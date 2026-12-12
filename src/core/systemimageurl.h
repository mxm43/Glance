#pragma once

#include <QDateTime>
#include <QString>

namespace pv {

// URLs of the "system" image provider, which decodes the formats Qt has no
// image plugin for (HEIC/HEIF, AVIF, camera RAW) through the Windows codecs.
// Kept apart from the provider itself so the models can build these URLs without
// pulling in Qt Quick.
QString systemImageUrl(const QString &path, const QDateTime &modified);
// The file path stored in such a URL, empty when the URL is not one of ours.
QString systemImagePath(const QString &url);

} // namespace pv
