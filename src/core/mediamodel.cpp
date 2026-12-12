#include "mediamodel.h"

#include "dimensionstore.h"
#include "formatregistry.h"
#include "justifiedlayout.h"
#include "platformutils.h"
#include "systemimageurl.h"
#include "thumbnailprovider.h"

#include <QDateTime>
#include <QFileInfo>
#include <QLocale>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <cstring>

namespace pv {

namespace {

const char *kKindImage = "image";
const char *kKindVideo = "video";
// More separate insertions than this become a model reset.
constexpr int kMaxInsertSegments = 64;

int compareKeys(const QByteArray &a, const QByteArray &b)
{
    const qsizetype n = qMin(a.size(), b.size());
    const int cmp = n > 0 ? std::memcmp(a.constData(), b.constData(), size_t(n)) : 0;
    if (cmp != 0)
        return cmp;
    return a.size() < b.size() ? -1 : (a.size() > b.size() ? 1 : 0);
}

} // namespace

MediaModel::MediaModel(QObject *parent)
    : QAbstractListModel(parent)
{
    m_aspectTimer = new QTimer(this);
    m_aspectTimer->setSingleShot(true);
    m_aspectTimer->setInterval(40);
    connect(m_aspectTimer, &QTimer::timeout, this, &MediaModel::aspectsChanged);

    // Scanned items are merged at most this often (the first batch at once).
    m_mergeTimer = new QTimer(this);
    m_mergeTimer->setSingleShot(true);
    m_mergeTimer->setInterval(250);
    connect(m_mergeTimer, &QTimer::timeout, this, [this]() {
        if (m_pending.isEmpty())
            return;
        flushPending();
        m_mergeTimer->start();
    });

    m_resortTimer = new QTimer(this);
    m_resortTimer->setSingleShot(true);
    m_resortTimer->setInterval(800);
    connect(m_resortTimer, &QTimer::timeout, this, [this]() {
        if (m_sortKey == QLatin1String("dimensions"))
            rebuild();
    });

    connect(DimensionStore::instance(), &DimensionStore::dimensionsReady, this,
            &MediaModel::applySizes);

    connect(DimensionStore::instance(), &DimensionStore::durationsReady, this,
            [this](const QHash<QString, qint64> &durations) {
                bool changed = false;
                for (auto it = durations.constBegin(); it != durations.constEnd(); ++it) {
                    const auto index = m_indexByPath.constFind(it.key());
                    if (index == m_indexByPath.constEnd())
                        continue;
                    MediaItem &item = m_all[*index];
                    if (item.durationMs != it.value()) {
                        item.durationMs = it.value();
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

                const auto indexIt = m_indexByPath.constFind(path);
                if (indexIt == m_indexByPath.constEnd())
                    return;

                MediaItem &item = m_all[*indexIt];
                // Video frames ignore rotation; keep a probed video size.
                const bool update = !dimensions.isEmpty() && item.dimensions != dimensions
                    && (item.kind != Kind::Video || item.dimensions.isEmpty());
                if (update) {
                    item.dimensions = dimensions;
                    DimensionStore::instance()->record(item.path, item.modified, dimensions);
                    scheduleAspectsChanged();
                    if (m_sortKey == QLatin1String("dimensions"))
                        m_resortTimer->start();
                }
                if (size != ThumbnailProvider::kGridSize)
                    return;

                const int row = rowOfPath(path);
                if (row < 0)
                    return;
                const QModelIndex modelIndex = index(row);
                emit dataChanged(modelIndex, modelIndex,
                                 { ThumbUrlRole, HasThumbRole, WidthRole, HeightRole,
                                   DimensionsTextRole });
            });
}

void MediaModel::applySizes(const QHash<QString, QSize> &sizes)
{
    bool changed = false;
    for (auto it = sizes.constBegin(); it != sizes.constEnd(); ++it) {
        const auto index = m_indexByPath.constFind(it.key());
        if (index != m_indexByPath.constEnd()) {
            MediaItem &item = m_all[*index];
            if (item.dimensions != it.value()) {
                item.dimensions = it.value();
                changed = true;
            }
            continue;
        }
        const auto pending = m_pendingByPath.constFind(it.key());
        if (pending != m_pendingByPath.constEnd())
            m_pending[*pending].dimensions = it.value();
    }
    if (!changed)
        return;
    scheduleAspectsChanged();
    if (m_sortKey == QLatin1String("dimensions"))
        m_resortTimer->start();
}

qreal MediaModel::layoutAspect(int row) const
{
    if (row < 0 || row >= m_visible.size())
        return 0;
    const MediaItem &item = m_all.at(m_visible.at(row));
    if (!item.dimensions.isValid())
        return 0;
    return JustifiedLayout::aspectFor(item.dimensions.width(), item.dimensions.height(),
                                      item.kind == Kind::Video);
}

void MediaModel::requestAspects(const QList<int> &rows)
{
    DimensionStore *store = DimensionStore::instance();
    QList<DimensionStore::Request> requests;
    QHash<QString, QSize> known;
    bool durations = false;
    for (int row : rows) {
        if (row < 0 || row >= m_visible.size())
            continue;
        MediaItem &item = m_all[m_visible.at(row)];
        if (item.dimensions.isValid())
            continue;
        QSize size;
        qint64 duration = 0;
        if (store->lookup(item.path, item.modified, &size, &duration)) {
            known.insert(item.path, size);
            if (duration > 0 && item.durationMs != duration) {
                item.durationMs = duration;
                durations = true;
            }
        } else
            requests.append({ item.path, item.modified, item.kind == Kind::Video });
    }
    store->request(requests, this, true);
    if (!known.isEmpty())
        applySizes(known);
    if (durations) {
        ++m_dataRevision;
        emit dataRevisionChanged();
    }
}

void MediaModel::scheduleAspectsChanged()
{
    if (!m_aspectTimer->isActive())
        m_aspectTimer->start();
}

int MediaModel::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid())
        return 0;
    return m_visible.size();
}

QVariant MediaModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_visible.size())
        return {};

    const MediaItem &item = m_all.at(m_visible.at(index.row()));

    switch (role) {
    case PathRole:
        return item.path;
    case FileUrlRole:
        return QUrl::fromLocalFile(item.path);
    case FileNameRole:
        return item.fileName;
    case BaseNameRole:
        return QFileInfo(item.fileName).completeBaseName();
    case SuffixRole:
        return item.suffix;
    case KindRole:
        return item.kind == Kind::Video ? QString::fromLatin1(kKindVideo)
                                        : QString::fromLatin1(kKindImage);
    case IsVideoRole:
        return item.kind == Kind::Video;
    case AnimatedRole:
        return item.animated;
    case SizeRole:
        return item.size;
    case SizeTextRole:
        return QLocale().formattedDataSize(item.size);
    case CreatedRole:
        return item.created;
    case CreatedTextRole:
        return item.created.isValid() ? QLocale().toString(item.created, QLocale::ShortFormat)
                                      : QString();
    case ModifiedRole:
        return item.modified;
    case ModifiedTextRole:
        return item.modified.isValid() ? QLocale().toString(item.modified, QLocale::ShortFormat)
                                       : QString();
    case WidthRole:
        return item.dimensions.width();
    case HeightRole:
        return item.dimensions.height();
    case DimensionsTextRole:
        if (item.dimensions.isEmpty())
            return QString();
        return QStringLiteral("%1 × %2")
            .arg(item.dimensions.width())
            .arg(item.dimensions.height());
    case ThumbUrlRole:
        return ThumbnailProvider::instance()->urlFor(item.path, item.suffix, item.modified,
                                                     ThumbnailProvider::kGridSize);
    case HasThumbRole:
        return !ThumbnailProvider::instance()
                    ->urlFor(item.path, item.suffix, item.modified, ThumbnailProvider::kGridSize)
                    .isEmpty();
    case DateGroupRole:
        return m_groupMode == QLatin1String("date") ? dateGroupFor(item) : QString();
    case SelectedRole:
        return m_selected.contains(item.path);
    default:
        return {};
    }
}

