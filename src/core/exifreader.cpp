#include "exifreader.h"

#include "dimensionstore.h"
#include "formatregistry.h"
#include "wicdecoder.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QImageReader>
#include <QLocale>
#include <QtQml/qqmlengine.h>

namespace pv {

namespace {

QHash<QString, QString> friendlyExifNames()
{
    static const QHash<QString, QString> names = {
        { QStringLiteral("DateTimeOriginal"), QStringLiteral("拍摄时间") },
        { QStringLiteral("DateTimeDigitized"), QStringLiteral("数字化时间") },
        { QStringLiteral("Make"), QStringLiteral("相机制造商") },
        { QStringLiteral("Model"), QStringLiteral("相机型号") },
        { QStringLiteral("LensModel"), QStringLiteral("镜头") },
        { QStringLiteral("ExposureTime"), QStringLiteral("曝光时间") },
        { QStringLiteral("FNumber"), QStringLiteral("光圈") },
        { QStringLiteral("ISOSpeedRatings"), QStringLiteral("ISO") },
        { QStringLiteral("FocalLength"), QStringLiteral("焦距") },
        { QStringLiteral("Flash"), QStringLiteral("闪光灯") },
        { QStringLiteral("WhiteBalance"), QStringLiteral("白平衡") },
        { QStringLiteral("Orientation"), QStringLiteral("方向") },
        { QStringLiteral("Software"), QStringLiteral("软件") },
        { QStringLiteral("Artist"), QStringLiteral("作者") },
        { QStringLiteral("Copyright"), QStringLiteral("版权") },
        { QStringLiteral("Description"), QStringLiteral("描述") },
        { QStringLiteral("Comment"), QStringLiteral("注释") },
        { QStringLiteral("Title"), QStringLiteral("标题") },
        { QStringLiteral("Author"), QStringLiteral("作者") },
        { QStringLiteral("Subject"), QStringLiteral("主题") },
        { QStringLiteral("Rating"), QStringLiteral("评分") }
    };
    return names;
}

void addEntry(QVariantList &list, const QString &label, const QString &value)
{
    if (value.trimmed().isEmpty())
        return;
    QVariantMap map;
    map.insert(QStringLiteral("label"), label);
    map.insert(QStringLiteral("value"), value);
    list.append(map);
}

} // namespace

ExifReader::ExifReader(QObject *parent)
    : QObject(parent)
{
}

ExifReader *ExifReader::instance()
{
    static ExifReader *s_instance = new ExifReader;
    return s_instance;
}

ExifReader *ExifReader::create(QQmlEngine *, QJSEngine *)
{
    ExifReader *reader = instance();
    QQmlEngine::setObjectOwnership(reader, QQmlEngine::CppOwnership);
    return reader;
}

QSize ExifReader::orientedSize(const QString &path, bool video) const
{
    const QFileInfo info(path);
    QSize size;
    if (DimensionStore::instance()->lookup(path, info.lastModified(), &size) && !size.isEmpty())
        return size;
    if (video)
        return DimensionStore::probe(path, true);
    QImageReader reader(path);
    size = reader.size();
    if (!size.isValid())
        size = decodeWithWic(path, QSize(16, 16)).fullSize;
    return size;
}

QVariantMap ExifReader::summary(const QString &path) const
{
    QVariantMap map;
    const QFileInfo info(path);
    if (!info.exists())
        return map;

    const QLocale locale;
    map.insert(QStringLiteral("name"), info.fileName());
    map.insert(QStringLiteral("date"),
               locale.toString(info.lastModified(), QLocale::LongFormat));
    map.insert(QStringLiteral("size"), locale.formattedDataSize(info.size()));
    const bool video = !info.isDir() && FormatRegistry::kindForPath(path) == Kind::Video;
    const QSize size = info.isDir() ? QSize() : orientedSize(path, video);
    map.insert(QStringLiteral("dimensions"),
               size.isValid() ? QStringLiteral("%1 × %2").arg(size.width()).arg(size.height())
                              : QString());
    map.insert(QStringLiteral("isFolder"), info.isDir());
    return map;
}

QVariantMap ExifReader::info(const QString &path) const
{
    QVariantMap map;
    const QFileInfo info(path);
    if (!info.exists())
        return map;

    const QLocale locale;
    const bool folder = info.isDir();
    const bool video = !folder && FormatRegistry::kindForPath(path) == Kind::Video;
    map.insert(QStringLiteral("name"), info.fileName());
    map.insert(QStringLiteral("path"), QDir::toNativeSeparators(info.absoluteFilePath()));
    map.insert(QStringLiteral("folder"), QDir::toNativeSeparators(info.absolutePath()));
    map.insert(QStringLiteral("type"),
               folder ? QStringLiteral("文件夹")
                      : (info.suffix().toUpper() + QStringLiteral(" 文件")));
    map.insert(QStringLiteral("kind"),
               folder ? QStringLiteral("folder")
                      : (video ? QStringLiteral("video") : QStringLiteral("image")));
    map.insert(QStringLiteral("size"), locale.formattedDataSize(info.size()));
    if (info.birthTime().isValid()) {
        map.insert(QStringLiteral("created"),
                   locale.toString(info.birthTime(), QLocale::LongFormat));
    }
    map.insert(QStringLiteral("modified"),
               locale.toString(info.lastModified(), QLocale::LongFormat));

    const QSize size = folder ? QSize() : orientedSize(path, video);
    map.insert(QStringLiteral("dimensions"),
               size.isValid() ? QStringLiteral("%1 × %2").arg(size.width()).arg(size.height())
                              : QString());

    QVariantList tags;
    QVariantList exif;
    QStringList descriptions;
    QString taken;
    if (!folder && !video) {
        const QHash<QString, QString> names = friendlyExifNames();
        QImageReader reader(path);
        const QStringList keys = reader.textKeys();
        for (const QString &key : keys) {
            const QString value = reader.text(key).trimmed();
            if (value.isEmpty())
                continue;
            const QString label = names.value(key, key);
            if (label == QStringLiteral("评分") || label == QStringLiteral("主题")
                || label == QStringLiteral("标题") || label == QStringLiteral("作者")
                || label == QStringLiteral("版权")) {
                QVariantMap tag;
                tag.insert(QStringLiteral("label"), label);
                tag.insert(QStringLiteral("value"), value);
                tags.append(tag);
            } else if (label == QStringLiteral("描述") || label == QStringLiteral("注释")) {
                if (!descriptions.contains(value))
                    descriptions.append(value);
            } else {
                if (key == QLatin1String("DateTimeOriginal") && taken.isEmpty())
                    taken = value;
                if (key == QLatin1String("Orientation"))
                    continue; // already applied to the reported size
                QVariantMap entry;
                entry.insert(QStringLiteral("label"), label);
                entry.insert(QStringLiteral("value"), value);
                exif.append(entry);
            }
        }
    }
    map.insert(QStringLiteral("taken"), taken);
    map.insert(QStringLiteral("tags"), tags);
    map.insert(QStringLiteral("description"), descriptions.join(QLatin1Char('\n')));
    map.insert(QStringLiteral("exif"), exif);
    return map;
}

QVariantList ExifReader::details(const QString &path) const
{
    QVariantList list;
    const QFileInfo info(path);
    if (!info.exists())
        return list;

    const QLocale locale;
    addEntry(list, QStringLiteral("名称"), info.fileName());
    addEntry(list, QStringLiteral("位置"), info.absolutePath());
    addEntry(list, QStringLiteral("类型"),
             QFileInfo(path).suffix().toUpper() + QStringLiteral(" 文件"));
    addEntry(list, QStringLiteral("大小"), locale.formattedDataSize(info.size()));
    if (info.birthTime().isValid())
        addEntry(list, QStringLiteral("创建时间"),
                 locale.toString(info.birthTime(), QLocale::LongFormat));
    addEntry(list, QStringLiteral("修改时间"), locale.toString(info.lastModified(),
                                                            QLocale::LongFormat));

    const Kind kind = FormatRegistry::kindForPath(path);
    if (kind != Kind::Image)
        return list;

    QImageReader reader(path);
    QSize size = reader.size();
    if (!size.isValid()) {
        const WicDecodeResult probe = decodeWithWic(path, QSize(16, 16));
        size = probe.fullSize;
    }
    if (size.isValid())
        addEntry(list, QStringLiteral("尺寸"),
                 QStringLiteral("%1 × %2 像素").arg(size.width()).arg(size.height()));

    const QHash<QString, QString> names = friendlyExifNames();
    const QStringList keys = reader.textKeys();
    for (const QString &key : keys) {
        const QString label = names.value(key, key);
        addEntry(list, label, reader.text(key));
    }

    return list;
}

} // namespace pv
