#include "justifiedlayout.h"

#include "layoutsource.h"

#include <QAbstractItemModel>
#include <QDateTime>
#include <QHash>
#include <QMetaObject>
#include <QTimer>

#include <cmath>
#include <limits>

namespace pv {

namespace {

constexpr qreal kMinRowFactor = 0.6;
constexpr qreal kMaxRowFactor = 1.6;
constexpr int kMaxItemsPerRow = 60;
// The last items of a group (up to this many) are broken optimally, so the
// group can end with a row that is not stretched.
constexpr int kOptimalTail = 60;
// Strong enough to outweigh the row costs of a whole group, so a trailing row
// is only left short when it cannot be avoided.
constexpr qreal kTrailingShortRowPenalty = 1000;
// Rows waiting for picture sizes use the default shape after this long.
constexpr int kFallbackMs = 2000;
constexpr int kMaxAspectRequests = 300;
constexpr int kMaxSplices = 64;
constexpr qreal kDefaultAspect = 4.0 / 3.0;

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

qreal clampAspect(qreal raw)
{
    return qBound(JustifiedLayout::kMinAspect,
                  (raw > 0 && std::isfinite(raw)) ? raw : 1.0, JustifiedLayout::kMaxAspect);
}

} // namespace

// ---------------------------------------------------------------------------

void JustifiedLayoutRows::reset(int count)
{
    beginResetModel();
    m_count = count;
    endResetModel();
}

void JustifiedLayoutRows::splice(int position, int removed, int inserted)
{
    if (removed > 0) {
        beginRemoveRows(QModelIndex(), position, position + removed - 1);
        m_count -= removed;
        endRemoveRows();
    }
    if (inserted > 0) {
        beginInsertRows(QModelIndex(), position, position + inserted - 1);
        m_count += inserted;
        endInsertRows();
    }
}

// ---------------------------------------------------------------------------

// Fixed aspects for layout() (tests).
class JustifiedLayout::StaticSource : public LayoutSource
{
public:
    QList<qreal> aspects;
    QVariantList groups;