QHash<int, QByteArray> MediaModel::roleNames() const
{
    return {
        { PathRole, "path" },
        { FileUrlRole, "fileUrl" },
        { FileNameRole, "fileName" },
        { BaseNameRole, "baseName" },
        { SuffixRole, "suffix" },
        { KindRole, "kind" },
        { IsVideoRole, "isVideo" },
        { AnimatedRole, "animated" },
        { SizeRole, "fileSize" },
        { SizeTextRole, "sizeText" },
        { CreatedRole, "created" },
        { CreatedTextRole, "createdText" },
        { ModifiedRole, "modified" },
        { ModifiedTextRole, "modifiedText" },
        { WidthRole, "imageWidth" },
        { HeightRole, "imageHeight" },
        { DimensionsTextRole, "dimensionsText" },
        { ThumbUrlRole, "thumbUrl" },
        { HasThumbRole, "hasThumb" },
        { DateGroupRole, "dateGroup" },
        { SelectedRole, "selected" }
    };
}

void MediaModel::setSortKey(const QString &key)
{
    if (m_sortKey == key)
        return;
    m_sortKey = key;
    emit sortChanged();
    rebuild();
}

void MediaModel::setSortAscending(bool ascending)
{
    if (m_sortAscending == ascending)
        return;
    m_sortAscending = ascending;
    emit sortChanged();
    rebuild();
}

