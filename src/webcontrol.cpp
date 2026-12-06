#include "webcontrol.h"

#include <QDir>
#include <QCryptographicHash>
#include <QRegularExpression>
#include <QFile>
#include <QSaveFile>
#include <QStorageInfo>
#include <QTemporaryFile>
#include <QStandardPaths>
#include <QTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkInterface>
#include <QHash>
#include <QSet>
#include <QUrlQuery>
#include <QUuid>
#include <algorithm>
#include <cmath>
#include <tuple>
#include <qhttprequest.h>
#include <qhttpresponse.h>
#include <libupnpp/control/description.hxx>

#include "avtransport.h"
#include "connectivitydetector.h"
#include "directory.h"
#include "playlistmodel.h"
#include "renderingcontrol.h"
#include "services.h"
#include "settings.h"

static QUrl youtubeVideo(const QString &value) {
    const QUrl input{value.trimmed(), QUrl::StrictMode};
    if (!input.isValid() || (input.scheme() != "https" && input.scheme() != "http") ||
        !input.userInfo().isEmpty() || input.port() != -1)
        return {};

    const auto host = input.host();
    const auto path = input.path();
    QString id;
    if (host == "youtu.be") {
        id = path.mid(1);
    } else if (host == "youtube.com" || host == "www.youtube.com" || host == "m.youtube.com") {
        if (path == "/watch") id = QUrlQuery{input}.queryItemValue("v");
        else if (path.startsWith("/shorts/")) id = path.mid(8);
    }
    static const QRegularExpression videoId{QStringLiteral("\\A[A-Za-z0-9_-]{11}\\z")};
    if (!videoId.match(id).hasMatch()) return {};
    return QUrl{QStringLiteral("https://www.youtube.com/watch?v=") + id};
}

