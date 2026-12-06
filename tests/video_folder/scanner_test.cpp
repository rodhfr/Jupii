#include "videofolderscanner.h"

#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>
#include <cstdlib>

static void check(bool condition) {
    if (!condition) qFatal("Video folder scanner check failed");
}

static void write(const QString &path, const QByteArray &data) {
    QFile file{path};
    check(file.open(QIODevice::WriteOnly));
    check(file.write(data) == data.size());
}

int main(int argc, char **argv) {
    QCoreApplication app{argc, argv};
    QTemporaryDir dir;
    check(dir.isValid());
    check(QDir{dir.path()}.mkpath("nested"));
    const auto video = dir.filePath("nested/movie.MP4");
    write(video, "first");
    write(dir.filePath("audio.mp3"), "audio");
    write(dir.filePath("empty.mp4"), {});
    check(QFile::link(video, dir.filePath("link.mp4")));
    VideoFolderScanner scanner;
    const QStringList filters{"*.mp4"};
    check(scanner.scan(dir.path(), filters).isEmpty());
    write(video, "still copying");
    check(scanner.scan(dir.path(), filters).isEmpty());
    check(scanner.scan(dir.path(), filters) == QList<QUrl>{QUrl::fromLocalFile(video)});
    check(scanner.scan(dir.path(), filters).isEmpty());
    write(video, "changed after import");
    check(scanner.scan(dir.path(), filters).isEmpty());
    check(scanner.scan(dir.path(), filters).isEmpty());
    check(QFile::remove(video));
    check(scanner.scan(dir.path(), filters).isEmpty());
    write(video, "replacement");
    check(scanner.scan(dir.path(), filters).isEmpty());
    check(scanner.scan(dir.path(), filters).size() == 1);
    check(scanner.scan({}, filters).isEmpty());
    check(scanner.scan(dir.path(), filters).isEmpty());
    check(scanner.scan(dir.path(), filters).size() == 1);
    QTemporaryDir other;
    check(other.isValid());
    write(other.filePath("other.mp4"), "other");
    check(scanner.scan(other.path(), filters).isEmpty());
    check(scanner.scan(other.path(), filters).size() == 1);
    check(scanner.scan(dir.filePath("missing"), filters).isEmpty());
    const QList<QUrl> expected{QUrl::fromLocalFile(video)};
    check(scanner.scan(dir.path(), filters, true) == expected);
    check(scanner.scan(dir.path(), filters).isEmpty());
    check(scanner.scan(dir.path(), filters, true) == expected);
    return EXIT_SUCCESS;
}