void MediaModel::setFilterText(const QString &text)
{
    const QString trimmed = text.trimmed();
    if (m_filterText == trimmed)
        return;
    m_filterText = trimmed;
    emit filterChanged();
    rebuild();
}

void MediaModel::setGroupByDate(bool enabled)
{
    setGroupMode(enabled ? QStringLiteral("date") : QStringLiteral("none"));
}

void MediaModel::setGroupMode(const QString &mode)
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
    // Grouping changes the order (group first, then the chosen sort key).
    rebuild();
}

void MediaModel::clear()
{
    DimensionStore::instance()->cancel(this);
    m_mergeTimer->stop();
    m_resortTimer->stop();
    beginResetModel();
    m_all.clear();
    m_visible.clear();
    m_indexByPath.clear();
    m_rowByPath.clear();
    m_rowsDirty = true;
    m_pending.clear();
    m_pendingByPath.clear();
    m_selected.clear();
    endResetModel();
    emit countChanged();
    emit selectionChanged();
    emit itemsChanged();
}

void MediaModel::prepare(MediaItem &item)
{
    if (item.nameKey.isEmpty())
        item.nameKey = naturalSortKey(item.fileName);
    if (!item.day.isValid())
        item.day = groupDay(item);
}

void MediaModel::appendItems(const MediaItemList &incoming)
{
    if (incoming.isEmpty())
        return;

    MediaItemList updates;
    for (const MediaItem &item : incoming) {
        if (m_indexByPath.contains(item.path)) {
            updates.append(item);
            continue;
        }
        const auto pending = m_pendingByPath.constFind(item.path);
        if (pending != m_pendingByPath.constEnd()) {
            m_pending[*pending] = item;
            continue;
        }
        m_pendingByPath.insert(item.path, m_pending.size());
        m_pending.append(item);
    }
    if (!updates.isEmpty())
        updateItems(updates);

    if (!m_pending.isEmpty() && !m_mergeTimer->isActive()) {
        flushPending();
        m_mergeTimer->start();
    }
}

void MediaModel::flushPending()
{
    if (m_pending.isEmpty())
        return;
    const MediaItemList items = std::move(m_pending);
    m_pending.clear();
    m_pendingByPath.clear();
    insertSorted(items);
}

void MediaModel::insertSorted(const MediaItemList &items)
{
    if (items.isEmpty())
        return;

    QVector<int> fresh;
    fresh.reserve(items.size());
    m_all.reserve(m_all.size() + items.size());
    for (MediaItem item : items) {
        prepare(item);
        const int index = m_all.size();
        m_indexByPath.insert(item.path, index);
        const bool visible = matchesFilter(item);
        m_all.append(std::move(item));
        if (visible)
            fresh.append(index);
    }
    if (m_sortKey == QLatin1String("dimensions"))
        requestAllSizes();
    if (fresh.isEmpty()) {
        emit itemsChanged();
        return;
    }

    std::sort(fresh.begin(), fresh.end(), [this](int a, int b) { return before(a, b); });
    m_rowsDirty = true;

    if (m_visible.isEmpty()) {
        beginInsertRows(QModelIndex(), 0, fresh.size() - 1);
        m_visible = std::move(fresh);
        endInsertRows();
    } else {
        QVector<int> merged;
        merged.reserve(m_visible.size() + fresh.size());
        std::merge(m_visible.cbegin(), m_visible.cend(), fresh.cbegin(), fresh.cend(),
                   std::back_inserter(merged), [this](int a, int b) { return before(a, b); });

        // New entries have the highest m_all indices.
        const int firstNew = m_all.size() - items.size();
        int segments = 0;
        for (int i = 0; i < merged.size(); ++i) {
            if (merged.at(i) >= firstNew && (i == 0 || merged.at(i - 1) < firstNew))
                ++segments;
        }
        if (segments > kMaxInsertSegments) {
            beginResetModel();
            m_visible = std::move(merged);
            endResetModel();
        } else {
            for (int i = 0; i < merged.size();) {
                if (merged.at(i) < firstNew) {
                    ++i;
                    continue;
                }
                int end = i;
                while (end < merged.size() && merged.at(end) >= firstNew)
                    ++end;
                beginInsertRows(QModelIndex(), i, end - 1);
                m_visible.insert(i, end - i, 0);
                for (int k = i; k < end; ++k)
                    m_visible[k] = merged.at(k);
                endInsertRows();
                i = end;
            }
        }
    }
    emit countChanged();
    emit itemsChanged();
}

