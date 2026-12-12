#pragma once

#include <QAbstractListModel>
#include <QElapsedTimer>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QRectF>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>
#include <QtQml/qqmlregistration.h>

class QTimer;

namespace pv {

class LayoutSource;

// Row list for the ListView in ThumbGrid. Changes arrive as row insertions and
// removals, so delegates of rows that did not change are kept.
class JustifiedLayoutRows : public QAbstractListModel
{
    Q_OBJECT
    QML_ANONYMOUS

public:
    explicit JustifiedLayoutRows(QObject *parent = nullptr)
        : QAbstractListModel(parent)
    {
    }

    int rowCount(const QModelIndex &parent = QModelIndex()) const override
    {
        return parent.isValid() ? 0 : m_count;
    }
    QVariant data(const QModelIndex &, int) const override { return {}; }
    QHash<int, QByteArray> roleNames() const override { return { { Qt::UserRole, "rowId" } }; }

    void reset(int count);
    void splice(int position, int removed, int inserted);

private:
    int m_count = 0;
};

// Justified ("Photos style") thumbnail layout: tiles keep their aspect ratio
// (clamped to [kMinAspect, kMaxAspect], the rest is cropped), every row is the
// target height and fills the available width exactly. Optional groups get a
// header row each.
//
// Only the rows around the viewport are laid out ("realized"); the rest of
// each group is covered by placeholder rows of the same height holding an
// estimated number of items, so the scroll range is right without knowing
// every picture's size. Realized rows are never changed again while the user
// scrolls: the realized range grows at its ends (greedy line breaking, and an
// optimal break for the last few dozen items of a group), and is only thrown
// away when the viewport jumps somewhere else.
class JustifiedLayout : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(int rowCount READ rowCount NOTIFY layoutChanged)
    Q_PROPERTY(qreal contentHeight READ contentHeight NOTIFY layoutChanged)
    Q_PROPERTY(int revision READ revision NOTIFY layoutChanged)
    Q_PROPERTY(QAbstractListModel *rows READ rows CONSTANT)

public:
    static constexpr qreal kMinAspect = 2.0 / 3.0;
    static constexpr qreal kMaxAspect = 3.0;

    // Aspect ratio every grid model reports for an entry. Entries without known
    // pixel dimensions (unreadable files, folders) share the same default.
    static qreal aspectFor(int width, int height, bool isVideo)
    {
        if (width > 0 && height > 0)
            return qreal(width) / height;
        return isVideo ? 16.0 / 9.0 : 4.0 / 3.0;
    }

    struct Group
    {
        int start = 0;
        int count = 0;
    };

    explicit JustifiedLayout(QObject *parent = nullptr);
    ~JustifiedLayout() override;

    int rowCount() const { return m_rows.size(); }
    qreal contentHeight() const { return m_height; }
    int revision() const { return m_revision; }
    QAbstractListModel *rows() const { return m_rowModel; }

    // Starts over for `model` (a LayoutSource). The rows around `anchorItem`
    // are realized right away, the anchor starting a row.
    Q_INVOKABLE void compute(QObject *model, bool grouped, qreal width, qreal rowHeight,
                             qreal spacing, qreal headerHeight, bool hideFirstHeader,
                             int anchorItem = -1, qreal viewportHeight = 0);
    // Lays out every item (tests). Empty groups: one group without a header.
    void layout(const QList<qreal> &aspects, const QList<Group> &groups, qreal width,
                qreal rowHeight, qreal spacing, qreal headerHeight, bool hideFirstHeader);
    Q_INVOKABLE void clear();

    // The viewport covers [top, bottom] in layout coordinates; realizes the
    // rows around it.
    Q_INVOKABLE void realize(qreal top, qreal bottom);
    // Makes sure `item` sits in a realized row (starting over around it when
    // it is far away). Returns its row.
    Q_INVOKABLE int ensureItem(int item);

