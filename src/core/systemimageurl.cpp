#include "systemimageurl.h"

namespace pv {

namespace {

const char *kPrefix = "image://system/";

// Path and modification time travel in the URL so a cached pixmap belongs to one
// version of the file. base64url keeps the id free of characters that would need
// escaping (paths carry spaces, non-ASCII names and so on).
QByteArray encodeValue(const QString &path, const QDateTime &modified)
{
    const QString value = path + QLatin1Char('\n')
                          + QString::number(modified.toMSecsSinceEpoch());
    return value.toUtf8().toBase64(QByteArray::Base64UrlEncoding
                                   | QByteArray::OmitTrailingEquals);
}

QString pathFromId(const QString &id)
{
    const QByteArray decoded = QByteArray::fromBase64(id.toLatin1(),
                                                     QByteArray::Base64UrlEncoding);
    return QString::fromUtf8(decoded).section(QLatin1Char('\n'), 0, 0);
}

} // namespace

QString systemImageUrl(const QString &path, const QDateTime &modified)
{
    if (path.isEmpty())
        return QString();
    return QString::fromLatin1(kPrefix) + QString::fromLatin1(encodeValue(path, modified));
}

QString systemImagePath(const QString &url)
{
    const QString prefix = QString::fromLatin1(kPrefix);
    if (!url.startsWith(prefix))
        return QString();
    // A query string is not used today; drop one anyway.
    return pathFromId(url.mid(prefix.length()).section(QLatin1Char('?'), 0, 0));
}

} // namespace pv
