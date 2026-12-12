#include "favoritesmanager.h"

#include "appsettings.h"
#include "dimensionstore.h"
#include "formatregistry.h"
#include "justifiedlayout.h"
#include "mediaindex.h"
#include "mediascanner.h"
#include "systemimageurl.h"
#include "platformutils.h"
#include "thumbnailprovider.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <QVariant>
#include <QtQml/qqmlengine.h>

#include <algorithm>
#include <cstring>

namespace pv {

namespace {

const char *kFormatId = "picviewer-favorites";
constexpr int kFormatVersion = 2;

// items.state: a file inside a favored folder keeps following the folder until
// the user hides it (Excluded); favoring it again makes it independent.
enum FileState { kIncluded = 0, kExcluded = 1 };

QString nowIso()
{
    return QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
}

QString cleanAbsolute(const QString &path)
{
    if (path.isEmpty())
        return QString();
    return QDir::cleanPath(QFileInfo(path).absoluteFilePath());
}

// Windows paths compare case-insensitively; SQLite comparisons do not.
QString pathKey(const QString &path)
{
    return cleanAbsolute(path).toLower();
}

bool isInside(const QString &path, const QString &folder)
{
    if (path.isEmpty() || folder.isEmpty())
        return false;
    QString prefix = QDir::cleanPath(folder).toLower();
    if (!prefix.endsWith(QLatin1Char('/')))
        prefix += QLatin1Char('/');
    return QDir::cleanPath(path).toLower().startsWith(prefix);
}

struct ImportEntry
{
    QString kind;
    QString path;
    int state = kIncluded;
};

ImportEntry importEntryFrom(const QJsonObject &object)
{
    ImportEntry entry;
    entry.path = object.value(QStringLiteral("path")).toString();
    entry.kind = object.value(QStringLiteral("kind")).toString();
    if (entry.kind != QLatin1String("folder"))
        entry.kind = QStringLiteral("file");
    if (object.value(QStringLiteral("state")).toString() == QLatin1String("excluded"))
        entry.state = kExcluded;
    return entry;
}

} // namespace

FavoritesManager::FavoritesManager(QObject *parent)
    : QObject(parent)
{
    m_databasePath = dataDirectory() + QStringLiteral("/favorites.db");
    m_connectionName = QStringLiteral("picviewer_favorites");
    ensureDatabase();
}

FavoritesManager *FavoritesManager::instance()
{
    static FavoritesManager *s_instance = new FavoritesManager;
    return s_instance;
}

FavoritesManager *FavoritesManager::create(QQmlEngine *, QJSEngine *)
{
    FavoritesManager *manager = instance();
    QQmlEngine::setObjectOwnership(manager, QQmlEngine::CppOwnership);
    return manager;
}

bool FavoritesManager::ensureDatabase()
{
    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connectionName);
    db.setDatabaseName(m_databasePath);
    if (!db.open())
        return false;

    QSqlQuery query(db);
    query.exec(QStringLiteral("PRAGMA foreign_keys = ON"));
    query.exec(QStringLiteral("PRAGMA journal_mode = WAL"));
    query.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS collections ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  name TEXT NOT NULL,"
        "  created_at TEXT NOT NULL"
        ")"));
    query.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS items ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  collection_id INTEGER NOT NULL REFERENCES collections(id) ON DELETE CASCADE,"
        "  kind TEXT NOT NULL,"
        "  path TEXT NOT NULL,"
        "  note TEXT NOT NULL DEFAULT '',"
        "  state INTEGER NOT NULL DEFAULT 0,"
        "  added_at TEXT NOT NULL,"
        "  UNIQUE(collection_id, path)"
        ")"));
    query.exec(QStringLiteral(
        "CREATE INDEX IF NOT EXISTS idx_items_collection ON items(collection_id)"));

    // Databases created before per-file state existed miss the column.
    bool hasState = false;
    QSqlQuery info(db);
    if (info.exec(QStringLiteral("PRAGMA table_info(items)"))) {
        while (info.next()) {
            if (info.value(1).toString() == QLatin1String("state"))
                hasState = true;
        }
    }
    if (!hasState) {
        query.exec(QStringLiteral(
            "ALTER TABLE items ADD COLUMN state INTEGER NOT NULL DEFAULT 0"));
    }
    return true;
}

QVariantList FavoritesManager::collections() const
{
    QVariantList result;
    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    if (!db.isOpen())
        return result;

    QSqlQuery query(db);
    query.prepare(QStringLiteral("SELECT id, name FROM collections ORDER BY id ASC"));
    if (!query.exec())
        return result;

    while (query.next()) {
        QVariantMap map;
        map.insert(QStringLiteral("id"), query.value(0).toInt());
        map.insert(QStringLiteral("name"), query.value(1).toString());
        result.append(map);
    }
    return result;
}

int FavoritesManager::createCollectionInternal(const QString &name)
{
    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    if (!db.isOpen())
        return -1;

    QSqlQuery query(db);
    query.prepare(QStringLiteral("INSERT INTO collections (name, created_at) VALUES (?, ?)"));
    query.addBindValue(name);
    query.addBindValue(nowIso());
    if (!query.exec())
        return -1;
    return query.lastInsertId().toInt();
}

int FavoritesManager::createCollection(const QString &name)
{
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty())
        return -1;
    const int id = createCollectionInternal(trimmed);
    if (id > 0)
        emit collectionsChanged();
    return id;
}

bool FavoritesManager::renameCollection(int id, const QString &name)
{
    const QString trimmed = name.trimmed();
    if (id <= 0 || trimmed.isEmpty())
        return false;
    QSqlQuery query(QSqlDatabase::database(m_connectionName));
    query.prepare(QStringLiteral("UPDATE collections SET name = ? WHERE id = ?"));
    query.addBindValue(trimmed);
    query.addBindValue(id);
    if (!query.exec())
        return false;
    emit collectionsChanged();
    return true;
}

bool FavoritesManager::removeCollection(int id)
{
    if (id <= 0)
        return false;
    QSqlQuery query(QSqlDatabase::database(m_connectionName));
    query.prepare(QStringLiteral("DELETE FROM collections WHERE id = ?"));
    query.addBindValue(id);
    if (!query.exec())
        return false;
    emit collectionsChanged();
    emit itemsChanged(id);
    return true;
}

int FavoritesManager::itemCount(int collectionId) const
{
    QSqlQuery query(QSqlDatabase::database(m_connectionName));
    query.prepare(QStringLiteral("SELECT COUNT(*) FROM items WHERE collection_id = ?"));
    query.addBindValue(collectionId);
    if (!query.exec() || !query.next())
        return 0;
    return query.value(0).toInt();
}

int FavoritesManager::singleFileCount(int collectionId) const
{
    QSqlQuery query(QSqlDatabase::database(m_connectionName));
    query.prepare(QStringLiteral(
        "SELECT COUNT(*) FROM items WHERE collection_id = ? AND kind = 'file' AND state = ?"));
    query.addBindValue(collectionId);
    query.addBindValue(kIncluded);
    if (!query.exec() || !query.next())
        return 0;
    return query.value(0).toInt();
}

bool FavoritesManager::addPaths(int collectionId, const QStringList &paths)
{
    if (collectionId <= 0 || paths.isEmpty())
        return false;

    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    if (!db.isOpen())
        return false;

    db.transaction();
    bool changed = false;
    QSqlQuery insert(db);
    insert.prepare(QStringLiteral(
        "INSERT OR IGNORE INTO items (collection_id, kind, path, state, added_at) "
        "VALUES (?, ?, ?, ?, ?)"));
    QSqlQuery find(db);
    find.prepare(QStringLiteral(
        "SELECT id, kind, state FROM items WHERE collection_id = ? AND path = ? LIMIT 1"));
    QSqlQuery promote(db);
    promote.prepare(QStringLiteral("UPDATE items SET state = 0 WHERE id = ?"));

    for (const QString &path : paths) {
        const QFileInfo info(path);
        if (!info.exists())
            continue;
        const QString clean = QDir::cleanPath(info.absoluteFilePath());

        // A file that was hidden from a favored folder is favored explicitly
        // now, so it keeps its place when that folder leaves the collection.
        find.addBindValue(collectionId);
        find.addBindValue(clean);
        if (find.exec() && find.next()) {
            const bool isFolder = find.value(1).toString() == QLatin1String("folder");
            if (!isFolder && find.value(2).toInt() != kIncluded) {
                promote.addBindValue(find.value(0).toInt());
                if (promote.exec())
                    changed = true;
            }
            continue;
        }

        insert.addBindValue(collectionId);
        insert.addBindValue(info.isDir() ? QStringLiteral("folder") : QStringLiteral("file"));
        insert.addBindValue(clean);
        insert.addBindValue(kIncluded);
        insert.addBindValue(nowIso());
        if (insert.exec() && insert.numRowsAffected() > 0)
            changed = true;
    }
    db.commit();

    if (changed) {
        emit itemsChanged(collectionId);
        emit collectionsChanged();
    }
    return changed;
}

