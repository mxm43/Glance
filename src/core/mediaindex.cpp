#include "mediaindex.h"

#include <QtQml/qqmlengine.h>

#include "platformutils.h"

#include <QAtomicInteger>
#include <QCoreApplication>
#include <QDataStream>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QThread>
#include <QTimer>
#include <QUuid>
#include <QVariant>

namespace pv {

namespace {

constexpr qint64 kRetentionMs = qint64(90) * 24 * 60 * 60 * 1000;

qint64 nowMs()
{
    return QDateTime::currentMSecsSinceEpoch();
}

void ensureSchema(QSqlDatabase &db)
{
    QSqlQuery query(db);
    query.exec(QStringLiteral("PRAGMA busy_timeout = 10000"));
    query.exec(QStringLiteral("PRAGMA journal_mode = WAL"));
    query.exec(QStringLiteral("PRAGMA synchronous = NORMAL"));
    query.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS meta (key TEXT PRIMARY KEY, value TEXT)"));
    query.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS dirs ("
        "  id INTEGER PRIMARY KEY,"
        "  path TEXT NOT NULL UNIQUE COLLATE NOCASE,"
        "  parent_id INTEGER,"
        "  mtime INTEGER NOT NULL DEFAULT 0,"
        "  hidden INTEGER NOT NULL DEFAULT 0,"
        "  listed_at INTEGER,"
        "  accessed_at INTEGER NOT NULL DEFAULT 0"
        ")"));
    query.exec(QStringLiteral("CREATE INDEX IF NOT EXISTS dirs_parent ON dirs(parent_id)"));
    query.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS files ("
        "  dir_id INTEGER NOT NULL,"
        "  name TEXT NOT NULL COLLATE NOCASE,"
        "  size INTEGER NOT NULL DEFAULT 0,"
        "  ctime INTEGER NOT NULL DEFAULT 0,"
        "  mtime INTEGER NOT NULL DEFAULT 0,"
        "  hidden INTEGER NOT NULL DEFAULT 0,"
        "  width INTEGER NOT NULL DEFAULT 0,"
        "  height INTEGER NOT NULL DEFAULT 0,"
        "  duration_ms INTEGER NOT NULL DEFAULT 0,"
        "  probe_mtime INTEGER NOT NULL DEFAULT 0,"
        "  PRIMARY KEY (dir_id, name)"
        ") WITHOUT ROWID"));
    query.exec(QStringLiteral(
        "INSERT OR IGNORE INTO meta (key, value) VALUES ('schema_version', '1')"));
}

QString openConnection(bool *ok)
{
    const QString name = QStringLiteral("media-index-")
        + QUuid::createUuid().toString(QUuid::WithoutBraces);
    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
    db.setDatabaseName(MediaIndex::databasePath());
    db.setConnectOptions(QStringLiteral("QSQLITE_BUSY_TIMEOUT=10000"));
    *ok = db.open();
    if (*ok)
        ensureSchema(db);
    return name;
}

// Subtree of the listed directory `?1` (first bound value), as a CTE.
const char kSubtree[] =
    "WITH RECURSIVE sub(id) AS ("
    "  SELECT id FROM dirs WHERE path = ? AND listed_at IS NOT NULL"
    "  UNION"
    "  SELECT d.id FROM dirs d JOIN sub ON d.parent_id = sub.id"
    "  WHERE d.listed_at IS NOT NULL) ";

const char kSubtreeAny[] =
    "WITH RECURSIVE sub(id) AS ("
    "  SELECT id FROM dirs WHERE path = ?"
    "  UNION"
    "  SELECT d.id FROM dirs d JOIN sub ON d.parent_id = sub.id) ";

QSize storedSize(const QSqlQuery &query, int widthColumn, qint64 mtime, qint64 probeMtime)
{
    if (probeMtime == 0 || probeMtime != mtime)
        return QSize();
    const int w = query.value(widthColumn).toInt();
    const int h = query.value(widthColumn + 1).toInt();
    return (w > 0 && h > 0) ? QSize(w, h) : QSize(0, 0);
}

} // namespace

void splitPath(const QString &path, QString *dir, QString *name)
{
    const int slash = path.lastIndexOf(QLatin1Char('/'));
    if (slash < 0) {
        *dir = QString();
        *name = path;
        return;
    }
    // Keep the slash of a drive root ("C:/").
    *dir = (slash == 2 && path.at(1) == QLatin1Char(':')) ? path.left(3) : path.left(slash);
    *name = path.mid(slash + 1);
}

