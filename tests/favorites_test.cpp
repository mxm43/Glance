#include "favoritesmanager.h"
#include "mediascanner.h"
#include "platformutils.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QThread>
#include <QUrl>
#include <QVariantMap>
#include <QtTest/QtTest>

namespace {

// Inserts rows straight into the SQLite file so the test can simulate very
// large collections without creating tens of thousands of files on disk.
int insertRowsDirectly(int collectionId, int count)
{
    const QString connection = QStringLiteral("test_seed_%1").arg(quintptr(QThread::currentThreadId()));
    int inserted = 0;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        db.setDatabaseName(pv::dataDirectory() + QStringLiteral("/favorites.db"));
        if (!db.open())
            return 0;

        db.transaction();
        QSqlQuery query(db);
        query.prepare(QStringLiteral(
            "INSERT OR IGNORE INTO items (collection_id, kind, path, added_at) VALUES (?, ?, ?, ?)"));
        for (int i = 0; i < count; ++i) {
            query.addBindValue(collectionId);
            query.addBindValue(QStringLiteral("file"));
            query.addBindValue(QStringLiteral("C:/synthetic/photo-%1.jpg").arg(i, 6, 10, QLatin1Char('0')));
            query.addBindValue(QStringLiteral("2026-01-01T00:00:00Z"));
            if (query.exec() && query.numRowsAffected() > 0)
                ++inserted;
        }
        db.commit();
    }
    QSqlDatabase::removeDatabase(connection);
    return inserted;
}

int countLines(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return -1;
    int lines = 0;
    while (!file.atEnd()) {
        file.readLine();
        ++lines;
    }
    return lines;
}

// The scanner only looks at file names, so a stub is enough for these tests.
QString writeFile(const QString &directory, const QString &name)
{
    const QString path = directory + QLatin1Char('/') + name;
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return QString();
    file.write("stub");
    file.close();
    return path;
}

} // namespace

class FavoritesTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void exportImportLargeCollection();
    void selectionSurvivesReload();
    void folderShowsItsContents();
    void droppedUrlsBecomeFavorites();
    void hiddenFileFollowsItsFolder();
    void explicitFileSurvivesFolderRemoval();
    void folderTransferKeepsExclusions();
    void folderMoveRoundTripKeepsExclusions();
    void folderOrderReorderKeepsEntries();
    void scopedFolderHonorsExclusions();
    void collectionSortsAsOneList();
    void naturalSortKeyOrder();
    void scannerReportsOnlyChanges();

private:
    QTemporaryDir m_dataDir;
};

void FavoritesTest::initTestCase()
{
    QVERIFY(m_dataDir.isValid());
    qputenv("PICVIEWER_DATA_DIR", m_dataDir.path().toLocal8Bit());
    QCoreApplication::setOrganizationName(QStringLiteral("PicViewerTest"));
    QCoreApplication::setApplicationName(QStringLiteral("PicViewerTest"));
}

void FavoritesTest::exportImportLargeCollection()
{
    pv::FavoritesManager *manager = pv::FavoritesManager::instance();
    const int collectionId = manager->createCollection(QStringLiteral("Large"));
    QVERIFY(collectionId > 0);

    const int expected = 20000;
    QCOMPARE(insertRowsDirectly(collectionId, expected), expected);
    QCOMPARE(manager->itemCount(collectionId), expected);

    const QString exportPath = m_dataDir.path() + QStringLiteral("/large.jsonl");
    QElapsedTimer timer;
    timer.start();
    const QString exportError = manager->exportCollection(QUrl::fromLocalFile(exportPath), collectionId);
    const qint64 exportMs = timer.elapsed();
    QVERIFY2(exportError.isEmpty(), qPrintable(exportError));

    // one header line + one line per entry
    QCOMPARE(countLines(exportPath), expected + 1);
    qInfo() << "exported" << expected << "entries in" << exportMs << "ms";

    // Import into a fresh database and make sure everything arrives.
    const int collectionCountBefore = manager->collections().size();
    timer.restart();
    const QString importError = manager->importCollection(QUrl::fromLocalFile(exportPath));
    const qint64 importMs = timer.elapsed();
    QVERIFY2(importError.isEmpty(), qPrintable(importError));
    qInfo() << "imported" << expected << "entries in" << importMs << "ms";

    const QVariantList collections = manager->collections();
    QCOMPARE(collections.size(), collectionCountBefore + 1);

    int importedId = -1;
    for (const QVariant &entry : collections) {
        const QVariantMap map = entry.toMap();
        if (map.value(QStringLiteral("name")).toString() == QStringLiteral("Large (2)"))
            importedId = map.value(QStringLiteral("id")).toInt();
    }
    QVERIFY(importedId > 0);
    QCOMPARE(manager->itemCount(importedId), expected);

    // Exporting 20k entries must stay well within interactive limits.
    QVERIFY2(exportMs < 5000, "export took too long");
    QVERIFY2(importMs < 15000, "import took too long");
}

