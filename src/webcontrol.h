#ifndef WEBCONTROL_H
#define WEBCONTROL_H

#include <QObject>
#include <QStringList>
#include <QProcess>
#include <QTemporaryDir>
#include <QUrl>
#include <QJsonArray>
#include <QJsonObject>
#include <QElapsedTimer>
#include <QTimer>
#include <memory>
#include <qhttpserver.h>

class QHttpRequest;
class QHttpResponse;
class PlaylistItem;

class WebControl : public QObject {
    Q_OBJECT
    Q_PROPERTY(QStringList urls READ urls NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)

   public:
    explicit WebControl(QObject *parent = nullptr);
    QStringList urls() const;
    QString error() const { return m_error; }
    Q_INVOKABLE void resetToken();

   signals:
    void changed();
    void restartRequested();

   private:
    QHttpServer m_server;
    const QString m_instanceId;
    bool m_restartPending = false;
    QString m_error;
    QString m_youtubeRequest;
    QString m_youtubeStatus;
    QString m_youtubeError;
    QString m_youtubePath;
    QString m_youtubeTitle;
    QUrl m_youtubeUrl;
    bool m_youtubeInspecting = false;
    QByteArray m_youtubeOutput;
    int m_youtubeProgress = -1;
    QJsonArray m_youtubeQueue;
    QJsonObject m_youtubeLastFailure;
    bool m_youtubeQueueInvalid = false;
    QProcess m_youtubeDownload;
    std::unique_ptr<QTemporaryDir> m_youtubeTemporary;
    QProcess m_probe;
    QProcess m_aacConversion;
    double m_mediaDuration = 0;
    double m_aacDuration = 0;
    int m_aacProgress = -1;
    std::unique_ptr<QTemporaryDir> m_aacTemporary;
    QString m_lastActiveId, m_mediaId, m_mediaName, m_mediaPath, m_probePath;
    QStringList m_videoCodecs, m_audioCodecs;
    QJsonArray m_subtitleTracks;
    QString m_subtitleStatus, m_subtitleItem;
    QString m_playbackId, m_playbackName, m_playbackStatus, m_playbackError;
    int m_playbackProgress = -1;
    QElapsedTimer m_playbackElapsed;
    QString m_reconnectDevice, m_reconnectStatus;
    QTimer m_reconnectTimer;
    QElapsedTimer m_reconnectElapsed;
    bool m_reconnectStarted = false;
    void retryRenderer();
    QString m_mediaStatus, m_aacStatus, m_aacError, m_aacPath, m_aacName;
    void selectMedia(const PlaylistItem *item);
    void startProbe();
    void addConvertedVideo();
    void addDownloadedYoutube();
    bool saveYoutubeQueue(const QJsonArray &queue);
    void startNextYoutube();
    void finishYoutube(bool success);
    void startYoutubeDownload(const QString &subtitles);
    void restart();
    void request(QHttpRequest *req, QHttpResponse *resp);
};

#endif