bool FavoritesManager::addDroppedUrls(int collectionId, const QList<QUrl> &urls)
{
    QStringList paths;
    for (const QUrl &url : urls) {
        if (!url.isLocalFile())
            continue;
        const QFileInfo info(url.toLocalFile());
        if (info.exists())
            paths.append(info.absoluteFilePath());
    }
    return addPaths(collectionId, paths);
}

bool FavoritesManager::removeItem(int itemId)
{
    if (itemId <= 0)
        return false;
    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    QSqlQuery query(db);
    query.prepare(QStringLiteral("SELECT collection_id, kind, path FROM items WHERE id = ?"));
    query.addBindValue(itemId);
    int collectionId = -1;
    QString kind;
    QString path;
    if (query.exec() && query.next()) {
        collectionId = query.value(0).toInt();
        kind = query.value(1).toString();
        path = query.value(2).toString();
    }

    if (collectionId > 0 && kind == QLatin1String("folder"))
        return removeFolderEntry(collectionId, path);

    query.prepare(QStringLiteral("DELETE FROM items WHERE id = ?"));
    query.addBindValue(itemId);
    if (!query.exec())
        return false;

    if (collectionId > 0)
        emit itemsChanged(collectionId);
    emit collectionsChanged();
    return true;
}

QVariantList FavoritesManager::items(int collectionId) const
{
    QVariantList result;
    QSqlQuery query(QSqlDatabase::database(m_connectionName));
    query.prepare(QStringLiteral(
        "SELECT id, kind, path, added_at, state FROM items WHERE collection_id = ? "
        "ORDER BY id ASC"));
    query.addBindValue(collectionId);
    if (!query.exec())
        return result;

    while (query.next()) {
        QVariantMap map;
        map.insert(QStringLiteral("id"), query.value(0).toInt());
        map.insert(QStringLiteral("kind"), query.value(1).toString());
        map.insert(QStringLiteral("path"), query.value(2).toString());
        map.insert(QStringLiteral("addedAt"), query.value(3).toString());
        map.insert(QStringLiteral("state"), query.value(4).toInt());
        result.append(map);
    }
    return result;
}

QStringList FavoritesManager::folderPathsInternal(int collectionId) const
{
    QStringList result;
    QSqlQuery query(QSqlDatabase::database(m_connectionName));
    query.prepare(QStringLiteral(
        "SELECT path FROM items WHERE collection_id = ? AND kind = 'folder' ORDER BY id ASC"));
    query.addBindValue(collectionId);
    if (!query.exec())
        return result;
    while (query.next())
        result.append(query.value(0).toString());
    return result;
}

QVariantList FavoritesManager::folders(int collectionId) const
{
    QVariantList result;
    if (collectionId <= 0)
        return result;
    QSqlQuery query(QSqlDatabase::database(m_connectionName));
    query.prepare(QStringLiteral(
        "SELECT id, path FROM items WHERE collection_id = ? AND kind = 'folder' ORDER BY id ASC"));
    query.addBindValue(collectionId);
    if (!query.exec())
        return result;
    while (query.next()) {
        const QString path = query.value(1).toString();
        const QFileInfo info(path);
        QVariantMap map;
        map.insert(QStringLiteral("id"), query.value(0).toInt());
        map.insert(QStringLiteral("path"), path);
        map.insert(QStringLiteral("name"),
                   info.fileName().isEmpty() ? path : info.fileName());
        map.insert(QStringLiteral("exists"), info.exists());
        result.append(map);
    }
    return result;
}

bool FavoritesManager::isPathIncluded(int collectionId, const QString &path) const
{
    if (collectionId <= 0)
        return false;
    const QString clean = cleanAbsolute(path);
    if (clean.isEmpty())
        return false;

    QSqlQuery query(QSqlDatabase::database(m_connectionName));
    query.prepare(QStringLiteral(
        "SELECT state FROM items WHERE collection_id = ? AND kind = 'file' AND path = ? LIMIT 1"));
    query.addBindValue(collectionId);
    query.addBindValue(clean);
    if (query.exec() && query.next())
        return query.value(0).toInt() == kIncluded;

    const QStringList folders = folderPathsInternal(collectionId);
    for (const QString &folder : folders) {
        if (isInside(clean, folder))
            return true;
    }
    return false;
}

bool FavoritesManager::setPathIncludedInternal(int collectionId, const QString &path,
                                               bool included, int *itemId)
{
    const QString clean = cleanAbsolute(path);
    if (collectionId <= 0 || clean.isEmpty())
        return false;

    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    if (!db.isOpen())
        return false;

    QSqlQuery query(db);
    query.prepare(QStringLiteral(
        "SELECT id, kind, state FROM items WHERE collection_id = ? AND path = ? LIMIT 1"));
    query.addBindValue(collectionId);
    query.addBindValue(clean);
    const bool exists = query.exec() && query.next();
    const int existingId = exists ? query.value(0).toInt() : 0;
    const QString kind = exists ? query.value(1).toString() : QString();
    const int existingState = exists ? query.value(2).toInt() : -1;

    if (itemId)
        *itemId = existingId;

    // Whole folders are removed through removeFolderEntry().
    if (exists && kind == QLatin1String("folder"))
        return false;

    if (!included) {
        // A file provided by a favored folder is only hidden there; anything
        // else leaves the collection for good.
        bool insideFolder = false;
        const QStringList folders = folderPathsInternal(collectionId);
        for (const QString &folder : folders) {
            if (isInside(clean, folder)) {
                insideFolder = true;
                break;
            }
        }
        if (!insideFolder) {
            if (!exists)
                return false;
            QSqlQuery drop(db);
            drop.prepare(QStringLiteral("DELETE FROM items WHERE id = ?"));
            drop.addBindValue(existingId);
            if (itemId)
                *itemId = 0;
            return drop.exec();
        }
    }

    if (exists) {
        const int state = included ? kIncluded : kExcluded;
        if (existingState == state)
            return true;
        QSqlQuery update(db);
        update.prepare(QStringLiteral("UPDATE items SET state = ? WHERE id = ?"));
        update.addBindValue(state);
        update.addBindValue(existingId);
        return update.exec();
    }

    QSqlQuery insert(db);
    insert.prepare(QStringLiteral(
        "INSERT OR IGNORE INTO items (collection_id, kind, path, state, added_at) "
        "VALUES (?, 'file', ?, ?, ?)"));
    insert.addBindValue(collectionId);
    insert.addBindValue(clean);
    insert.addBindValue(included ? kIncluded : kExcluded);
    insert.addBindValue(nowIso());
    if (!insert.exec() || insert.numRowsAffected() <= 0)
        return false;
    if (itemId)
        *itemId = insert.lastInsertId().toInt();
    return true;
}

bool FavoritesManager::setPathIncluded(int collectionId, const QString &path, bool included)
{
    if (!setPathIncludedInternal(collectionId, path, included))
        return false;
    emit itemsChanged(collectionId);
    emit collectionsChanged();
    return true;
}

bool FavoritesManager::removePathsFromCollection(int collectionId, const QStringList &paths)
{
    if (collectionId <= 0 || paths.isEmpty())
        return false;
    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    db.transaction();
    bool changed = false;
    for (const QString &path : paths) {
        if (setPathIncludedInternal(collectionId, path, false))
            changed = true;
    }
    db.commit();
    if (changed) {
        emit itemsChanged(collectionId);
        emit collectionsChanged();
    }
    return changed;
}

bool FavoritesManager::removeFolderEntry(int collectionId, const QString &path)
{
    const QString clean = cleanAbsolute(path);
    if (collectionId <= 0 || clean.isEmpty())
        return false;

    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    if (!db.isOpen())
        return false;

    QSqlQuery query(db);
    query.prepare(QStringLiteral(
        "DELETE FROM items WHERE collection_id = ? AND kind = 'folder' AND path = ?"));
    query.addBindValue(collectionId);
    query.addBindValue(clean);
    if (!query.exec() || query.numRowsAffected() <= 0)
        return false;

    // Files hidden from this folder only exist because it was favored; drop the
    // preference so that adding the folder again brings those files back.
    QSqlQuery hidden(db);
    hidden.prepare(QStringLiteral(
        "SELECT id, path FROM items WHERE collection_id = ? AND kind = 'file' AND state = ?"));
    hidden.addBindValue(collectionId);
    hidden.addBindValue(kExcluded);
    QList<int> stale;
    if (hidden.exec()) {
        while (hidden.next()) {
            if (isInside(hidden.value(1).toString(), clean))
                stale.append(hidden.value(0).toInt());
        }
    }
    QSqlQuery drop(db);
    drop.prepare(QStringLiteral("DELETE FROM items WHERE id = ?"));
    for (int id : stale) {
        drop.addBindValue(id);
        drop.exec();
    }

    emit itemsChanged(collectionId);
    emit collectionsChanged();
    return true;
}