WebControl::WebControl(QObject *parent)
    : QObject{parent}, m_instanceId{QUuid::createUuid().toString(QUuid::Id128)} {
    auto *settings = Settings::instance();
    auto *playlist = PlaylistModel::instance();
    auto *av = Services::instance()->avTransport.get();
    connect(av, &AVTransport::subtitleChangeFinished, this,
            [this](const QString &status) { m_subtitleStatus = status; });
    connect(av, &AVTransport::preparingCompatiblePlayback, this, [this](const QString &id) {
        if (m_playbackId == id) {
            m_playbackStatus = "preparing";
            m_playbackProgress = 0;
        }
    });
    connect(av, &AVTransport::playbackPreparationProgress, this,
            [this](const QString &id, int progress) {
        if (m_playbackId == id) m_playbackProgress = progress;
    });
    connect(av, &AVTransport::playbackPreparationFinished, this,
            [this](const QString &id, bool succeeded) {
        if (m_playbackId != id) return;
        m_playbackStatus = succeeded ? "starting" : "failed";
        m_playbackProgress = succeeded ? 100 : -1;
        m_playbackError = succeeded ? QString{} : tr("A preparação do vídeo foi interrompida ou falhou.");
        m_playbackElapsed.restart();
    });
    connect(av, &Service::error, this, [this](Service::ErrorType error) {
        if (m_playbackId.isEmpty() || m_playbackStatus == "playing") return;
        m_playbackStatus = "failed";
        switch (error) {
            case Service::E_PlaybackConversion:
                m_playbackError = tr("Não foi possível preparar o vídeo para a TV.");
                break;
            case Service::E_LostConnection:
            case Service::E_NotInited:
                m_playbackError = tr("A conexão com a TV foi perdida.");
                break;
            default:
                m_playbackError = tr("A TV ou o Jupii retornou um erro ao iniciar o vídeo.");
                break;
        }
    });
    m_reconnectTimer.setInterval(250);
    connect(&m_reconnectTimer, &QTimer::timeout, this, &WebControl::retryRenderer);
    QFile queueFile{QDir{QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)}.filePath("youtube-queue.json")};
    if (queueFile.exists()) {
        if (!queueFile.open(QIODevice::ReadOnly)) m_youtubeQueueInvalid = true;
        else {
            QJsonParseError error;
            const auto data = QJsonDocument::fromJson(queueFile.readAll(), &error);
            if (error.error != QJsonParseError::NoError || !data.isArray()) m_youtubeQueueInvalid = true;
            else {
                m_youtubeQueue = data.array();
                for (const auto &item : m_youtubeQueue)
                    if (youtubeVideo(item.toObject().value("url").toString()).isEmpty() ||
                        item.toObject().value("request").toString().isEmpty()) m_youtubeQueueInvalid = true;
            }
        }
    }
    connect(playlist, &PlaylistModel::itemsAdded, this, [this] {
        if (m_youtubeStatus == "adding") finishYoutube(true);
        if (m_aacStatus == "adding") m_aacStatus = "done";
    });
    connect(playlist, &PlaylistModel::busyChanged, this, [this, playlist] {
        if (m_youtubeStatus == "adding" && !playlist->isBusy())
            finishYoutube(false);
        if (m_aacStatus == "adding" && !playlist->isBusy()) {
            m_aacStatus = "failed";
            m_aacError = tr("O arquivo foi salvo, mas não pôde ser adicionado à fila.");
        }
    });
    connect(&m_probe, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this](int code, QProcess::ExitStatus status) {
        if (m_probePath != m_mediaPath) { startProbe(); return; }
        const auto data = QJsonDocument::fromJson(m_probe.readAllStandardOutput()).object();
        if (status != QProcess::NormalExit || code != 0 || data.isEmpty()) {
            m_mediaStatus = "unavailable";
            return;
        }
        const auto duration = data.value("format").toObject().value("duration").toString().toDouble();
        if (std::isfinite(duration) && duration > 0) m_mediaDuration = duration;
        for (const auto &stream : data.value("streams").toArray()) {
            const auto info = stream.toObject();
            const auto codec = info.value("codec_name").toString();
            const auto type = info.value("codec_type").toString();
            if (!codec.isEmpty() && type == "video" && !m_videoCodecs.contains(codec)) m_videoCodecs << codec;
            if (!codec.isEmpty() && type == "audio" && !m_audioCodecs.contains(codec)) m_audioCodecs << codec;
            if (type == "subtitle" && (codec == "ass" || codec == "ssa" || codec == "subrip")) {
                const auto tags = info.value("tags").toObject();
                m_subtitleTracks.append(QJsonObject{
                    {"index", info.value("index")}, {"language", tags.value("language")},
                    {"title", tags.value("title")}});
            }
        }
        m_mediaStatus = "ready";
    });
    connect(&m_probe, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) m_mediaStatus = "unavailable";
    });
    connect(&m_aacConversion, &QProcess::readyReadStandardOutput, this, [this] {
        while (m_aacConversion.canReadLine()) {
            const auto line = m_aacConversion.readLine().trimmed();
            if (!line.startsWith("out_time_us=") || m_aacDuration <= 0) continue;
            bool valid = false;
            const auto micros = line.mid(sizeof("out_time_us=") - 1).toLongLong(&valid);
            if (valid && micros >= 0) {
                const auto percent = (micros / 1000000.0) / m_aacDuration * 100;
                m_aacProgress = qMax(m_aacProgress, static_cast<int>(qMin(99.0, percent)));
            }
        }
    });
    connect(&m_aacConversion, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this](int code, QProcess::ExitStatus status) {
        const auto output = m_aacTemporary->filePath("video.mkv");
        if (status != QProcess::NormalExit || code != 0 || QFileInfo{output}.size() <= 0 ||
            !QFile::rename(output, m_aacPath)) {
            qWarning() << "AAC conversion failed:" << m_aacConversion.readAllStandardError();
            m_aacStatus = "failed";
            m_aacError = tr("Não foi possível converter o áudio. O arquivo original foi preservado.");
        } else {
            m_aacStatus = "waiting";
            QTimer::singleShot(0, this, &WebControl::addConvertedVideo);
        }
        m_aacTemporary.reset();
    });
    connect(&m_aacConversion, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            m_aacStatus = "failed";
            m_aacError = tr("Não foi possível iniciar a conversão.");
            m_aacTemporary.reset();
        }
    });
    connect(&m_youtubeDownload, &QProcess::readyReadStandardOutput, this, [this] {
        m_youtubeOutput += m_youtubeDownload.readAllStandardOutput();
        if (m_youtubeInspecting) return;
        int end;
        while ((end = m_youtubeOutput.indexOf('\n')) >= 0) {
            const auto line = QString::fromUtf8(m_youtubeOutput.left(end)).trimmed();
            m_youtubeOutput.remove(0, end + 1);
            if (line.startsWith("title:")) m_youtubeTitle = line.mid(6);
            static const QRegularExpression percent{QStringLiteral("^progress:\\s*([0-9.]+)%")};
            const auto match = percent.match(line);
            if (match.hasMatch()) m_youtubeProgress = qBound(0, qRound(match.captured(1).toDouble()), 100);
        }
    });
    connect(&m_youtubeDownload, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this](int code, QProcess::ExitStatus status) {
        if (m_youtubeInspecting) {
            m_youtubeInspecting = false;
            m_youtubeOutput += m_youtubeDownload.readAllStandardOutput();
            const auto info = QJsonDocument::fromJson(m_youtubeOutput).object();
            m_youtubeOutput.clear();
            if (status != QProcess::NormalExit || code != 0 || info.isEmpty()) {
                qWarning() << "YouTube metadata failed:" << m_youtubeDownload.readAllStandardError();
                m_youtubeError = tr("Não foi possível obter os dados do vídeo.");
                finishYoutube(false);
                m_youtubeTemporary.reset();
                return;
            }
            const auto manual = info.value("subtitles").toObject();
            const auto automatic = info.value("automatic_captions").toObject();
            const auto language = info.value("language").toString();
            QString subtitles;
            if (!language.isEmpty() && manual.contains(language)) subtitles = language;
            else if (!language.isEmpty() && automatic.contains(language + "-orig")) subtitles = language + "-orig";
            else if (!language.isEmpty() && automatic.contains(language)) subtitles = language;
            else if (manual.contains("en")) subtitles = "en";
            else if (automatic.contains("en-orig")) subtitles = "en-orig";
            else if (automatic.contains("en")) subtitles = "en";
            startYoutubeDownload(subtitles);
            return;
        }
        const auto output = m_youtubeTemporary->filePath("video.mkv");
        if (status != QProcess::NormalExit || code != 0 || QFileInfo{output}.size() <= 0 ||
            !QFile::rename(output, m_youtubePath)) {
            const auto error = m_youtubeDownload.readAllStandardError();
            qWarning() << "YouTube download failed:" << error;
            if (error.contains("subtitles") && error.contains("HTTP Error 429"))
                m_youtubeError = tr("O YouTube limitou o download da legenda. Tente novamente mais tarde.");
            finishYoutube(false);
        } else {
            m_youtubeStatus = "waiting";
            addDownloadedYoutube();
        }
        m_youtubeTemporary.reset();
    });
    connect(&m_youtubeDownload, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            m_youtubeError = tr("Não foi possível iniciar o yt-dlp.");
            finishYoutube(false);
            m_youtubeTemporary.reset();
        }
    });
    if (settings->getWebControlToken().isEmpty()) resetToken();
    connect(&m_server, &QHttpServer::newRequest, this, &WebControl::request);
    connect(settings, &Settings::webControlEnabledChanged, this, &WebControl::restart);
    connect(ConnectivityDetector::instance(), &ConnectivityDetector::networkStateChanged,
            this, &WebControl::changed);
    restart();
    if (!m_youtubeQueueInvalid && !m_youtubeQueue.isEmpty())
        QTimer::singleShot(0, this, &WebControl::startNextYoutube);
}

