#include "dimensionstore.h"

#include "mfthumbnail.h"
#include "platformutils.h"
#include "wicdecoder.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageIOHandler>
#include <QImageReader>
#include <QSaveFile>
#include <QThreadPool>
#include <QTimer>

namespace pv {

namespace {

constexpr quint32 kMagic = 0x50564432; // "PVD2" (adds video duration)
constexpr int kChunkSize = 24;

} // namespace

DimensionStore::DimensionStore(QObject *parent)
    : QObject(parent)
{
    m_file = dataDirectory() + QStringLiteral("/dimensions.bin");
    m_pool = new QThreadPool(this);
    m_pool->setMaxThreadCount(3);
    m_pool->setExpiryTimeout(10000);

    m_flushTimer = new QTimer(this);
    m_flushTimer->setSingleShot(true);
    m_flushTimer->setInterval(100);
    connect(m_flushTimer, &QTimer::timeout, this, &DimensionStore::flush);

    m_saveTimer = new QTimer(this);
    m_saveTimer->setSingleShot(true);
    m_saveTimer->setInterval(5000);
    connect(m_saveTimer, &QTimer::timeout, this, &DimensionStore::save);

    if (QCoreApplication::instance()) {
        connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, this,
                &DimensionStore::save);
    }
    load();
}

DimensionStore *DimensionStore::instance()
{
    static DimensionStore *s_instance = nullptr;
    if (!s_instance) {
        s_instance = new DimensionStore;
        // Join the probe threads and persist the cache before Qt tears down
        // (QTest-style mains never emit aboutToQuit).
        qAddPostRoutine([]() {
            DimensionStore *store = s_instance;
            s_instance = nullptr;
            store->m_queue.clear();
            store->m_pool->clear();
            store->m_pool->waitForDone();
            store->save();
            delete store;
        });
    }
    return s_instance;
}

bool DimensionStore::lookup(const QString &path, const QDateTime &modified, QSize *size,
                            qint64 *durationMs) const
{
    const auto it = m_entries.constFind(path);
    if (it == m_entries.constEnd() || it->modified != modified.toMSecsSinceEpoch())
        return false;
    if (size)
        *size = it->size;
    if (durationMs)
        *durationMs = it->durationMs;
    return true;
}

void DimensionStore::request(const QList<Request> &requests, const QObject *owner)
{
    for (const Request &request : requests) {
        if (request.path.isEmpty() || m_queued.contains(request.path))
            continue;
        m_queued.insert(request.path);
        m_queue.append({ request, owner });
    }
    dispatch();
}

void DimensionStore::cancel(const QObject *owner)
{
    QList<Pending> kept;
    kept.reserve(m_queue.size());
    for (const Pending &pending : std::as_const(m_queue)) {
        if (pending.owner == owner)
            m_queued.remove(pending.request.path);
        else
            kept.append(pending);
    }
    m_queue = std::move(kept);
}

void DimensionStore::record(const QString &path, const QDateTime &modified, const QSize &size,
                            qint64 durationMs)
{
    if (path.isEmpty() || !size.isValid())
        return;
    Entry &entry = m_entries[path];
    const qint64 stamp = modified.toMSecsSinceEpoch();
    // Recording only the size (thumbnail pipeline) must not forget a duration
    // that was probed earlier.
    if (durationMs <= 0 && entry.modified == stamp)
        durationMs = entry.durationMs;
    if (entry.modified == stamp && entry.size == size && entry.durationMs == durationMs)
        return;
    entry.modified = stamp;
    entry.size = size;
    entry.durationMs = durationMs;
    m_dirty = true;
    m_saveTimer->start();
    m_batch.insert(path, size);
    if (durationMs > 0)
        m_durationBatch.insert(path, durationMs);
    if (!m_flushTimer->isActive())
        m_flushTimer->start();
}

QSize DimensionStore::probe(const QString &path, bool video)
{
    if (video)
        return probeVideoSize(path);

    QImageReader reader(path);
    reader.setAutoTransform(true);
    QSize size = reader.size();
    if (size.isValid()) {
        if (reader.transformation() & QImageIOHandler::TransformationRotate90)
            size.transpose();
        return size;
    }
    return probeSizeWithWic(path);
}