bool FavoritesManager::moveFolderEntry(int fromCollectionId, int toCollectionId,
                                       const QString &path)
{
    return transferFolderEntry(fromCollectionId, toCollectionId, path, true);
}

bool FavoritesManager::copyFolderEntry(int fromCollectionId, int toCollectionId,
                                       const QString &path)
{
    return transferFolderEntry(fromCollectionId, toCollectionId, path, false);
}

bool FavoritesManager::transferFolderEntry(int fromCollectionId, int toCollectionId,
                                          const QString &path, bool move)
{
    const QString clean = cleanAbsolute(path);
    if (fromCollectionId <= 0 || toCollectionId <= 0 || fromCollectionId == toCollectionId
        || clean.isEmpty())
        return false;

    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    if (!db.isOpen())
        return false;

    QSqlQuery folder(db);
    folder.prepare(QStringLiteral(
        "SELECT note FROM items WHERE collection_id = ? AND kind = 'folder' AND path = ?"));
    folder.addBindValue(fromCollectionId);
    folder.addBindValue(clean);
    if (!folder.exec() || !folder.next())
        return false;
    const QString folderNote = folder.value(0).toString();

    // The files hidden from this folder only exist because of it, so they follow
    // it to the other collection.
    struct Hidden
    {
        int id = 0;
        QString path;
        QString note;
    };
    QList<Hidden> hidden;
    QSqlQuery hiddenQuery(db);
    hiddenQuery.prepare(QStringLiteral(
        "SELECT id, path, note FROM items WHERE collection_id = ? AND kind = 'file' "
        "AND state = ? ORDER BY id ASC"));
    hiddenQuery.addBindValue(fromCollectionId);
    hiddenQuery.addBindValue(kExcluded);
    if (hiddenQuery.exec()) {
        while (hiddenQuery.next()) {
            if (isInside(hiddenQuery.value(1).toString(), clean))
                hidden.append({ hiddenQuery.value(0).toInt(),
                                hiddenQuery.value(1).toString(),
                                hiddenQuery.value(2).toString() });
        }
    }

    db.transaction();

    QSqlQuery insertFolder(db);
    insertFolder.prepare(QStringLiteral(
        "INSERT OR IGNORE INTO items (collection_id, kind, path, note, state, added_at) "
        "VALUES (?, 'folder', ?, ?, ?, ?)"));
    insertFolder.addBindValue(toCollectionId);
    insertFolder.addBindValue(clean);
    insertFolder.addBindValue(folderNote);
    insertFolder.addBindValue(kIncluded);
    insertFolder.addBindValue(nowIso());
    if (!insertFolder.exec()) {
        db.rollback();
        return false;
    }

    QSqlQuery insertHidden(db);
    insertHidden.prepare(QStringLiteral(
        "INSERT OR IGNORE INTO items (collection_id, kind, path, note, state, added_at) "
        "VALUES (?, 'file', ?, ?, ?, ?)"));
    for (const Hidden &entry : std::as_const(hidden)) {
        insertHidden.addBindValue(toCollectionId);
        insertHidden.addBindValue(entry.path);
        insertHidden.addBindValue(entry.note);
        insertHidden.addBindValue(kExcluded);
        insertHidden.addBindValue(nowIso());
        if (!insertHidden.exec()) {
            // Never drop the source rules when they could not be written.
            db.rollback();
            return false;
        }
    }

    if (move) {
        QSqlQuery dropFolder(db);
        dropFolder.prepare(QStringLiteral(
            "DELETE FROM items WHERE collection_id = ? AND kind = 'folder' AND path = ?"));
        dropFolder.addBindValue(fromCollectionId);
        dropFolder.addBindValue(clean);
        dropFolder.exec();

        QSqlQuery dropHidden(db);
        dropHidden.prepare(QStringLiteral("DELETE FROM items WHERE id = ?"));
        for (const Hidden &entry : std::as_const(hidden)) {
            dropHidden.addBindValue(entry.id);
            dropHidden.exec();
        }
    }
    db.commit();

    emit itemsChanged(toCollectionId);
    if (move)
        emit itemsChanged(fromCollectionId);
    emit collectionsChanged();
    return true;
}

bool FavoritesManager::moveFolderOrder(int collectionId, int from, int to)
{
    if (collectionId <= 0 || from < 0 || to < 0 || from == to)
        return false;

    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    if (!db.isOpen())
        return false;

    struct Folder
    {
        QString path;
        QString note;
        QString addedAt;
    };
    QList<Folder> folders;
    QSqlQuery query(db);
    query.prepare(QStringLiteral(
        "SELECT path, note, added_at FROM items WHERE collection_id = ? AND kind = 'folder' "
        "ORDER BY id ASC"));
    query.addBindValue(collectionId);
    if (!query.exec())
        return false;
    while (query.next())
        folders.append({ query.value(0).toString(), query.value(1).toString(),
                         query.value(2).toString() });

    if (from >= folders.size() || to >= folders.size())
        return false;
    folders.move(from, to);

    db.transaction();
    // The list is ordered by row id, so reordering means writing the rows again
    // in the new order. Hidden files belong to their folder by path, not id, and
    // are left alone.
    QSqlQuery remove(db);
    remove.prepare(QStringLiteral(
        "DELETE FROM items WHERE collection_id = ? AND kind = 'folder'"));
    remove.addBindValue(collectionId);
    if (!remove.exec()) {
        db.rollback();
        return false;
    }

    QSqlQuery insert(db);
    insert.prepare(QStringLiteral(
        "INSERT INTO items (collection_id, kind, path, note, state, added_at) "
        "VALUES (?, 'folder', ?, ?, ?, ?)"));
    for (const Folder &folder : std::as_const(folders)) {
        insert.addBindValue(collectionId);
        insert.addBindValue(folder.path);
        insert.addBindValue(folder.note);
        insert.addBindValue(kIncluded);
        insert.addBindValue(folder.addedAt);
        if (!insert.exec()) {
            db.rollback();
            return false;
        }
    }
    db.commit();

    emit itemsChanged(collectionId);
    emit collectionsChanged();
    return true;
}

int FavoritesManager::duplicateCollection(int id, const QString &name)
{
    if (id <= 0)
        return -1;

    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    if (!db.isOpen())
        return -1;

    QString newName = name.trimmed();
    if (newName.isEmpty())
        newName = QStringLiteral("收藏夹副本");

    struct Row
    {
        QString kind;
        QString path;
        QString note;
        int state = kIncluded;
        QString addedAt;
    };
    QList<Row> rows;
    QSqlQuery source(db);
    source.prepare(QStringLiteral(
        "SELECT kind, path, note, state, added_at FROM items WHERE collection_id = ? "
        "ORDER BY id ASC"));
    source.addBindValue(id);
    if (source.exec()) {
        while (source.next())
            rows.append({ source.value(0).toString(), source.value(1).toString(),
                          source.value(2).toString(), source.value(3).toInt(),
                          source.value(4).toString() });
    }

    db.transaction();
    const int newId = createCollectionInternal(newName);
    if (newId <= 0) {
        db.rollback();
        return -1;
    }

    // Same kind/state/note per entry, so folder exclusions keep working.
    QSqlQuery insert(db);
    insert.prepare(QStringLiteral(
        "INSERT OR IGNORE INTO items (collection_id, kind, path, note, state, added_at) "
        "VALUES (?, ?, ?, ?, ?, ?)"));
    for (const Row &row : std::as_const(rows)) {
        insert.addBindValue(newId);
        insert.addBindValue(row.kind);
        insert.addBindValue(row.path);
        insert.addBindValue(row.note);
        insert.addBindValue(row.state);
        insert.addBindValue(row.addedAt);
        insert.exec();
    }
    db.commit();

    emit collectionsChanged();
    emit itemsChanged(newId);
    return newId;
}

QString FavoritesManager::suggestedExportName(int collectionId) const
{
    QString name;
    const QVariantList all = collections();
    for (const QVariant &entry : all) {
        const QVariantMap map = entry.toMap();
        if (map.value(QStringLiteral("id")).toInt() == collectionId) {
            name = map.value(QStringLiteral("name")).toString();
            break;
        }
    }
    if (name.isEmpty())
        name = QStringLiteral("favorites");
    const QString date = QDate::currentDate().toString(QStringLiteral("yyyyMMdd"));
    return QStringLiteral("%1-%2.jsonl").arg(name, date);
}