void WebControl::selectMedia(const PlaylistItem *item) {
    m_mediaId = item ? item->id() : QString{};
    m_mediaName = item ? item->name() : QString{};
    m_mediaPath = item && item->itemType() == ContentServer::ItemType_LocalFile ? item->path() : QString{};
    if (!QFileInfo{m_mediaPath}.isFile()) m_mediaPath.clear();
    m_videoCodecs.clear();
    m_audioCodecs.clear();
    m_subtitleTracks = {};
    m_mediaDuration = 0;
    m_mediaStatus = m_mediaPath.isEmpty() ? "unavailable" : "probing";
    if (m_probe.state() != QProcess::NotRunning) { m_probePath.clear(); m_probe.kill(); }
    else startProbe();
}

void WebControl::startProbe() {
    if (m_mediaPath.isEmpty()) return;
    m_probePath = m_mediaPath;
    m_probe.start("ffprobe", {"-v", "error", "-show_entries", "stream=index,codec_type,codec_name:stream_tags=language,title:format=duration",
                              "-of", "json", m_mediaPath});
}

void WebControl::retryRenderer() {
    const auto services = Services::instance();
    const auto av = services->avTransport;
    const auto directory = Directory::instance();
    if (!m_reconnectStarted && !directory->getBusy() &&
        directory->getDeviceDescs().contains(m_reconnectDevice)) {
        m_reconnectStarted = av->init(m_reconnectDevice);
        if (m_reconnectStarted) services->renderingControl->init(m_reconnectDevice);
    }

    if (m_reconnectStarted && av->getInited() && !av->getBusy() &&
        av->getDeviceId() == m_reconnectDevice && av->getTransportState() != AVTransport::Unknown)
        m_reconnectStatus = "connected";
    else if (m_reconnectElapsed.hasExpired(20000) ||
             (m_reconnectStarted && !av->isInitedOrIniting() && !av->getBusy()))
        m_reconnectStatus = "failed";
    else
        return;
    m_reconnectTimer.stop();
}

void WebControl::addConvertedVideo() {
    if (m_aacStatus != "waiting") return;
    auto *playlist = PlaylistModel::instance();
    if (playlist->pathExists(m_aacPath)) { m_aacStatus = "done"; return; }
    if (playlist->isBusy() || playlist->isRefreshing()) {
        QTimer::singleShot(1000, this, &WebControl::addConvertedVideo);
        return;
    }
    m_aacStatus = "adding";
    playlist->addItemPath(m_aacPath, ContentServer::Type::Type_Video);
}

bool WebControl::saveYoutubeQueue(const QJsonArray &queue) {
    const auto dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (!QDir{}.mkpath(dir)) return false;
    QSaveFile file{QDir{dir}.filePath("youtube-queue.json")};
    const auto data = QJsonDocument{queue}.toJson(QJsonDocument::Compact);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.commit();
}

void WebControl::finishYoutube(bool success) {
    if (m_youtubeQueue.isEmpty()) return;
    const auto item = m_youtubeQueue.first().toObject();
    auto remaining = m_youtubeQueue;
    remaining.removeFirst();
    if (!saveYoutubeQueue(remaining)) {
        m_youtubeStatus = "failed";
        m_youtubeError = tr("Não foi possível salvar a fila de downloads. Reinicie o Jupii para tentar novamente.");
        m_youtubeQueueInvalid = true;
        return;
    }
    m_youtubeQueue = remaining;
    m_youtubeStatus = success ? "added" : "failed";
    if (!success) m_youtubeLastFailure = QJsonObject{{"url", item.value("url")},
        {"error", m_youtubeError.isEmpty() ? tr("Não foi possível baixar o vídeo.") : m_youtubeError}};
    if (!m_youtubeQueue.isEmpty()) QTimer::singleShot(0, this, &WebControl::startNextYoutube);
}

void WebControl::startNextYoutube() {
    if (m_youtubeQueueInvalid || m_youtubeQueue.isEmpty() ||
        m_youtubeStatus == "pending" || m_youtubeStatus == "waiting" || m_youtubeStatus == "adding") return;
    const auto item = m_youtubeQueue.first().toObject();
    m_youtubeRequest = item.value("request").toString();
    m_youtubeUrl = youtubeVideo(item.value("url").toString());
    m_youtubeProgress = -1;
    m_youtubeError.clear();
    m_youtubeOutput.clear();
    m_youtubeTitle.clear();
    const auto folder = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation) + "/youtube";
    if (!QDir{}.mkpath(folder)) {
        m_youtubeError = tr("Não foi possível criar a pasta de vídeos.");
        finishYoutube(false);
        return;
    }
    const auto id = QString::fromLatin1(QCryptographicHash::hash(m_youtubeUrl.toEncoded(), QCryptographicHash::Sha256).toHex());
    m_youtubePath = QDir{folder}.filePath(id + ".mkv");
    if (QFileInfo::exists(m_youtubePath)) {
        m_youtubeStatus = "waiting";
        addDownloadedYoutube();
    } else {
        m_youtubeTemporary = std::make_unique<QTemporaryDir>(folder + "/.youtube-XXXXXX");
        if (!m_youtubeTemporary->isValid()) {
            m_youtubeError = tr("Não foi possível preparar o download.");
            m_youtubeTemporary.reset();
            finishYoutube(false);
            return;
        }
        m_youtubeStatus = "pending";
        m_youtubeInspecting = true;
        m_youtubeDownload.start("yt-dlp", {"--force-ipv4", "--ignore-config", "--no-playlist",
            "--socket-timeout", "10", "--retries", "1", "--skip-download", "--dump-single-json", "--", m_youtubeUrl.toString()});
    }
}

