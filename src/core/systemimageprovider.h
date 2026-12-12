#pragma once

#include <QDateTime>
#include <QImage>
#include <QQuickImageProvider>
#include <QSize>
#include <QString>

namespace pv {

// Decodes images for the full screen viewer. Qt's own image plugins cover the
// common formats, but HEIC/HEIF, AVIF and camera RAW are only decodable through
// the Windows codecs (WIC), which QQuickImage cannot reach on its own: a plain
// file:// source fails with "Image.Error" and the viewer shows nothing. Formats
// without a Qt plugin are therefore loaded through this provider instead.
class SystemImageProvider : public QQuickImageProvider
{
public:
    SystemImageProvider();

    QImage requestImage(const QString &id, QSize *size, const QSize &requestedSize) override;
};

} // namespace pv