QString FavoritesManager::databasePath() const
{
    return m_databasePath;
}

QUrl FavoritesManager::suggestedExportUrl(int collectionId) const
{
    QString folder = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    if (folder.isEmpty())
        folder = QDir::homePath();
    return QUrl::fromLocalFile(folder + QLatin1Char('/') + suggestedExportName(collectionId));
}

QString FavoritesManager::exportCollection(const QUrl &fileUrl, int collectionId)
{
    if (collectionId <= 0)
        return QStringLiteral("收藏夹不存在");

    QString name;
    const QVariantList all = collections();
    for (const QVariant &entry : all) {
        const QVariantMap map = entry.toMap();
        if (map.value(QStringLiteral("id")).toInt() == collectionId) {
            name = map.value(QStringLiteral("name")).toString();
            break;
        }
    }
    if (name.isEmpty())
        return QStringLiteral("收藏夹不存在");

    const QString filePath = localPath(fileUrl);
    QFile file(filePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return QStringLiteral("无法写入文件：%1").arg(file.errorString());

    QJsonObject header;
    header.insert(QStringLiteral("format"), QString::fromLatin1(kFormatId));
    header.insert(QStringLiteral("version"), kFormatVersion);
    header.insert(QStringLiteral("collection"), name);
    header.insert(QStringLiteral("exported"), nowIso());
    file.write(QJsonDocument(header).toJson(QJsonDocument::Compact));
    file.write("\n");

    // Line based JSON keeps memory flat even for collections with tens of
    // thousands of entries.
    QSqlQuery query(QSqlDatabase::database(m_connectionName));
    query.prepare(QStringLiteral(
        "SELECT kind, path, note, state FROM items WHERE collection_id = ? ORDER BY id ASC"));
    query.addBindValue(collectionId);
    if (!query.exec())
        return QStringLiteral("读取收藏夹失败：%1").arg(query.lastError().text());

    while (query.next()) {
        QJsonObject item;
        item.insert(QStringLiteral("kind"), query.value(0).toString());
        item.insert(QStringLiteral("path"), query.value(1).toString());
        const QString note = query.value(2).toString();
        if (!note.isEmpty())
            item.insert(QStringLiteral("note"), note);
        if (query.value(3).toInt() == kExcluded)
            item.insert(QStringLiteral("state"), QStringLiteral("excluded"));
        file.write(QJsonDocument(item).toJson(QJsonDocument::Compact));
        file.write("\n");
    }

    file.close();
    return QString();
}

QString FavoritesManager::importCollection(const QUrl &fileUrl)
{
    const QString filePath = localPath(fileUrl);
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly))
        return QStringLiteral("无法读取文件：%1").arg(file.errorString());

    QString collectionName;
    QVector<ImportEntry> entries;

    const QByteArray firstLine = file.readLine(65536).trimmed();
    const QJsonDocument firstDoc = QJsonDocument::fromJson(firstLine);
    const bool streaming = firstDoc.isObject()
        && firstDoc.object().value(QStringLiteral("format")).toString()
            == QString::fromLatin1(kFormatId);

    if (streaming) {
        collectionName = firstDoc.object().value(QStringLiteral("collection")).toString();
        while (!file.atEnd()) {
            const QByteArray line = file.readLine(65536).trimmed();
            if (line.isEmpty())
                continue;
            const QJsonDocument doc = QJsonDocument::fromJson(line);
            if (!doc.isObject())
                continue;
            const ImportEntry entry = importEntryFrom(doc.object());
            if (entry.path.isEmpty())
                continue;
            entries.append(entry);
        }
    } else {
        // Whole-document fallback: an array of entries or an object with items.
        const QByteArray payload = firstLine + file.readAll();
        const QJsonDocument doc = QJsonDocument::fromJson(payload);
        QJsonArray array;
        if (doc.isArray()) {
            array = doc.array();
        } else if (doc.isObject()) {
            const QJsonObject object = doc.object();
            collectionName = object.value(QStringLiteral("collection")).toString();
            array = object.value(QStringLiteral("items")).toArray();
        }
        for (const QJsonValue &value : array) {
            if (value.isString()) {
                entries.append({ QStringLiteral("file"), value.toString(), kIncluded });
                continue;
            }
            if (!value.isObject())
                continue;
            const ImportEntry entry = importEntryFrom(value.toObject());
            if (entry.path.isEmpty())
                continue;
            entries.append(entry);
        }
    }
    file.close();

    if (entries.isEmpty())
        return QStringLiteral("文件中没有可导入的条目");

    if (collectionName.trimmed().isEmpty())
        collectionName = QFileInfo(filePath).completeBaseName();

    // Never overwrite an existing collection: pick a unique name.
    QString uniqueName = collectionName.trimmed();
    const QVariantList existing = collections();
    auto nameExists = [&existing](const QString &candidate) {
        for (const QVariant &entry : existing) {
            if (entry.toMap().value(QStringLiteral("name")).toString() == candidate)
                return true;
        }
        return false;
    };
    if (nameExists(uniqueName)) {
        int suffix = 2;
        const QString base = uniqueName;
        while (nameExists(QStringLiteral("%1 (%2)").arg(base).arg(suffix)))
            ++suffix;
        uniqueName = QStringLiteral("%1 (%2)").arg(base).arg(suffix);
    }

    const int collectionId = createCollectionInternal(uniqueName);
    if (collectionId <= 0)
        return QStringLiteral("创建收藏夹失败");

    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    db.transaction();
    QSqlQuery query(db);
    query.prepare(QStringLiteral(
        "INSERT OR IGNORE INTO items (collection_id, kind, path, state, added_at) "
        "VALUES (?, ?, ?, ?, ?)"));
    const QString stamp = nowIso();
    int added = 0;
    for (const ImportEntry &entry : entries) {
        query.addBindValue(collectionId);
        query.addBindValue(entry.kind);
        query.addBindValue(QDir::cleanPath(entry.path));
        query.addBindValue(entry.state);
        query.addBindValue(stamp);
        if (query.exec() && query.numRowsAffected() > 0)
            ++added;
    }
    db.commit();

    emit collectionsChanged();
    emit itemsChanged(collectionId);

    if (added == 0)
        return QStringLiteral("没有新增条目（可能都已在收藏夹中）");
    return QString();
}

void FavoritesManager::notifyItemsChanged(int collectionId)
{
    emit itemsChanged(collectionId);
    emit collectionsChanged();
}

