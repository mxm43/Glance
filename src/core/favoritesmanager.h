#pragma once

#include "mediaitem.h"

#include <QAbstractListModel>
#include <QCollator>
#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QSet>
#include <QSize>
#include <QStringList>
#include <QUrl>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

class QQmlEngine;
class QJSEngine;

namespace pv {

class MediaScanner;

// Multiple named collections ("收藏夹"). Entries can be single media files or
// whole folders. Data lives in a local SQLite database.
class FavoritesManager : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

public:
    static FavoritesManager *instance();
    static FavoritesManager *create(QQmlEngine *engine, QJSEngine *jsEngine);

    Q_INVOKABLE QVariantList collections() const;
    Q_INVOKABLE int createCollection(const QString &name);
    Q_INVOKABLE bool renameCollection(int id, const QString &name);
    Q_INVOKABLE bool removeCollection(int id);
    Q_INVOKABLE int itemCount(int collectionId) const;

    Q_INVOKABLE bool addPaths(int collectionId, const QStringList &paths);
    Q_INVOKABLE bool removeItem(int itemId);
    Q_INVOKABLE QVariantList items(int collectionId) const;
    // Effective membership: true when the file itself is favored or it lives
    // inside a favored folder and has not been hidden from it.
    Q_INVOKABLE bool isPathIncluded(int collectionId, const QString &path) const;

    // Favors or hides one file. Hiding only records a preference while the file
    // is provided by a favored folder; it is dropped together with that folder,
    // so re-adding the folder brings the file back. Explicitly favored files
    // survive the removal of their folder.
    Q_INVOKABLE bool setPathIncluded(int collectionId, const QString &path, bool included);
    Q_INVOKABLE bool removePathsFromCollection(int collectionId, const QStringList &paths);

    // Folder entries of one collection, as shown in the sidebar tree.
    Q_INVOKABLE QVariantList folders(int collectionId) const;
    Q_INVOKABLE bool removeFolderEntry(int collectionId, const QString &path);

    // Streaming JSONL export/import. Returns an empty string on success and a
    // human readable message otherwise.
    Q_INVOKABLE QString exportCollection(const QUrl &fileUrl, int collectionId);
    Q_INVOKABLE QString importCollection(const QUrl &fileUrl);

    Q_INVOKABLE QString suggestedExportName(int collectionId) const;
    Q_INVOKABLE QUrl suggestedExportUrl(int collectionId) const;
    Q_INVOKABLE QString databasePath() const;

    void notifyItemsChanged(int collectionId);

signals:
    void collectionsChanged();
    void itemsChanged(int collectionId);

private:
    explicit FavoritesManager(QObject *parent = nullptr);
    bool ensureDatabase();
    int createCollectionInternal(const QString &name);
    bool setPathIncludedInternal(int collectionId, const QString &path, bool included,
                                 int *itemId = nullptr);
    QStringList folderPathsInternal(int collectionId) const;

    QString m_databasePath;
    QString m_connectionName;
};