    // {header, placeholder, group, start, count, y, h, tileHeight, xs, ws, aspects}
    Q_INVOKABLE QVariantMap row(int index) const;
    // Model groups plus {displayRow, y}.
    Q_INVOKABLE QVariantList groups() const { return m_groupInfo; }
    Q_INVOKABLE int rowOfItem(int item) const;
    Q_INVOKABLE int rowAtY(qreal y) const;
    Q_INVOKABLE qreal rowY(int row) const;
    Q_INVOKABLE QRectF itemRect(int item) const;
    Q_INVOKABLE int itemInRowAtX(int row, qreal x) const;
    Q_INVOKABLE int itemAt(qreal x, qreal y) const;
    Q_INVOKABLE int itemAbove(int item) const;
    Q_INVOKABLE int itemBelow(int item) const;
    Q_INVOKABLE bool isRealized(int item) const { return item >= m_rs && item < m_re; }
    Q_INVOKABLE QString keyOf(int item) const;
    Q_INVOKABLE int itemOfKey(const QString &key) const;

    // Where the top of the viewport belongs after the rows changed: the item
    // that was at the top keeps its place on screen.
    Q_INVOKABLE qreal anchorY() const;

signals:
    void layoutChanged();

private:
    enum class Kind : quint8 { Header, Placeholder, Real };
    struct Row
    {
        Kind kind = Kind::Placeholder;
        int group = 0;
        int start = 0;
        int count = 0;
        int y = 0;
        int h = 0;
        int tileHeight = 0;
        int real = -1; // index into m_real
    };
    struct RealRow
    {
        int start = 0;
        int count = 0;
        int tileHeight = 0;
        bool trailing = false; // last row of its group, not stretched
        QVector<int> xs;
        QVector<int> ws;
        QVector<qreal> aspects;
        QStringList keys;
    };
    struct GroupRange
    {
        int start = 0;
        int end = 0;
    };
    class StaticSource;

    void attach(QObject *model);
    void onSourceChanged();
    Q_SLOT void onAspectsChanged();
    void sync();
    void loadGroups();
    int groupOf(int item) const;
    qreal aspectAt(int item, bool *pending) const;
    bool aspectsReady(int from, int to);
    bool extendDown(int target);
    bool extendUp(int target);
    QVector<RealRow> breakOptimal(int start, int count, bool trailingLast) const;
    RealRow makeRow(int start, int count, bool trailing) const;
    bool greedyForward(int start, int end, RealRow *row);
    bool greedyBackward(int start, int end, RealRow *row);
    void resetWindow(int item);
    bool realizeRange(int needA, int needB);
    void rebuild(bool resetModel);
    void requestVisibleAspects(int from, int to);
    int nearestInRow(int row, qreal centerX) const;
    int width() const { return m_width; }

    QPointer<QObject> m_model;
    LayoutSource *m_source = nullptr;
    StaticSource *m_static = nullptr;
    JustifiedLayoutRows *m_rowModel = nullptr;
    QTimer *m_syncTimer = nullptr;
    QTimer *m_fallbackTimer = nullptr;

    bool m_grouped = false;
    int m_width = 1;
    qreal m_target = 200;
    int m_spacing = 0;
    int m_headerHeight = 0;
    bool m_hideFirstHeader = false;
    int m_estimate = 1;     // items per placeholder row

    int m_count = 0;
    QVector<GroupRange> m_groups;
    QVariantList m_groupInfo;

    // Realized items [m_rs, m_re), covered by m_real in order.
    int m_rs = 0;
    int m_re = 0;
    QVector<RealRow> m_real;
    bool m_blocked = false;
    qint64 m_blockedSince = 0;
    bool m_allowDefaults = false;

    // Viewport of the last realize() call, kept relative to the item at its top.
    qreal m_viewHeight = 0;
    QString m_anchorKey;
    qreal m_anchorDelta = 0;
    // Index of the anchor item, kept so a deleted anchor can fall back to the
    // item that took its place instead of jumping back to the first row.
    int m_anchorIndex = -1;
    bool m_hasView = false;
    bool m_wasReset = false;

    QVector<Row> m_rows;
    QVector<int> m_itemRow;
    QVector<QString> m_rowIds; // identity of each row, to splice the row model
    int m_height = 0;
    int m_revision = 0;
};

} // namespace pv