void WebControl::startYoutubeDownload(const QString &subtitles) {
    QStringList args{"--force-ipv4", "--ignore-config", "--no-playlist", "--progress", "--newline",
        "--progress-template", "download:progress:%(progress._percent_str)s",
        "--print", "before_dl:title:%(title)s", "--socket-timeout", "10", "--retries", "1",
        "-f", "bv[vcodec=vp9][height<=1080][fps<=60]+ba[acodec^=mp4a]",
        "--merge-output-format", "mkv", "--sponsorblock-remove", "all", "--force-keyframes-at-cuts",
        "--postprocessor-args", "ModifyChapters+ffmpeg_o:-c:v libvpx-vp9 -c:a copy -c:s copy -deadline realtime -cpu-used 4"};
    if (!subtitles.isEmpty()) args << "--write-subs" << "--write-auto-subs" << "--sub-langs" << subtitles
        << "--sub-format" << "srt/vtt" << "--convert-subs" << "srt" << "--embed-subs";
    args << "-o" << m_youtubeTemporary->filePath("video.mkv") << "--" << m_youtubeUrl.toString();
    m_youtubeDownload.start("yt-dlp", args);
}

void WebControl::addDownloadedYoutube() {
    if (m_youtubeStatus != "waiting") return;
    auto *playlist = PlaylistModel::instance();
    if (playlist->isBusy() || playlist->isRefreshing()) {
        QTimer::singleShot(1000, this, &WebControl::addDownloadedYoutube);
        return;
    }
    m_youtubeStatus = "adding";
    playlist->addItemPath(m_youtubePath, ContentServer::Type::Type_Video, m_youtubeTitle);
}

void WebControl::resetToken() {
    Settings::instance()->setWebControlToken(QUuid::createUuid().toString(QUuid::Id128));
    emit changed();
}

static bool webControlEnabled() {
    return qEnvironmentVariableIsSet("JUPII_HEADLESS") ||
           Settings::instance()->getWebControlEnabled();
}

void WebControl::restart() {
    m_server.close();
    m_error.clear();
    if (webControlEnabled() &&
        !m_server.listen(QHostAddress::AnyIPv4, 9093))
        m_error = tr("Cannot start web control on port 9093. Check if another app is using it.");
    emit changed();
}

QStringList WebControl::urls() const {
    QStringList urls;
    if (!webControlEnabled() || !m_error.isEmpty()) return urls;
    for (const auto &address : QNetworkInterface::allAddresses()) {
        if (address.protocol() == QAbstractSocket::IPv4Protocol && !address.isLoopback())
            urls << QStringLiteral("http://%1:9093/#%2").arg(
                address.toString(), Settings::instance()->getWebControlToken());
    }
    urls.removeDuplicates();
    return urls;
}

static QString trashableVideo(const PlaylistItem &item, const QString &folder) {
    if (folder.isEmpty() || item.itemType() != ContentServer::ItemType_LocalFile)
        return {};
    const auto root = QFileInfo{folder}.canonicalFilePath();
    const QFileInfo file{item.path()};
    if (root.isEmpty() || !file.isFile() || file.isSymLink()) return {};
    const auto path = file.canonicalFilePath();
    if (!path.startsWith((root.endsWith('/') ? root : root + '/')) ||
        ContentServer::getContentTypeByExtension(path) != ContentServer::Type::Type_Video)
        return {};
    return path;
}

static bool isMoeSeasonName(const QString &name) {
    static const QRegularExpression namePattern{
        QStringLiteral("\\Amoeseason-[a-f0-9]{20}-[0-9]+\\.[A-Za-z0-9]+\\z")};
    return namePattern.match(name).hasMatch() &&
        ContentServer::getContentTypeByExtension(name) == ContentServer::Type::Type_Video;
}

static bool isMoeSeasonFile(const QFileInfo &file) {
    return file.isFile() && !file.isSymLink() && isMoeSeasonName(file.fileName());
}

