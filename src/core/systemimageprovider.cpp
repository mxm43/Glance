#include "systemimageprovider.h"

#include "systemimageurl.h"
#include "wicdecoder.h"

#include <QFileInfo>
#include <QImageReader>

namespace pv {

namespace {

// Qt first: it knows about orientation and scaled decodes for the formats it
// ships plugins for. Everything else (HEIC/HEIF, AVIF, camera RAW) goes to the
// system codecs.
QImage decodeForViewer(const QString &path, const QSize &requestedSize)
{
    QImageReader reader(path);
    reader.setAutoTransform(true);
    if (reader.canRead()) {
        if (requestedSize.isValid()) {
            const QSize sourceSize = reader.size();
            if (sourceSize.isValid()
                && (sourceSize.width() > requestedSize.width()
                    || sourceSize.height() > requestedSize.height())) {
                reader.setScaledSize(sourceSize.scaled(requestedSize, Qt::KeepAspectRatio));
            }
        }
        const QImage image = reader.read();
        if (!image.isNull())
            return image;
    }
    return decodeWithWic(path, requestedSize).image;
}

} // namespace

SystemImageProvider::SystemImageProvider()
    : QQuickImageProvider(QQuickImageProvider::Image)
{
}

QImage SystemImageProvider::requestImage(const QString &id, QSize *size,
                                         const QSize &requestedSize)
{
    // Called on the pixmap reader thread: nothing here touches shared state.
    const QString path = systemImagePath(QStringLiteral("image://system/") + id);
    QImage image;
    if (!path.isEmpty() && QFileInfo(path).exists())
        image = decodeForViewer(path, requestedSize);

    if (size)
        *size = image.size();
    return image;
}

} // namespace pv
