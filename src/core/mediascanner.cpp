#include "mediascanner.h"

#include "formatregistry.h"
#include "mediaindex.h"
#include "platformutils.h"

#include <QAtomicInt>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QHash>
#include <QSet>
#include <QThread>

#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

#include <windows.h>

namespace pv {

namespace {

constexpr int kListerThreads = 4;
constexpr int kFlushIntervalMs = 150;
constexpr int kMaxBatch = 4000;

qint64 fileTimeToMs(const FILETIME &ft)
{
    const qint64 ticks = (qint64(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    if (ticks <= 0)
        return 0;
    return (ticks - 116444736000000000LL) / 10000;
}

std::wstring nativeLongPath(const QString &path)
{
    QString native = QDir::toNativeSeparators(path);
    if (native.startsWith(QLatin1String("\\\\?\\")))
        ; // already prefixed
    else if (native.startsWith(QLatin1String("\\\\")))
        native = QStringLiteral("\\\\?\\UNC\\") + native.mid(2);
    else
        native = QStringLiteral("\\\\?\\") + native;
    return native.toStdWString();
}

bool isHiddenAttr(DWORD attrs)
{
    return (attrs & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) != 0;
}

QString suffixOf(const QString &name)
{
    const int dot = name.lastIndexOf(QLatin1Char('.'));
    return dot < 0 ? QString() : name.mid(dot + 1).toLower();
}

QString cleanRoot(const QString &path)
{
    QString clean = QDir::cleanPath(QDir::fromNativeSeparators(path));
    if (clean.size() == 2 && clean.at(1) == QLatin1Char(':'))
        clean += QLatin1Char('/');
    return clean;
}

// Directory or root folder for the "path is below dir" checks.
bool isBelow(const QString &pathKey, const QString &dirKey)
{
    if (!pathKey.startsWith(dirKey))
        return false;
    if (dirKey.endsWith(QLatin1Char('/')))
        return pathKey.size() > dirKey.size();
    return pathKey.size() > dirKey.size() && pathKey.at(dirKey.size()) == QLatin1Char('/');
}

struct Listing
{
    QString path;
    QString parentPath;
    qint64 mtime = 0;
    bool hidden = false;
    bool ok = false;
    QList<MediaIndex::File> files; // media files only
    struct Sub
    {
        QString name;
        qint64 mtime = 0;
        bool hidden = false;
    };
    QList<Sub> dirs;
};

struct DirTask
{
    QString path;
    QString parentPath;
    qint64 mtime = 0;
    bool hidden = false;
};

Listing listDirectory(const DirTask &task, const std::atomic<bool> &cancelled)
{
    Listing listing;
    listing.path = task.path;
    listing.parentPath = task.parentPath;
    listing.mtime = task.mtime;
    listing.hidden = task.hidden;

    std::wstring pattern = nativeLongPath(task.path);
    if (!pattern.empty() && pattern.back() != L'\\')
        pattern.push_back(L'\\');
    pattern.push_back(L'*');

    WIN32_FIND_DATAW data;
    HANDLE handle = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &data,
                                     FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (handle == INVALID_HANDLE_VALUE) {
        // An empty drive root reports "file not found"; anything else is an error.
        listing.ok = GetLastError() == ERROR_FILE_NOT_FOUND;
        return listing;
    }
    do {
        if (cancelled.load(std::memory_order_relaxed))
            break;
        const wchar_t *name = data.cFileName;
        if (name[0] == L'.' && (name[1] == 0 || (name[1] == L'.' && name[2] == 0)))
            continue;
        const QString fileName = QString::fromWCharArray(name);
        if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            // Junctions and symlinks could loop or leave the folder.
            if (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
                continue;
            listing.dirs.append({ fileName, fileTimeToMs(data.ftLastWriteTime),
                                  isHiddenAttr(data.dwFileAttributes) });
            continue;
        }
        if (FormatRegistry::kindForSuffix(suffixOf(fileName)) == Kind::Unknown)
            continue;
        MediaIndex::File file;
        file.name = fileName;
        file.size = (qint64(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
        file.mtime = fileTimeToMs(data.ftLastWriteTime);
        file.ctime = fileTimeToMs(data.ftCreationTime);
        if (file.ctime == 0)
            file.ctime = file.mtime;
        file.hidden = isHiddenAttr(data.dwFileAttributes);
        listing.files.append(file);
    } while (FindNextFileW(handle, &data));
    const DWORD error = GetLastError();
    FindClose(handle);
    listing.ok = !cancelled.load() && (error == ERROR_NO_MORE_FILES || error == ERROR_SUCCESS);
    return listing;
}

MediaItem makeItem(const QString &dirPath, const MediaIndex::File &file)
{
    MediaItem item;
    item.path = joinPath(dirPath, file.name);
    item.fileName = file.name;
    item.suffix = suffixOf(file.name);
    item.kind = FormatRegistry::kindForSuffix(item.suffix);
    item.animated = FormatRegistry::isAnimatedSuffix(item.suffix);
    item.size = file.size;
    item.modified = QDateTime::fromMSecsSinceEpoch(file.mtime);
    item.created = QDateTime::fromMSecsSinceEpoch(file.ctime ? file.ctime : file.mtime);
    item.day = item.created.date();
    item.nameKey = naturalSortKey(item.fileName);
    item.dimensions = file.dimensions;
    item.durationMs = file.durationMs;
    return item;
}

bool sameVersion(const MediaIndex::File &a, const MediaIndex::File &b)
{
    return a.size == b.size && a.mtime == b.mtime && a.ctime == b.ctime;
}

// Lists directories on a few threads; results are collected by the scan thread.
class ListerPool
{
public:
    explicit ListerPool(const std::atomic<bool> &cancelled)
        : m_cancelled(cancelled)
    {
        for (int i = 0; i < kListerThreads; ++i)
            m_threads.emplace_back([this]() { run(); });
    }

    ~ListerPool()
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_stop = true;
        }
        m_taskCv.notify_all();
        for (std::thread &thread : m_threads)
            thread.join();
    }

    void add(DirTask task)
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_tasks.push_back(std::move(task));
            ++m_outstanding;
        }
        m_taskCv.notify_one();
    }

    bool idle()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_outstanding == 0;
    }