void FavoritesTest::selectionSurvivesReload()
{
    auto *manager = pv::FavoritesManager::instance();
    const int collection = manager->createCollection(QStringLiteral("Selection"));
    QVERIFY(collection > 0);
    QCOMPARE(insertRowsDirectly(collection, 4), 4);
    pv::FavoritesItemModel model;
    model.setCollectionId(collection);
    model.toggleRow(0);
    model.toggleRow(2);
    QCOMPARE(model.selectedCount(), 2);
    const QStringList selected = model.selectedPaths();
    const int removedId = model.entryAt(0).value(QStringLiteral("itemId")).toInt();
    QVERIFY(manager->removeItem(removedId));
    QCOMPARE(model.count(), 3);
    QCOMPARE(model.selectedCount(), 1);
    QCOMPARE(model.selectedPaths(), QStringList{selected.at(1)});
    QVERIFY(model.isRowSelected(model.rowOfPath(selected.at(1))));
    QCOMPARE(model.entryAt(0).value(QStringLiteral("fileUrl")).toUrl(),
             QUrl::fromLocalFile(model.entryAt(0).value(QStringLiteral("path")).toString()));
    model.selectRange(0, 1);
    QCOMPARE(model.selectedCount(), 2);
    model.selectAll();
    QCOMPARE(model.selectedCount(), 3);
    model.clearSelection();
    QCOMPARE(model.selectedCount(), 0);
    model.selectRow(0);
    model.setCollectionId(-1);
    QCOMPARE(model.selectedCount(), 0);
}

void FavoritesTest::folderShowsItsContents()
{
    auto *manager = pv::FavoritesManager::instance();
    const int collection = manager->createCollection(QStringLiteral("Folder contents"));
    QVERIFY(collection > 0);
    const QString folder = m_dataDir.path() + QStringLiteral("/shown-folder");
    QVERIFY(QDir().mkpath(folder + QStringLiteral("/nested")));
    const QString top = writeFile(folder, QStringLiteral("top.png"));
    const QString nested = writeFile(folder + QStringLiteral("/nested"), QStringLiteral("nested.jpg"));

    QVERIFY(manager->addPaths(collection, {folder}));
    pv::FavoritesItemModel model;
    model.setCollectionId(collection);
    // The folder is not a tile of its own: its media fill the grid instead.
    QTRY_COMPARE(model.count(), 2);
    QVERIFY(model.rowOfPath(top) >= 0);
    QVERIFY(model.rowOfPath(nested) >= 0);
    for (int row = 0; row < model.count(); ++row)
        QVERIFY(!model.entryAt(row).value(QStringLiteral("isFolder")).toBool());
    QCOMPARE(model.aspectRatios().size(), 2);

    const QVariantList folders = manager->folders(collection);
    QCOMPARE(folders.size(), 1);
    QCOMPARE(folders.value(0).toMap().value(QStringLiteral("name")).toString(),
             QStringLiteral("shown-folder"));
}