FavoritesItemModel::FavoritesItemModel(QObject *parent)
    : QAbstractListModel(parent)
    , m_scanner(new MediaScanner(this))
{
    qRegisterMetaType<MediaItemList>("pv::MediaItemList");

    m_resortTimer = new QTimer(this);
    m_resortTimer->setSingleShot(true);
    m_resortTimer->setInterval(800);
    connect(m_resortTimer, &QTimer::timeout, this, [this]() {
        if (m_sortKey == QLatin1String("dimensions"))
            rebuildRowIndex();
    });

    // The grid sorts and groups the whole collection with the same switches as
    // the browser, no matter which folder an entry came from.
    AppSettings *settings = AppSettings::instance();
    m_sortKey = settings->sortKey();
    m_sortAscending = settings->sortAscending();
    m_groupMode = settings->groupMode();
    connect(settings, &AppSettings::sortChanged, this, [this, settings]() {
        setSortKey(settings->sortKey());
        setSortAscending(settings->sortAscending());
    });
    connect(settings, &AppSettings::groupModeChanged, this, [this, settings]() {
        setGroupMode(settings->groupMode());
    });

    connect(FavoritesManager::instance(), &FavoritesManager::itemsChanged, this,
            [this](int collectionId) {
                if (collectionId == m_collectionId && !m_suppressReload)
                    reload();
            });
    // Renaming leaves the items alone; only a deletion has to clear the grid.
    connect(FavoritesManager::instance(), &FavoritesManager::collectionsChanged, this,
            [this]() {
                if (m_collectionId <= 0)
                    return;
                const QVariantList all = FavoritesManager::instance()->collections();
                for (const QVariant &entry : all) {
                    if (entry.toMap().value(QStringLiteral("id")).toInt() == m_collectionId)
                        return;
                }
                m_entries.clear();
                m_entryByKey.clear();
                m_excluded.clear();
                m_selected.clear();
                rebuildRowIndex();
                emit selectionChanged();
            });
    connect(m_scanner, &MediaScanner::batchReady, this,
            [this](quint64 generation, const MediaItemList &items) {
                if (generation == m_generation)
                    appendScanned(items);
            });
    connect(MediaIndex::instance(), &MediaIndex::cleared, this, [this]() {
        if (m_collectionId > 0)
            reload();
    });
    connect(m_scanner, &MediaScanner::itemsUpdated, this,
            [this](quint64 generation, const MediaItemList &items) {
                if (generation == m_generation)
                    updateScanned(items);
            });
    connect(m_scanner, &MediaScanner::itemsRemoved, this,
            [this](quint64 generation, const QStringList &paths) {
                if (generation != m_generation)
                    return;
                QSet<QString> keys;
                for (const QString &path : paths)
                    keys.insert(pathKey(path));
                removeEntries(keys);
            });
    connect(m_scanner, &MediaScanner::finished, this,
            [this](quint64 generation, int total, const QStringList &failedRoots) {
                Q_UNUSED(total)
                Q_UNUSED(failedRoots)
                if (generation != m_generation)
                    return;
                setScanning(false);
                pruneSelection();
            });
    connect(DimensionStore::instance(), &DimensionStore::dimensionsReady, this,
            &FavoritesItemModel::applySizes);
    connect(DimensionStore::instance(), &DimensionStore::durationsReady, this,
            [this](const QHash<QString, qint64> &durations) {
                bool changed = false;
                for (auto it = durations.constBegin(); it != durations.constEnd(); ++it) {
                    const int index = m_entryByKey.value(pathKey(it.key()), -1);
                    if (index >= 0 && m_entries.at(index).durationMs != it.value()) {
                        m_entries[index].durationMs = it.value();
                        changed = true;
                    }
                }
                if (changed) {
                    ++m_dataRevision;
                    emit dataRevisionChanged();
                }
            });
    connect(ThumbnailProvider::instance(), &ThumbnailProvider::thumbnailReady, this,
            [this](const QString &path, int size, const QString &url, const QSize &dimensions) {
                ++m_thumbVersion;
                emit thumbVersionChanged();
                if (url.isEmpty())
                    return;
                const int row = rowOfPath(path);
                if (row < 0)
                    return;
                const Entry &entry = m_entries.at(m_visible.at(row));
                if (!dimensions.isEmpty() && !entry.isFolder && entry.dimensions != dimensions
                    && (!entry.isVideo || entry.dimensions.isEmpty())) {
                    // Updates every model showing the path through dimensionsReady.
                    DimensionStore::instance()->record(entry.path, entry.modified, dimensions);
                }
                if (size == ThumbnailProvider::kGridSize) {
                    const QModelIndex idx = index(row);
                    emit dataChanged(idx, idx, { ThumbUrlRole });
                }
            });
}

void FavoritesItemModel::setCollectionId(int id)
{
    if (m_collectionId == id)
        return;
    clearSelection();
    m_collectionId = id;
    emit collectionIdChanged();
    reload();
}

void FavoritesItemModel::setSortKey(const QString &key)
{
    if (m_sortKey == key)
        return;
    m_sortKey = key;
    emit sortChanged();
    rebuildRowIndex();
}

void FavoritesItemModel::setSortAscending(bool ascending)
{
    if (m_sortAscending == ascending)
        return;
    m_sortAscending = ascending;
    emit sortChanged();
    rebuildRowIndex();
}

void FavoritesItemModel::setFilterText(const QString &text)
{
    if (m_filterText == text)
        return;
    m_filterText = text;
    emit filterChanged();
    rebuildRowIndex();
}

void FavoritesItemModel::setGroupByDate(bool enabled)
{
    setGroupMode(enabled ? QStringLiteral("date") : QStringLiteral("none"));
}

void FavoritesItemModel::setGroupMode(const QString &mode)
{
    const QString normalized = mode == QLatin1String("date") || mode == QLatin1String("type")
        ? mode : QStringLiteral("none");
    if (m_groupMode == normalized)
        return;
    const bool wasDate = groupByDate();
    m_groupMode = normalized;
    emit groupModeChanged();
    if (wasDate != groupByDate())
        emit groupByDateChanged();
    rebuildRowIndex();
}

void FavoritesItemModel::setShowExcludedOnly(bool enabled)
{
    if (m_showExcludedOnly == enabled)
        return;
    m_showExcludedOnly = enabled;
    emit showExcludedOnlyChanged();
    reload();
}

void FavoritesItemModel::setSinglesOnly(bool enabled)
{
    if (m_singlesOnly == enabled)
        return;
    m_singlesOnly = enabled;
    if (enabled) {
        // The two scopes exclude each other, and the removed-files view has
        // nothing of its own to show here.
        m_folderScope.clear();
        m_showExcludedOnly = false;
        emit folderScopeChanged();
        emit showExcludedOnlyChanged();
    }
    emit singlesOnlyChanged();
    reload();
}

void FavoritesItemModel::setFolderScope(const QString &path)
{
    const QString cleaned = path.isEmpty()
        ? QString() : QDir::cleanPath(QDir::fromNativeSeparators(path));
    if (m_folderScope == cleaned)
        return;
    m_folderScope = cleaned;
    if (!cleaned.isEmpty() && m_singlesOnly) {
        m_singlesOnly = false;
        emit singlesOnlyChanged();
    }
    emit folderScopeChanged();
    reload();
}

void FavoritesItemModel::reload()
{
    ++m_generation;
    m_scanner->cancel();
    setScanning(false);

    const QVariantList raw =
        m_collectionId > 0 ? FavoritesManager::instance()->items(m_collectionId) : QVariantList();

    QList<ScanRoot> roots;
    const QLocale locale;
    DimensionStore *store = DimensionStore::instance();
    store->cancel(this);

    // A scope replaces the collection's folders: only that folder is scanned.
    const QString scope = m_folderScope;
    const bool scoped = !scope.isEmpty() && QFileInfo(scope).isDir();
    // The singles view lists exactly what was added one file at a time: no
    // folder is scanned and no hidden-file view applies.
    const bool singles = m_singlesOnly;

    m_entries.clear();
    m_entryByKey.clear();
    m_excluded.clear();
    for (const QVariant &entry : raw) {
        const QVariantMap map = entry.toMap();
        const QString path = QDir::cleanPath(map.value(QStringLiteral("path")).toString());
        if (path.isEmpty())
            continue;

        // Folders stand for their contents: the grid shows the media inside.
        if (map.value(QStringLiteral("kind")).toString() == QLatin1String("folder")) {
            if (!scoped && !singles)
                roots.append({ path, true });
            continue;
        }
        if (map.value(QStringLiteral("state")).toInt() == kExcluded) {
            m_excluded.insert(pathKey(path));
            continue;
        }
        // Single favored files: not part of a folder view, and not in the list
        // of removed files.
        if (scoped && !isInside(path, scope))
            continue;
        if (m_showExcludedOnly && !singles)
            continue;
        const QFileInfo info(path);
        Entry item;
        item.itemId = map.value(QStringLiteral("id")).toInt();
        item.path = path;
        item.fileName = info.fileName().isEmpty() ? path : info.fileName();
        item.suffix = info.suffix().toLower();
        item.isVideo = FormatRegistry::kindForSuffix(item.suffix) == Kind::Video;
        item.exists = info.exists();
        item.created = info.birthTime();
        if (!item.created.isValid())
            item.created = info.metadataChangeTime();
        item.modified = info.lastModified();
        item.size = info.size();
        const QDateTime added = QDateTime::fromString(
            map.value(QStringLiteral("addedAt")).toString(), Qt::ISODate);
        item.addedText = added.isValid()
            ? locale.toString(added.toLocalTime(), QLocale::ShortFormat)
            : QString();
        if (item.exists)
            store->lookup(item.path, item.modified, &item.dimensions, &item.durationMs);
        prepare(item);
        m_entryByKey.insert(pathKey(item.path), m_entries.size());
        m_entries.append(item);
    }

    if (scoped)
        roots.append({ scope, true });

    rebuildRowIndex();

    emit selectionChanged();

    if (roots.isEmpty()) {
        pruneSelection();
        return;
    }

    setScanning(true);
    m_scanner->requestScan(m_generation, roots, AppSettings::instance()->includeHidden());
}
void FavoritesItemModel::prepare(Entry &entry)
{
    if (entry.nameKey.isEmpty())
        entry.nameKey = naturalSortKey(entry.fileName);
    if (!entry.day.isValid())
        entry.day = groupDay(entry);
}