QString joinPath(const QString &dir, const QString &name)
{
    if (dir.endsWith(QLatin1Char('/')))
        return dir + name;
    return dir + QLatin1Char('/') + name;
}

// ---------------------------------------------------------------------------
// Session
// ---------------------------------------------------------------------------

MediaIndex::Session::Session()
{
    m_name = openConnection(&m_open);
}

MediaIndex::Session::~Session()
{
    if (m_inTransaction)
        commit();
    {
        QSqlDatabase db = QSqlDatabase::database(m_name, false);
        if (db.isOpen())
            db.close();
    }
    QSqlDatabase::removeDatabase(m_name);
}

QHash<QString, MediaIndex::Dir> MediaIndex::Session::loadTree(const QString &root, bool recursive)
{
    QHash<QString, Dir> result;
    if (!m_open)
        return result;
    QSqlDatabase db = QSqlDatabase::database(m_name, false);

    const QString subtree = recursive
        ? QString::fromLatin1(kSubtree)
        : QStringLiteral("WITH sub(id) AS (SELECT id FROM dirs WHERE path = ? "
                         "AND listed_at IS NOT NULL) ");

    QHash<qint64, QString> keyById;
    QHash<qint64, qint64> parentById;
    {
        QSqlQuery query(db);
        query.setForwardOnly(true);
        query.prepare(subtree
                      + QStringLiteral("SELECT d.id, d.path, d.hidden, d.parent_id "
                                       "FROM dirs d JOIN sub ON d.id = sub.id"));
        query.addBindValue(root);
        if (!query.exec())
            return result;
        while (query.next()) {
            Dir dir;
            dir.id = query.value(0).toLongLong();
            dir.path = query.value(1).toString();
            dir.hidden = query.value(2).toInt() != 0;
            const QString key = dir.path.toLower();
            keyById.insert(dir.id, key);
            parentById.insert(dir.id, query.value(3).toLongLong());
            result.insert(key, dir);
        }
    }
    if (result.isEmpty())
        return result;

    for (auto it = parentById.constBegin(); it != parentById.constEnd(); ++it) {
        const auto parent = keyById.constFind(it.value());
        if (parent == keyById.constEnd())
            continue;
        Dir &parentDir = result[*parent];
        const QString &childPath = result.value(keyById.value(it.key())).path;
        QString dirName;
        QString childName;
        splitPath(childPath, &dirName, &childName);
        parentDir.dirs.insert(childName.toLower(), childPath);
    }

    {
        QSqlQuery query(db);
        query.setForwardOnly(true);
        query.prepare(subtree
                      + QStringLiteral("SELECT f.dir_id, f.name, f.size, f.ctime, f.mtime, "
                                       "f.hidden, f.width, f.height, f.duration_ms, "
                                       "f.probe_mtime FROM files f JOIN sub ON f.dir_id = sub.id"));
        query.addBindValue(root);
        if (query.exec()) {
            Dir *current = nullptr;
            qint64 currentId = -1;
            while (query.next()) {
                const qint64 dirId = query.value(0).toLongLong();
                if (dirId != currentId) {
                    currentId = dirId;
                    const auto key = keyById.constFind(dirId);
                    current = key == keyById.constEnd() ? nullptr : &result[*key];
                }
                if (!current)
                    continue;
                File file;
                file.name = query.value(1).toString();
                file.size = query.value(2).toLongLong();
                file.ctime = query.value(3).toLongLong();
                file.mtime = query.value(4).toLongLong();
                file.hidden = query.value(5).toInt() != 0;
                file.dimensions = storedSize(query, 6, file.mtime, query.value(9).toLongLong());
                file.durationMs = file.dimensions.isValid() ? query.value(8).toLongLong() : 0;
                current->files.insert(file.name.toLower(), file);
            }
        }
    }

    QSqlQuery touch(db);
    touch.prepare(subtree
                  + QStringLiteral("UPDATE dirs SET accessed_at = ? "
                                   "WHERE id IN (SELECT id FROM sub)"));
    touch.addBindValue(root);
    touch.addBindValue(nowMs());
    touch.exec();
    return result;
}

void MediaIndex::Session::begin()
{
    if (!m_open || m_inTransaction)
        return;
    QSqlDatabase db = QSqlDatabase::database(m_name, false);
    m_inTransaction = db.transaction();
}

void MediaIndex::Session::commit()
{
    if (!m_open || !m_inTransaction)
        return;
    QSqlDatabase db = QSqlDatabase::database(m_name, false);
    db.commit();
    m_inTransaction = false;
}