void MediaModel::finishScan()
{
    m_mergeTimer->stop();
    flushPending();
    emit itemsChanged();
}

void MediaModel::updateItems(const MediaItemList &items)
{
    QVector<int> indices;
    MediaItemList replacements;
    for (const MediaItem &item : items) {
        const auto pending = m_pendingByPath.constFind(item.path);
        if (pending != m_pendingByPath.constEnd()) {
            m_pending[*pending] = item;
            continue;
        }
        const auto index = m_indexByPath.constFind(item.path);
        if (index == m_indexByPath.constEnd())
            continue;
        MediaItem replacement = item;
        const MediaItem &old = m_all.at(*index);
        if (replacement.dimensions.isEmpty() && old.modified == replacement.modified)
            replacement.dimensions = old.dimensions;
        indices.append(*index);
        replacements.append(replacement);
    }
    if (indices.isEmpty())
        return;
    // Re-inserting puts the entry where its new values sort.
    removeIndices(indices, true);
    insertSorted(replacements);
}

void MediaModel::removePaths(const QStringList &paths)
{
    if (paths.isEmpty())
        return;
    QVector<int> indices;
    bool pendingChanged = false;
    for (const QString &path : paths) {
        const auto index = m_indexByPath.constFind(path);
        if (index != m_indexByPath.constEnd())
            indices.append(*index);
        if (m_pendingByPath.contains(path))
            pendingChanged = true;
    }
    if (pendingChanged) {
        const QSet<QString> removed(paths.begin(), paths.end());
        MediaItemList kept;
        m_pendingByPath.clear();
        for (const MediaItem &item : std::as_const(m_pending)) {
            if (removed.contains(item.path))
                continue;
            m_pendingByPath.insert(item.path, kept.size());
            kept.append(item);
        }
        m_pending = std::move(kept);
    }
    if (!indices.isEmpty())
        removeIndices(indices, false);
}

void MediaModel::removeIndices(const QVector<int> &indices, bool keepSelection)
{
    QVector<bool> dead(m_all.size(), false);
    for (int index : indices)
        dead[index] = true;

    // Visible rows to remove, as runs from the end.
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

    bool selectionChanged = false;
    if (!keepSelection) {
        for (int index : indices)
            selectionChanged |= m_selected.remove(m_all.at(index).path);
    }

    // Compact m_all and renumber.
    QVector<int> renumber(m_all.size(), -1);
    MediaItemList remaining;
    remaining.reserve(m_all.size() - indices.size());
    for (int i = 0; i < m_all.size(); ++i) {
        if (dead.at(i))
            continue;
        renumber[i] = remaining.size();
        remaining.append(m_all.at(i));
    }

    auto applyCompaction = [&]() {
        m_all = std::move(remaining);
        m_indexByPath.clear();
        m_indexByPath.reserve(m_all.size());
        for (int i = 0; i < m_all.size(); ++i)
            m_indexByPath.insert(m_all.at(i).path, i);
        QVector<int> visible;
        visible.reserve(m_visible.size());
        for (int index : std::as_const(m_visible)) {
            if (renumber.at(index) >= 0)
                visible.append(renumber.at(index));
        }
        m_visible = std::move(visible);
        m_rowsDirty = true;
    };

    if (runs.size() > kMaxInsertSegments) {
        beginResetModel();
        applyCompaction();
        endResetModel();
    } else {
        // m_visible keeps referring to the old m_all while rows are removed.
        for (const Run &run : std::as_const(runs)) {
            beginRemoveRows(QModelIndex(), run.first, run.last);
            m_visible.remove(run.first, run.last - run.first + 1);
            m_rowsDirty = true;
            endRemoveRows();
        }
        applyCompaction();
    }

    if (!runs.isEmpty())
        emit countChanged();
    if (selectionChanged)
        emit this->selectionChanged();
    emit itemsChanged();
}