void WebControl::request(QHttpRequest *req, QHttpResponse *resp) {
    auto send = [resp](int status, const QByteArray &body, const QString &type = "application/json; charset=utf-8", bool flush = false) {
        resp->setHeader("Content-Type", type);
        resp->setHeader("Content-Length", QString::number(body.size()));
        resp->setHeader("Connection", "close");
        resp->setHeader("Cache-Control", "no-store");
        resp->setHeader("X-Content-Type-Options", "nosniff");
        resp->setHeader("Referrer-Policy", "no-referrer");
        resp->setHeader("Content-Security-Policy", "default-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'self'");
        resp->writeHead(status);
        if (flush) {
            resp->write(body);
            resp->flush();
            resp->end();
        } else resp->end(body);
    };
    const auto path = req->url().path();
    if (req->method() == QHttpRequest::HTTP_GET &&
        (path == "/" || path == "/control.js" || path == "/style.css")) {
        QFile file{":/web/" + (path == "/" ? QString{"index.html"} : path.mid(1))};
        if (!file.open(QIODevice::ReadOnly)) return send(404, "{}");
        return send(200, file.readAll(), path.endsWith(".js") ? "text/javascript; charset=utf-8" :
                    path.endsWith(".css") ? "text/css; charset=utf-8" : "text/html; charset=utf-8");
    }
    if (req->header("authorization") != "Bearer " + Settings::instance()->getWebControlToken())
        return send(401, R"({"error":"Abra o link com a chave nas configurações do Jupii."})");
    const auto origin = req->header("origin");
    if (!origin.isEmpty() && origin != "http://" + req->header("host"))
        return send(403, R"({"error":"Origem não permitida."})");

    auto *playlist = PlaylistModel::instance();
    auto av = Services::instance()->avTransport;
    auto rc = Services::instance()->renderingControl;
    auto *directory = Directory::instance();
    const auto &devices = directory->getDeviceDescs();
    if (path == "/api/state" && req->method() == QHttpRequest::HTTP_GET) {
        const auto activeId = playlist->activeId();
        if (activeId != m_lastActiveId) {
            m_lastActiveId = activeId;
            selectMedia(playlist->getActiveItem());
        }
        QJsonArray queue, renderers;
        for (int i = 0; i < playlist->rowCount(); ++i) {
            const auto *item = qobject_cast<PlaylistItem *>(playlist->readRow(i));
            const auto filename = item->itemType() == ContentServer::ItemType_LocalFile
                ? QFileInfo{item->path()}.fileName() : QString{};
            queue.append(QJsonObject{{"id", item->id()}, {"name", item->name()}, {"active", item->active()},
                {"filename", filename},
                {"trashable", !trashableVideo(*item, Settings::instance()->getWatchedVideoFolder()).isEmpty()}});
        }
        for (const auto &device : devices) {
            if (QString::fromStdString(device.deviceType).contains("MediaRenderer", Qt::CaseInsensitive))
                renderers.append(QJsonObject{{"id", QString::fromStdString(device.UDN)},
                                             {"name", QString::fromStdString(device.friendlyName)}});
        }
        if (!m_playbackId.isEmpty() && m_playbackStatus != "playing") {
            if (av->getTransportState() == AVTransport::Playing &&
                activeId == m_playbackId && av->getCurrentId() == QUrl{activeId}) {
                m_playbackStatus = "playing";
                m_playbackError.clear();
            } else if ((m_playbackStatus == "requested" || m_playbackStatus == "starting") &&
                       m_playbackElapsed.hasExpired(20000)) {
                m_playbackStatus = "failed";
                m_playbackError = tr("A TV não confirmou o início da reprodução.");
            }
        }
        const bool subtitleAvailable = av->getInited() && av->isLgRenderer() &&
            !activeId.isEmpty() && activeId == m_mediaId && av->getCurrentId() == QUrl{activeId} &&
            QFileInfo{m_mediaPath}.suffix().compare("mkv", Qt::CaseInsensitive) == 0 &&
            !m_subtitleTracks.isEmpty();
        return send(200, QJsonDocument{QJsonObject{
            {"instanceId", m_instanceId},
            {"subtitles", QJsonObject{
                {"id", subtitleAvailable ? activeId : QString{}},
                {"tracks", subtitleAvailable ? m_subtitleTracks : QJsonArray{}},
                {"selection", av->subtitleSelection(activeId)},
                {"status", m_subtitleItem == activeId ? m_subtitleStatus : QString{}}}},
            {"lastDeviceId", Settings::instance()->getLastRenderer()},
            {"reconnectStatus", m_reconnectStatus},
            {"playbackRequest", QJsonObject{{"id", m_playbackId}, {"name", m_playbackName},
                {"status", m_playbackStatus}, {"progress", m_playbackProgress},
                {"error", m_playbackError}}},
            {"queue", queue}, {"devices", renderers}, {"deviceId", av->getDeviceId()},
            {"discovering", directory->getBusy()}, {"discoveryReady", directory->getInited()},
            {"connected", av->getInited()}, {"playing", av->getTransportState() == AVTransport::Playing},
            {"youtubeRequest", m_youtubeRequest}, {"youtubeStatus", m_youtubeStatus},
            {"youtubeProgress", m_youtubeProgress}, {"youtubeError", m_youtubeError},
            {"youtubeQueue", m_youtubeQueue}, {"youtubeLastFailure", m_youtubeLastFailure},
            {"mediaInfo", QJsonObject{{"id", m_mediaId}, {"name", m_mediaName}, {"status", m_mediaStatus},
                {"video", QJsonArray::fromStringList(m_videoCodecs)}, {"audio", QJsonArray::fromStringList(m_audioCodecs)}}},
            {"aacStatus", m_aacStatus}, {"aacError", m_aacError}, {"aacName", m_aacName}, {"aacProgress", m_aacProgress},
            {"busy", playlist->isBusy()}, {"title", av->getCurrentTitle()},
            {"canRescanVideoFolder", !Settings::instance()->getWatchedVideoFolder().isEmpty() &&
                directory->getInited() && !playlist->isBusy() && !playlist->isRefreshing()},
            {"volume", rc->getVolume()}, {"volumeSupported", rc->getInited()},
            {"mute", rc->getMute()}, {"position", av->getRelativeTimePosition()},
            {"duration", av->getCurrentTrackDuration()}, {"seekSupported", av->getSeekSupported()},
            {"nextSupported", playlist->isNextSupported()}, {"prevSupported", playlist->isPrevSupported()}
        }}.toJson(QJsonDocument::Compact));
    }
    if (!path.startsWith("/api/")) return send(404, "{}");
    if (req->method() != QHttpRequest::HTTP_POST) return send(405, "{}");
    if (path == "/api/restart") {
        if (m_restartPending) return send(409, R"({"error":"O Jupii já está reiniciando."})");
        m_restartPending = true;
        connect(resp, &QHttpResponse::allBytesWritten, this, &WebControl::restartRequested,
                Qt::QueuedConnection);
        connect(resp, &QObject::destroyed, this, [this] { m_restartPending = false; });
        return send(202, QJsonDocument{QJsonObject{{"instanceId", m_instanceId}}}
                             .toJson(QJsonDocument::Compact), "application/json; charset=utf-8", true);
    }
    const QUrlQuery query{req->url()};
    const auto value = query.queryItemValue("value", QUrl::FullyDecoded);
    if (path == "/api/moeseason-ensure-retention") {
        const auto folder = Settings::instance()->getWatchedVideoFolder();
        if (folder.isEmpty() || !QFileInfo{folder}.isDir())
            return send(409, R"({"error":"Configure a pasta de vídeos monitorada no Jupii."})");
        if (playlist->isBusy() || playlist->isRefreshing())
            return send(409, R"({"error":"Aguarde a atualização da fila."})");

        bool limitValid = false;
        const auto limit = query.queryItemValue("limit", QUrl::FullyDecoded).toLongLong(&limitValid);
        const auto filesDocument = QJsonDocument::fromJson(query.queryItemValue("files", QUrl::FullyDecoded).toUtf8());
        const auto filesArray = filesDocument.array();
        constexpr qint64 maxLimit = 5;
        if (!limitValid || limit <= 0 || limit > maxLimit || !filesDocument.isArray() || filesArray.size() > 512)
            return send(400, R"({"error":"Parâmetros de armazenamento inválidos."})");

        QHash<QString, qint64> requestedFiles;
        for (const auto &entry : filesArray) {
            const auto object = entry.toObject();
            const auto name = object.value("name").toString();
            if (!isMoeSeasonName(name) || requestedFiles.contains(name))
                return send(400, R"({"error":"Arquivo MoeSeason inválido."})");
            requestedFiles.insert(name, 1);
        }

        QHash<QString, QString> queueIds;
        QString activeId;
        for (int index = 0; index < playlist->rowCount(); ++index) {
            const auto *item = qobject_cast<PlaylistItem *>(playlist->readRow(index));
            if (!item || item->itemType() != ContentServer::ItemType_LocalFile) continue;
            const auto name = QFileInfo{item->path()}.fileName();
            if (!isMoeSeasonFile(QFileInfo{item->path()})) continue;
            queueIds.insert(name, item->id());
            if (item->active()) activeId = item->id();
        }
        qint64 requestedCount = 0;
        for (auto it = requestedFiles.cbegin(); it != requestedFiles.cend(); ++it) {
            if (queueIds.value(it.key()).isEmpty()) requestedCount++;
        }
        if (requestedCount > limit)
            return send(409, R"({"error":"O lote excede o limite de cinco arquivos do Jupii."})");

        struct ManagedFile {
            QString name;
            QString path;
            QString queueId;
            qint64 size;
            qint64 modified;
        };
        QList<ManagedFile> managed;
        qint64 currentCount = 0;
        const auto entries = QDir{folder}.entryInfoList(QDir::Files | QDir::NoSymLinks, QDir::Name);
        for (const auto &file : entries) {
            if (!isMoeSeasonFile(file)) continue;
            currentCount++;
            managed.push_back({file.fileName(), file.absoluteFilePath(), queueIds.value(file.fileName()), file.size(),
                               file.lastModified().toMSecsSinceEpoch()});
        }
        const auto beforeCount = currentCount;
        QJsonArray deleted;
        auto deleteFile = [&](const ManagedFile &file) {
            if (!file.queueId.isEmpty() && file.queueId != activeId && !playlist->remove(file.queueId))
                return false;
            if (!QFile::remove(file.path)) return false;
            deleted.append(QJsonObject{{"name", file.name}, {"size", file.size}});
            currentCount = std::max<qint64>(0, currentCount - 1);
            return true;
        };

        QSet<QString> protectedNames;
        for (auto it = requestedFiles.cbegin(); it != requestedFiles.cend(); ++it) {
            const auto queueId = queueIds.value(it.key());
            if (!queueId.isEmpty()) {
                protectedNames.insert(it.key());
                continue;
            }
            const auto existing = std::find_if(managed.cbegin(), managed.cend(), [&](const auto &file) {
                return file.name == it.key();
            });
            if (existing != managed.cend() && !deleteFile(*existing))
                return send(409, R"({"error":"Não foi possível substituir um arquivo antigo do MoeSeason."})");
        }

        QList<ManagedFile> candidates;
        for (const auto &file : managed) {
            if (!protectedNames.contains(file.name) && requestedFiles.value(file.name, 0) == 0)
                candidates.push_back(file);
        }
        std::sort(candidates.begin(), candidates.end(), [](const auto &left, const auto &right) {
            return std::tie(left.modified, left.name) < std::tie(right.modified, right.name);
        });
        while (currentCount > limit - requestedCount && !candidates.isEmpty()) {
            const auto candidate = candidates.takeFirst();
            if (candidate.queueId == activeId) continue;
            if (!deleteFile(candidate))
                return send(409, R"({"error":"Não foi possível remover um arquivo antigo do MoeSeason."})");
        }
        if (currentCount > limit - requestedCount)
            return send(409, R"({"error":"Não há espaço suficiente sem remover o episódio em reprodução."})");

        return send(200, QJsonDocument{QJsonObject{
            {"ok", true}, {"limit", limit}, {"beforeCount", beforeCount},
            {"requiredCount", requestedCount}, {"afterCount", currentCount}, {"deleted", deleted},
        }}.toJson(QJsonDocument::Compact));
    }
    if (path == "/api/youtube") {
        const auto url = youtubeVideo(value);
        if (url.isEmpty())
            return send(400, R"({"error":"Cole um link para um vídeo do YouTube."})");
        if (m_youtubeQueueInvalid) return send(500, R"({"error":"Não foi possível carregar ou salvar a fila de downloads."})");
        const auto request = QUuid::createUuid().toString(QUuid::Id128);
        auto queue = m_youtubeQueue;
        queue.append(QJsonObject{{"request", request}, {"url", url.toString()}});
        if (!saveYoutubeQueue(queue)) return send(500, R"({"error":"Não foi possível salvar a fila de downloads."})");
        m_youtubeQueue = queue;
        if (m_youtubeLastFailure.value("url").toString() == url.toString()) m_youtubeLastFailure = {};
        QTimer::singleShot(0, this, &WebControl::startNextYoutube);
        return send(202, QJsonDocument{QJsonObject{{"request", request}}}
                             .toJson(QJsonDocument::Compact));
    }
    if (path == "/api/upload") {
        const auto folder = Settings::instance()->getWatchedVideoFolder();
        if (folder.isEmpty() || !QFileInfo{folder}.isDir())
            return send(409, R"({"error":"Configure a pasta de vídeos monitorada no Jupii."})");
        if (value.isEmpty() || value.startsWith('.') || value.contains('/') ||
            value.contains('\\') || value.contains(QChar::Null) ||
            ContentServer::getContentTypeByExtension(value) != ContentServer::Type::Type_Video)
            return send(400, R"({"error":"Escolha um arquivo de vídeo com formato reconhecido."})");

        bool validLength = false;
        const auto length = req->header("content-length").toLongLong(&validLength);
        constexpr qint64 limit = 20LL * 1024 * 1024 * 1024;
        if (!validLength || length <= 0 || length > limit)
            return send(413, R"({"error":"Envie um arquivo de até 20 GiB."})");
        const auto available = QStorageInfo{folder}.bytesAvailable();
        if (available >= 0 && length > available)
            return send(507, R"({"error":"Espaço insuficiente na pasta de vídeos."})");

        const auto target = QDir{folder}.filePath(value);
        if (QFileInfo::exists(target))
            return send(409, R"({"error":"Já existe um arquivo com esse nome."})");
        auto file = std::make_shared<QTemporaryFile>(QDir{folder}.filePath(".jupii-upload-XXXXXX"));
        if (!file->open())
            return send(507, R"({"error":"Não foi possível gravar na pasta de vídeos."})");

        connect(req, &QHttpRequest::data, resp, [file, length](const QByteArray &data) {
            if (file->isOpen() && (data.size() > length - file->pos() ||
                                  file->write(data) != data.size()))
                file->close();
        });
        connect(req, &QHttpRequest::end, resp, [req, file, length, target, send] {
            if (!req->successful()) return;
            if (!file->isOpen() || file->pos() != length || !file->flush())
                return send(507, R"({"error":"Não foi possível salvar o vídeo completo."})");
            if (!file->rename(target))
                return send(409, R"({"error":"Não foi possível salvar o vídeo com esse nome."})");
            file->setAutoRemove(false);
            send(201, QJsonDocument{QJsonObject{{"ok", true}, {"filename", QFileInfo{target}.fileName()}}}
                          .toJson(QJsonDocument::Compact));
        });
        return;
    }

    bool numberValid = false;
    const auto number = value.toInt(&numberValid);
    if (path == "/api/media") {
        const auto *item = qobject_cast<PlaylistItem *>(playlist->find(value));
        if (!item) return send(404, R"({"error":"O item já saiu da fila."})");
        selectMedia(item);
        return send(202, R"({"ok":true})");
    }
    if (path == "/api/convert-aac") {
        if (m_aacStatus == "converting" || m_aacStatus == "waiting" || m_aacStatus == "adding")
            return send(409, R"({"error":"Aguarde a conversão atual terminar."})");
        const auto *item = qobject_cast<PlaylistItem *>(playlist->find(value));
        if (!item || item->id() != m_mediaId || item->path() != m_mediaPath || m_mediaStatus != "ready" ||
            m_videoCodecs.isEmpty() || m_audioCodecs.isEmpty())
            return send(400, R"({"error":"Selecione um arquivo de vídeo local com áudio."})");
        if (m_audioCodecs.size() == 1 && m_audioCodecs.first() == "aac")
            return send(409, R"({"error":"O áudio deste vídeo já é AAC."})");
        const QFileInfo source{m_mediaPath};
        if (!source.isFile() || source.isSymLink())
            return send(400, R"({"error":"O arquivo não está disponível para conversão."})");
        m_aacPath = source.dir().filePath(source.completeBaseName() + ".aac.mkv");
        if (QFileInfo::exists(m_aacPath))
            return send(409, R"({"error":"Já existe uma cópia AAC com esse nome."})");
        m_aacTemporary = std::make_unique<QTemporaryDir>(source.dir().filePath(".jupii-aac-XXXXXX"));
        if (!m_aacTemporary->isValid()) {
            m_aacTemporary.reset();
            return send(500, R"({"error":"Não foi possível criar o arquivo de conversão."})");
        }
        m_aacStatus = "converting";
        m_aacError.clear();
        m_aacName = item->name();
        m_aacDuration = m_mediaDuration;
        m_aacProgress = -1;
        m_aacConversion.start("ffmpeg", {"-nostdin", "-hide_banner", "-loglevel", "error",
            "-nostats", "-progress", "file:/dev/stdout", "-n", "-i", m_mediaPath,
            "-map", "0", "-map_metadata", "0", "-map_chapters", "0", "-c", "copy", "-c:a", "aac", "-b:a", "192k",
            "-f", "matroska", m_aacTemporary->filePath("video.mkv")});
        return send(202, R"({"ok":true})");
    }
    if (path == "/api/rescan-video-folder") {
        if (Settings::instance()->getWatchedVideoFolder().isEmpty())
            return send(409, R"({"error":"Configure a pasta monitorada no Jupii."})");
        if (!playlist->rescanVideoFolder())
            return send(409, R"({"error":"Aguarde a atualização da fila."})");
        return send(200, R"({"ok":true})");
    }
    if (path == "/api/sort") {
        if (playlist->isBusy() || playlist->isRefreshing())
            return send(409, R"({"error":"Aguarde a atualização da fila."})");
        playlist->sortAlphabetically();
        return send(200, R"({"ok":true})");
    }
    if (path == "/api/move-up" || path == "/api/move-down" ||
        path == "/api/move-top" || path == "/api/move-bottom") {
        if (playlist->isBusy() || playlist->isRefreshing())
            return send(409, R"({"error":"Aguarde a atualização da fila."})");
        const auto index = playlist->indexFromId(value);
        if (index < 0) return send(404, R"({"error":"O item já saiu da fila."})");
        const auto last = playlist->rowCount() - 1;
        auto destination = index;
        if (path == "/api/move-up") destination = index - 1;
        else if (path == "/api/move-down") destination = index + 1;
        else if (path == "/api/move-top") destination = 0;
        else destination = last;
        if (destination < 0 || destination > last || destination == index)
            return send(409, R"({"error":"O item já está no limite da fila."})");
        playlist->moveItemByIndex(index, destination);
        return send(200, R"({"ok":true})");
    }
    if (path == "/api/remove" || path == "/api/trash") {
        if (playlist->isBusy() || playlist->isRefreshing())
            return send(409, R"({"error":"Aguarde a atualização da fila."})");
        auto *item = qobject_cast<PlaylistItem *>(playlist->find(value));
        if (!item) return send(404, R"({"error":"O item já saiu da fila."})");
        if (path == "/api/trash") {
            const auto file = trashableVideo(*item, Settings::instance()->getWatchedVideoFolder());
            if (file.isEmpty())
                return send(400, R"({"error":"Apenas vídeos da pasta monitorada podem ir para a lixeira."})");
            if (!QFile::moveToTrash(file))
                return send(409, R"({"error":"Não foi possível mover o vídeo para a lixeira."})");
        }
        if (!playlist->remove(value))
            return send(409, R"({"error":"Não foi possível tirar o item da fila."})");
        return send(200, R"({"ok":true})");
    }
    if (path == "/api/subtitle") {
        const auto item = playlist->getActiveItem();
        bool valid = false;
        const int selection = query.queryItemValue("track").toInt(&valid);
        if (!item || item->id() != value || m_mediaId != value ||
            QFileInfo{m_mediaPath}.suffix().compare("mkv", Qt::CaseInsensitive) != 0 ||
            m_subtitleTracks.isEmpty() || !valid ||
            (selection != ContentServer::NoSubtitle &&
             selection != ContentServer::AutomaticSubtitle &&
             std::none_of(m_subtitleTracks.begin(), m_subtitleTracks.end(),
                          [selection](const QJsonValue &entry) {
                              return entry.toObject().value("index").toInt(-1) == selection;
                          })))
            return send(400, R"({"error":"Faixa de legenda indisponível para o vídeo atual."})");
        if (!av->changeSubtitle(value, selection))
            return send(409, R"({"error":"Não foi possível iniciar a troca de legenda."})");
        m_subtitleItem = value;
        m_subtitleStatus = "preparing";
        return send(202, R"({"ok":true})");
    }

    if (path == "/api/reconnect") {
        if (m_reconnectTimer.isActive() || !directory->getInited() ||
            av->getBusy() || rc->getBusy())
            return send(409, R"({"error":"Aguarde a conexão atual terminar."})");
        const auto last = Settings::instance()->getLastRenderer();
        const auto target = value.isEmpty() ? last : value;
        const auto device = devices.constFind(target);
        if (target.isEmpty() || (target != last &&
            (device == devices.cend() || !QString::fromStdString(device->deviceType).contains("MediaRenderer", Qt::CaseInsensitive))))
            return send(400, R"({"error":"Selecione uma TV para reconectar."})");

        m_playbackId.clear();
        m_playbackStatus.clear();
        av->deInit();
        rc->deInit();
        m_reconnectDevice = target;
        m_reconnectStatus = "pending";
        m_reconnectStarted = false;
        m_reconnectElapsed.start();
        if (device == devices.cend() && !directory->getBusy()) directory->discover();
        m_reconnectTimer.start();
        retryRenderer();
        return send(202, R"({"ok":true})");
    }

    if (path == "/api/discover") {
        if (m_reconnectTimer.isActive() || directory->getBusy() || !directory->getInited()) return send(409, R"({"error":"Busca de dispositivos indisponível agora."})");
        directory->discover();
    } else if (path == "/api/device") {
        if (m_reconnectTimer.isActive())
            return send(409, R"({"error":"Aguarde a reconexão terminar."})");
        m_reconnectStatus.clear();
        const auto device = devices.constFind(value);
        if (device == devices.cend() || !QString::fromStdString(device->deviceType).contains("MediaRenderer", Qt::CaseInsensitive))
            return send(400, R"({"error":"Dispositivo inválido."})");
        rc->init(value);
        av->init(value);
    } else {
        if (!av->getInited()) return send(409, R"({"error":"Selecione uma TV ou dispositivo primeiro."})");
        if (path == "/api/play") {
            if (playlist->isBusy()) return send(409, R"({"error":"Aguarde a atualização da fila."})");
            if (value.isEmpty()) playlist->play();
            else {
                const auto item = qobject_cast<PlaylistItem *>(playlist->find(value));
                if (!item || !playlist->play(value))
                    return send(400, R"({"error":"Item indisponível."})");
                m_playbackId = value;
                m_playbackName = item->name();
                m_playbackStatus = "requested";
                m_playbackProgress = -1;
                m_playbackError.clear();
                m_playbackElapsed.start();
            }
        } else if (path == "/api/pause") playlist->pause();
        else if (path == "/api/next" && playlist->isNextSupported()) playlist->next();
        else if (path == "/api/previous" && playlist->isPrevSupported()) playlist->prev();
        else if (path == "/api/stop") {
            m_playbackId.clear();
            m_playbackStatus.clear();
            m_playbackProgress = -1;
            av->stop();
        }
        else if (path == "/api/volume" && rc->getInited() && numberValid && number >= 0 && number <= 100) rc->setVolume(number);
        else if (path == "/api/mute" && rc->getInited() && (value == "true" || value == "false")) rc->setMute(value == "true");
        else if (path == "/api/seek" && av->getSeekSupported() && numberValid && number >= 0 && number <= av->getCurrentTrackDuration()) av->seek(number);
        else return send(400, R"({"error":"Comando inválido ou indisponível."})");
    }
    send(200, R"({"ok":true})");
}
