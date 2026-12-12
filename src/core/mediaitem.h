#pragma once

#include "formatregistry.h"

#include <QDateTime>
#include <QMetaType>
#include <QSize>
#include <QString>
#include <QVector>

namespace pv {

struct MediaItem
{
    QString path;          // absolute path
    QString fileName;
    QString suffix;        // lower case, without dot
    Kind kind = Kind::Unknown;
    bool animated = false;
    qint64 size = 0;
    QDateTime created;     // file creation time (fallback: modification time)
    QDateTime modified;
    QDate day;             // local date of `created`, for date groups
    QByteArray nameKey;    // naturalSortKey(fileName)
    QSize dimensions;      // filled lazily; (0, 0) when the file cannot be read
    qint64 durationMs = 0; // videos only, filled by the probe

    bool isValid() const { return !path.isEmpty() && kind != Kind::Unknown; }
};

using MediaItemList = QVector<MediaItem>;

} // namespace pv

Q_DECLARE_METATYPE(pv::MediaItem)
Q_DECLARE_METATYPE(pv::MediaItemList)