void FavoritesItemModel::appendScanned(const MediaItemList &items)
{
    const QLocale locale;
    const int from = m_entries.size();
    MediaItemList updates;

    for (const MediaItem &item : items) {
        const QString key = pathKey(item.path);
        if (key.isEmpty())
            continue;
        if (m_entryByKey.contains(key)) {
            updates.append(item);
            continue;
        }
        // In the collection view the removed files stay hidden; the "removed"
        // view does the opposite and shows only them.
        if (m_excluded.contains(key) != m_showExcludedOnly)
            continue;

        Entry entry;
        entry.path = item.path;
        entry.fileName = item.fileName;
        entry.suffix = item.suffix;
        entry.isVideo = item.kind == Kind::Video;
        entry.exists = true;
        entry.created = item.created;
        entry.modified = item.modified;
        entry.size = item.size;
        entry.dimensions = item.dimensions;
        entry.durationMs = item.durationMs;
        entry.day = item.day;
        entry.nameKey = item.nameKey;
        entry.addedText = item.created.isValid()
            ? locale.toString(item.created.toLocalTime(), QLocale::ShortFormat)
            : QString();
        prepare(entry);

        m_entryByKey.insert(key, m_entries.size());
        m_entries.append(entry);
    }
    insertEntries(from);
    if (!updates.isEmpty())
        updateScanned(updates);
}

void FavoritesItemModel::updateScanned(const MediaItemList &items)
{
    QSet<QString> keys;
    MediaItemList replacements;
    for (const MediaItem &item : items) {
        const QString key = pathKey(item.path);
        const int index = m_entryByKey.value(key, -1);
        if (index < 0)
            continue;
        MediaItem replacement = item;
        const Entry &old = m_entries.at(index);
        if (replacement.dimensions.isEmpty() && old.modified == replacement.modified)
            replacement.dimensions = old.dimensions;
        keys.insert(key);
        replacements.append(replacement);
    }
    if (keys.isEmpty())
        return;
    // Re-inserting puts the entries where their new values sort; the
    // selection is kept by path.
    const QSet<QString> selected = m_selected;
    removeEntries(keys);
    appendScanned(replacements);
    if (m_selected != selected) {
        m_selected = selected;
        pruneSelection();
        emit dataChanged(index(0), index(qMax(0, count() - 1)), { SelectedRole });
        emit selectionChanged();
    }
}

void FavoritesItemModel::insertEntries(int from)
{
    QVector<int> fresh;
    for (int i = from; i < m_entries.size(); ++i) {
        if (matchesFilter(m_entries.at(i)))
            fresh.append(i);
    }
    if (m_sortKey == QLatin1String("dimensions") && from < m_entries.size())
        requestAllSizes();
    if (fresh.isEmpty())
        return;
    std::sort(fresh.begin(), fresh.end(), [this](int a, int b) { return lessThan(a, b); });
    m_rowsDirty = true;

    if (m_visible.isEmpty()) {
        beginInsertRows(QModelIndex(), 0, fresh.size() - 1);
        m_visible = std::move(fresh);
        endInsertRows();
        emit countChanged();
        return;
    }

    QVector<int> merged;
    merged.reserve(m_visible.size() + fresh.size());
    std::merge(m_visible.cbegin(), m_visible.cend(), fresh.cbegin(), fresh.cend(),
               std::back_inserter(merged), [this](int a, int b) { return lessThan(a, b); });
    int segments = 0;
    for (int i = 0; i < merged.size(); ++i) {
        if (merged.at(i) >= from && (i == 0 || merged.at(i - 1) < from))
            ++segments;
    }
    if (segments > 64) {
        beginResetModel();
        m_visible = std::move(merged);
        endResetModel();
    } else {
        for (int i = 0; i < merged.size();) {
            if (merged.at(i) < from) {
                ++i;
                continue;
            }
            int end = i;
            while (end < merged.size() && merged.at(end) >= from)
                ++end;
            beginInsertRows(QModelIndex(), i, end - 1);
            m_visible.insert(i, end - i, 0);
            for (int k = i; k < end; ++k)
                m_visible[k] = merged.at(k);
            endInsertRows();
            i = end;
        }
    }
    emit countChanged();
}

void FavoritesItemModel::removePaths(const QStringList &paths)
{
    QSet<QString> keys;
    for (const QString &path : paths)
        keys.insert(pathKey(path));
    removeEntries(keys);
}

void FavoritesItemModel::removeEntries(const QSet<QString> &keys)
{
    QVector<bool> dead(m_entries.size(), false);
    int deadCount = 0;
    for (const QString &key : keys) {
        const int index = m_entryByKey.value(key, -1);
        if (index >= 0 && !dead.at(index)) {
            dead[index] = true;
            ++deadCount;
        }
    }
    if (deadCount == 0)
        return;

    struct Run
    {
        int first;
        int last;
    };
    QVector<Run> runs;
    for (int row = m_visible.size() - 1; row >= 0; --row) {
        if (!dead.at(m_visible.at(row)))
            continue;
        if (!runs.isEmpty() && runs.last().first == row + 1)
            runs.last().first = row;
        else
            runs.append({ row, row });
    }

    QVector<int> renumber(m_entries.size(), -1);
    QVector<Entry> remaining;
    remaining.reserve(m_entries.size() - deadCount);
    for (int i = 0; i < m_entries.size(); ++i) {
        if (dead.at(i))
            continue;
        renumber[i] = remaining.size();
        remaining.append(m_entries.at(i));
    }
    auto compact = [&]() {
        m_entries = std::move(remaining);
        m_entryByKey.clear();
        m_entryByKey.reserve(m_entries.size());
        for (int i = 0; i < m_entries.size(); ++i)
            m_entryByKey.insert(pathKey(m_entries.at(i).path), i);
        QVector<int> visible;
        visible.reserve(m_visible.size());
        for (int index : std::as_const(m_visible)) {
            if (renumber.at(index) >= 0)
                visible.append(renumber.at(index));
        }
        m_visible = std::move(visible);
        m_rowsDirty = true;
    };
    if (runs.size() > 64) {
        beginResetModel();
        compact();
        endResetModel();
    } else {
        for (const Run &run : std::as_const(runs)) {
            beginRemoveRows(QModelIndex(), run.first, run.last);
            m_visible.remove(run.first, run.last - run.first + 1);
            m_rowsDirty = true;
            endRemoveRows();
        }
        compact();
    }
    bool selectionChanged = false;
    for (const QString &key : keys)
        selectionChanged |= m_selected.remove(key);
    if (selectionChanged)
        emit this->selectionChanged();
    if (!runs.isEmpty())
        emit countChanged();
}

void FavoritesItemModel::applySizes(const QHash<QString, QSize> &sizes)
{
    bool changed = false;
    for (auto it = sizes.constBegin(); it != sizes.constEnd(); ++it) {
        const int index = m_entryByKey.value(pathKey(it.key()), -1);
        if (index >= 0 && m_entries.at(index).dimensions != it.value()) {
            m_entries[index].dimensions = it.value();
            changed = true;
        }
    }
    if (!changed)
        return;
    emit aspectsChanged();
    if (m_sortKey == QLatin1String("dimensions"))
        m_resortTimer->start();
}

void FavoritesItemModel::requestAllSizes()
{
    QList<DimensionStore::Request> requests;
    for (const Entry &entry : std::as_const(m_entries)) {
        if (entry.exists && !entry.isFolder && !entry.dimensions.isValid())
            requests.append({ entry.path, entry.modified, entry.isVideo });
    }
    if (!requests.isEmpty())
        DimensionStore::instance()->request(requests, this, false);
}

qreal FavoritesItemModel::layoutAspect(int row) const
{
    if (row < 0 || row >= m_visible.size())
        return 0;
    const Entry &entry = m_entries.at(m_visible.at(row));
    if (entry.isFolder || !entry.exists)
        return JustifiedLayout::aspectFor(0, 0, entry.isVideo);
    if (!entry.dimensions.isValid())
        return 0;
    return JustifiedLayout::aspectFor(entry.dimensions.width(), entry.dimensions.height(),
                                      entry.isVideo);
}

QString FavoritesItemModel::layoutKey(int row) const
{
    if (row < 0 || row >= m_visible.size())
        return QString();
    return m_entries.at(m_visible.at(row)).path;
}

void FavoritesItemModel::requestAspects(const QList<int> &rows)
{
    DimensionStore *store = DimensionStore::instance();
    QList<DimensionStore::Request> requests;
    QHash<QString, QSize> known;
    bool durations = false;
    for (int row : rows) {
        if (row < 0 || row >= m_visible.size())
            continue;
        Entry &entry = m_entries[m_visible.at(row)];
        if (entry.isFolder || !entry.exists || entry.dimensions.isValid())
            continue;
        QSize size;
        qint64 duration = 0;
        if (store->lookup(entry.path, entry.modified, &size, &duration)) {
            known.insert(entry.path, size);
            if (duration > 0 && entry.durationMs != duration) {
                entry.durationMs = duration;
                durations = true;
            }
        } else {
            requests.append({ entry.path, entry.modified, entry.isVideo });
        }
    }
    store->request(requests, this, true);
    if (!known.isEmpty())
        applySizes(known);
    if (durations) {
        ++m_dataRevision;
        emit dataRevisionChanged();
    }
}

