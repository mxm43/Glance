#pragma once

#include <QString>
#include <QUrl>

namespace pv {

// Root directory for the favorites database and the thumbnail cache. In
// portable mode (a "portable.txt" file next to the executable) data lives in
// "<exe>/data", otherwise under %LOCALAPPDATA%/PicViewer.
QString dataDirectory();

bool isPortable();

// Converts a QML url to a local path, accepting plain paths as well.
QString localPath(const QUrl &url);

} // namespace pv
