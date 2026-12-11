#pragma once

#include <QImage>
#include <QSize>
#include <QString>

namespace pv {

struct WicDecodeResult
{
    QImage image;
    QSize fullSize; // intrinsic size of the decoded frame (before scaling)
};

// Decodes formats handled by the Windows Imaging Component (HEIC/HEIF, AVIF,
// camera RAW when a codec is installed, ...). Returns an empty image on failure.
WicDecodeResult decodeWithWic(const QString &path, const QSize &maxSize);

// Reads only the header: the displayed size with EXIF orientation applied.
QSize probeSizeWithWic(const QString &path);

} // namespace pv