void FavoritesTest::droppedUrlsBecomeFavorites()
{
    auto *manager = pv::FavoritesManager::instance();
    const int collection = manager->createCollection(QStringLiteral("Dropped folders"));
    QVERIFY(collection > 0);
    const QString folder = m_dataDir.path() + QStringLiteral("/dropped-folder");
    QVERIFY(QDir().mkpath(folder));
    const QString picture = writeFile(folder, QStringLiteral("dropped.png"));

    // Explorer hands folders over as local file URLs; other URLs are ignored,
    // and so are paths that no longer exist.
    QVERIFY(manager->addDroppedUrls(collection,
                                    {QUrl::fromLocalFile(folder),
                                     QUrl(QStringLiteral("https://example.com/remote.jpg")),
                                     QUrl::fromLocalFile(m_dataDir.path()
                                                         + QStringLiteral("/missing-folder"))}));
    const QVariantList folders = manager->folders(collection);
    QCOMPARE(folders.size(), 1);
    QCOMPARE(folders.value(0).toMap().value(QStringLiteral("path")).toString(),
             QDir::cleanPath(folder));

    pv::FavoritesItemModel model;
    model.setCollectionId(collection);
    QTRY_COMPARE(model.count(), 1);
    QCOMPARE(model.entryAt(0).value(QStringLiteral("path")).toString(), QDir::cleanPath(picture));

    // Dropping the same folder again leaves the collection as it is.
    QVERIFY(!manager->addDroppedUrls(collection, {QUrl::fromLocalFile(folder)}));
    QCOMPARE(manager->folders(collection).size(), 1);
}

void FavoritesTest::hiddenFileFollowsItsFolder()
{
    auto *manager = pv::FavoritesManager::instance();
    const int collection = manager->createCollection(QStringLiteral("Hidden file"));
    QVERIFY(collection > 0);
    const QString folder = m_dataDir.path() + QStringLiteral("/hidden-folder");
    QVERIFY(QDir().mkpath(folder));
    const QString kept = writeFile(folder, QStringLiteral("kept.png"));
    const QString hidden = writeFile(folder, QStringLiteral("hidden.png"));

    QVERIFY(manager->addPaths(collection, {folder}));
    pv::FavoritesItemModel model;
    model.setCollectionId(collection);
    QTRY_COMPARE(model.count(), 2);

    QVERIFY(model.setPathIncluded(hidden, false));
    QCOMPARE(model.count(), 1);
    QCOMPARE(model.entryAt(0).value(QStringLiteral("path")).toString(), QDir::cleanPath(kept));
    QVERIFY(!manager->isPathIncluded(collection, hidden));

    // Removing the folder drops the hidden list too, so adding it again brings
    // that file back with its folder.
    QVERIFY(manager->removeFolderEntry(collection, folder));
    QTRY_COMPARE(model.count(), 0);
    QVERIFY(manager->addPaths(collection, {folder}));
    QTRY_COMPARE(model.count(), 2);
    QVERIFY(model.rowOfPath(hidden) >= 0);
}

void FavoritesTest::explicitFileSurvivesFolderRemoval()
{
    auto *manager = pv::FavoritesManager::instance();
    const int collection = manager->createCollection(QStringLiteral("Explicit file"));
    QVERIFY(collection > 0);
    const QString folder = m_dataDir.path() + QStringLiteral("/explicit-folder");
    QVERIFY(QDir().mkpath(folder));
    const QString starred = writeFile(folder, QStringLiteral("starred.png"));
    const QString other = writeFile(folder, QStringLiteral("other.png"));

    QVERIFY(manager->addPaths(collection, {folder}));
    pv::FavoritesItemModel model;
    model.setCollectionId(collection);
    QTRY_COMPARE(model.count(), 2);

    // Hiding then favoring the same file makes it independent from the folder.
    QVERIFY(model.setPathIncluded(starred, false));
    QCOMPARE(model.count(), 1);
    QVERIFY(model.setPathIncluded(starred, true));
    QTRY_COMPARE(model.count(), 2);

    QVERIFY(manager->removeFolderEntry(collection, folder));
    QTRY_COMPARE(model.count(), 1);
    QCOMPARE(model.entryAt(0).value(QStringLiteral("path")).toString(), QDir::cleanPath(starred));
    QVERIFY(!manager->isPathIncluded(collection, other));

    QVERIFY(manager->addPaths(collection, {folder}));
    QTRY_COMPARE(model.count(), 2);
    QVERIFY(model.rowOfPath(other) >= 0);
}