    int layoutCount() const override { return aspects.size(); }
    qreal layoutAspect(int row) const override
    {
        const qreal a = aspects.value(row);
        return a > 0 ? a : 1.0;
    }
    QString layoutKey(int row) const override { return QString::number(row); }
    int layoutRowOfKey(const QString &key) const override
    {
        bool ok = false;
        const int row = key.toInt(&ok);
        return ok && row >= 0 && row < aspects.size() ? row : -1;
    }
    QVariantList layoutGroups() const override { return groups; }
    void requestAspects(const QList<int> &) override {}
};

JustifiedLayout::JustifiedLayout(QObject *parent)
    : QObject(parent)
{
    m_rowModel = new JustifiedLayoutRows(this);

    m_syncTimer = new QTimer(this);
    m_syncTimer->setSingleShot(true);
    m_syncTimer->setInterval(0);
    connect(m_syncTimer, &QTimer::timeout, this, &JustifiedLayout::sync);

    m_fallbackTimer = new QTimer(this);
    m_fallbackTimer->setSingleShot(true);
    m_fallbackTimer->setInterval(kFallbackMs);
    connect(m_fallbackTimer, &QTimer::timeout, this, [this]() {
        m_allowDefaults = true;
        onAspectsChanged();
        m_allowDefaults = false;
    });
}

JustifiedLayout::~JustifiedLayout()
{
    delete m_static;
}

void JustifiedLayout::attach(QObject *model)
{
    if (m_model)
        disconnect(m_model, nullptr, this, nullptr);
    m_model = model;
    m_source = model ? qobject_cast<LayoutSource *>(model) : nullptr;
    if (!m_source)
        return;
    if (auto *itemModel = qobject_cast<QAbstractItemModel *>(model)) {
        connect(itemModel, &QAbstractItemModel::rowsInserted, this,
                &JustifiedLayout::onSourceChanged);
        connect(itemModel, &QAbstractItemModel::rowsRemoved, this,
                &JustifiedLayout::onSourceChanged);
        connect(itemModel, &QAbstractItemModel::rowsMoved, this,
                &JustifiedLayout::onSourceChanged);
        connect(itemModel, &QAbstractItemModel::modelReset, this, [this]() {
            m_wasReset = true;
            onSourceChanged();
        });
        connect(itemModel, &QAbstractItemModel::layoutChanged, this,
                &JustifiedLayout::onSourceChanged);
    }
    if (model->metaObject()->indexOfSignal("aspectsChanged()") >= 0)
        connect(model, SIGNAL(aspectsChanged()), this, SLOT(onAspectsChanged()));
}

void JustifiedLayout::onSourceChanged()
{
    if (!m_syncTimer->isActive())
        m_syncTimer->start();
}

void JustifiedLayout::loadGroups()
{
    m_groups.clear();
    m_groupInfo.clear();
    if (m_grouped && m_source && m_count > 0) {
        const QVariantList info = m_source->layoutGroups();
        int expected = 0;
        for (const QVariant &value : info) {
            const QVariantMap map = value.toMap();
            const int start = map.value(QStringLiteral("start")).toInt();
            const int count = map.value(QStringLiteral("count")).toInt();
            if (start != expected || count <= 0 || start + count > m_count)
                break;
            m_groups.append({ start, start + count });
            m_groupInfo.append(map);
            expected = start + count;
        }
        if (expected != m_count) {
            m_groups.clear();
            m_groupInfo.clear();
        }
    }
    if (m_groups.isEmpty() && m_count > 0)
        m_groups.append({ 0, m_count });
}

int JustifiedLayout::groupOf(int item) const
{
    int lo = 0;
    int hi = m_groups.size() - 1;
    while (lo < hi) {
        const int mid = (lo + hi + 1) / 2;
        if (m_groups.at(mid).start <= item)
            lo = mid;
        else
            hi = mid - 1;
    }
    return lo;
}

qreal JustifiedLayout::aspectAt(int item, bool *pending) const
{
    const qreal raw = m_source ? m_source->layoutAspect(item) : 0;
    if (raw > 0) {
        *pending = false;
        return raw;
    }
    *pending = !m_allowDefaults;
    return kDefaultAspect;
}

bool JustifiedLayout::aspectsReady(int from, int to)
{
    bool pending = false;
    for (int i = from; i < to; ++i) {
        aspectAt(i, &pending);
        if (pending)
            return false;
    }
    return true;
}

JustifiedLayout::RealRow JustifiedLayout::makeRow(int start, int count, bool trailing) const
{
    RealRow row;
    row.start = start;
    row.count = count;
    row.trailing = trailing;
    row.xs.resize(count);
    row.ws.resize(count);
    row.aspects.resize(count);
    row.keys.reserve(count);

    QVector<qreal> a(count);
    qreal sum = 0;
    for (int i = 0; i < count; ++i) {
        bool pending = false;
        row.aspects[i] = aspectAt(start + i, &pending);
        a[i] = clampAspect(row.aspects.at(i));
        sum += a.at(i);
        row.keys.append(m_source->layoutKey(start + i));
    }

    const int avail = qMax(count, m_width - (count - 1) * m_spacing);
    QVector<qreal> widths(count);
    qreal h = m_target;
    if (trailing) {
        // The trailing row of a group keeps the target height instead of being
        // enlarged (and cropped) to fill the line; the rest of it stays empty.
        // It is only shorter when a single picture is too wide to fit.
        h = qMax<qreal>(1, qMin<qreal>(m_target, avail / sum));
        for (int i = 0; i < count; ++i)
            widths[i] = a.at(i) * h;
    } else {
        // Every row is exactly the configured height: it fills the width by
        // widening its tiles a little, never by changing their height.
        for (int i = 0; i < count; ++i)
            widths[i] = avail * a.at(i) / sum;
    }
    row.tileHeight = qMax(1, qRound(h));

    qreal acc = 0;
    int left = 0;
    for (int i = 0; i < count; ++i) {
        acc += widths.at(i);
        const int right = (i == count - 1 && !trailing) ? avail : qRound(acc);
        row.xs[i] = left + i * m_spacing;
        row.ws[i] = qMax(1, right - left);
        left = right;
    }
    return row;
}

QVector<JustifiedLayout::RealRow> JustifiedLayout::breakOptimal(int start, int count,
                                                                bool trailingLast) const
{
    QVector<qreal> a(count);
    for (int i = 0; i < count; ++i) {
        bool pending = false;
        a[i] = clampAspect(aspectAt(start + i, &pending));
    }
    const qreal target = m_target;
    const int width = m_width;
    const int spacing = m_spacing;

    // Optimal line breaking: minimise the squared deviation of every row
    // height from the target (the last row included).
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
            const bool trailing = trailingLast && j == count;
            // The trailing row is not stretched to fill the line, so its
            // effective height is the target height (or less when the items
            // need more room).
            const qreal effective = trailing ? qMin(h, target) : h;
            qreal cost = best.at(i) + rowCost(effective, target);
            // A trailing row that cannot hold its items at the target height
            // would be shorter than the configured height; moving an item out
            // of it costs less, so such a split is only taken for one picture.
            if (trailing && k > 1 && h < target)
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

    QVector<RealRow> rows;
    rows.reserve(breaks.size());
    int begin = 0;
    for (int end : std::as_const(breaks)) {
        rows.append(makeRow(start + begin, end - begin, trailingLast && end == count));
        begin = end;
    }
    return rows;
}

// One full row starting at `start`; false when a size is still unknown.
bool JustifiedLayout::greedyForward(int start, int end, RealRow *row)
{
    qreal sum = 0;
    qreal previousHeight = 0;
    const int limit = qMin(kMaxItemsPerRow, end - start);
    int k = 1;
    for (; k <= limit; ++k) {
        bool pending = false;
        const qreal a = clampAspect(aspectAt(start + k - 1, &pending));
        if (pending)
            return false;
        const qreal avail = m_width - (k - 1) * m_spacing;
        if (k > 1 && avail <= k) {
            --k;
            break;
        }
        sum += a;
        const qreal h = avail / sum;
        if (h <= m_target) {
            if (k > 1 && rowCost(previousHeight, m_target) < rowCost(h, m_target))
                --k;
            break;
        }
        previousHeight = h;
    }
    k = qBound(1, k, limit);
    *row = makeRow(start, k, false);
    return true;
}

// One full row ending at `end`; false when a size is still unknown.
bool JustifiedLayout::greedyBackward(int start, int end, RealRow *row)
{
    qreal sum = 0;
    qreal previousHeight = 0;
    const int limit = qMin(kMaxItemsPerRow, end - start);
    int k = 1;
    for (; k <= limit; ++k) {
        bool pending = false;
        const qreal a = clampAspect(aspectAt(end - k, &pending));
        if (pending)
            return false;
        const qreal avail = m_width - (k - 1) * m_spacing;
        if (k > 1 && avail <= k) {
            --k;
            break;
        }
        sum += a;
        const qreal h = avail / sum;
        if (h <= m_target) {
            if (k > 1 && rowCost(previousHeight, m_target) < rowCost(h, m_target))
                --k;
            break;
        }
        previousHeight = h;
    }
    k = qBound(1, k, limit);
    *row = makeRow(end - k, k, false);
    return true;
}

bool JustifiedLayout::extendDown(int target)
{
    bool changed = false;
    target = qMin(target, m_count);
    while (m_re < target) {
        const GroupRange group = m_groups.at(groupOf(m_re));
        if (group.end - m_re <= kOptimalTail) {
            if (!aspectsReady(m_re, group.end)) {
                m_blocked = true;
                break;
            }
            const QVector<RealRow> rows = breakOptimal(m_re, group.end - m_re, true);
            m_real += rows;
            m_re = group.end;
        } else {
            RealRow row;
            if (!greedyForward(m_re, group.end, &row)) {
                m_blocked = true;
                break;
            }
            m_re += row.count;
            m_real.append(row);
        }
        changed = true;
    }
    return changed;
}

bool JustifiedLayout::extendUp(int target)
{
    bool changed = false;
    target = qMax(target, 0);
    while (m_rs > target) {
        const GroupRange group = m_groups.at(groupOf(m_rs - 1));
        if (m_rs - group.start <= kOptimalTail) {
            if (!aspectsReady(group.start, m_rs)) {
                m_blocked = true;
                break;
            }
            // The rows above the realized range fill their lines completely,
            // except for the group's own last row.
            const QVector<RealRow> rows =
                breakOptimal(group.start, m_rs - group.start, m_rs == group.end);
            m_real = rows + m_real;
            m_rs = group.start;
        } else {
            RealRow row;
            if (!greedyBackward(group.start, m_rs, &row)) {
                m_blocked = true;
                break;
            }
            m_rs -= row.count;
            m_real.prepend(row);
        }
        changed = true;
    }
    return changed;
}

void JustifiedLayout::resetWindow(int item)
{
    m_real.clear();
    item = qBound(0, item, qMax(0, m_count - 1));
    if (m_count > 0) {
        // Near the start of a group, lay the group out from its beginning.
        const GroupRange group = m_groups.at(groupOf(item));
        if (item - group.start <= kOptimalTail)
            item = group.start;
    }
    m_rs = m_re = item;
}

void JustifiedLayout::requestVisibleAspects(int from, int to)
{
    if (!m_source)
        return;
    QList<int> rows;
    const int downEnd = qMin(m_count, to + kOptimalTail);
    for (int i = m_re; i < downEnd && rows.size() < kMaxAspectRequests; ++i) {
        if (m_source->layoutAspect(i) <= 0)
            rows.append(i);
    }
    const int upEnd = qMax(0, from - kOptimalTail);
    for (int i = m_rs - 1; i >= upEnd && rows.size() < kMaxAspectRequests; --i) {
        if (m_source->layoutAspect(i) <= 0)
            rows.append(i);
    }
    m_source->requestAspects(rows);
}

bool JustifiedLayout::realizeRange(int needA, int needB)
{
    m_blocked = false;
    bool changed = extendDown(needB);
    changed |= extendUp(needA);
    requestVisibleAspects(needA, needB);
    if (m_blocked) {
        if (!m_fallbackTimer->isActive())
            m_fallbackTimer->start();
    } else {
        m_fallbackTimer->stop();
    }
    return changed;
}

void JustifiedLayout::compute(QObject *model, bool grouped, qreal width, qreal rowHeight,
                              qreal spacing, qreal headerHeight, bool hideFirstHeader,
                              int anchorItem, qreal viewportHeight)
{
    m_syncTimer->stop();
    m_wasReset = false;
    attach(model);
    m_grouped = grouped;
    m_width = qMax(1, int(std::floor(width)));
    m_target = qMax<qreal>(16, rowHeight);
    m_spacing = qMax(0, qRound(spacing));
    m_headerHeight = qMax(0, qRound(headerHeight));
    m_hideFirstHeader = hideFirstHeader;
    if (viewportHeight > 0)
        m_viewHeight = viewportHeight;
    m_count = m_source ? m_source->layoutCount() : 0;
    loadGroups();

    // Items per placeholder row, from the sizes known so far.
    qreal sum = 0;
    int known = 0;
    const int step = qMax(1, m_count / 400);
    for (int i = 0; i < m_count; i += step) {
        const qreal a = m_source->layoutAspect(i);
        if (a > 0) {
            sum += clampAspect(a);
            ++known;
        }
    }
    const qreal average = known > 0 ? sum / known : kDefaultAspect;
    m_estimate = qMax(1, qRound((m_width + m_spacing) / (m_target * average + m_spacing)));

    m_real.clear();
    m_rs = m_re = 0;
    m_hasView = false;
    m_anchorKey.clear();
    m_anchorIndex = -1;
    m_anchorDelta = 0;
    if (m_count > 0) {
        const int anchor = anchorItem >= 0 && anchorItem < m_count ? anchorItem : 0;
        resetWindow(anchor);
        const int rowsPerScreen = m_viewHeight > 0
            ? int(std::ceil(m_viewHeight / (m_target + m_spacing))) : 4;
        const int perScreen = rowsPerScreen * m_estimate;
        realizeRange(anchor - perScreen, anchor + 3 * perScreen);
        m_anchorKey = m_source->layoutKey(anchor);
        m_anchorIndex = anchor;
        m_hasView = m_viewHeight > 0;
    }
    rebuild(true);
}

void JustifiedLayout::layout(const QList<qreal> &aspects, const QList<Group> &groups,
                             qreal width, qreal rowHeight, qreal spacing, qreal headerHeight,
                             bool hideFirstHeader)
{
    if (!m_static)
        m_static = new StaticSource;
    m_static->aspects = aspects;
    m_static->groups.clear();
    for (const Group &group : groups) {
        QVariantMap map;
        map.insert(QStringLiteral("start"), group.start);
        map.insert(QStringLiteral("count"), group.count);
        m_static->groups.append(map);
    }
    attach(nullptr);
    m_source = m_static;
    m_grouped = !groups.isEmpty();
    m_width = qMax(1, int(std::floor(width)));
    m_target = qMax<qreal>(16, rowHeight);
    m_spacing = qMax(0, qRound(spacing));
    m_headerHeight = qMax(0, qRound(headerHeight));
    m_hideFirstHeader = hideFirstHeader;
    m_count = aspects.size();
    loadGroups();
    m_estimate = 4;
    m_hasView = false;
    resetWindow(0);
    realizeRange(0, m_count);
    rebuild(true);
}

void JustifiedLayout::clear()
{
    m_syncTimer->stop();
    m_fallbackTimer->stop();
    attach(nullptr);
    m_count = 0;
    m_groups.clear();
    m_groupInfo.clear();
    m_real.clear();
    m_rs = m_re = 0;
    m_hasView = false;
    rebuild(true);
}

void JustifiedLayout::sync()
{
    if (!m_source)
        return;
    m_count = m_source->layoutCount();
    loadGroups();

    // Keep the realized rows whose items are still there, in the same order,
    // as one run around the item at the top of the screen. When that item was
    // just deleted, the one that took its place anchors the viewport instead:
    // the rows below slide up by what was removed instead of the view jumping
    // back to the very start.
    int anchor = m_anchorKey.isEmpty() ? -1 : m_source->layoutRowOfKey(m_anchorKey);
    // Row removal preserves the old index as a fallback; a model reset can mean
    // another folder, and must not inherit that index.
    if (anchor < 0 && m_anchorIndex >= 0 && m_count > 0 && !m_wasReset) {
        anchor = qBound(0, m_anchorIndex, m_count - 1);
        m_anchorKey = m_source->layoutKey(anchor);
    }
    m_anchorIndex = anchor;
    QVector<RealRow> run;
    QVector<RealRow> current;
    bool runHasAnchor = false;
    bool currentHasAnchor = false;
    int expectedStart = -1;
    auto closeCurrent = [&]() {
        if (!current.isEmpty() && (currentHasAnchor || (!runHasAnchor && run.isEmpty()))) {
            run = current;
            runHasAnchor = currentHasAnchor;
        }
        current.clear();
        currentHasAnchor = false;
    };
    for (RealRow row : std::as_const(m_real)) {
        const int start = m_source->layoutRowOfKey(row.keys.value(0));
        bool valid = start >= 0 && start + row.count <= m_count;
        for (int i = 1; valid && i < row.count; ++i)
            valid = m_source->layoutKey(start + i) == row.keys.at(i);
        if (valid) {
            const int g = groupOf(start);
            valid = groupOf(start + row.count - 1) == g
                && (!row.trailing || start + row.count == m_groups.at(g).end);
        }
        if (!valid) {
            closeCurrent();
            expectedStart = -1;
            continue;
        }
        if (start != expectedStart)
            closeCurrent();
        row.start = start;
        if (anchor >= start && anchor < start + row.count)
            currentHasAnchor = true;
        current.append(row);
        expectedStart = start + row.count;
    }
    closeCurrent();

    // New contents (another folder): start again from the top.
    const bool restart = m_wasReset && anchor < 0;
    if (m_count > 0)
        m_wasReset = false;
    if (restart) {
        m_real.clear();
        m_rs = m_re = 0;
        m_anchorKey = m_count > 0 ? m_source->layoutKey(0) : QString();
        m_anchorIndex = m_count > 0 ? 0 : -1;
        m_anchorDelta = 0;
        if (m_count > 0)
            resetWindow(0);
    } else if (!run.isEmpty() && (runHasAnchor || anchor < 0)) {
        m_real = run;
        m_rs = run.first().start;
        m_re = run.last().start + run.last().count;
    } else {
        resetWindow(anchor >= 0 ? anchor : qMin(m_rs, qMax(0, m_count - 1)));
    }
    if (m_count == 0) {
        m_real.clear();
        m_rs = m_re = 0;
    }

    if (!m_hasView && m_count > 0)
        realizeRange(m_rs, m_rs + 8 * m_estimate);
    rebuild(false);
    if (restart && m_count > 0) {
        // The viewport top goes to the very top, above the first header.
        const int r = rowOfItem(0);
        m_anchorDelta = r >= 0 ? -m_rows.at(r).y : 0;
    }
    if (m_hasView && m_count > 0)
        onAspectsChanged(); // realizes around the remembered viewport
}

void JustifiedLayout::onAspectsChanged()
{
    if (!m_source || !m_hasView || m_count == 0 || m_rows.isEmpty())
        return;
    int anchor = m_anchorKey.isEmpty() ? -1 : m_source->layoutRowOfKey(m_anchorKey);
    if (anchor < 0 && m_anchorIndex >= 0)
        anchor = qBound(0, m_anchorIndex, m_count - 1);
    if (anchor < 0)
        anchor = qBound(0, m_rs, m_count - 1);
    const int r = rowOfItem(anchor);
    if (r < 0)
        return;
    const qreal top = m_rows.at(r).y + m_anchorDelta;
    const QString key = m_anchorKey;
    const qreal delta = m_anchorDelta;
    const int anchorIndex = m_anchorIndex;
    realize(top, top + m_viewHeight);
    // The viewport did not move; keep the anchor it had.
    m_anchorKey = key;
    m_anchorDelta = delta;
    m_anchorIndex = anchorIndex;
}

void JustifiedLayout::realize(qreal top, qreal bottom)
{
    if (!m_source || m_count == 0 || m_rows.isEmpty())
        return;
    const qreal height = qMax<qreal>(1, bottom - top);
    m_viewHeight = height;
    m_hasView = true;

    // Remember what is at the top of the viewport.
    int topRow = qMax(0, rowAtY(top));
    m_anchorDelta = top - m_rows.at(topRow).y;
    int anchorRow = topRow;
    while (anchorRow < m_rows.size() && m_rows.at(anchorRow).count == 0)
        ++anchorRow;
    if (anchorRow >= m_rows.size())
        return;
    const int anchorItem = m_rows.at(anchorRow).start;
    m_anchorKey = keyOf(anchorItem);
    m_anchorIndex = anchorItem;
    if (anchorRow != topRow)
        m_anchorDelta = top - m_rows.at(anchorRow).y;

    auto firstItemFrom = [this](int row) {
        for (int r = qMax(0, row); r < m_rows.size(); ++r) {
            if (m_rows.at(r).count > 0)
                return m_rows.at(r).start;
        }
        return m_count;
    };
    auto endItemUpTo = [this](int row) {
        for (int r = qMin(row, int(m_rows.size()) - 1); r >= 0; --r) {
            if (m_rows.at(r).count > 0)
                return m_rows.at(r).start + m_rows.at(r).count;
        }
        return 0;
    };

    const int needA = firstItemFrom(rowAtY(top - height));
    const int needB = endItemUpTo(rowAtY(bottom + height));
    const bool covered = m_rs < m_re && needA >= m_rs && needB <= m_re;
    if (covered && !m_blocked)
        return;

    const int extA = firstItemFrom(rowAtY(top - 2 * height));
    const int extB = endItemUpTo(rowAtY(bottom + 2 * height));
    if (m_rs >= m_re || extB < m_rs || extA > m_re)
        resetWindow(anchorItem);
    if (realizeRange(extA, extB))
        rebuild(false);
}

int JustifiedLayout::ensureItem(int item)
{
    if (!m_source || item < 0 || item >= m_count)
        return -1;
    if (!isRealized(item)) {
        resetWindow(item);
        const int rowsPerScreen = m_viewHeight > 0
            ? int(std::ceil(m_viewHeight / (m_target + m_spacing))) : 4;
        const int perScreen = rowsPerScreen * m_estimate;
        realizeRange(item - perScreen, item + 2 * perScreen);
        m_anchorKey = m_source->layoutKey(item);
        m_anchorIndex = item;
        m_anchorDelta = 0;
        rebuild(false);
    }
    return rowOfItem(item);
}

void JustifiedLayout::rebuild(bool resetModel)
{
    const QVector<QString> oldIds = m_rowIds;
    m_rows.clear();
    m_rowIds.clear();
    m_itemRow = QVector<int>(m_count, -1);

    const bool headers = m_grouped && !m_groupInfo.isEmpty();
    const int placeholderHeight = qRound(m_target) + m_spacing;
    int y = 0;

    auto addRow = [&](const Row &row, const QString &id) {
        Row placed = row;
        placed.y = y;
        y += placed.h;
        const int index = m_rows.size();
        for (int i = placed.start; i < placed.start + placed.count; ++i)
            m_itemRow[i] = index;
        m_rows.append(placed);
        m_rowIds.append(id);
    };
    auto key = [this](int item) { return m_source ? m_source->layoutKey(item) : QString(); };

    // Placeholders before the realized range are counted from the group's
    // start, the ones after it from the group's end, so growing the range
    // only touches the placeholder next to it.
    auto addPlaceholdersForward = [&](int group, int from, int to) {
        for (int s = from; s < to; s += m_estimate) {
            Row row;
            row.kind = Kind::Placeholder;
            row.group = group;
            row.start = s;
            row.count = qMin(m_estimate, to - s);
            row.h = placeholderHeight;
            row.tileHeight = qRound(m_target);
            addRow(row, QStringLiteral("P%1/%2").arg(key(s)).arg(row.count));
        }
    };
    auto addPlaceholdersBackward = [&](int group, int from, int to) {
        const int count = to - from;
        if (count <= 0)
            return;
        const int head = count % m_estimate;
        if (head > 0)
            addPlaceholdersForward(group, from, from + head);
        addPlaceholdersForward(group, from + head, to);
    };

    int realIndex = 0;
    for (int g = 0; g < m_groups.size(); ++g) {
        const GroupRange group = m_groups.at(g);
        if (headers) {
            Row header;
            header.kind = Kind::Header;
            header.group = g;
            header.start = group.start;
            header.count = 0;
            header.h = (g == 0 && m_hideFirstHeader) ? 0 : m_headerHeight;
            QVariantMap info = m_groupInfo.at(g).toMap();
            info.insert(QStringLiteral("displayRow"), int(m_rows.size()));
            info.insert(QStringLiteral("y"), y);
            m_groupInfo[g] = info;
            addRow(header, QStringLiteral("H%1").arg(key(group.start)));
        }
        const bool hasWindow = m_rs < m_re;
        const int before = hasWindow ? qBound(group.start, m_rs, group.end) : group.end;
        addPlaceholdersForward(g, group.start, before);
        while (realIndex < m_real.size() && m_real.at(realIndex).start < group.end) {
            const RealRow &real = m_real.at(realIndex);
            Row row;
            row.kind = Kind::Real;
            row.group = g;
            row.start = real.start;
            row.count = real.count;
            row.tileHeight = real.tileHeight;
            row.h = real.tileHeight + m_spacing;
            row.real = realIndex;
            addRow(row, QStringLiteral("R%1/%2/%3")
                            .arg(real.keys.value(0))
                            .arg(real.count)
                            .arg(real.tileHeight));
            ++realIndex;
        }
        if (hasWindow)
            addPlaceholdersBackward(g, qBound(group.start, m_re, group.end), group.end);
    }
    m_height = y;

    if (resetModel || oldIds.isEmpty() || m_rowIds.isEmpty()) {
        m_rowModel->reset(m_rows.size());
    } else {
        // Match unchanged rows and splice the gaps between them, last first.
        QHash<QString, int> oldIndex;
        oldIndex.reserve(oldIds.size());
        for (int i = 0; i < oldIds.size(); ++i)
            oldIndex.insert(oldIds.at(i), i);
        struct Gap
        {
            int oldPos;
            int oldLen;
            int newLen;
        };
        QVector<Gap> gaps;
        int lastOld = -1;
        int lastNew = -1;
        auto addGap = [&](int oldIdx, int newIdx) {
            const int oldLen = oldIdx - lastOld - 1;
            const int newLen = newIdx - lastNew - 1;
            if (oldLen != newLen)
                gaps.append({ lastOld + 1, oldLen, newLen });
            lastOld = oldIdx;
            lastNew = newIdx;
        };
        for (int j = 0; j < m_rowIds.size() && gaps.size() <= kMaxSplices; ++j) {
            const auto it = oldIndex.constFind(m_rowIds.at(j));
            if (it != oldIndex.constEnd() && *it > lastOld)
                addGap(*it, j);
        }
        if (gaps.size() <= kMaxSplices)
            addGap(oldIds.size(), m_rowIds.size());
        if (gaps.size() > kMaxSplices) {
            m_rowModel->reset(m_rows.size());
        } else {
            for (int i = gaps.size() - 1; i >= 0; --i)
                m_rowModel->splice(gaps.at(i).oldPos, gaps.at(i).oldLen, gaps.at(i).newLen);
        }
    }

    ++m_revision;
    emit layoutChanged();
}

QVariantMap JustifiedLayout::row(int index) const
{
    QVariantMap map;
    if (index < 0 || index >= m_rows.size()) {
        map.insert(QStringLiteral("header"), true);
        map.insert(QStringLiteral("placeholder"), false);
        map.insert(QStringLiteral("group"), -1);
        map.insert(QStringLiteral("start"), 0);
        map.insert(QStringLiteral("count"), 0);
        map.insert(QStringLiteral("y"), 0);
        map.insert(QStringLiteral("h"), 0);
        map.insert(QStringLiteral("tileHeight"), 0);
        return map;
    }
    const Row &row = m_rows.at(index);
    map.insert(QStringLiteral("header"), row.kind == Kind::Header);
    map.insert(QStringLiteral("placeholder"), row.kind == Kind::Placeholder);
    map.insert(QStringLiteral("group"), row.group);
    map.insert(QStringLiteral("start"), row.start);
    map.insert(QStringLiteral("count"), row.count);
    map.insert(QStringLiteral("y"), row.y);
    map.insert(QStringLiteral("h"), row.h);
    map.insert(QStringLiteral("tileHeight"), row.tileHeight);
    QVariantList xs;
    QVariantList ws;
    QVariantList as;
    if (row.kind == Kind::Real) {
        const RealRow &real = m_real.at(row.real);
        for (int i = 0; i < real.count; ++i) {
            xs.append(real.xs.at(i));
            ws.append(real.ws.at(i));
            as.append(real.aspects.at(i));
        }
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
    if (row.kind == Kind::Real) {
        const RealRow &real = m_real.at(row.real);
        const int i = item - real.start;
        return QRectF(real.xs.at(i), row.y, real.ws.at(i), row.tileHeight);
    }
    const qreal w = qreal(m_width) / qMax(1, m_estimate);
    return QRectF((item - row.start) * w, row.y, w, row.tileHeight);
}

int JustifiedLayout::itemInRowAtX(int row, qreal x) const
{
    if (row < 0 || row >= m_rows.size() || m_rows.at(row).kind != Kind::Real)
        return -1;
    const RealRow &real = m_real.at(m_rows.at(row).real);
    for (int i = 0; i < real.count; ++i) {
        if (x >= real.xs.at(i) && x < real.xs.at(i) + real.ws.at(i))
            return real.start + i;
    }
    return -1;
}

int JustifiedLayout::itemAt(qreal x, qreal y) const
{
    const int r = rowAtY(y);
    if (r < 0 || m_rows.at(r).kind != Kind::Real
        || y >= m_rows.at(r).y + m_rows.at(r).tileHeight)
        return -1;
    return itemInRowAtX(r, x);
}

int JustifiedLayout::nearestInRow(int row, qreal centerX) const
{
    const Row &r = m_rows.at(row);
    if (r.kind != Kind::Real) {
        const qreal w = qreal(m_width) / qMax(1, r.count);
        return r.start + qBound(0, int(centerX / w), r.count - 1);
    }
    const RealRow &real = m_real.at(r.real);
    int best = real.start;
    qreal bestDistance = std::numeric_limits<qreal>::infinity();
    for (int i = 0; i < real.count; ++i) {
        const qreal x = real.xs.at(i);
        const qreal w = real.ws.at(i);
        if (centerX >= x && centerX < x + w)
            return real.start + i;
        const qreal distance = std::abs(x + w / 2.0 - centerX);
        if (distance < bestDistance) {
            bestDistance = distance;
            best = real.start + i;
        }
    }
    return best;
}

int JustifiedLayout::itemAbove(int item) const
{
    const int r = rowOfItem(item);
    if (r < 0)
        return -1;
    const QRectF rect = itemRect(item);
    const qreal center = rect.x() + rect.width() / 2.0;
    for (int i = r - 1; i >= 0; --i) {
        if (m_rows.at(i).kind != Kind::Header && m_rows.at(i).count > 0)
            return nearestInRow(i, center);
    }
    return -1;
}

int JustifiedLayout::itemBelow(int item) const
{
    const int r = rowOfItem(item);
    if (r < 0)
        return -1;
    const QRectF rect = itemRect(item);
    const qreal center = rect.x() + rect.width() / 2.0;
    for (int i = r + 1; i < m_rows.size(); ++i) {
        if (m_rows.at(i).kind != Kind::Header && m_rows.at(i).count > 0)
            return nearestInRow(i, center);
    }
    return -1;
}

QString JustifiedLayout::keyOf(int item) const
{
    const int r = rowOfItem(item);
    if (r >= 0 && m_rows.at(r).kind == Kind::Real) {
        const RealRow &real = m_real.at(m_rows.at(r).real);
        return real.keys.value(item - real.start);
    }
    return m_source && item >= 0 && item < m_count ? m_source->layoutKey(item) : QString();
}

qreal JustifiedLayout::anchorY() const
{
    const int item = itemOfKey(m_anchorKey);
    const int r = rowOfItem(item);
    return r < 0 ? -1 : m_rows.at(r).y + m_anchorDelta;
}

int JustifiedLayout::itemOfKey(const QString &key) const
{
    return m_source && !key.isEmpty() ? m_source->layoutRowOfKey(key) : -1;
}

} // namespace pv