void MediaIndex::Session::writeDir(const QString &path, const QString &parentPath, qint64 mtime,
                                   bool hidden, const QList<File> &upserts,
                                   const QStringList &removedNames)
{
    if (!m_open)
        return;
    QSqlDatabase db = QSqlDatabase::database(m_name, false);
    const qint64 now = nowMs();

    QSqlQuery dir(db);
    dir.prepare(QStringLiteral(
        "INSERT INTO dirs (path, parent_id, mtime, hidden, listed_at, accessed_at) "
        "VALUES (?, (SELECT id FROM dirs WHERE path = ?), ?, ?, ?, ?) "
        "ON CONFLICT(path) DO UPDATE SET "
        "  parent_id = COALESCE(excluded.parent_id, dirs.parent_id),"
        "  mtime = excluded.mtime, hidden = excluded.hidden,"
        "  listed_at = excluded.listed_at, accessed_at = excluded.accessed_at"));
    dir.addBindValue(path);
    dir.addBindValue(parentPath);
    dir.addBindValue(mtime);
    dir.addBindValue(hidden ? 1 : 0);
    dir.addBindValue(now);
    dir.addBindValue(now);
    if (!dir.exec())
        return;

    QSqlQuery idQuery(db);
    idQuery.prepare(QStringLiteral("SELECT id FROM dirs WHERE path = ?"));
    idQuery.addBindValue(path);
    if (!idQuery.exec() || !idQuery.next())
        return;
    const qint64 dirId = idQuery.value(0).toLongLong();

    if (!removedNames.isEmpty()) {
        QSqlQuery remove(db);
        remove.prepare(QStringLiteral("DELETE FROM files WHERE dir_id = ? AND name = ?"));
        for (const QString &name : removedNames) {
            remove.addBindValue(dirId);
            remove.addBindValue(name);
            remove.exec();
        }
    }
    if (!upserts.isEmpty()) {
        QSqlQuery upsert(db);
        upsert.prepare(QStringLiteral(
            "INSERT INTO files (dir_id, name, size, ctime, mtime, hidden) "
            "VALUES (?, ?, ?, ?, ?, ?) "
            "ON CONFLICT(dir_id, name) DO UPDATE SET name = excluded.name,"
            "  size = excluded.size, ctime = excluded.ctime, mtime = excluded.mtime,"
            "  hidden = excluded.hidden"));
        for (const File &file : upserts) {
            upsert.addBindValue(dirId);
            upsert.addBindValue(file.name);
            upsert.addBindValue(file.size);
            upsert.addBindValue(file.ctime);
            upsert.addBindValue(file.mtime);
            upsert.addBindValue(file.hidden ? 1 : 0);
            upsert.exec();
        }
    }
}

void MediaIndex::Session::removeTree(const QString &path)
{
    if (!m_open)
        return;
    QSqlDatabase db = QSqlDatabase::database(m_name, false);
    QSqlQuery files(db);
    files.prepare(QString::fromLatin1(kSubtreeAny)
                  + QStringLiteral("DELETE FROM files WHERE dir_id IN (SELECT id FROM sub)"));
    files.addBindValue(path);
    files.exec();
    QSqlQuery dirs(db);
    dirs.prepare(QString::fromLatin1(kSubtreeAny)
                 + QStringLiteral("DELETE FROM dirs WHERE id IN (SELECT id FROM sub)"));
    dirs.addBindValue(path);
    dirs.exec();
}

bool MediaIndex::Session::lookupDimensions(const QString &path, qint64 mtime, QSize *size,
                                           qint64 *durationMs)
{
    if (!m_open)
        return false;
    QString dirPath;
    QString name;
    splitPath(path, &dirPath, &name);
    QSqlDatabase db = QSqlDatabase::database(m_name, false);
    QSqlQuery query(db);
    query.prepare(QStringLiteral(
        "SELECT f.mtime, f.width, f.height, f.duration_ms, f.probe_mtime FROM files f "
        "JOIN dirs d ON d.id = f.dir_id WHERE d.path = ? AND f.name = ?"));
    query.addBindValue(dirPath);
    query.addBindValue(name);
    if (!query.exec() || !query.next())
        return false;
    const qint64 probeMtime = query.value(4).toLongLong();
    if (probeMtime == 0 || probeMtime != mtime)
        return false;
    const int w = query.value(1).toInt();
    const int h = query.value(2).toInt();
    if (size)
        *size = (w > 0 && h > 0) ? QSize(w, h) : QSize(0, 0);
    if (durationMs)
        *durationMs = query.value(3).toLongLong();
    return true;
}