void FavoritesTest::folderTransferKeepsExclusions()
{
    auto *manager = pv::FavoritesManager::instance();
    const int source = manager->createCollection(QStringLiteral("Transfer source"));
    QVERIFY(source > 0);
    const int target = manager->createCollection(QStringLiteral("Transfer target"));
    QVERIFY(target > 0);

    const QString folder = m_dataDir.path() + QStringLiteral("/transfer-folder");
    QVERIFY(QDir().mkpath(folder));
    const QString kept = writeFile(folder, QStringLiteral("kept.png"));
    const QString hidden = writeFile(folder, QStringLiteral("hidden.png"));

    // A second favored folder stands for the exclusions that must stay behind.
    const QString other = m_dataDir.path() + QStringLiteral("/transfer-other");
    QVERIFY(QDir().mkpath(other));
    const QString otherKept = writeFile(other, QStringLiteral("other-kept.png"));
    const QString otherHidden = writeFile(other, QStringLiteral("other-hidden.png"));

    QVERIFY(manager->addPaths(source, { folder, other }));
    QVERIFY(manager->setPathIncluded(source, hidden, false));
    QVERIFY(manager->setPathIncluded(source, otherHidden, false));

    // Copying carries the folder and its hidden file, and leaves the source be.
    QVERIFY(manager->copyFolderEntry(source, target, folder));
    QCOMPARE(manager->folders(target).size(), 1);
    QVERIFY(manager->isPathIncluded(target, kept));
    QVERIFY(!manager->isPathIncluded(target, hidden));
    QVERIFY(!manager->isPathIncluded(target, otherKept));
    QCOMPARE(manager->folders(source).size(), 2);

    // Moving takes the folder and its hidden file away; the other folder's
    // exclusion stays where it belongs.
    const int moved = manager->createCollection(QStringLiteral("Transfer moved"));
    QVERIFY(moved > 0);
    QVERIFY(manager->moveFolderEntry(source, moved, folder));
    QCOMPARE(manager->folders(moved).size(), 1);
    QVERIFY(!manager->isPathIncluded(moved, hidden));
    QCOMPARE(manager->folders(source).size(), 1);

    pv::FavoritesItemModel sourceModel;
    sourceModel.setCollectionId(source);
    QTRY_COMPARE(sourceModel.count(), 1);
    QCOMPARE(sourceModel.entryAt(0).value(QStringLiteral("path")).toString(),
             QDir::cleanPath(otherKept));

    pv::FavoritesItemModel movedModel;
    movedModel.setCollectionId(moved);
    QTRY_COMPARE(movedModel.count(), 1);
    QCOMPARE(movedModel.entryAt(0).value(QStringLiteral("path")).toString(),
             QDir::cleanPath(kept));

    // Duplicating a collection keeps folders and their exclusions.
    const int copy = manager->duplicateCollection(moved, QStringLiteral("Transfer moved copy"));
    QVERIFY(copy > 0);
    QCOMPARE(manager->folders(copy).size(), 1);
    pv::FavoritesItemModel copyModel;
    copyModel.setCollectionId(copy);
    QTRY_COMPARE(copyModel.count(), 1);
    QCOMPARE(copyModel.entryAt(0).value(QStringLiteral("path")).toString(),
             QDir::cleanPath(kept));
}