// Model backing the favorites grid. Favorited folders are expanded into their
// media files, reloading asynchronously when a collection changes. The whole
// collection is sorted and grouped as one list, independently of which folder
// an entry came from.
class FavoritesItemModel : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(int collectionId READ collectionId WRITE setCollectionId NOTIFY collectionIdChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(QString sortKey READ sortKey WRITE setSortKey NOTIFY sortChanged)
    Q_PROPERTY(bool sortAscending READ sortAscending WRITE setSortAscending NOTIFY sortChanged)
    Q_PROPERTY(QString filterText READ filterText WRITE setFilterText NOTIFY filterChanged)
    Q_PROPERTY(bool groupByDate READ groupByDate WRITE setGroupByDate NOTIFY groupByDateChanged)
    Q_PROPERTY(int thumbVersion READ thumbVersion NOTIFY thumbVersionChanged)
    // Bumped when entry fields beyond the thumb change (video duration).
    Q_PROPERTY(int dataRevision READ dataRevision NOTIFY dataRevisionChanged)
    Q_PROPERTY(int selectedCount READ selectedCount NOTIFY selectionChanged)
    // Favorite folders are scanned in the background; the grid hides its empty
    // state while a scan is running.
    Q_PROPERTY(bool scanning READ scanning NOTIFY scanningChanged)

public:
    enum Roles {
        ItemIdRole = Qt::UserRole + 1,
        PathRole,
        FileNameRole,
        KindRole,
        IsVideoRole,
        IsFolderRole,
        ExistsRole,
        SuffixRole,
        ThumbUrlRole,
        AddedTextRole,
        SelectedRole
    };
    Q_ENUM(Roles)

    explicit FavoritesItemModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int collectionId() const { return m_collectionId; }
    void setCollectionId(int id);
    int count() const { return m_visible.size(); }
    QString sortKey() const { return m_sortKey; }
    bool sortAscending() const { return m_sortAscending; }
    QString filterText() const { return m_filterText; }
    bool groupByDate() const { return m_groupByDate; }
    int thumbVersion() const { return m_thumbVersion; }
    int dataRevision() const { return m_dataRevision; }
    int selectedCount() const { return m_selected.size(); }
    bool scanning() const { return m_scanning; }

    void setSortKey(const QString &key);
    void setSortAscending(bool ascending);
    void setFilterText(const QString &text);
    void setGroupByDate(bool enabled);

    Q_INVOKABLE void reload();
    Q_INVOKABLE QVariantMap entryAt(int row) const;
    Q_INVOKABLE QString thumbUrlAt(int row, int size) const;
    Q_INVOKABLE QList<qreal> aspectRatios() const;
    Q_INVOKABLE int rowOfPath(const QString &path) const;
    // [{label, start, count, year, month}] for consecutive date groups.
    Q_INVOKABLE QVariantList groupLayout() const;
    Q_INVOKABLE bool isRowSelected(int row) const;
    Q_INVOKABLE void selectRow(int row);
    Q_INVOKABLE void toggleRow(int row);
    Q_INVOKABLE void selectRange(int from, int to);
    Q_INVOKABLE void clearSelection();
    Q_INVOKABLE void selectAll();
    Q_INVOKABLE QStringList selectedPaths() const;
    // Toggles one file without rescanning the favorited folders.
    Q_INVOKABLE bool setPathIncluded(const QString &path, bool included);

signals:
    void collectionIdChanged();
    void countChanged();
    void sortChanged();
    void filterChanged();
    void groupByDateChanged();
    void thumbVersionChanged();
    void dataRevisionChanged();
    void selectionChanged();
    void aspectsChanged();
    void scanningChanged();

private:
    struct Entry
    {
        int itemId = 0;
        QString path;
        QString fileName;
        QString suffix;
        bool isFolder = false;
        bool isVideo = false;
        bool exists = false;
        QString addedText;
        QDateTime created;
        QDateTime modified;
        qint64 size = 0;
        QSize dimensions;
        qint64 durationMs = 0;
    };

    static QString pathKey(const QString &path);
    void appendScanned(const MediaItemList &items);
    void setScanning(bool scanning);
    void rebuildRowIndex();
    // Visible order helpers (indices into m_entries).
    bool matchesFilter(const Entry &entry) const;
    // Full display order: date groups first (when enabled), then the sort key.
    bool lessThan(int a, int b) const;
    // Comparison of the selected sort key only.
    bool sortKeyLessThan(int a, int b) const;
    int insertPosition(int entryIndex) const;
    void removeEntry(int entryIndex);
    static QDate groupDay(const Entry &entry);
    QString dateGroupFor(const Entry &entry) const;
    void pruneSelection();
    void setSelection(const QSet<QString> &paths);

    int m_collectionId = -1;
    QVector<Entry> m_entries;
    QVector<int> m_visible;
    QHash<QString, int> m_entryByKey;  // path key -> index in m_entries
    QHash<QString, int> m_rowByKey;    // path key -> visible row
    QSet<QString> m_selected;          // path keys
    QSet<QString> m_excluded;          // path keys hidden from a favored folder
    QString m_sortKey = QStringLiteral("name");
    bool m_sortAscending = true;
    QString m_filterText;
    bool m_groupByDate = true;
    QCollator m_collator;
    quint64 m_generation = 0;
    bool m_scanning = false;
    bool m_suppressReload = false;
    MediaScanner *m_scanner = nullptr;
    int m_thumbVersion = 0;
    int m_dataRevision = 0;
};

} // namespace pv
