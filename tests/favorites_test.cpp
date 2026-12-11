#include "favoritesmanager.h"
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
    void hiddenFileFollowsItsFolder();
    void explicitFileSurvivesFolderRemoval();
    void collectionSortsAsOneList();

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

QTEST_GUILESS_MAIN(FavoritesTest)

#include "favorites_test.moc"