// ---------------------------------------------------------------------------
// Writer: background thread for size records, cleanup and clearing.
// ---------------------------------------------------------------------------

class MediaIndex::Writer : public QObject
{
    Q_OBJECT
public:
    struct Record
    {
        QString path;
        qint64 mtime = 0;
        QSize size;
        qint64 durationMs = 0;
    };

    void enqueue(const Record &record)
    {
        QMutexLocker locker(&m_mutex);
        m_pending.append(record);
        if (!m_scheduled) {
            m_scheduled = true;
            QMetaObject::invokeMethod(this, &Writer::scheduleFlush, Qt::QueuedConnection);
        }
    }

public slots:
    void start()
    {
        m_timer = new QTimer(this);
        m_timer->setSingleShot(true);
        m_timer->setInterval(800);
        connect(m_timer, &QTimer::timeout, this, &Writer::flush);
        migrateLegacySizes();
        cleanup();
    }

    void stop()
    {
        flush();
        closeConnection();
    }

    void scheduleFlush()
    {
        if (m_timer && !m_timer->isActive())
            m_timer->start();
    }

    void flush()
    {
        QList<Record> records;
        {
            QMutexLocker locker(&m_mutex);
            records = std::move(m_pending);
            m_pending.clear();
            m_scheduled = false;
        }
        if (!records.isEmpty())
            write(records);
    }

    void clearAll()
    {
        flush();
        QSqlDatabase db = database();
        if (!db.isOpen())
            return;
        QSqlQuery query(db);
        query.exec(QStringLiteral("DELETE FROM files"));
        query.exec(QStringLiteral("DELETE FROM dirs"));
        query.exec(QStringLiteral("VACUUM"));
        query.exec(QStringLiteral("PRAGMA wal_checkpoint(TRUNCATE)"));
    }

private:
    QSqlDatabase database()
    {
        if (m_connection.isEmpty()) {
            bool ok = false;
            m_connection = openConnection(&ok);
        }
        return QSqlDatabase::database(m_connection, false);
    }

    void closeConnection()
    {
        if (m_connection.isEmpty())
            return;
        {
            QSqlDatabase db = QSqlDatabase::database(m_connection, false);
            if (db.isOpen())
                db.close();
        }
        QSqlDatabase::removeDatabase(m_connection);
        m_connection.clear();
    }

    void write(const QList<Record> &records)
    {
        QSqlDatabase db = database();
        if (!db.isOpen())
            return;
        db.transaction();
        QSqlQuery dir(db);
        dir.prepare(QStringLiteral(
            "INSERT INTO dirs (path, accessed_at) VALUES (?, ?) ON CONFLICT(path) DO NOTHING"));
        QSqlQuery file(db);
        file.prepare(QStringLiteral(
            "INSERT INTO files (dir_id, name, mtime, width, height, duration_ms, probe_mtime) "
            "VALUES ((SELECT id FROM dirs WHERE path = ?), ?, ?, ?, ?, ?, ?) "
            "ON CONFLICT(dir_id, name) DO UPDATE SET width = excluded.width,"
            "  height = excluded.height, duration_ms = excluded.duration_ms,"
            "  probe_mtime = excluded.probe_mtime"));
        const qint64 now = nowMs();
        QSet<QString> knownDirs;
        for (const Record &record : records) {
            QString dirPath;
            QString fileName;
            splitPath(record.path, &dirPath, &fileName);
            if (dirPath.isEmpty() || fileName.isEmpty())
                continue;
            if (!knownDirs.contains(dirPath)) {
                knownDirs.insert(dirPath);
                dir.addBindValue(dirPath);
                dir.addBindValue(now);
                dir.exec();
            }
            const bool valid = record.size.width() > 0 && record.size.height() > 0;
            file.addBindValue(dirPath);
            file.addBindValue(fileName);
            file.addBindValue(record.mtime);
            file.addBindValue(valid ? record.size.width() : 0);
            file.addBindValue(valid ? record.size.height() : 0);
            file.addBindValue(record.durationMs);
            file.addBindValue(record.mtime);
            file.exec();
        }
        db.commit();
    }