const QHash<QString, int> &FavoritesItemModel::rowIndex() const
{
    if (m_rowsDirty) {
        m_rowByKey.clear();
        m_rowByKey.reserve(m_visible.size());
        for (int row = 0; row < m_visible.size(); ++row)
            m_rowByKey.insert(pathKey(m_entries.at(m_visible.at(row)).path), row);
        m_rowsDirty = false;
    }
    return m_rowByKey;
}

void FavoritesItemModel::setScanning(bool scanning)
{
    if (m_scanning == scanning)
        return;
    m_scanning = scanning;
    emit scanningChanged();
}

QString FavoritesItemModel::pathKey(const QString &path)
{
    return cleanAbsolute(path).toLower();
}

void FavoritesItemModel::rebuildRowIndex()
{
    beginResetModel();
    m_visible.clear();
    m_visible.reserve(m_entries.size());
    for (int i = 0; i < m_entries.size(); ++i) {
        if (matchesFilter(m_entries.at(i)))
            m_visible.append(i);
    }
    if (m_visible.size() > 1) {
        std::sort(m_visible.begin(), m_visible.end(),
                  [this](int a, int b) { return lessThan(a, b); });
    }
    m_rowsDirty = true;
    endResetModel();
    emit countChanged();
    if (m_sortKey == QLatin1String("dimensions"))
        requestAllSizes();
}

bool FavoritesItemModel::matchesFilter(const Entry &entry) const
{
    if (m_filterText.isEmpty())
        return true;
    return entry.fileName.contains(m_filterText, Qt::CaseInsensitive);
}

QDate FavoritesItemModel::groupDay(const Entry &entry)
{
    if (entry.day.isValid())
        return entry.day;
    const QDateTime date = entry.created.isValid() ? entry.created : entry.modified;
    return date.isValid() ? date.date() : QDate();
}

QString FavoritesItemModel::dateGroupFor(const Entry &entry) const
{
    const QDate day = groupDay(entry);
    if (!day.isValid()) {
        return QStringLiteral("未知日期");
    }

    const QDate today = QDate::currentDate();
    if (day == today) {
        return QStringLiteral("今天");
    }
    if (day == today.addDays(-1)) {
        return QStringLiteral("昨天");
    }

    const QLocale locale;
    if (day.year() == today.year()) {
        return locale.toString(day, QStringLiteral("M月d日 dddd"));
    }
    return locale.toString(day, QStringLiteral("yyyy年M月d日 dddd"));
}

bool FavoritesItemModel::lessThan(int a, int b) const
{
    if (m_groupMode == QLatin1String("type")) {
        const bool videoA = m_entries.at(a).isVideo;
        const bool videoB = m_entries.at(b).isVideo;
        if (videoA != videoB)
            return !videoA;  // pictures first, then videos
    } else if (m_groupMode == QLatin1String("date")) {
        const QDate dayA = groupDay(m_entries.at(a));
        const QDate dayB = groupDay(m_entries.at(b));
        if (dayA != dayB) {
            if (!dayA.isValid() || !dayB.isValid())
                return dayA.isValid();  // unknown dates go last
            // Newest day first, unless the user explicitly sorts by date ascending.
            const bool oldestFirst = m_sortAscending
                && (m_sortKey == QLatin1String("created")
                    || m_sortKey == QLatin1String("modified"));
            return oldestFirst ? dayA < dayB : dayA > dayB;
        }
    }
    return sortKeyLessThan(a, b);
}

bool FavoritesItemModel::sortKeyLessThan(int a, int b) const
{
    const Entry &ea = m_entries.at(a);
    const Entry &eb = m_entries.at(b);
    auto ascending = [this](bool result) { return m_sortAscending ? result : !result; };

    if (m_sortKey == QLatin1String("created")) {
        if (ea.created != eb.created)
            return ascending(ea.created < eb.created);
    } else if (m_sortKey == QLatin1String("modified")) {
        if (ea.modified != eb.modified)
            return ascending(ea.modified < eb.modified);
    } else if (m_sortKey == QLatin1String("size")) {
        if (ea.size != eb.size)
            return ascending(ea.size < eb.size);
    } else if (m_sortKey == QLatin1String("type")) {
        if (ea.suffix != eb.suffix)
            return ascending(ea.suffix < eb.suffix);
    } else if (m_sortKey == QLatin1String("dimensions")) {
        auto area = [](const QSize &size) {
            return size.isEmpty() ? qint64(0) : qint64(size.width()) * size.height();
        };
        const qint64 areaA = area(ea.dimensions);
        const qint64 areaB = area(eb.dimensions);
        if (areaA != areaB)
            return ascending(areaA < areaB);
    }

    // Fall back to a natural file name comparison so equal keys stay stable.
    const QByteArray &ka = ea.nameKey;
    const QByteArray &kb = eb.nameKey;
    const qsizetype n = qMin(ka.size(), kb.size());
    int cmp = n > 0 ? std::memcmp(ka.constData(), kb.constData(), size_t(n)) : 0;
    if (cmp == 0)
        cmp = ka.size() < kb.size() ? -1 : (ka.size() > kb.size() ? 1 : 0);
    if (cmp != 0)
        return ascending(cmp < 0);
    return ascending(ea.path < eb.path);
}

int FavoritesItemModel::insertPosition(int entryIndex) const
{
    int low = 0;
    int high = m_visible.size();
    while (low < high) {
        const int mid = low + (high - low) / 2;
        if (lessThan(entryIndex, m_visible.at(mid)))
            high = mid;
        else
            low = mid + 1;
    }
    return low;
}

void FavoritesItemModel::removeEntry(int entryIndex)
{
    if (entryIndex < 0 || entryIndex >= m_entries.size())
        return;
    removeEntries({ pathKey(m_entries.at(entryIndex).path) });
}

// Folders are expanded asynchronously: paths that never showed up cannot be
// selected any more.
void FavoritesItemModel::pruneSelection()
{
    if (m_selected.isEmpty())
        return;
    QSet<QString> remaining;
    for (const Entry &entry : m_entries) {
        const QString key = pathKey(entry.path);
        if (m_selected.contains(key))
            remaining.insert(key);
    }
    if (remaining == m_selected)
        return;
    m_selected = remaining;
    if (count() > 0)
        emit dataChanged(index(0), index(count() - 1), { SelectedRole });
    emit selectionChanged();
}

bool FavoritesItemModel::setPathIncluded(const QString &path, bool included)
{
    if (m_collectionId <= 0 || path.isEmpty())
        return false;
    FavoritesManager *manager = FavoritesManager::instance();
    if (included == manager->isPathIncluded(m_collectionId, path))
        return true;

    // The star click only moves one tile: rescanning every favored folder here
    // would empty the grid for a moment.
    m_suppressReload = true;
    const bool ok = manager->setPathIncluded(m_collectionId, path, included);
    m_suppressReload = false;
    if (!ok)
        return false;

    const QString key = pathKey(path);

    if (m_showExcludedOnly) {
        // Only removed files are listed here; restoring one drops it from the
        // list without touching the others.
        if (included) {
            m_excluded.remove(key);
            removeEntry(m_entryByKey.value(key, -1));
            if (m_selected.remove(key))
                emit selectionChanged();
        } else {
            m_excluded.insert(key);
        }
        return true;
    }

    if (!included) {
        m_excluded.insert(key);
        removeEntry(m_entryByKey.value(key, -1));
        if (m_selected.remove(key))
            emit selectionChanged();
        return true;
    }

    m_excluded.remove(key);
    if (m_entryByKey.contains(key))
        return true;

    const QFileInfo info(path);
    Entry entry;
    entry.path = QDir::cleanPath(info.absoluteFilePath());
    entry.fileName = info.fileName().isEmpty() ? entry.path : info.fileName();
    entry.suffix = info.suffix().toLower();
    entry.isVideo = FormatRegistry::kindForSuffix(entry.suffix) == Kind::Video;
    entry.exists = info.exists();
    entry.created = info.birthTime();
    if (!entry.created.isValid())
        entry.created = info.metadataChangeTime();
    entry.modified = info.lastModified();
    entry.size = info.size();
    if (entry.exists) {
        DimensionStore::instance()->lookup(entry.path, entry.modified, &entry.dimensions,
                                           &entry.durationMs);
    }
    prepare(entry);

    const int entryIndex = m_entries.size();
    m_entryByKey.insert(key, entryIndex);
    m_entries.append(entry);
    insertEntries(entryIndex);
    return true;
}

