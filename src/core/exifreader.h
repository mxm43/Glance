#pragma once

#include <QObject>
#include <QSize>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

class QQmlEngine;
class QJSEngine;

namespace pv {

// Collects file metadata and embedded EXIF/XMP fields for the info panel.
class ExifReader : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

public:
    static ExifReader *instance();
    static ExifReader *create(QQmlEngine *engine, QJSEngine *jsEngine);

    Q_INVOKABLE QVariantList details(const QString &path) const;
    // Compact subset for the hover popup on a thumbnail.
    Q_INVOKABLE QVariantMap summary(const QString &path) const;
    // Structured metadata for the detail pane: basic fields, tags, description
    // and the remaining EXIF entries.
    Q_INVOKABLE QVariantMap info(const QString &path) const;

private:
    explicit ExifReader(QObject *parent = nullptr);

    // Pixel size with EXIF/video rotation applied, from the cache when known.
    QSize orientedSize(const QString &path, bool video) const;
};

} // namespace pv