    // Sizes used to live in <data>/dimensions.bin.
    void migrateLegacySizes()
    {
        const QString legacy = dataDirectory() + QStringLiteral("/dimensions.bin");
        QFile file(legacy);
        if (!file.open(QIODevice::ReadOnly))
            return;
        QDataStream header(&file);
        quint32 magic = 0;
        header >> magic;
        QList<Record> records;
        if (magic == 0x50564432) {
            const QByteArray data = qUncompress(file.readAll());
            QDataStream in(data);
            in.setVersion(QDataStream::Qt_6_5);
            quint32 count = 0;
            in >> count;
            records.reserve(int(qMin<quint32>(count, 2000000)));
            for (quint32 i = 0; i < count && in.status() == QDataStream::Ok; ++i) {
                Record record;
                qint32 w = 0;
                qint32 h = 0;
                in >> record.path >> record.mtime >> w >> h >> record.durationMs;
                if (in.status() != QDataStream::Ok)
                    break;
                record.size = QSize(w, h);
                records.append(record);
            }
        }
        file.close();
        if (!records.isEmpty())
            write(records);
        QFile::remove(legacy);
    }

    void cleanup()
    {
        bool ok = false;
        QSqlDatabase db = database();
        if (!db.isOpen())
            return;
        const qint64 cutoff = nowMs() - kRetentionMs;
        QSqlQuery query(db);
        db.transaction();
        query.prepare(QStringLiteral(
            "DELETE FROM files WHERE dir_id IN (SELECT id FROM dirs WHERE accessed_at < ?)"));
        query.addBindValue(cutoff);
        query.exec();
        query.prepare(QStringLiteral("DELETE FROM dirs WHERE accessed_at < ?"));
        query.addBindValue(cutoff);
        query.exec();
        db.commit();
    }

    QMutex m_mutex;
    QList<Record> m_pending;
    bool m_scheduled = false;
    QTimer *m_timer = nullptr;
    QString m_connection;
};

// ---------------------------------------------------------------------------
// MediaIndex
// ---------------------------------------------------------------------------

QString MediaIndex::databasePath()
{
    static const QString path = []() {
        const QString dir = dataDirectory() + QStringLiteral("/index");
        QDir().mkpath(dir);
        return dir + QStringLiteral("/media-index.sqlite");
    }();
    return path;
}

MediaIndex::MediaIndex(QObject *parent)
    : QObject(parent)
{
    m_thread = new QThread;
    m_thread->setObjectName(QStringLiteral("MediaIndexWriter"));
    m_writer = new Writer;
    m_writer->moveToThread(m_thread);
    m_thread->start(QThread::LowPriority);
    QMetaObject::invokeMethod(m_writer, &Writer::start, Qt::QueuedConnection);
}

MediaIndex::~MediaIndex()
{
    QMetaObject::invokeMethod(m_writer, &Writer::stop, Qt::BlockingQueuedConnection);
    m_thread->quit();
    m_thread->wait();
    delete m_writer;
    delete m_thread;
    delete m_guiSession;
}

MediaIndex *MediaIndex::instance()
{
    static MediaIndex *s_instance = nullptr;
    if (!s_instance) {
        s_instance = new MediaIndex;
        qAddPostRoutine([]() {
            MediaIndex *index = s_instance;
            s_instance = nullptr;
            delete index;
        });
    }
    return s_instance;
}

MediaIndex *MediaIndex::create(QQmlEngine *, QJSEngine *)
{
    MediaIndex *index = instance();
    QQmlEngine::setObjectOwnership(index, QQmlEngine::CppOwnership);
    return index;
}

void MediaIndex::recordDimensions(const QString &path, qint64 mtime, const QSize &size,
                                  qint64 durationMs)
{
    if (path.isEmpty() || mtime == 0)
        return;
    m_writer->enqueue({ path, mtime, size, durationMs });
}

bool MediaIndex::lookupDimensions(const QString &path, qint64 mtime, QSize *size,
                                  qint64 *durationMs)
{
    if (!m_guiSession)
        m_guiSession = new Session;
    return m_guiSession->lookupDimensions(path, mtime, size, durationMs);
}

void MediaIndex::clear()
{
    QMetaObject::invokeMethod(m_writer, &Writer::clearAll, Qt::BlockingQueuedConnection);
    emit cleared();
}

qint64 MediaIndex::sizeOnDisk() const
{
    const QString path = databasePath();
    return QFileInfo(path).size() + QFileInfo(path + QStringLiteral("-wal")).size();
}

void MediaIndex::flush()
{
    QMetaObject::invokeMethod(m_writer, &Writer::flush, Qt::BlockingQueuedConnection);
}

} // namespace pv

#include "mediaindex.moc"