void MediaModel::rebuild()
{
    beginResetModel();
    m_visible.clear();
    m_visible.reserve(m_all.size());
    for (int i = 0; i < m_all.size(); ++i) {
        if (matchesFilter(m_all.at(i)))
            m_visible.append(i);
    }
    sortVisible();
    m_rowsDirty = true;
    endResetModel();
    emit countChanged();
    if (m_sortKey == QLatin1String("dimensions"))
        requestAllSizes();
}

void MediaModel::sortVisible()
{
    std::sort(m_visible.begin(), m_visible.end(), [this](int a, int b) { return before(a, b); });
}

void MediaModel::requestAllSizes()
{
    // Sorting by size needs every size; read them in the background.
    QList<DimensionStore::Request> requests;
    for (const MediaItem &item : std::as_const(m_all)) {
        if (!item.dimensions.isValid())
            requests.append({ item.path, item.modified, item.kind == Kind::Video });
    }
    if (!requests.isEmpty())
        DimensionStore::instance()->request(requests, this, false);
}

const QHash<QString, int> &MediaModel::rowIndex() const
{
    if (m_rowsDirty) {
        m_rowByPath.clear();
        m_rowByPath.reserve(m_visible.size());
        for (int row = 0; row < m_visible.size(); ++row)
            m_rowByPath.insert(m_all.at(m_visible.at(row)).path, row);
        m_rowsDirty = false;
    }
    return m_rowByPath;
}

bool MediaModel::before(int a, int b) const
{
    const MediaItem &x = m_all.at(a);
    const MediaItem &y = m_all.at(b);
    if (m_groupMode == QLatin1String("date")) {
        // Newest day first, unless the user explicitly sorts by date ascending.
        const bool oldestFirst = m_sortAscending
                                 && (m_sortKey == QLatin1String("created")
                                     || m_sortKey == QLatin1String("modified"));
        if (x.day != y.day) {
            if (!x.day.isValid() || !y.day.isValid())
                return x.day.isValid(); // unknown dates go last
            return oldestFirst ? x.day < y.day : x.day > y.day;
        }
    } else if (m_groupMode == QLatin1String("type")) {
        // Pictures first, videos after them, each part in the sort order.
        const int rankX = kindRank(x);
        const int rankY = kindRank(y);
        if (rankX != rankY)
            return rankX < rankY;
    }
    return lessThan(x, y);
}

bool MediaModel::matchesFilter(const MediaItem &item) const
{
    if (m_filterText.isEmpty())
        return true;
    return item.fileName.contains(m_filterText, Qt::CaseInsensitive);
}

bool MediaModel::lessThan(const MediaItem &a, const MediaItem &b) const
{
    auto ascending = [this](bool result) { return m_sortAscending ? result : !result; };

    if (m_sortKey == QLatin1String("created")) {
        if (a.created != b.created)
            return ascending(a.created < b.created);
    } else if (m_sortKey == QLatin1String("modified")) {
        if (a.modified != b.modified)
            return ascending(a.modified < b.modified);
    } else if (m_sortKey == QLatin1String("size")) {
        if (a.size != b.size)
            return ascending(a.size < b.size);
    } else if (m_sortKey == QLatin1String("type")) {
        if (a.suffix != b.suffix)
            return ascending(a.suffix < b.suffix);
    } else if (m_sortKey == QLatin1String("dimensions")) {
        auto area = [](const QSize &size) {
            return size.isEmpty() ? qint64(0) : qint64(size.width()) * size.height();
        };
        const qint64 areaA = area(a.dimensions);
        const qint64 areaB = area(b.dimensions);
        if (areaA != areaB)
            return ascending(areaA < areaB);
    }

    // Fall back to a natural file name comparison so equal keys stay stable.
    const int cmp = compareKeys(a.nameKey, b.nameKey);
    if (cmp != 0)
        return ascending(cmp < 0);
    return ascending(a.path < b.path);
}

