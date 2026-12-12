#include "formatregistry.h"

#include <QFileInfo>
#include <QSet>

namespace pv {

namespace {

const QStringList kImageSuffixes = {
    QStringLiteral("jpg"),   QStringLiteral("jpeg"), QStringLiteral("jpe"),
    QStringLiteral("jfif"),  QStringLiteral("png"),  QStringLiteral("apng"),
    QStringLiteral("bmp"),   QStringLiteral("dib"),  QStringLiteral("gif"),
    QStringLiteral("webp"),  QStringLiteral("tif"),  QStringLiteral("tiff"),
    QStringLiteral("ico"),   QStringLiteral("cur"),  QStringLiteral("svg"),
    QStringLiteral("svgz"),  QStringLiteral("heic"), QStringLiteral("heif"),
    QStringLiteral("hif"),   QStringLiteral("avif"), QStringLiteral("jxl"),
    QStringLiteral("tga"),   QStringLiteral("wbmp"), QStringLiteral("pbm"),
    QStringLiteral("pgm"),   QStringLiteral("ppm"),  QStringLiteral("xbm"),
    QStringLiteral("xpm"),   QStringLiteral("dds"),
    // Camera RAW formats (decoded through WIC when a codec is installed).
    QStringLiteral("cr2"),   QStringLiteral("cr3"),  QStringLiteral("nef"),
    QStringLiteral("nrw"),   QStringLiteral("arw"),  QStringLiteral("srf"),
    QStringLiteral("sr2"),   QStringLiteral("dng"),  QStringLiteral("orf"),
    QStringLiteral("rw2"),   QStringLiteral("raf"),  QStringLiteral("pef"),
    QStringLiteral("srw"),   QStringLiteral("x3f"),  QStringLiteral("3fr"),
    QStringLiteral("erf"),   QStringLiteral("kdc"),  QStringLiteral("mef"),
    QStringLiteral("mos"),   QStringLiteral("mrw"),  QStringLiteral("iiq"),
    QStringLiteral("rwl")
};

const QStringList kVideoSuffixes = {
    QStringLiteral("mp4"),  QStringLiteral("m4v"),  QStringLiteral("mov"),
    QStringLiteral("mkv"),  QStringLiteral("webm"), QStringLiteral("avi"),
    QStringLiteral("wmv"),  QStringLiteral("asf"),  QStringLiteral("flv"),
    QStringLiteral("f4v"),  QStringLiteral("mpg"),  QStringLiteral("mpeg"),
    QStringLiteral("m2ts"), QStringLiteral("mts"),  QStringLiteral("ts"),
    QStringLiteral("3gp"),  QStringLiteral("3g2"),  QStringLiteral("ogv"),
    QStringLiteral("vob"),  QStringLiteral("divx")
};

const QStringList kAnimatedSuffixes = {
    QStringLiteral("gif"),
    QStringLiteral("webp"),
    QStringLiteral("apng")
};

} // namespace

const QStringList &FormatRegistry::imageSuffixes()
{
    return kImageSuffixes;
}

const QStringList &FormatRegistry::videoSuffixes()
{
    return kVideoSuffixes;
}

const QStringList &FormatRegistry::animatedSuffixes()
{
    return kAnimatedSuffixes;
}

Kind FormatRegistry::kindForSuffix(const QString &suffix)
{
    if (suffix.isEmpty())
        return Kind::Unknown;
    const QString s = suffix.toLower();
    if (kVideoSuffixes.contains(s))
        return Kind::Video;
    if (kImageSuffixes.contains(s))
        return Kind::Image;
    return Kind::Unknown;
}

Kind FormatRegistry::kindForPath(const QString &path)
{
    return kindForSuffix(QFileInfo(path).suffix());
}

bool FormatRegistry::needsSystemDecoder(const QString &suffix)
{
    // Formats Qt ships no image plugin for on Windows: HEIC/HEIF, AVIF, JPEG XL
    // and the camera RAW files. They only decode through the system codecs
    // (WIC), so the viewer loads them through the system image provider instead
    // of a plain file URL.
    static const QSet<QString> suffixes = {
        QStringLiteral("heic"), QStringLiteral("heif"), QStringLiteral("hif"),
        QStringLiteral("avif"), QStringLiteral("jxl"),
        QStringLiteral("cr2"),  QStringLiteral("cr3"),  QStringLiteral("nef"),
        QStringLiteral("nrw"),  QStringLiteral("arw"),  QStringLiteral("srf"),
        QStringLiteral("sr2"),  QStringLiteral("dng"),  QStringLiteral("orf"),
        QStringLiteral("rw2"),  QStringLiteral("raf"),  QStringLiteral("pef"),
        QStringLiteral("srw"),  QStringLiteral("x3f"),  QStringLiteral("3fr"),
        QStringLiteral("erf"),  QStringLiteral("kdc"),  QStringLiteral("mef"),
        QStringLiteral("mos"),  QStringLiteral("mrw"),  QStringLiteral("iiq"),
        QStringLiteral("rwl")
    };
    return suffixes.contains(suffix.toLower());
}

bool FormatRegistry::isAnimatedSuffix(const QString &suffix)
{
    // Only formats that can actually carry animation are flagged. Animated PNGs
    // reuse the PNG extension; they are detected while decoding instead.
    return animatedSuffixes().contains(suffix.toLower());
}

QStringList FormatRegistry::allMediaPatterns()
{
    QStringList patterns;
    const auto &images = imageSuffixes();
    const auto &videos = videoSuffixes();
    patterns.reserve(images.size() + videos.size());
    for (const QString &s : images)
        patterns << QStringLiteral("*.") + s;
    for (const QString &s : videos)
        patterns << QStringLiteral("*.") + s;
    return patterns;
}

QStringList FormatRegistry::imagePatterns()
{
    QStringList patterns;
    const auto &images = imageSuffixes();
    patterns.reserve(images.size());
    for (const QString &s : images)
        patterns << QStringLiteral("*.") + s;
    return patterns;
}

QStringList FormatRegistry::videoPatterns()
{
    QStringList patterns;
    const auto &videos = videoSuffixes();
    patterns.reserve(videos.size());
    for (const QString &s : videos)
        patterns << QStringLiteral("*.") + s;
    return patterns;
}

} // namespace pv