void FavoritesTest::folderMoveRoundTripKeepsExclusions()
{
    auto *manager = pv::FavoritesManager::instance();
    const int collectionA = manager->createCollection(QStringLiteral("Round trip A"));
    const int collectionB = manager->createCollection(QStringLiteral("Round trip B"));
    QVERIFY(collectionA > 0 && collectionB > 0);

    // Paths shaped like the real ones: nested folders, spaces and brackets.
    const QString folder = m_dataDir.path() + QStringLiteral("/roundtrip_creator_a1b2c3");
    const QString nested = folder + QStringLiteral("/twitter/M_submission");
    QVERIFY(QDir().mkpath(nested));
    const QString kept = writeFile(
        nested, QStringLiteral("2024-05-16 20.32.59_[game]_image_0.jpeg"));
    const QString hidden = writeFile(
        nested, QStringLiteral("2026-12-03 21.16.09_[offer]_image_0.jpeg"));
    const QString otherDir = folder + QStringLiteral("/twitter/Mbratsub9");
    QVERIFY(QDir().mkpath(otherDir));
    const QString otherHidden = writeFile(
        otherDir, QStringLiteral("2026-09-08 21.08.09_[note]_image_0.jpeg"));

    QVERIFY(manager->addPaths(collectionA, { folder }));
    QVERIFY(manager->setPathIncluded(collectionA, hidden, false));
    QVERIFY(manager->setPathIncluded(collectionA, otherHidden, false));

    // The collection stays on screen while the folder travels.
    pv::FavoritesItemModel model;
    model.setCollectionId(collectionA);
    QTRY_COMPARE(model.count(), 1);
    QCOMPARE(model.entryAt(0).value(QStringLiteral("path")).toString(), QDir::cleanPath(kept));

    QVERIFY(manager->moveFolderEntry(collectionA, collectionB, folder));
    QCOMPARE(manager->folders(collectionA).size(), 0);
    QCOMPARE(manager->folders(collectionB).size(), 1);
    QVERIFY(!manager->isPathIncluded(collectionB, hidden));
    QVERIFY(!manager->isPathIncluded(collectionB, otherHidden));
    QTRY_COMPARE(model.count(), 0);

    // Moving it back has to bring the hidden files along, or they reappear.
    QVERIFY(manager->moveFolderEntry(collectionB, collectionA, folder));
    QCOMPARE(manager->folders(collectionA).size(), 1);
    QCOMPARE(manager->folders(collectionB).size(), 0);
    QVERIFY(!manager->isPathIncluded(collectionA, hidden));
    QVERIFY(!manager->isPathIncluded(collectionA, otherHidden));

    QTRY_COMPARE(model.count(), 1);
    QCOMPARE(model.entryAt(0).value(QStringLiteral("path")).toString(), QDir::cleanPath(kept));
}

void FavoritesTest::folderOrderReorderKeepsEntries()
{
    auto *manager = pv::FavoritesManager::instance();
    const int collection = manager->createCollection(QStringLiteral("Order reorder"));
    QVERIFY(collection > 0);

    QStringList dirs;
    for (const QString &name : { QStringLiteral("order-a"), QStringLiteral("order-b"),
                                 QStringLiteral("order-c") }) {
        const QString dir = m_dataDir.path() + QLatin1Char('/') + name;
        QVERIFY(QDir().mkpath(dir));
        writeFile(dir, QStringLiteral("one.png"));
        dirs << QDir::cleanPath(dir);
    }
    QVERIFY(manager->addPaths(collection, dirs));

    const QString hidden =
        writeFile(dirs.at(0), QStringLiteral("hidden.png"));
    QVERIFY(manager->setPathIncluded(collection, hidden, false));

    const auto names = [&]() {
        QStringList result;
        for (const QVariant &entry : manager->folders(collection))
            result << entry.toMap().value(QStringLiteral("path")).toString();
        return result;
    };
    QCOMPARE(names(), dirs);

    // Dragging the first folder to the end writes the new order.
    QVERIFY(manager->moveFolderOrder(collection, 0, 2));
    QCOMPARE(names(), (QStringList{ dirs.at(1), dirs.at(2), dirs.at(0) }));

    // Reordering must not disturb the files hidden inside a folder.
    QVERIFY(!manager->isPathIncluded(collection, hidden));
    pv::FavoritesItemModel model;
    model.setCollectionId(collection);
    QTRY_COMPARE(model.count(), 3);
    QVERIFY(model.rowOfPath(hidden) < 0);
}