QDate MediaModel::groupDay(const MediaItem &item)
{
    if (item.day.isValid())
        return item.day;
    const QDateTime date = item.created.isValid() ? item.created : item.modified;
    return date.isValid() ? date.date() : QDate();
}

QString MediaModel::dateGroupFor(const MediaItem &item) const
{
    const QDate day = groupDay(item);
    if (!day.isValid())
        return QStringLiteral("未知日期");

    const QDate today = QDate::currentDate();
    if (day == today)
        return QStringLiteral("今天");
    if (day == today.addDays(-1))
        return QStringLiteral("昨天");

    const QLocale locale;
    if (day.year() == today.year())
        return locale.toString(day, QStringLiteral("M月d日 dddd"));
    return locale.toString(day, QStringLiteral("yyyy年M月d日 dddd"));
}

QVariantMap MediaModel::entryAt(int row) const
{
    QVariantMap map;
    if (row < 0 || row >= m_visible.size())
        return map;

    const MediaItem &item = m_all.at(m_visible.at(row));
    map.insert(QStringLiteral("path"), item.path);
    map.insert(QStringLiteral("fileUrl"), QUrl::fromLocalFile(item.path));
    map.insert(QStringLiteral("fileName"), item.fileName);
    map.insert(QStringLiteral("suffix"), item.suffix);
    map.insert(QStringLiteral("kind"),
               item.kind == Kind::Video ? QString::fromLatin1(kKindVideo)
                                        : QString::fromLatin1(kKindImage));
    map.insert(QStringLiteral("isVideo"), item.kind == Kind::Video);
    map.insert(QStringLiteral("animated"), item.animated);
    map.insert(QStringLiteral("fileSize"), item.size);
    map.insert(QStringLiteral("sizeText"), QLocale().formattedDataSize(item.size));
    map.insert(QStringLiteral("created"), item.created);
    map.insert(QStringLiteral("modified"), item.modified);
    map.insert(QStringLiteral("durationMs"), item.durationMs);
    map.insert(QStringLiteral("width"), item.dimensions.width());
    map.insert(QStringLiteral("height"), item.dimensions.height());
    map.insert(QStringLiteral("thumbUrl"),
               ThumbnailProvider::instance()->urlFor(item.path, item.suffix, item.modified,
                                                     ThumbnailProvider::kGridSize));
    // Formats without a Qt image plugin only decode through the system codecs,
    // so the viewer must not load them from a file:// URL.
    map.insert(QStringLiteral("usesSystemDecoder"),
               FormatRegistry::needsSystemDecoder(item.suffix));
    map.insert(QStringLiteral("viewUrl"),
               FormatRegistry::needsSystemDecoder(item.suffix)
                   ? systemImageUrl(item.path, item.modified)
                   : QUrl::fromLocalFile(item.path).toString());
    return map;
}

QString MediaModel::pathAt(int row) const
{
    if (row < 0 || row >= m_visible.size())
        return QString();
    return m_all.at(m_visible.at(row)).path;
}

int MediaModel::rowOfPath(const QString &path) const
{
    return rowIndex().value(path, -1);
}

QString MediaModel::thumbUrlAt(int row, int size, bool generate) const
{
    if (row < 0 || row >= m_visible.size())
        return QString();
    const MediaItem &item = m_all.at(m_visible.at(row));
    return ThumbnailProvider::instance()->urlFor(item.path, item.suffix, item.modified, size,
                                                 generate);
}

QList<qreal> MediaModel::aspectRatios() const
{
    QList<qreal> result;
    result.reserve(m_visible.size());
    for (int index : m_visible) {
        const MediaItem &item = m_all.at(index);
        result.append(JustifiedLayout::aspectFor(item.dimensions.width(), item.dimensions.height(),
                                                 item.kind == Kind::Video));
    }
    return result;
}

QString MediaModel::groupLabelAt(int row) const
{
    if (!grouped() || row < 0 || row >= m_visible.size())
        return QString();
    if (m_groupMode == QLatin1String("type"))
        return kindLabel(m_all.at(m_visible.at(row)));
    return dateGroupFor(m_all.at(m_visible.at(row)));
}

