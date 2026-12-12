#pragma once

#include <QHash>
#include <QList>
#include <QObject>
#include <QSet>
#include <QSize>
#include <QString>
#include <QVector>
#include <QtQml/qqmlregistration.h>

class QJSEngine;
class QQmlEngine;
class QThread;

namespace pv {

// Persistent index of scanned folders: one SQLite database for the whole
// application (<data>/index/media-index.sqlite). It lets a folder show its
// last known contents immediately while a background walk checks for changes,
// and it stores the pixel sizes read from file headers.
//
//   dirs(id, path, parent_id, mtime, hidden, listed_at, accessed_at)
//   files(dir_id, name, size, ctime, mtime, hidden,
//         width, height, duration_ms, probe_mtime)
//
// Times are milliseconds since the epoch. A stored size belongs to the file
// version whose mtime equals probe_mtime; (0, 0) marks an unreadable file.
// Directories that were not opened for 90 days are dropped at startup.
class MediaIndex : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

public:
    struct File
    {
        QString name;
        qint64 size = 0;
        qint64 ctime = 0;
        qint64 mtime = 0;
        bool hidden = false;
        QSize dimensions;   // invalid when unknown for this mtime
        qint64 durationMs = 0;
    };

    struct Dir
    {
        qint64 id = 0;
        QString path;
        bool hidden = false;
        QHash<QString, File> files;   // key: lower-case name
        QHash<QString, QString> dirs; // lower-case name -> child path
    };

    // One database connection, used from a single thread.
    class Session
    {
    public:
        Session();
        ~Session();
        Session(const Session &) = delete;
        Session &operator=(const Session &) = delete;

        bool isOpen() const { return m_open; }

        // Every listed directory below `root` (only `root` when not
        // recursive), keyed by lower-case path. Marks them as used.
        QHash<QString, Dir> loadTree(const QString &root, bool recursive);

        void begin();
        void commit();
        // Stores a fresh listing of `path`. Files keep their stored sizes
        // when their mtime is unchanged.
        void writeDir(const QString &path, const QString &parentPath, qint64 mtime, bool hidden,
                      const QList<File> &upserts, const QStringList &removedNames);
        // Forgets a directory that no longer exists, with everything below it.
        void removeTree(const QString &path);

        bool lookupDimensions(const QString &path, qint64 mtime, QSize *size,
                              qint64 *durationMs);

    private:
        QString m_name;
        bool m_open = false;
        bool m_inTransaction = false;
    };

    static MediaIndex *instance();
    static MediaIndex *create(QQmlEngine *engine, QJSEngine *jsEngine);
    static QString databasePath();

    // Queued and written in batches on a background thread.
    void recordDimensions(const QString &path, qint64 mtime, const QSize &size,
                          qint64 durationMs);
    // Synchronous lookup on the calling (GUI) thread; meant for a handful of
    // files that are not part of a scanned folder.
    bool lookupDimensions(const QString &path, qint64 mtime, QSize *size,
                          qint64 *durationMs = nullptr);

    Q_INVOKABLE void clear();
    Q_INVOKABLE qint64 sizeOnDisk() const;
    // Blocks until queued writes are stored (tests, shutdown).
    void flush();

signals:
    void cleared();

private:
    class Writer;

    explicit MediaIndex(QObject *parent = nullptr);
    ~MediaIndex() override;

    Writer *m_writer = nullptr;
    QThread *m_thread = nullptr;
    Session *m_guiSession = nullptr;
};

// Splits "C:/a/b.jpg" into "C:/a" and "b.jpg".
void splitPath(const QString &path, QString *dir, QString *name);
QString joinPath(const QString &dir, const QString &name);

} // namespace pv
