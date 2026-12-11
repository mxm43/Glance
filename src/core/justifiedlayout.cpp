#include "justifiedlayout.h"

#include <QMetaObject>

#include <cmath>
#include <limits>

namespace pv {

namespace {

constexpr qreal kMinRowFactor = 0.6;
constexpr qreal kMaxRowFactor = 1.6;
constexpr int kMaxItemsPerRow = 60;
// Strong enough to outweigh the row costs of a whole group, so a trailing row
// is only left short when it cannot be avoided.
constexpr qreal kTrailingShortRowPenalty = 1000;

qreal rowCost(qreal h, qreal target)
{
    const qreal d = (h - target) / target;
    qreal cost = d * d;
    if (h > target * kMaxRowFactor) {
        const qreal e = (h - target * kMaxRowFactor) / target;
        cost += 10 * e * e;
    } else if (h < target * kMinRowFactor) {
        const qreal e = (target * kMinRowFactor - h) / target;
        cost += 10 * e * e;
    }
    return cost;
}

} // namespace

JustifiedLayout::JustifiedLayout(QObject *parent)
    : QObject(parent)
{
}

void JustifiedLayout::compute(QObject *model, bool grouped, qreal width, qreal rowHeight,
                              qreal spacing, qreal headerHeight, bool hideFirstHeader)
{
    QList<qreal> aspects;
    QList<Group> groups;
    m_groupInfo.clear();
    if (model) {
        if (!QMetaObject::invokeMethod(model, "aspectRatios", Qt::DirectConnection,
                                       Q_RETURN_ARG(QList<qreal>, aspects))) {
            aspects = QList<qreal>(model->property("count").toInt(), 1.0);
        }
        if (grouped) {
            QVariantList layout;
            QMetaObject::invokeMethod(model, "groupLayout", Qt::DirectConnection,
                                      Q_RETURN_ARG(QVariantList, layout));
            for (const QVariant &value : std::as_const(layout)) {
                const QVariantMap map = value.toMap();
                groups.append({ map.value(QStringLiteral("start")).toInt(),
                                map.value(QStringLiteral("count")).toInt() });
                m_groupInfo.append(map);
            }
            if (groups.isEmpty())
                aspects.clear();
        }
    }
    layout(aspects, groups, width, rowHeight, spacing, headerHeight, hideFirstHeader);
}

void JustifiedLayout::layout(const QList<qreal> &aspects, const QList<Group> &groups,
                             qreal width, qreal rowHeight, qreal spacing, qreal headerHeight,
                             bool hideFirstHeader)
{
    m_rows.clear();
    m_aspects = aspects;
    const int n = aspects.size();
    m_itemX = QVector<int>(n, 0);
    m_itemW = QVector<int>(n, 0);
    m_itemRow = QVector<int>(n, 0);

    const int w = qMax(1, int(std::floor(width)));
    const qreal target = qMax<qreal>(16, rowHeight);
    const int sp = qMax(0, qRound(spacing));
    int y = 0;

    if (groups.isEmpty()) {
        if (n > 0)
            layoutGroup(0, n, w, target, sp, y);
    } else {
        for (int g = 0; g < groups.size(); ++g) {
            const Group &group = groups.at(g);
            Row header;
            header.header = true;
            header.group = g;
            header.start = group.start;
            header.y = y;
            header.h = (g == 0 && hideFirstHeader) ? 0 : qRound(headerHeight);
            m_rows.append(header);
            if (g < m_groupInfo.size()) {
                QVariantMap info = m_groupInfo.at(g).toMap();
                info.insert(QStringLiteral("displayRow"), int(m_rows.size() - 1));
                info.insert(QStringLiteral("y"), y);
                m_groupInfo[g] = info;
            }
            y += header.h;
            const int start = qBound(0, group.start, n);
            const int count = qBound(0, group.count, n - start);
            if (count > 0) {
                const int firstRow = m_rows.size();
                layoutGroup(start, count, w, target, sp, y);
                for (int r = firstRow; r < m_rows.size(); ++r)
                    m_rows[r].group = g;
            }
        }
    }

    m_height = y;
    ++m_revision;
    emit layoutChanged();
}

void JustifiedLayout::layoutGroup(int start, int count, int width, qreal target, int spacing,
                                  int &y)
{
    QVector<qreal> a(count);
    for (int i = 0; i < count; ++i) {
        const qreal raw = m_aspects.at(start + i);
        a[i] = qBound(kMinAspect, (raw > 0 && std::isfinite(raw)) ? raw : 1.0, kMaxAspect);
    }

    // Optimal line breaking: minimise the squared deviation of every row
    // height from the target (the group's last row included).
    const qreal inf = std::numeric_limits<qreal>::infinity();
    QVector<qreal> best(count + 1, inf);
    QVector<int> from(count + 1, 0);
    best[0] = 0;
    for (int j = 1; j <= count; ++j) {
        qreal sum = 0;
        for (int i = j - 1; i >= 0; --i) {
            const int k = j - i;
            if (k > kMaxItemsPerRow)
                break;
            const qreal avail = width - (k - 1) * spacing;
            if (k > 1 && avail <= k)
                break;
            sum += a.at(i);
            const qreal h = avail / sum;
            // The last row is not stretched to fill the line, so its effective
            // height is the target height (or less when the items need more room).
            const qreal effective = (j == count) ? qMin(h, target) : h;
            qreal cost = best.at(i) + rowCost(effective, target);
            // A trailing row that cannot hold its items at the target height
            // would be shorter than the height chosen in the settings, and the
            // shortening would follow the width (pinning the sidebar would
            // resize that row). Moving an item out of it costs less, so such a
            // split is only taken when the row holds a single picture.
            if (j == count && k > 1 && h < target)
                cost += kTrailingShortRowPenalty;
            if (cost < best.at(j)) {
                best[j] = cost;
                from[j] = i;
            }
            if (h < target * kMinRowFactor)
                break; // more items only make the row shorter
        }
    }

    QVector<int> breaks;
    for (int j = count; j > 0; j = from.at(j))
        breaks.prepend(j);

    int begin = 0;
    for (int end : std::as_const(breaks)) {
        const int k = end - begin;
        const int avail = qMax(k, width - (k - 1) * spacing);
        // The trailing row of a group keeps the target height instead of being
        // enlarged (and cropped) to fill the line; the rest of it stays empty.
        const bool trailingRow = (end == count);
        qreal sum = 0;
        for (int i = begin; i < end; ++i)
            sum += a.at(i);

        QVector<qreal> widths(k);
        qreal h = 0;
        if (trailingRow) {
            // The trailing row keeps the configured height: the line breaking
            // below moves items out of it until they fit at that height, so it
            // only ends up shorter when it holds a single picture that is too
            // wide to fit even alone.
            h = qMax<qreal>(1, qMin<qreal>(target, avail / sum));
            for (int i = 0; i < k; ++i)
                widths[i] = a.at(begin + i) * h;
        } else {
            // Every row is exactly the height chosen in the settings: a row is
            // made to fill the width by widening its tiles a little, never by
            // changing their height. Otherwise pinning the sidebar (which
            // changes the width) would silently resize every card.
            for (int i = 0; i < k; ++i)
                widths[i] = avail * a.at(begin + i) / sum;
            h = target;
        }

        Row row;
        row.start = start + begin;
        row.count = k;
        row.y = y;
        row.tileHeight = qMax(1, qRound(h));
        row.h = row.tileHeight + spacing;
        const int rowIndex = m_rows.size();

        qreal acc = 0;
        int left = 0;
        for (int i = 0; i < k; ++i) {
            acc += widths.at(i);
            const int right = (i == k - 1 && !trailingRow) ? avail : qRound(acc);
            const int item = start + begin + i;
            m_itemX[item] = left + i * spacing;
            m_itemW[item] = qMax(1, right - left);
            m_itemRow[item] = rowIndex;
            left = right;
        }
        m_rows.append(row);
        y += row.h;
        begin = end;
    }
}

void JustifiedLayout::clear()
{
    m_rows.clear();
    m_itemX.clear();
    m_itemW.clear();
    m_itemRow.clear();
    m_aspects.clear();
    m_groupInfo.clear();
    m_height = 0;
    ++m_revision;
    emit layoutChanged();
}

QVariantMap JustifiedLayout::row(int index) const
{
    QVariantMap map;
    if (index < 0 || index >= m_rows.size()) {
        map.insert(QStringLiteral("header"), true);
        map.insert(QStringLiteral("group"), -1);
        map.insert(QStringLiteral("start"), 0);
        map.insert(QStringLiteral("count"), 0);
        map.insert(QStringLiteral("y"), 0);
        map.insert(QStringLiteral("h"), 0);
        map.insert(QStringLiteral("tileHeight"), 0);
        return map;
    }
    const Row &row = m_rows.at(index);
    map.insert(QStringLiteral("header"), row.header);
    map.insert(QStringLiteral("group"), row.group);
    map.insert(QStringLiteral("start"), row.start);
    map.insert(QStringLiteral("count"), row.count);
    map.insert(QStringLiteral("y"), row.y);
    map.insert(QStringLiteral("h"), row.h);
    map.insert(QStringLiteral("tileHeight"), row.tileHeight);
    QVariantList xs;
    QVariantList ws;
    QVariantList as;
    for (int i = row.start; i < row.start + row.count; ++i) {
        xs.append(m_itemX.at(i));
        ws.append(m_itemW.at(i));
        as.append(m_aspects.at(i));
    }
    map.insert(QStringLiteral("xs"), xs);
    map.insert(QStringLiteral("ws"), ws);
    map.insert(QStringLiteral("aspects"), as);
    return map;
}

int JustifiedLayout::rowOfItem(int item) const
{
    if (item < 0 || item >= m_itemRow.size())
        return -1;
    return m_itemRow.at(item);
}

int JustifiedLayout::rowAtY(qreal y) const
{
    if (m_rows.isEmpty())
        return -1;
    int lo = 0;
    int hi = m_rows.size() - 1;
    while (lo < hi) {
        const int mid = (lo + hi + 1) / 2;
        if (m_rows.at(mid).y <= y)
            lo = mid;
        else
            hi = mid - 1;
    }
    // Zero-height rows (hidden header) never own a coordinate.
    while (lo + 1 < m_rows.size() && m_rows.at(lo).h == 0)
        ++lo;
    return lo;
}

qreal JustifiedLayout::rowY(int row) const
{
    if (row < 0 || row >= m_rows.size())
        return 0;
    return m_rows.at(row).y;
}

QRectF JustifiedLayout::itemRect(int item) const
{
    const int r = rowOfItem(item);
    if (r < 0)
        return {};
    const Row &row = m_rows.at(r);
    return QRectF(m_itemX.at(item), row.y, m_itemW.at(item), row.tileHeight);
}

int JustifiedLayout::itemInRowAtX(int row, qreal x) const
{
    if (row < 0 || row >= m_rows.size() || m_rows.at(row).header)
        return -1;
    const Row &r = m_rows.at(row);
    for (int i = r.start; i < r.start + r.count; ++i) {
        if (x >= m_itemX.at(i) && x < m_itemX.at(i) + m_itemW.at(i))
            return i;
    }
    return -1;
}

int JustifiedLayout::itemAt(qreal x, qreal y) const
{
    const int r = rowAtY(y);
    if (r < 0 || m_rows.at(r).header || y >= m_rows.at(r).y + m_rows.at(r).tileHeight)
        return -1;
    return itemInRowAtX(r, x);
}

int JustifiedLayout::nearestInRow(int row, qreal centerX) const
{
    const Row &r = m_rows.at(row);
    int best = r.start;
    qreal bestDistance = std::numeric_limits<qreal>::infinity();
    for (int i = r.start; i < r.start + r.count; ++i) {
        if (centerX >= m_itemX.at(i) && centerX < m_itemX.at(i) + m_itemW.at(i))
            return i;
        const qreal distance = std::abs(m_itemX.at(i) + m_itemW.at(i) / 2.0 - centerX);
        if (distance < bestDistance) {
            bestDistance = distance;
            best = i;
        }
    }
    return best;
}

int JustifiedLayout::itemAbove(int item) const
{
    const int r = rowOfItem(item);
    if (r < 0)
        return -1;
    const qreal center = m_itemX.at(item) + m_itemW.at(item) / 2.0;
    for (int i = r - 1; i >= 0; --i) {
        if (!m_rows.at(i).header && m_rows.at(i).count > 0)
            return nearestInRow(i, center);
    }
    return -1;
}

int JustifiedLayout::itemBelow(int item) const
{
    const int r = rowOfItem(item);
    if (r < 0)
        return -1;
    const qreal center = m_itemX.at(item) + m_itemW.at(item) / 2.0;
    for (int i = r + 1; i < m_rows.size(); ++i) {
        if (!m_rows.at(i).header && m_rows.at(i).count > 0)
            return nearestInRow(i, center);
    }
    return -1;
}

} // namespace pv
