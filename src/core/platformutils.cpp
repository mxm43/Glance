#include "platformutils.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

#include <windows.h>

namespace pv {

QByteArray naturalSortKey(const QString &name)
{
    if (name.isEmpty())
        return QByteArray();
    const DWORD flags = LCMAP_SORTKEY | LINGUISTIC_IGNORECASE | SORT_DIGITSASNUMBERS;
    const auto *text = reinterpret_cast<LPCWSTR>(name.utf16());
    const int length = int(name.size());
    QByteArray key(length * 4 + 32, Qt::Uninitialized);
    int written = LCMapStringEx(LOCALE_NAME_USER_DEFAULT, flags, text, length,
                                reinterpret_cast<LPWSTR>(key.data()), int(key.size()), nullptr,
                                nullptr, 0);
    if (written == 0) {
        const int needed = LCMapStringEx(LOCALE_NAME_USER_DEFAULT, flags, text, length, nullptr,
                                         0, nullptr, nullptr, 0);
        if (needed <= 0)
            return name.toLower().toUtf8();
        key.resize(needed);
        written = LCMapStringEx(LOCALE_NAME_USER_DEFAULT, flags, text, length,
                                reinterpret_cast<LPWSTR>(key.data()), int(key.size()), nullptr,
                                nullptr, 0);
        if (written == 0)
            return name.toLower().toUtf8();
    }
    key.resize(written);
    return key;
}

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
