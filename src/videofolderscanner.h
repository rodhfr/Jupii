#ifndef VIDEOFOLDERSCANNER_H
#define VIDEOFOLDERSCANNER_H

#include <QDateTime>
#include <QDirIterator>
#include <QHash>
#include <QStringList>
#include <QUrl>
#include <utility>

// Polled by the playlist only when it is ready to accept another batch.
class VideoFolderScanner {
   public:
    QList<QUrl> scan(const QString &folder, const QStringList &filters,
                     bool manual = false) {
        if (folder != m_folder) {
            m_files.clear();
            m_folder = folder;
        }

        QHash<QString, File> files;
        QList<QUrl> added;
        if (!folder.isEmpty()) {
            QDirIterator it{folder, filters,
                            QDir::Files | QDir::Readable | QDir::NoSymLinks,
                            QDirIterator::Subdirectories};
            while (it.hasNext()) {
                it.next();
                const auto info = it.fileInfo();
                const auto path = info.absoluteFilePath();
                File file{info.size(), info.lastModified(), false};
                const auto previous = m_files.constFind(path);
                if (previous != m_files.cend()) {
                    file.reported = previous->reported;
                    // shortcut: a paused copy can look complete; use a completion marker if needed.
                }
                const bool stable = previous != m_files.cend() &&
                                    file.size == previous->size &&
                                    file.modified == previous->modified;
                if (file.size > 0 && (manual || (!file.reported && stable))) {
                    added << QUrl::fromLocalFile(path);
                    file.reported = true;
                }
                files.insert(path, file);
            }
        }
        m_files = std::move(files);
        return added;
    }

   private:
    struct File {
        qint64 size;
        QDateTime modified;
        bool reported;
    };
    QString m_folder;
    QHash<QString, File> m_files;
};

#endif
