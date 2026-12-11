#include "mediascanner.h"

#include "formatregistry.h"

#include <QAtomicInt>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QSet>
#include <QThread>

namespace pv {

class MediaScanner::Worker : public QObject
{
    Q_OBJECT
public:
    QAtomicInt cancelled { 0 };

    void scan(quint64 generation, const QList<ScanRoot> &roots, bool includeHidden)
    {
        cancelled.storeRelease(0);

        QSet<QString> seen;
        MediaItemList batch;
        batch.reserve(kBatchSize);

        int total = 0;
        QStringList failedRoots;
        QElapsedTimer timer;
        timer.start();

        auto flush = [this, generation, &batch]() {
            if (batch.isEmpty())
                return;
            emit batchReady(generation, batch);
            batch.clear();
            batch.reserve(kBatchSize);
        };

        QDir::Filters filters = QDir::Files | QDir::NoDotAndDotDot;
        if (includeHidden)
            filters |= QDir::Hidden | QDir::System;

        for (const ScanRoot &root : roots) {
            if (cancelled.loadAcquire())
                break;

            const QDir dir(root.path);
            if (!dir.exists()) {
                failedRoots << root.path;
                continue;
            }

            const QDirIterator::IteratorFlags iteratorFlags =
                root.recursive ? QDirIterator::Subdirectories : QDirIterator::NoIteratorFlags;
            QDirIterator it(root.path, filters, iteratorFlags);
            while (it.hasNext()) {
                if (cancelled.loadAcquire())
                    break;
                it.next();

                const QFileInfo info = it.fileInfo();
                const QString suffix = info.suffix().toLower();
                const Kind kind = FormatRegistry::kindForSuffix(suffix);
                if (kind == Kind::Unknown)
                    continue;

                MediaItem item;
                item.path = info.absoluteFilePath();
                if (seen.contains(item.path))
                    continue;
                seen.insert(item.path);

                item.fileName = info.fileName();
                item.suffix = suffix;
                item.kind = kind;
                item.animated = FormatRegistry::isAnimatedSuffix(suffix);
                item.size = info.size();
                item.created = info.birthTime();
                if (!item.created.isValid())
                    item.created = info.metadataChangeTime();
                item.modified = info.lastModified();

                batch.append(item);
                ++total;

                if (batch.size() >= kBatchSize || timer.elapsed() >= kFlushIntervalMs) {
                    flush();
                    timer.restart();
                }
            }
        }

        flush();
        emit finished(generation, total, failedRoots);
    }

signals:
    void batchReady(quint64 generation, const MediaItemList &items);
    void finished(quint64 generation, int total, const QStringList &failedRoots);

private:
    static constexpr int kBatchSize = 400;
    static constexpr int kFlushIntervalMs = 60;
};

MediaScanner::MediaScanner(QObject *parent)
    : QObject(parent)
{
    m_thread = new QThread(this);
    m_thread->setObjectName(QStringLiteral("PicViewerScanner"));

    m_worker = new Worker;
    m_worker->moveToThread(m_thread);

    connect(m_worker, &Worker::batchReady, this, &MediaScanner::batchReady);
    connect(m_worker, &Worker::finished, this, &MediaScanner::finished);

    m_thread->start();
}

MediaScanner::~MediaScanner()
{
    cancel();
    m_thread->quit();
    m_thread->wait(5000);
    delete m_worker;
}

void MediaScanner::requestScan(quint64 generation, const QList<ScanRoot> &roots,
                               bool includeHidden)
{
    Worker *worker = m_worker;
    QMetaObject::invokeMethod(
        worker,
        [worker, generation, roots, includeHidden]() {
            worker->scan(generation, roots, includeHidden);
        },
        Qt::QueuedConnection);
}

void MediaScanner::cancel()
{
    if (m_worker)
        m_worker->cancelled.storeRelease(1);
}

} // namespace pv

#include "mediascanner.moc"
