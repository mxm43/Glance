#include "platformutils.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

namespace pv {

bool isPortable()
{
    static const bool portable = []() {
        const QDir dir(QCoreApplication::applicationDirPath());
        return QFileInfo::exists(dir.filePath(QStringLiteral("portable.txt")));
    }();
    return portable;
}

QString dataDirectory()
{
    static const QString directory = []() {
        QString path;
        const QByteArray override = qgetenv("PICVIEWER_DATA_DIR");
        if (!override.isEmpty()) {
            path = QFileInfo(QString::fromLocal8Bit(override)).absoluteFilePath();
        } else if (isPortable()) {
            path = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("data"));
        } else {
            path = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
        }
        QDir().mkpath(path);
        return path;
    }();
    return directory;
}

QString localPath(const QUrl &url)
{
    if (url.isEmpty())
        return QString();
    return url.isLocalFile() ? url.toLocalFile() : url.toString();
}

} // namespace pv