int FavoritesItemModel::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid())
        return 0;
    return m_visible.size();
}

QVariant FavoritesItemModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_visible.size())
        return {};

    const Entry &entry = m_entries.at(m_visible.at(index.row()));
    switch (role) {
    case ItemIdRole:
        return entry.itemId;
    case PathRole:
        return entry.path;
    case FileNameRole:
        return entry.fileName;
    case KindRole:
        return entry.isFolder
            ? QStringLiteral("folder")
            : (entry.isVideo ? QStringLiteral("video") : QStringLiteral("image"));
    case IsVideoRole:
        return entry.isVideo;
    case IsFolderRole:
        return entry.isFolder;
    case ExistsRole:
        return entry.exists;
    case SuffixRole:
        return entry.suffix;
    case ThumbUrlRole:
        return entry.isFolder || !entry.exists
            ? QString()
            : ThumbnailProvider::instance()->url(entry.path, ThumbnailProvider::kGridSize);
    case AddedTextRole:
        return entry.addedText;
    case SelectedRole:
        return m_selected.contains(pathKey(entry.path));
    default:
        return {};
    }
}

QHash<int, QByteArray> FavoritesItemModel::roleNames() const
{
    return {
        { ItemIdRole, "itemId" },
        { PathRole, "path" },
        { FileNameRole, "fileName" },
        { KindRole, "kind" },
        { IsVideoRole, "isVideo" },
        { IsFolderRole, "isFolder" },
        { ExistsRole, "exists" },
        { SuffixRole, "suffix" },
        { ThumbUrlRole, "thumbUrl" },
        { AddedTextRole, "addedText" },
        { SelectedRole, "selected" }
    };
}

QVariantMap FavoritesItemModel::entryAt(int row) const
{
    QVariantMap map;
    if (row < 0 || row >= m_visible.size())
        return map;
    const Entry &entry = m_entries.at(m_visible.at(row));
    map.insert(QStringLiteral("path"), entry.path);
    map.insert(QStringLiteral("fileUrl"), QUrl::fromLocalFile(entry.path));
    map.insert(QStringLiteral("fileName"), entry.fileName);
    map.insert(QStringLiteral("isFolder"), entry.isFolder);
    map.insert(QStringLiteral("kind"),
               entry.isFolder
                   ? QStringLiteral("folder")
                   : (entry.isVideo ? QStringLiteral("video") : QStringLiteral("image")));
    map.insert(QStringLiteral("isVideo"), entry.isVideo);
    map.insert(QStringLiteral("exists"), entry.exists);
    map.insert(QStringLiteral("suffix"), entry.suffix);
    map.insert(QStringLiteral("itemId"), entry.itemId);
    map.insert(QStringLiteral("durationMs"), entry.durationMs);
    map.insert(QStringLiteral("thumbUrl"),
               entry.isFolder || !entry.exists
                   ? QString()
                   : ThumbnailProvider::instance()->url(entry.path,
                                                        ThumbnailProvider::kGridSize));
    // HEIC/HEIF, AVIF and RAW only decode through the system codecs; the viewer
    // loads those through the system image provider instead of a file URL.
    const bool systemDecoder = FormatRegistry::needsSystemDecoder(entry.suffix);
    map.insert(QStringLiteral("usesSystemDecoder"), systemDecoder);
    map.insert(QStringLiteral("viewUrl"),
               systemDecoder ? systemImageUrl(entry.path, entry.modified)
                             : QUrl::fromLocalFile(entry.path).toString());
    return map;
}

int FavoritesItemModel::rowOfPath(const QString &path) const
{
    return rowIndex().value(pathKey(path), -1);
}

QString FavoritesItemModel::thumbUrlAt(int row, int size, bool generate) const
{
    if (row < 0 || row >= m_visible.size())
        return QString();
    const Entry &entry = m_entries.at(m_visible.at(row));
    if (entry.isFolder || !entry.exists)
        return QString();
    return ThumbnailProvider::instance()->urlFor(entry.path, entry.suffix, entry.modified, size,
                                                 generate);
}

QList<qreal> FavoritesItemModel::aspectRatios() const
{
    QList<qreal> result;
    result.reserve(m_visible.size());
    for (int entryIndex : m_visible) {
        const Entry &entry = m_entries.at(entryIndex);
        result.append(JustifiedLayout::aspectFor(entry.dimensions.width(),
                                                 entry.dimensions.height(), entry.isVideo));
    }
    return result;
}

QVariantList FavoritesItemModel::groupLayout() const
{
    QVariantList groups;
    if (!grouped() || m_visible.isEmpty())
        return groups;

    if (m_groupMode == QLatin1String("type")) {
        int start = 0;
        bool video = m_entries.at(m_visible.at(0)).isVideo;
        auto flush = [&](int end) {
            QVariantMap group;
            group.insert(QStringLiteral("label"), video ? QStringLiteral("视频")
                                                        : QStringLiteral("图片"));
            group.insert(QStringLiteral("start"), start);
            group.insert(QStringLiteral("count"), end - start);
            group.insert(QStringLiteral("year"), 0);
            group.insert(QStringLiteral("month"), 0);
            groups.append(group);
        };
        for (int row = 1; row < m_visible.size(); ++row) {
            const bool current = m_entries.at(m_visible.at(row)).isVideo;
            if (current != video) {
                flush(row);
                start = row;
                video = current;
            }
        }
        flush(m_visible.size());
        return groups;
    }

    int start = 0;
    QDate day = groupDay(m_entries.at(m_visible.at(0)));
    auto flush = [&](int end) {
        QVariantMap group;
        group.insert(QStringLiteral("label"), dateGroupFor(m_entries.at(m_visible.at(start))));
        group.insert(QStringLiteral("start"), start);
        group.insert(QStringLiteral("count"), end - start);
        group.insert(QStringLiteral("year"), day.isValid() ? day.year() : 0);
        group.insert(QStringLiteral("month"), day.isValid() ? day.month() : 0);
        // Julian day of the group's date: the timeline places its marks and
        // turns clicks back into dates with it.
        group.insert(QStringLiteral("day"), day.isValid() ? day.toJulianDay() : 0);
        groups.append(group);
    };
    for (int row = 1; row < m_visible.size(); ++row) {
        const QDate current = groupDay(m_entries.at(m_visible.at(row)));
        if (current != day) {
            flush(row);
            start = row;
            day = current;
        }
    }
    flush(m_visible.size());
    return groups;
}

bool FavoritesItemModel::isRowSelected(int row) const
{
    return row >= 0 && row < m_visible.size()
        && m_selected.contains(pathKey(m_entries.at(m_visible.at(row)).path));
}

void FavoritesItemModel::setSelection(const QSet<QString> &paths)
{
    if (m_selected == paths)
        return;
    m_selected = paths;
    if (count() > 0)
        emit dataChanged(index(0), index(count() - 1), { SelectedRole });
    emit selectionChanged();
}

void FavoritesItemModel::selectRow(int row)
{
    if (row >= 0 && row < m_visible.size())
        setSelection({ pathKey(m_entries.at(m_visible.at(row)).path) });
}

void FavoritesItemModel::toggleRow(int row)
{
    if (row < 0 || row >= m_visible.size())
        return;
    QSet<QString> paths = m_selected;
    const QString key = pathKey(m_entries.at(m_visible.at(row)).path);
    if (!paths.remove(key))
        paths.insert(key);
    setSelection(paths);
}

void FavoritesItemModel::selectRange(int from, int to)
{
    if (m_visible.isEmpty())
        return;
    const int first = qBound(0, qMin(from, to), m_visible.size() - 1);
    const int last = qBound(0, qMax(from, to), m_visible.size() - 1);
    QSet<QString> paths;
    for (int row = first; row <= last; ++row)
        paths.insert(pathKey(m_entries.at(m_visible.at(row)).path));
    setSelection(paths);
}

void FavoritesItemModel::clearSelection()
{
    setSelection({});
}

void FavoritesItemModel::selectAll()
{
    QSet<QString> paths;
    for (int entryIndex : m_visible)
        paths.insert(pathKey(m_entries.at(entryIndex).path));
    setSelection(paths);
}

QStringList FavoritesItemModel::selectedPaths() const
{
    QStringList paths;
    for (int entryIndex : m_visible) {
        const Entry &entry = m_entries.at(entryIndex);
        if (m_selected.contains(pathKey(entry.path)))
            paths.append(entry.path);
    }
    return paths;
}

} // namespace pv