QVariantList MediaModel::groupLayout() const
{
    QVariantList groups;
    if (!grouped() || m_visible.isEmpty())
        return groups;

    if (m_groupMode == QLatin1String("type")) {
        int start = 0;
        int rank = kindRank(m_all.at(m_visible.at(0)));
        auto flush = [&](int end) {
            QVariantMap group;
            group.insert(QStringLiteral("label"), kindLabel(m_all.at(m_visible.at(start))));
            group.insert(QStringLiteral("start"), start);
            group.insert(QStringLiteral("count"), end - start);
            group.insert(QStringLiteral("year"), 0);
            group.insert(QStringLiteral("month"), 0);
            groups.append(group);
        };
        for (int row = 1; row < m_visible.size(); ++row) {
            const int current = kindRank(m_all.at(m_visible.at(row)));
            if (current != rank) {
                flush(row);
                start = row;
                rank = current;
            }
        }
        flush(m_visible.size());
        return groups;
    }

    int start = 0;
    QDate day = groupDay(m_all.at(m_visible.at(0)));
    auto flush = [&](int end) {
        QVariantMap group;
        group.insert(QStringLiteral("label"), dateGroupFor(m_all.at(m_visible.at(start))));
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
        const QDate current = groupDay(m_all.at(m_visible.at(row)));
        if (current != day) {
            flush(row);
            start = row;
            day = current;
        }
    }
    flush(m_visible.size());
    return groups;
}

int MediaModel::kindRank(const MediaItem &item)
{
    return item.kind == Kind::Video ? 1 : 0;
}

QString MediaModel::kindLabel(const MediaItem &item)
{
    return item.kind == Kind::Video ? QStringLiteral("视频") : QStringLiteral("图片");
}

int MediaModel::nextVideoRow(int from) const
{
    for (int row = qMax(0, from + 1); row < m_visible.size(); ++row) {
        if (m_all.at(m_visible.at(row)).kind == Kind::Video)
            return row;
    }
    return -1;
}

bool MediaModel::isRowSelected(int row) const
{
    if (row < 0 || row >= m_visible.size())
        return false;
    return m_selected.contains(m_all.at(m_visible.at(row)).path);
}

void MediaModel::selectRow(int row)
{
    if (row < 0 || row >= m_visible.size())
        return;
    const QString path = m_all.at(m_visible.at(row)).path;
    if (m_selected.size() == 1 && m_selected.contains(path))
        return;
    m_selected.clear();
    m_selected.insert(path);
    emit dataChanged(index(0), index(m_visible.size() - 1), { SelectedRole });
    emit selectionChanged();
}

void MediaModel::toggleRow(int row)
{
    if (row < 0 || row >= m_visible.size())
        return;
    const QString path = m_all.at(m_visible.at(row)).path;
    if (m_selected.contains(path))
        m_selected.remove(path);
    else
        m_selected.insert(path);
    const QModelIndex idx = index(row);
    emit dataChanged(idx, idx, { SelectedRole });
    emit selectionChanged();
}

void MediaModel::selectRange(int from, int to)
{
    if (m_visible.isEmpty())
        return;
    const int lo = qBound(0, qMin(from, to), m_visible.size() - 1);
    const int hi = qBound(0, qMax(from, to), m_visible.size() - 1);
    for (int row = lo; row <= hi; ++row)
        m_selected.insert(m_all.at(m_visible.at(row)).path);
    emit dataChanged(index(lo), index(hi), { SelectedRole });
    emit selectionChanged();
}

void MediaModel::clearSelection()
{
    if (m_selected.isEmpty())
        return;
    m_selected.clear();
    emit dataChanged(index(0), index(m_visible.size() - 1), { SelectedRole });
    emit selectionChanged();
}

void MediaModel::selectAll()
{
    if (m_visible.isEmpty())
        return;
    for (int row = 0; row < m_visible.size(); ++row)
        m_selected.insert(m_all.at(m_visible.at(row)).path);
    emit dataChanged(index(0), index(m_visible.size() - 1), { SelectedRole });
    emit selectionChanged();
}

QStringList MediaModel::selectedPaths() const
{
    QStringList paths(m_selected.begin(), m_selected.end());
    return paths;
}

} // namespace pv