void FavoritesTest::scopedFolderHonorsExclusions()
{
    auto *manager = pv::FavoritesManager::instance();
    const int collection = manager->createCollection(QStringLiteral("Scoped folder"));
    QVERIFY(collection > 0);
    const QString folder = m_dataDir.path() + QStringLiteral("/scoped-folder");
    QVERIFY(QDir().mkpath(folder));
    const QString kept = writeFile(folder, QStringLiteral("kept.png"));
    const QString hidden = writeFile(folder, QStringLiteral("hidden.png"));

    QVERIFY(manager->addPaths(collection, { folder }));
    QVERIFY(manager->setPathIncluded(collection, hidden, false));

    // Browsing the folder on its own still applies what was removed from it.
    pv::FavoritesItemModel model;
    model.setCollectionId(collection);
    model.setFolderScope(folder);
    QTRY_COMPARE(model.count(), 1);
    QCOMPARE(model.entryAt(0).value(QStringLiteral("path")).toString(), QDir::cleanPath(kept));
    QVERIFY(model.rowOfPath(hidden) < 0);

    // The removed view lists exactly those files instead.
    model.setShowExcludedOnly(true);
    QTRY_COMPARE(model.count(), 1);
    QCOMPARE(model.entryAt(0).value(QStringLiteral("path")).toString(), QDir::cleanPath(hidden));

    // Restoring one takes it back into the folder and out of that list.
    QVERIFY(model.setPathIncluded(hidden, true));
    QTRY_COMPARE(model.count(), 0);
    QVERIFY(manager->isPathIncluded(collection, hidden));

    model.setShowExcludedOnly(false);
    QTRY_COMPARE(model.count(), 2);
    QVERIFY(model.rowOfPath(hidden) >= 0);
}

void FavoritesTest::collectionSortsAsOneList()
{
    auto *manager = pv::FavoritesManager::instance();
    const int collection = manager->createCollection(QStringLiteral("Sorted"));
    QVERIFY(collection > 0);
    const QString folderA = m_dataDir.path() + QStringLiteral("/sort-a");
    const QString folderB = m_dataDir.path() + QStringLiteral("/sort-b");
    QVERIFY(QDir().mkpath(folderA));
    QVERIFY(QDir().mkpath(folderB));
    const QString second = writeFile(folderA, QStringLiteral("2-photo.png"));
    writeFile(folderA, QStringLiteral("4-photo.png"));
    const QString third = writeFile(folderB, QStringLiteral("3-photo.png"));

    QVERIFY(manager->addPaths(collection, { folderA, folderB }));
    pv::FavoritesItemModel model;
    model.setCollectionId(collection);
    QTRY_COMPARE(model.count(), 3);

    const auto names = [&model]() {
        QStringList result;
        for (int row = 0; row < model.count(); ++row)
            result << model.entryAt(row).value(QStringLiteral("fileName")).toString();
        return result;
    };

    // Sorting mixes both folders: the collection is one list, not one per folder.
    model.setGroupByDate(false);
    model.setSortKey(QStringLiteral("name"));
    model.setSortAscending(true);
    QCOMPARE(names(), QStringList({ QStringLiteral("2-photo.png"), QStringLiteral("3-photo.png"),
                                    QStringLiteral("4-photo.png") }));
    model.setSortAscending(false);
    QCOMPARE(names(), QStringList({ QStringLiteral("4-photo.png"), QStringLiteral("3-photo.png"),
                                    QStringLiteral("2-photo.png") }));

    // The title bar search filters the collection as well.
    model.setFilterText(QStringLiteral("3-"));
    QCOMPARE(model.count(), 1);
    QCOMPARE(model.entryAt(0).value(QStringLiteral("path")).toString(), QDir::cleanPath(third));
    model.setFilterText(QString());
    QCOMPARE(model.count(), 3);

    // Grouping covers the whole collection, so the timeline can be shown.
    model.setGroupByDate(true);
    const QVariantList groups = model.groupLayout();
    QCOMPARE(groups.size(), 1);
    QCOMPARE(groups.value(0).toMap().value(QStringLiteral("count")).toInt(), 3);
    QCOMPARE(groups.value(0).toMap().value(QStringLiteral("year")).toInt(),
             QDate::currentDate().year());
    model.setGroupByDate(false);
    QVERIFY(model.groupLayout().isEmpty());
    QVERIFY(model.rowOfPath(second) >= 0);

    QVERIFY(manager->removeCollection(collection));
}

