#pragma once

#include <QDateTime>
#include <QHash>
#include <QList>
#include <QObject>
#include <QSet>
#include <QSize>
#include <QString>

class QThreadPool;
class QTimer;

namespace pv {

// Caches the oriented pixel size of media files so the thumbnail grid can lay
// out tiles by aspect ratio before thumbnails exist. Unknown sizes are read
// from file headers on a background pool; results are persisted between runs
// and announced in batches.
class DimensionStore : public QObject
{
    Q_OBJECT

public:
    struct Request
    {
        QString path;
        QDateTime modified;
        bool video = false;
    };

    static DimensionStore *instance();

    // True when the size is known (it may still be invalid if probing failed).
    // For videos the duration is reported as well; 0 means "unknown".
    bool lookup(const QString &path, const QDateTime &modified, QSize *size,
                qint64 *durationMs = nullptr) const;
    void request(const QList<Request> &requests, const QObject *owner);
    void cancel(const QObject *owner);
    void record(const QString &path, const QDateTime &modified, const QSize &size,
                qint64 durationMs = 0);
    void save();

    // Reads the displayed size (EXIF / rotation applied) from the file header.
    static QSize probe(const QString &path, bool video);
    // Duration of a video file in milliseconds (0 when unknown).
    static qint64 probeDuration(const QString &path);

signals:
    void dimensionsReady(const QHash<QString, QSize> &sizes);
    // Video durations in milliseconds, announced with the same batching.
    void durationsReady(const QHash<QString, qint64> &durations);

private:
    struct Entry
    {
        qint64 modified = 0;
        QSize size;
        qint64 durationMs = 0;
    };
    struct Pending
    {
        Request request;
        const QObject *owner = nullptr;
    };

    explicit DimensionStore(QObject *parent = nullptr);
    void load();
    void dispatch();
    void finishChunk(const QList<Request> &requests, const QList<QSize> &sizes,
                     const QList<qint64> &durations);
    void flush();

    QHash<QString, Entry> m_entries;
    QList<Pending> m_queue;
    QSet<QString> m_queued;
    QHash<QString, QSize> m_batch;
    QHash<QString, qint64> m_durationBatch;
    QThreadPool *m_pool = nullptr;
    QTimer *m_flushTimer = nullptr;
    QTimer *m_saveTimer = nullptr;
    QString m_file;
    int m_running = 0;
    bool m_dirty = false;
};

} // namespace pv
