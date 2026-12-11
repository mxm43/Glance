#include "mediamodel.h"

#include "dimensionstore.h"
#include "justifiedlayout.h"
#include "thumbnailprovider.h"

#include <QDateTime>
#include <QFileInfo>
#include <QLocale>
#include <QTimer>
#include <QUrl>

#include <algorithm>

namespace pv {

namespace {

const char *kKindImage = "image";
const char *kKindVideo = "video";

} // namespace

MediaModel::MediaModel(QObject *parent)
    : QAbstractListModel(parent)
{
    m_collator.setNumericMode(true);
    m_collator.setCaseSensitivity(Qt::CaseInsensitive);
    m_collator.setIgnorePunctuation(false);

    m_aspectTimer = new QTimer(this);
    m_aspectTimer->setSingleShot(true);
    m_aspectTimer->setInterval(120);
    connect(m_aspectTimer, &QTimer::timeout, this, &MediaModel::aspectsChanged);

    connect(DimensionStore::instance(), &DimensionStore::dimensionsReady, this,
            [this](const QHash<QString, QSize> &sizes) {
                bool changed = false;
                for (MediaItem &item : m_all) {
                    const auto it = sizes.constFind(item.path);
                    if (it != sizes.constEnd() && item.dimensions != *it) {
                        item.dimensions = *it;
                        changed = true;
                    }
                }
                if (changed)
                    scheduleAspectsChanged();
            });

    connect(DimensionStore::instance(), &DimensionStore::durationsReady, this,
            [this](const QHash<QString, qint64> &durations) {
                bool changed = false;
                for (MediaItem &item : m_all) {
                    const auto it = durations.constFind(item.path);
                    if (it != durations.constEnd() && item.durationMs != *it) {
                        item.durationMs = *it;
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

                const auto rowIt = m_rowByPath.constFind(path);
                if (rowIt == m_rowByPath.constEnd())
                    return;

                const int row = *rowIt;
                const int allIndex = m_visible.at(row);
                MediaItem &item = m_all[allIndex];
                // Video frames ignore rotation; keep a probed video size.
                const bool update = dimensions.isValid() && item.dimensions != dimensions
                    && (item.kind != Kind::Video || !item.dimensions.isValid());
                if (update) {
                    item.dimensions = dimensions;
                    DimensionStore::instance()->record(item.path, item.modified, dimensions);
                    scheduleAspectsChanged();
                }
                if (size != ThumbnailProvider::kGridSize)
                    return;

                const QModelIndex modelIndex = index(row);
                emit dataChanged(modelIndex, modelIndex,
                                 { ThumbUrlRole, HasThumbRole, WidthRole, HeightRole,
                                   DimensionsTextRole });
            });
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
        if (!item.dimensions.isValid())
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
        return m_groupByDate ? dateGroupFor(item) : QString();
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
    if (m_groupByDate == enabled)
        return;
    m_groupByDate = enabled;
    emit groupByDateChanged();
    // Grouping changes the order (date first, then the chosen sort key).
    rebuild();
}

void MediaModel::clear()
{
    DimensionStore::instance()->cancel(this);
    beginResetModel();
    m_all.clear();
    m_visible.clear();
    m_rowByPath.clear();
    m_selected.clear();
    endResetModel();
    emit countChanged();
    emit selectionChanged();
    emit itemsChanged();
}

void MediaModel::appendItems(const MediaItemList &incoming)
{
    if (incoming.isEmpty())
        return;

    // Fill in sizes known from earlier runs; probe the rest in the background.
    MediaItemList items = incoming;
    QList<DimensionStore::Request> probes;
    DimensionStore *store = DimensionStore::instance();
    for (MediaItem &item : items) {
        if (item.dimensions.isValid())
            continue;
        QSize size;
        qint64 duration = 0;
        if (store->lookup(item.path, item.modified, &size, &duration)) {
            item.dimensions = size;
            item.durationMs = duration;
        } else {
            probes.append({ item.path, item.modified, item.kind == Kind::Video });
        }
    }
    if (!probes.isEmpty())
        store->request(probes, this);

    int matching = 0;
    if (m_filterText.isEmpty()) {
        matching = items.size();
    } else {
        for (const MediaItem &item : items) {
            if (matchesFilter(item))
                ++matching;
        }
    }

    if (matching == 0) {
        m_all.reserve(m_all.size() + items.size());
        for (const MediaItem &item : items)
            m_all.append(item);
        return;
    }

    const int firstRow = m_visible.size();
    beginInsertRows(QModelIndex(), firstRow, firstRow + matching - 1);

    m_all.reserve(m_all.size() + items.size());
    for (const MediaItem &item : items) {
        const int allIndex = m_all.size();
        m_all.append(item);
        if (matchesFilter(item)) {
            m_rowByPath.insert(item.path, m_visible.size());
            m_visible.append(allIndex);
        }
    }

    endInsertRows();
    emit countChanged();
    emit itemsChanged();
}

void MediaModel::finishScan()
{
    rebuild();
    emit itemsChanged();
}

void MediaModel::removePaths(const QStringList &paths)
{
    if (paths.isEmpty())
        return;
    const QSet<QString> removed(paths.begin(), paths.end());

    MediaItemList remaining;
    remaining.reserve(m_all.size());
    for (const MediaItem &item : m_all) {
        if (!removed.contains(item.path))
            remaining.append(item);
    }
    if (remaining.size() == m_all.size())
        return;

    beginResetModel();
    m_all = std::move(remaining);
    for (const QString &path : paths)
        m_selected.remove(path);
    rebuildRowIndex();
    endResetModel();
    emit countChanged();
    emit selectionChanged();
    emit itemsChanged();
}

void MediaModel::rebuild()
{
    beginResetModel();
    rebuildRowIndex();
    endResetModel();
    emit countChanged();
}

void MediaModel::rebuildRowIndex()
{
    m_visible.clear();
    m_visible.reserve(m_all.size());
    for (int i = 0; i < m_all.size(); ++i) {
        if (matchesFilter(m_all.at(i)))
            m_visible.append(i);
    }

    if (m_visible.size() > 1) {
        if (m_groupByDate) {
            // Newest day first, unless the user explicitly sorts by date ascending.
            const bool oldestFirst = m_sortAscending
                                     && (m_sortKey == QLatin1String("created")
                                         || m_sortKey == QLatin1String("modified"));
            QVector<QDate> days(m_all.size());
            for (int index : std::as_const(m_visible))
                days[index] = groupDay(m_all.at(index));
            std::stable_sort(m_visible.begin(), m_visible.end(),
                             [this, &days, oldestFirst](int a, int b) {
                const QDate &da = days.at(a);
                const QDate &db = days.at(b);
                if (da != db) {
                    if (!da.isValid() || !db.isValid())
                        return da.isValid(); // unknown dates go last
                    return oldestFirst ? da < db : da > db;
                }
                return lessThan(m_all.at(a), m_all.at(b));
            });
        } else {
            std::stable_sort(m_visible.begin(), m_visible.end(), [this](int a, int b) {
                return lessThan(m_all.at(a), m_all.at(b));
            });
        }
    }

    m_rowByPath.clear();
    m_rowByPath.reserve(m_visible.size());
    for (int row = 0; row < m_visible.size(); ++row)
        m_rowByPath.insert(m_all.at(m_visible.at(row)).path, row);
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
        const qint64 areaA = qint64(a.dimensions.width()) * a.dimensions.height();
        const qint64 areaB = qint64(b.dimensions.width()) * b.dimensions.height();
        if (areaA != areaB)
            return ascending(areaA < areaB);
    }

    // Fall back to a natural file name comparison so equal keys stay stable.
    const int cmp = m_collator.compare(a.fileName, b.fileName);
    if (cmp != 0)
        return ascending(cmp < 0);
    return ascending(a.path < b.path);
}

QDate MediaModel::groupDay(const MediaItem &item)
{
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
    return m_rowByPath.value(path, -1);
}

QString MediaModel::thumbUrlAt(int row, int size) const
{
    if (row < 0 || row >= m_visible.size())
        return QString();
    const MediaItem &item = m_all.at(m_visible.at(row));
    return ThumbnailProvider::instance()->urlFor(item.path, item.suffix, item.modified, size);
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
    if (!m_groupByDate || row < 0 || row >= m_visible.size())
        return QString();
    return dateGroupFor(m_all.at(m_visible.at(row)));
}

QVariantList MediaModel::groupLayout() const
{
    QVariantList groups;
    if (!m_groupByDate || m_visible.isEmpty())
        return groups;

    int start = 0;
    QDate day = groupDay(m_all.at(m_visible.at(0)));
    auto flush = [&](int end) {
        QVariantMap group;
        group.insert(QStringLiteral("label"), dateGroupFor(m_all.at(m_visible.at(start))));
        group.insert(QStringLiteral("start"), start);
        group.insert(QStringLiteral("count"), end - start);
        group.insert(QStringLiteral("year"), day.isValid() ? day.year() : 0);
        group.insert(QStringLiteral("month"), day.isValid() ? day.month() : 0);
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