void FavoritesTest::naturalSortKeyOrder()
{
    const auto less = [](const char *a, const char *b) {
        return pv::naturalSortKey(QString::fromUtf8(a)) < pv::naturalSortKey(QString::fromUtf8(b));
    };
    QVERIFY(less("img2.jpg", "img10.jpg"));
    QVERIFY(less("IMG2.jpg", "img10.jpg"));
    QVERIFY(less("a.jpg", "B.jpg"));
    QVERIFY(less("photo 9.png", "Photo 10.png"));
    QVERIFY(!less("img10.jpg", "img2.jpg"));
}

void FavoritesTest::scannerReportsOnlyChanges()
{
    const QString root = m_dataDir.filePath(QStringLiteral("scan-root"));
    QVERIFY(QDir().mkpath(root + QStringLiteral("/sub")));
    const QString kept = writeFile(root, QStringLiteral("kept.jpg"));
    const QString changed = writeFile(root, QStringLiteral("changed.jpg"));
    const QString nested = writeFile(root + QStringLiteral("/sub"), QStringLiteral("nested.jpg"));
    QVERIFY(!kept.isEmpty() && !changed.isEmpty() && !nested.isEmpty());

    pv::MediaScanner scanner;
    QStringList listed;
    QStringList updated;
    QStringList removed;
    QStringList failed;
    bool done = false;
    connect(&scanner, &pv::MediaScanner::batchReady, this,
            [&](quint64, const pv::MediaItemList &items) {
                for (const pv::MediaItem &item : items)
                    listed << QDir::cleanPath(item.path);
            });
    connect(&scanner, &pv::MediaScanner::itemsUpdated, this,
            [&](quint64, const pv::MediaItemList &items) {
                for (const pv::MediaItem &item : items)
                    updated << QDir::cleanPath(item.path);
            });
    connect(&scanner, &pv::MediaScanner::itemsRemoved, this,
            [&](quint64, const QStringList &paths) {
                for (const QString &path : paths)
                    removed << QDir::cleanPath(path);
            });
    connect(&scanner, &pv::MediaScanner::finished, this,
            [&](quint64, int, const QStringList &roots) {
                failed = roots;
                done = true;
            });
    const auto scan = [&](quint64 generation, const QString &path) {
        listed.clear();
        updated.clear();
        removed.clear();
        failed.clear();
        done = false;
        scanner.requestScan(generation, { { path, true } }, false);
        return QTest::qWaitFor([&]() { return done; }, 10000);
    };

    QVERIFY(scan(1, root));
    listed.sort();
    QCOMPARE(listed, QStringList({ QDir::cleanPath(changed), QDir::cleanPath(kept),
                                   QDir::cleanPath(nested) }));
    QVERIFY(updated.isEmpty() && removed.isEmpty());

    // Second visit: the indexed contents come first, then only the differences.
    const QString added = writeFile(root, QStringLiteral("added.jpg"));
    {
        QFile file(changed);
        QVERIFY(file.open(QIODevice::Append));
        file.write("more");
        file.close();
        QVERIFY(file.open(QIODevice::ReadWrite));
        QVERIFY(file.setFileTime(QDateTime::currentDateTime().addSecs(60),
                                 QFileDevice::FileModificationTime));
    }
    QVERIFY(QDir(root + QStringLiteral("/sub")).removeRecursively());
    QVERIFY(scan(2, root));
    QCOMPARE(listed.count(QDir::cleanPath(added)), 1);
    QCOMPARE(listed.count(QDir::cleanPath(kept)), 1);
    QCOMPARE(updated, QStringList({ QDir::cleanPath(changed) }));
    QCOMPARE(removed, QStringList({ QDir::cleanPath(nested) }));

    // An unreachable root is reported, not treated as empty.
    QVERIFY(scan(3, root + QStringLiteral("/missing")));
    QCOMPARE(failed.size(), 1);
    QVERIFY(listed.isEmpty() && removed.isEmpty());
}

QTEST_GUILESS_MAIN(FavoritesTest)

#include "favorites_test.moc"
