#pragma once

#include <QString>
#include <QStringList>

namespace pv {

enum class Kind {
    Unknown = 0,
    Image,
    Video
};

// Central registry of file extensions the browser can display. Extensions are
// lower case and never include the leading dot.
class FormatRegistry
{
public:
    static const QStringList &imageSuffixes();
    static const QStringList &videoSuffixes();
    static const QStringList &animatedSuffixes();

    static Kind kindForSuffix(const QString &suffix);
    static Kind kindForPath(const QString &path);
    static bool isAnimatedSuffix(const QString &suffix);
    // True for formats Qt has no image plugin for: they need the Windows codecs.
    static bool needsSystemDecoder(const QString &suffix);

    // Name filters suitable for a file dialog, e.g. "*.jpg".
    static QStringList allMediaPatterns();
    static QStringList imagePatterns();
    static QStringList videoPatterns();
};

} // namespace pv