    // Waits up to `ms` for listings; returns those available.
    std::vector<Listing> take(int ms)
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        m_resultCv.wait_for(lock, std::chrono::milliseconds(ms),
                            [this]() { return !m_results.empty() || m_outstanding == 0; });
        std::vector<Listing> results;
        results.swap(m_results);
        m_outstanding -= int(results.size());
        return results;
    }

private:
    void run()
    {
        for (;;) {
            DirTask task;
            {
                std::unique_lock<std::mutex> lock(m_mutex);
                m_taskCv.wait(lock, [this]() { return m_stop || !m_tasks.empty(); });
                if (m_stop)
                    return;
                task = std::move(m_tasks.front());
                m_tasks.pop_front();
            }
            Listing listing = listDirectory(task, m_cancelled);
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_results.push_back(std::move(listing));
            }
            m_resultCv.notify_all();
        }
    }

    const std::atomic<bool> &m_cancelled;
    std::mutex m_mutex;
    std::condition_variable m_taskCv;
    std::condition_variable m_resultCv;
    std::deque<DirTask> m_tasks;
    std::vector<Listing> m_results;
    std::vector<std::thread> m_threads;
    int m_outstanding = 0;
    bool m_stop = false;
};

} // namespace

class MediaScanner::Worker : public QObject
{
    Q_OBJECT
public:
    std::atomic<bool> cancelled { false };

    void shutdown()
    {
        delete m_session;
        m_session = nullptr;
    }

    void scan(quint64 generation, const QList<ScanRoot> &roots, bool includeHidden)
    {
        cancelled.store(false);
        if (!m_session)
            m_session = new MediaIndex::Session;

        m_generation = generation;
        m_includeHidden = includeHidden;
        m_emitted.clear();
        m_added.clear();
        m_updated.clear();
        m_removed.clear();
        m_timer.start();

        QStringList failedRoots;
        for (const ScanRoot &scanRoot : roots) {
            if (cancelled.load())
                break;
            const QString root = cleanRoot(scanRoot.path);
            const DWORD attrs = GetFileAttributesW(nativeLongPath(root).c_str());
            if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY)) {
                // Offline share or deleted folder: show nothing, keep the index.
                failedRoots << scanRoot.path;
                continue;
            }
            scanRoot_(root, scanRoot.recursive);
        }
        flushChanges(true);
        if (m_inTransaction) {
            m_session->commit();
            m_inTransaction = false;
        }
        emit finished(generation, int(m_emitted.size()), failedRoots);
        m_emitted.clear();
    }

