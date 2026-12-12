#include "dimensionstore.h"

#include "mediaindex.h"
#include "mfthumbnail.h"
#include "wicdecoder.h"

#include <QCoreApplication>
#include <QImageIOHandler>
#include <QImageReader>
#include <QThreadPool>
#include <QTimer>

namespace pv {

namespace {

constexpr int kVisibleChunk = 6;
constexpr int kBackgroundChunk = 24;

} // namespace

DimensionStore::DimensionStore(QObject *parent)
    : QObject(parent)
{
    m_pool = new QThreadPool(this);
    m_pool->setMaxThreadCount(3);
    m_pool->setExpiryTimeout(10000);

    m_flushTimer = new QTimer(this);
    m_flushTimer->setSingleShot(true);
    m_flushTimer->setInterval(60);
    connect(m_flushTimer, &QTimer::timeout, this, &DimensionStore::flush);

    connect(MediaIndex::instance(), &MediaIndex::cleared, this, &DimensionStore::clearCache);
}

DimensionStore *DimensionStore::instance()
{
    static DimensionStore *s_instance = nullptr;
    if (!s_instance) {
        s_instance = new DimensionStore;
        // Join the probe threads before Qt tears down.
        qAddPostRoutine([]() {
            DimensionStore *store = s_instance;
            s_instance = nullptr;
            store->m_visible.clear();
            store->m_background.clear();
            store->m_pool->clear();
            store->m_pool->waitForDone();
            delete store;
        });
    }
    return s_instance;
}

bool DimensionStore::lookup(const QString &path, const QDateTime &modified, QSize *size,
                            qint64 *durationMs)
{
    const qint64 stamp = modified.toMSecsSinceEpoch();
    auto it = m_entries.constFind(path);
    if (it == m_entries.constEnd() || it->modified != stamp) {
        Entry entry;
        entry.modified = stamp;
        if (!MediaIndex::instance()->lookupDimensions(path, stamp, &entry.size,
                                                      &entry.durationMs))
            return false;
        it = m_entries.insert(path, entry);
    }
    if (size)
        *size = it->size;
    if (durationMs)
        *durationMs = it->durationMs;
    return true;
}

void DimensionStore::request(const QList<Request> &requests, const QObject *owner, bool visible)
{
    if (visible) {
        // The new visible set replaces what this owner asked for before.
        QList<Pending> kept;
        kept.reserve(m_visible.size());
        for (const Pending &pending : std::as_const(m_visible)) {
            if (pending.owner != owner) {
                kept.append(pending);
                continue;
            }
            auto state = m_state.find(pending.request.path);
            if (state != m_state.end() && !(*state & Running)) {
                *state &= ~Visible;
                if (*state == 0)
                    m_state.erase(state);
            }
        }
        m_visible = std::move(kept);
    }

    for (const Request &request : requests) {
        if (request.path.isEmpty())
            continue;
        quint8 &state = m_state[request.path];
        if (state & Running)
            continue;
        if (visible) {
            if (state & Visible)
                continue;
            state |= Visible;
            m_visible.append({ request, owner });
        } else {
            if (state & Background)
                continue;
            state |= Background;
            m_background.append({ request, owner });
        }
    }
    dispatch();
}

void DimensionStore::cancel(const QObject *owner)
{
    auto drop = [this, owner](QList<Pending> &queue, quint8 flag, qsizetype from) {
        QList<Pending> kept;
        for (qsizetype i = from; i < queue.size(); ++i) {
            const Pending &pending = queue.at(i);
            if (pending.owner != owner) {
                kept.append(pending);
                continue;
            }
            auto state = m_state.find(pending.request.path);
            if (state != m_state.end() && !(*state & Running)) {
                *state &= ~flag;
                if (*state == 0)
                    m_state.erase(state);
            }
        }
        queue = std::move(kept);
    };
    drop(m_visible, Visible, 0);
    drop(m_background, Background, m_backgroundHead);
    m_backgroundHead = 0;
}

void DimensionStore::record(const QString &path, const QDateTime &modified, const QSize &size,
                            qint64 durationMs)
{
    if (path.isEmpty() || size.isEmpty())
        return;
    store(path, modified.toMSecsSinceEpoch(), size, durationMs);
}

void DimensionStore::store(const QString &path, qint64 stamp, const QSize &size,
                           qint64 durationMs)
{
    Entry &entry = m_entries[path];
    // Recording only the size (thumbnail pipeline) must not forget a duration
    // that was probed earlier.
    if (durationMs <= 0 && entry.modified == stamp)
        durationMs = entry.durationMs;
    if (entry.modified == stamp && entry.size == size && entry.durationMs == durationMs)
        return;
    entry.modified = stamp;
    entry.size = size;
    entry.durationMs = durationMs;
    MediaIndex::instance()->recordDimensions(path, stamp, size, durationMs);
    m_batch.insert(path, size);
    if (durationMs > 0)
        m_durationBatch.insert(path, durationMs);
    if (!m_flushTimer->isActive())
        m_flushTimer->start();
}

void DimensionStore::clearCache()
{
    m_entries.clear();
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

bool DimensionStore::takeChunk(QList<Request> *chunk)
{
    while (!m_visible.isEmpty() && chunk->size() < kVisibleChunk) {
        const Pending pending = m_visible.takeFirst();
        auto state = m_state.find(pending.request.path);
        if (state == m_state.end() || !(*state & Visible) || (*state & Running))
            continue;
        *state = Running;
        chunk->append(pending.request);
    }
    if (!chunk->isEmpty())
        return true;
    while (m_backgroundHead < m_background.size() && chunk->size() < kBackgroundChunk) {
        const Pending &pending = m_background.at(m_backgroundHead++);
        auto state = m_state.find(pending.request.path);
        if (state == m_state.end() || !(*state & Background) || (*state & Running))
            continue;
        *state = Running;
        chunk->append(pending.request);
    }
    if (m_backgroundHead >= m_background.size()) {
        m_background.clear();
        m_backgroundHead = 0;
    } else if (m_backgroundHead > 4096) {
        m_background.remove(0, m_backgroundHead);
        m_backgroundHead = 0;
    }
    return !chunk->isEmpty();
}

void DimensionStore::dispatch()
{
    const int maxThreads = m_pool->maxThreadCount();
    while (m_running < maxThreads) {
        QList<Request> chunk;
        if (!takeChunk(&chunk))
            break;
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
        m_state.remove(request.path);
        const QSize size = sizes.at(i);
        // Failures are remembered too, so unreadable files are not probed again.
        const QSize known = size.isEmpty() ? QSize(0, 0) : size;
        store(request.path, request.modified.toMSecsSinceEpoch(), known, durations.value(i));
        // Always answer, even when another request stored the same size.
        m_batch.insert(request.path, known);
    }
    // One signal per finished chunk keeps visible tiles responsive.
    flush();
    dispatch();
}

void DimensionStore::flush()
{
    m_flushTimer->stop();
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

} // namespace pv
