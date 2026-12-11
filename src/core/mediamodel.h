#pragma once

#include "mediaitem.h"

#include <QAbstractListModel>
#include <QCollator>
#include <QHash>
#include <QSet>
#include <QStringList>
#include <QUrl>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

class QTimer;

namespace pv {

// List model used by the thumbnail grid, the filmstrip and the viewer. It owns
// the scanned items, applies filtering and sorting, and tracks selection.
class MediaModel : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(QString sortKey READ sortKey WRITE setSortKey NOTIFY sortChanged)
    Q_PROPERTY(bool sortAscending READ sortAscending WRITE setSortAscending NOTIFY sortChanged)
    Q_PROPERTY(QString filterText READ filterText WRITE setFilterText NOTIFY filterChanged)
    Q_PROPERTY(bool groupByDate READ groupByDate WRITE setGroupByDate NOTIFY groupByDateChanged)
    Q_PROPERTY(int thumbVersion READ thumbVersion NOTIFY thumbVersionChanged)
    // Bumped when entry fields beyond the thumb change (video duration).
    Q_PROPERTY(int dataRevision READ dataRevision NOTIFY dataRevisionChanged)
    Q_PROPERTY(int selectedCount READ selectedCount NOTIFY selectionChanged)

public:
    enum Roles {
        PathRole = Qt::UserRole + 1,
        FileUrlRole,
        FileNameRole,
        BaseNameRole,
        SuffixRole,
        KindRole,
        IsVideoRole,
        AnimatedRole,
        SizeRole,
        SizeTextRole,
        CreatedRole,
        CreatedTextRole,
        ModifiedRole,
        ModifiedTextRole,
        WidthRole,
        HeightRole,
        DimensionsTextRole,
        ThumbUrlRole,
        HasThumbRole,
        DateGroupRole,
        SelectedRole
    };
    Q_ENUM(Roles)

    explicit MediaModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int count() const { return m_visible.size(); }
    QString sortKey() const { return m_sortKey; }
    bool sortAscending() const { return m_sortAscending; }
    QString filterText() const { return m_filterText; }
    bool groupByDate() const { return m_groupByDate; }
    int thumbVersion() const { return m_thumbVersion; }
    int dataRevision() const { return m_dataRevision; }
    int selectedCount() const { return m_selected.size(); }

    void setSortKey(const QString &key);
    void setSortAscending(bool ascending);
    void setFilterText(const QString &text);
    void setGroupByDate(bool enabled);

    void clear();
    void appendItems(const MediaItemList &items);
    void finishScan();

    void removePaths(const QStringList &paths);

    Q_INVOKABLE QVariantMap entryAt(int row) const;
    Q_INVOKABLE QString pathAt(int row) const;
    Q_INVOKABLE int rowOfPath(const QString &path) const;
    Q_INVOKABLE QString thumbUrlAt(int row, int size) const;
    // Displayed width / height per visible row (defaults while unknown).
    Q_INVOKABLE QList<qreal> aspectRatios() const;
    Q_INVOKABLE QString groupLabelAt(int row) const;
    // [{label, start, count, year, month}] for consecutive date groups.
    Q_INVOKABLE QVariantList groupLayout() const;
    Q_INVOKABLE int nextVideoRow(int from) const;
    Q_INVOKABLE bool isRowSelected(int row) const;

    Q_INVOKABLE void selectRow(int row);
    Q_INVOKABLE void toggleRow(int row);
    Q_INVOKABLE void selectRange(int from, int to);
    Q_INVOKABLE void clearSelection();
    Q_INVOKABLE void selectAll();
    Q_INVOKABLE QStringList selectedPaths() const;

signals:
    void countChanged();
    void sortChanged();
    void filterChanged();
    void groupByDateChanged();
    void thumbVersionChanged();
    void dataRevisionChanged();
    void selectionChanged();
    void itemsChanged();
    // Some item sizes became known (debounced); the grid re-lays out.
    void aspectsChanged();

private:
    void scheduleAspectsChanged();
    void rebuild();
    void rebuildRowIndex();
    bool matchesFilter(const MediaItem &item) const;
    bool lessThan(const MediaItem &a, const MediaItem &b) const;
    QString dateGroupFor(const MediaItem &item) const;
    static QDate groupDay(const MediaItem &item);

    MediaItemList m_all;
    QVector<int> m_visible;        // indices into m_all
    QHash<QString, int> m_rowByPath;

    QString m_sortKey = QStringLiteral("name");
    bool m_sortAscending = true;
    QString m_filterText;
    bool m_groupByDate = true;
    int m_thumbVersion = 0;
    int m_dataRevision = 0;

    QSet<QString> m_selected;
    QCollator m_collator;
    QTimer *m_aspectTimer = nullptr;
};

} // namespace pv