signals:
    void batchReady(quint64 generation, const MediaItemList &items);
    void itemsUpdated(quint64 generation, const MediaItemList &items);
    void itemsRemoved(quint64 generation, const QStringList &paths);
    void finished(quint64 generation, int total, const QStringList &failedRoots);

private:
    void scanRoot_(const QString &root, bool recursive)
    {
        QHash<QString, MediaIndex::Dir> cache = m_session->loadTree(root, recursive);
        emitCached(root, cache);

        ListerPool pool(cancelled);
        QString parentPath;
        QString rootName;
        splitPath(root, &parentPath, &rootName);
        pool.add({ root, parentPath, 0, false });

        while (!cancelled.load()) {
            std::vector<Listing> listings = pool.take(kFlushIntervalMs);
            for (Listing &listing : listings) {
                if (cancelled.load())
                    break;
                apply(listing, cache, recursive, pool);
            }
            flushChanges(false);
            if (listings.empty() && pool.idle())
                break;
        }
    }

    void emitCached(const QString &root, const QHash<QString, MediaIndex::Dir> &cache)
    {
        const auto rootIt = cache.constFind(root.toLower());
        if (rootIt == cache.constEnd())
            return;
        MediaItemList items;
        // Walk from the root so hidden folders hide their whole subtree.
        QList<const MediaIndex::Dir *> stack { &*rootIt };
        while (!stack.isEmpty()) {
            const MediaIndex::Dir *dir = stack.takeLast();
            for (const MediaIndex::File &file : dir->files) {
                if (file.hidden && !m_includeHidden)
                    continue;
                const QString path = joinPath(dir->path, file.name);
                const QString key = path.toLower();
                if (m_emitted.contains(key))
                    continue;
                m_emitted.insert(key, path);
                items.append(makeItem(dir->path, file));
            }
            for (const QString &childPath : dir->dirs) {
                const auto child = cache.constFind(childPath.toLower());
                if (child != cache.constEnd() && (m_includeHidden || !child->hidden))
                    stack.append(&*child);
            }
        }
        if (!items.isEmpty())
            emit batchReady(m_generation, items);
    }

    void apply(const Listing &listing, QHash<QString, MediaIndex::Dir> &cache, bool recursive,
               ListerPool &pool)
    {
        if (!listing.ok)
            return; // keep what the index knows
        const QString dirKey = listing.path.toLower();
        const MediaIndex::Dir cached = cache.take(dirKey);

        QList<MediaIndex::File> upserts;
        QStringList removedNames;
        QSet<QString> listedNames;
        for (const MediaIndex::File &file : listing.files) {
            const QString nameKey = file.name.toLower();
            listedNames.insert(nameKey);
            const auto old = cached.files.constFind(nameKey);
            const bool changed = old == cached.files.constEnd() || !sameVersion(*old, file)
                || old->hidden != file.hidden || old->name != file.name;
            if (changed)
                upserts.append(file);

            const QString path = joinPath(listing.path, file.name);
            const QString key = path.toLower();
            const bool visible = m_includeHidden || !file.hidden;
            const auto emitted = m_emitted.find(key);
            if (emitted != m_emitted.end()) {
                if (!visible) {
                    m_removed.append(*emitted);
                    m_emitted.erase(emitted);
                } else if (*emitted != path) {
                    // Renamed by case only.
                    m_removed.append(*emitted);
                    *emitted = path;
                    m_added.append(makeItem(listing.path, file));
                } else if (old == cached.files.constEnd() || !sameVersion(*old, file)) {
                    m_updated.append(makeItem(listing.path, file));
                }
            } else if (visible) {
                m_emitted.insert(key, path);
                MediaIndex::File fresh = file;
                if (old != cached.files.constEnd() && sameVersion(*old, file)) {
                    fresh.dimensions = old->dimensions;
                    fresh.durationMs = old->durationMs;
                }
                m_added.append(makeItem(listing.path, fresh));
            }
        }
        for (auto it = cached.files.constBegin(); it != cached.files.constEnd(); ++it) {
            if (listedNames.contains(it.key()))
                continue;
            removedNames.append(it->name);
            const auto emitted = m_emitted.find(joinPath(listing.path, it->name).toLower());
            if (emitted != m_emitted.end()) {
                m_removed.append(*emitted);
                m_emitted.erase(emitted);
            }
        }

        QSet<QString> listedDirs;
        for (const Listing::Sub &sub : listing.dirs) {
            const QString childPath = joinPath(listing.path, sub.name);
            listedDirs.insert(sub.name.toLower());
            if (!recursive)
                continue;
            if (sub.hidden && !m_includeHidden) {
                removeEmittedBelow(childPath);
                continue;
            }
            pool.add({ childPath, listing.path, sub.mtime, sub.hidden });
        }
        if (recursive) {
            for (auto it = cached.dirs.constBegin(); it != cached.dirs.constEnd(); ++it) {
                if (listedDirs.contains(it.key()))
                    continue;
                removeEmittedBelow(it.value());
                m_session->removeTree(it.value());
            }
        }

        if (!m_inTransaction) {
            m_session->begin();
            m_inTransaction = true;
        }
        m_session->writeDir(listing.path, listing.parentPath, listing.mtime, listing.hidden,
                            upserts, removedNames);
    }

    void removeEmittedBelow(const QString &dirPath)
    {
        const QString dirKey = dirPath.toLower();
        for (auto it = m_emitted.begin(); it != m_emitted.end();) {
            if (isBelow(it.key(), dirKey)) {
                m_removed.append(it.value());
                it = m_emitted.erase(it);
            } else {
                ++it;
            }
        }
    }

    void flushChanges(bool force)
    {
        const bool due = force || m_timer.elapsed() >= kFlushIntervalMs
            || m_added.size() >= kMaxBatch;
        if (!due)
            return;
        m_timer.restart();
        if (m_inTransaction) {
            m_session->commit();
            m_inTransaction = false;
        }
        if (!m_removed.isEmpty()) {
            emit itemsRemoved(m_generation, m_removed);
            m_removed.clear();
        }
        if (!m_updated.isEmpty()) {
            emit itemsUpdated(m_generation, m_updated);
            m_updated.clear();
        }
        if (!m_added.isEmpty()) {
            emit batchReady(m_generation, m_added);
            m_added.clear();
        }
    }

    MediaIndex::Session *m_session = nullptr;
    quint64 m_generation = 0;
    bool m_includeHidden = false;
    bool m_inTransaction = false;
    QHash<QString, QString> m_emitted; // lower-case path -> path sent to the receiver
    MediaItemList m_added;
    MediaItemList m_updated;
    QStringList m_removed;
    QElapsedTimer m_timer;
};

MediaScanner::MediaScanner(QObject *parent)
    : QObject(parent)
{
    m_thread = new QThread(this);
    m_thread->setObjectName(QStringLiteral("PicViewerScanner"));

    m_worker = new Worker;
    m_worker->moveToThread(m_thread);

    connect(m_worker, &Worker::batchReady, this, &MediaScanner::batchReady);
    connect(m_worker, &Worker::itemsUpdated, this, &MediaScanner::itemsUpdated);
    connect(m_worker, &Worker::itemsRemoved, this, &MediaScanner::itemsRemoved);
    connect(m_worker, &Worker::finished, this, &MediaScanner::finished);

    m_thread->start();
}

MediaScanner::~MediaScanner()
{
    cancel();
    // The index connection belongs to the worker thread.
    Worker *worker = m_worker;
    QMetaObject::invokeMethod(worker, [worker]() { worker->shutdown(); },
                              Qt::BlockingQueuedConnection);
    m_thread->quit();
    m_thread->wait();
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
        m_worker->cancelled.store(true);
}

} // namespace pv

#include "mediascanner.moc"
