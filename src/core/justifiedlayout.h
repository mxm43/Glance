#pragma once

#include <QList>
#include <QObject>
#include <QRectF>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>
#include <QtQml/qqmlregistration.h>

namespace pv {

// Justified ("Photos style") thumbnail layout: tiles keep their aspect ratio
// (clamped to [kMinAspect, kMaxAspect], the rest is cropped), rows are broken
// so their heights stay close to the target height, and every row fills the
// available width exactly. Optional date groups get a header row each.
class JustifiedLayout : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(int rowCount READ rowCount NOTIFY layoutChanged)
    Q_PROPERTY(qreal contentHeight READ contentHeight NOTIFY layoutChanged)
    Q_PROPERTY(int revision READ revision NOTIFY layoutChanged)

public:
    static constexpr qreal kMinAspect = 2.0 / 3.0;
    static constexpr qreal kMaxAspect = 3.0;

    // Aspect ratio every grid model reports for an entry. Entries without known
    // pixel dimensions (still being read, or folders) share the same default.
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

    int rowCount() const { return m_rows.size(); }
    qreal contentHeight() const { return m_height; }
    int revision() const { return m_revision; }

    // Reads aspectRatios() (and groupLayout() when grouped) from the model.
    Q_INVOKABLE void compute(QObject *model, bool grouped, qreal width, qreal rowHeight,
                             qreal spacing, qreal headerHeight, bool hideFirstHeader);
    // Empty groups: one group without a header.
    void layout(const QList<qreal> &aspects, const QList<Group> &groups, qreal width,
                qreal rowHeight, qreal spacing, qreal headerHeight, bool hideFirstHeader);
    Q_INVOKABLE void clear();

    // {header, group, start, count, y, h, tileHeight, xs, ws, aspects}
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

signals:
    void layoutChanged();

private:
    struct Row
    {
        bool header = false;
        int group = 0;
        int start = 0;
        int count = 0;
        int y = 0;
        int h = 0;
        int tileHeight = 0;
    };

    void layoutGroup(int start, int count, int width, qreal target, int spacing, int &y);
    int nearestInRow(int row, qreal centerX) const;

    QVector<Row> m_rows;
    QVector<int> m_itemX;
    QVector<int> m_itemW;
    QVector<int> m_itemRow;
    QList<qreal> m_aspects; // unclamped, for thumbnail resolution choice
    QVariantList m_groupInfo;
    int m_height = 0;
    int m_revision = 0;
};

} // namespace pv