qint64 DimensionStore::probeDuration(const QString &path)
{
    return probeVideoDurationMs(path);
}

void DimensionStore::dispatch()
{
    const int maxThreads = m_pool->maxThreadCount();
    while (m_running < maxThreads && !m_queue.isEmpty()) {
        QList<Request> chunk;
        const int n = qMin(kChunkSize, int(m_queue.size()));
        chunk.reserve(n);
        for (int i = 0; i < n; ++i)
            chunk.append(m_queue.at(i).request);
        m_queue.remove(0, n);
        ++m_running;
        m_pool->start([this, chunk]() {
            QList<QSize> sizes;
            QList<qint64> durations;
            sizes.reserve(chunk.size());
            durations.reserve(chunk.size());
            for (const Request &request : chunk) {
                if (request.video) {
                    QSize size;
                    qint64 duration = 0;
                    probeVideo(request.path, &size, &duration);
                    sizes.append(size);
                    durations.append(duration);
                } else {
                    sizes.append(probe(request.path, false));
                    durations.append(0);
                }
            }
            QMetaObject::invokeMethod(
                this, [this, chunk, sizes, durations]() { finishChunk(chunk, sizes, durations); },
                Qt::QueuedConnection);
        });
    }
}

void DimensionStore::finishChunk(const QList<Request> &requests, const QList<QSize> &sizes,
                                 const QList<qint64> &durations)
{
    --m_running;
    for (int i = 0; i < requests.size(); ++i) {
        const Request &request = requests.at(i);
        m_queued.remove(request.path);
        const QSize size = sizes.at(i);
        if (size.isValid()) {
            record(request.path, request.modified, size, durations.value(i));
        } else {
            // Remember failures too, so unreadable files are not probed every run.
            Entry &entry = m_entries[request.path];
            entry.modified = request.modified.toMSecsSinceEpoch();
            entry.size = QSize();
            m_dirty = true;
            m_saveTimer->start();
        }
    }
    dispatch();
}

void DimensionStore::flush()
{
    if (m_batch.isEmpty())
        return;
    const QHash<QString, QSize> batch = std::move(m_batch);
    const QHash<QString, qint64> durations = std::move(m_durationBatch);
    m_batch.clear();
    m_durationBatch.clear();
    emit dimensionsReady(batch);
    if (!durations.isEmpty())
        emit durationsReady(durations);
}

void DimensionStore::load()
{
    QFile file(m_file);
    if (!file.open(QIODevice::ReadOnly))
        return;
    QDataStream header(&file);
    quint32 magic = 0;
    header >> magic;
    if (magic != kMagic)
        return;
    const QByteArray data = qUncompress(file.readAll());
    QDataStream in(data);
    in.setVersion(QDataStream::Qt_6_5);
    quint32 count = 0;
    in >> count;
    m_entries.reserve(count);
    for (quint32 i = 0; i < count && in.status() == QDataStream::Ok; ++i) {
        QString path;
        qint64 modified = 0;
        qint32 w = 0;
        qint32 h = 0;
        qint64 duration = 0;
        in >> path >> modified >> w >> h >> duration;
        if (in.status() != QDataStream::Ok)
            break;
        m_entries.insert(path,
                         { modified, w > 0 && h > 0 ? QSize(w, h) : QSize(), duration });
    }
}

void DimensionStore::save()
{
    if (!m_dirty)
        return;
    QByteArray data;
    {
        QDataStream out(&data, QIODevice::WriteOnly);
        out.setVersion(QDataStream::Qt_6_5);
        out << quint32(m_entries.size());
        for (auto it = m_entries.constBegin(); it != m_entries.constEnd(); ++it) {
            out << it.key() << it->modified << qint32(it->size.width())
                << qint32(it->size.height()) << qint64(it->durationMs);
        }
    }
    QDir().mkpath(QFileInfo(m_file).absolutePath());
    QSaveFile file(m_file);
    if (!file.open(QIODevice::WriteOnly))
        return;
    QDataStream header(&file);
    header << kMagic;
    file.write(qCompress(data, 3));
    if (file.commit())
        m_dirty = false;
}

} // namespace pv
