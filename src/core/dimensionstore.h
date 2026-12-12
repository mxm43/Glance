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

// Pixel sizes (EXIF orientation applied) and video durations of media files.
// Sizes are read from file headers on a background pool, kept in memory for
// the session and stored in MediaIndex.
//
// A size of (0, 0) means "known but unreadable": such files use the default
// tile shape. An invalid QSize means "unknown".
//
// Requests come in two priorities: visible requests (the tiles on screen) are
// served first and replace the owner's previous visible request; background
// requests are served in order when nothing is visible.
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

    // True when the size is known (possibly (0, 0) for unreadable files).
    // For videos the duration is reported as well; 0 means "unknown".
    bool lookup(const QString &path, const QDateTime &modified, QSize *size,
                qint64 *durationMs = nullptr);
    void request(const QList<Request> &requests, const QObject *owner, bool visible = false);
    void cancel(const QObject *owner);
    void record(const QString &path, const QDateTime &modified, const QSize &size,
                qint64 durationMs = 0);
    // Forgets the in-memory cache (after the index was cleared).
    void clearCache();

    // Reads the displayed size (EXIF / rotation applied) from the file header.
    static QSize probe(const QString &path, bool video);
    // Duration of a video file in milliseconds (0 when unknown).
    static qint64 probeDuration(const QString &path);

signals:
    // Includes (0, 0) for files that could not be read.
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
    enum State : quint8 { Background = 1, Visible = 2, Running = 4 };

    explicit DimensionStore(QObject *parent = nullptr);
    void dispatch();
    bool takeChunk(QList<Request> *chunk);
    void finishChunk(const QList<Request> &requests, const QList<QSize> &sizes,
                     const QList<qint64> &durations);
    void store(const QString &path, qint64 modified, const QSize &size, qint64 durationMs);
    void flush();

    QHash<QString, Entry> m_entries;
    QList<Pending> m_visible;
    QList<Pending> m_background;
    qsizetype m_backgroundHead = 0;
    QHash<QString, quint8> m_state;
    QHash<QString, QSize> m_batch;
    QHash<QString, qint64> m_durationBatch;
    QThreadPool *m_pool = nullptr;
    QTimer *m_flushTimer = nullptr;
    int m_running = 0;
};

} // namespace pv
