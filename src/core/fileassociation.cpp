#include "fileassociation.h"

#include "formatregistry.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <QUrl>
#include <QtQml/qqmlengine.h>

#include <windows.h>
#include <shlobj.h>

namespace pv {

namespace {

// Internal identifiers keep the original project name so registrations made by
// earlier builds remain valid after the rebrand to "Glance".
const char *kImageProgId = "PicViewer.Image";
const char *kVideoProgId = "PicViewer.Video";
const char *kLegacyExeName = "PicViewer.exe";

QString classesRoot()
{
    return QStringLiteral("HKEY_CURRENT_USER\\Software\\Classes\\");
}

QString exePath()
{
    return QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
}

QString exeName()
{
    return QFileInfo(QCoreApplication::applicationFilePath()).fileName();
}

QString applicationKey(const QString &name)
{
    // QSettings takes the constructor path literally; a '/' here would create a
    // single key named "Applications/<exe>" instead of a subkey.
    return classesRoot() + QStringLiteral("Applications\\") + name;
}

// Application entries that should no longer exist: the one for the pre-rebrand
// executable name, and the misplaced "Applications/<exe>" keys older builds wrote.
QStringList staleApplicationKeys()
{
    QStringList keys;
    for (const QString &name : {exeName(), QString::fromLatin1(kLegacyExeName)}) {
        keys << classesRoot() + QStringLiteral("Applications/") + name;
        if (name.compare(exeName(), Qt::CaseInsensitive) != 0)
            keys << applicationKey(name);
    }
    keys.removeDuplicates();
    return keys;
}

bool isOurOpenWithEntry(const QString &value)
{
    return value.compare(exeName(), Qt::CaseInsensitive) == 0
        || value.compare(QLatin1String(kLegacyExeName), Qt::CaseInsensitive) == 0;
}

QString openCommand()
{
    return QStringLiteral("\"%1\" \"%2\"").arg(exePath(), QStringLiteral("%1"));
}

QString imageDescription()
{
    return QStringLiteral("Glance 图片");
}

QString videoDescription()
{
    return QStringLiteral("Glance 视频");
}

} // namespace

FileAssociation::FileAssociation(QObject *parent)
    : QObject(parent)
{
}

FileAssociation *FileAssociation::instance()
{
    static FileAssociation *s_instance = new FileAssociation;
    return s_instance;
}

FileAssociation *FileAssociation::create(QQmlEngine *, QJSEngine *)
{
    FileAssociation *association = instance();
    QQmlEngine::setObjectOwnership(association, QQmlEngine::CppOwnership);
    return association;
}

QString FileAssociation::progIdForSuffix(const QString &suffix)
{
    return FormatRegistry::kindForSuffix(suffix) == Kind::Video
        ? QString::fromLatin1(kVideoProgId)
        : QString::fromLatin1(kImageProgId);
}

void FileAssociation::registerProgId(const QString &progId, const QString &description,
                                     bool video)
{
    QSettings progIdSettings(classesRoot() + progId, QSettings::NativeFormat);
    progIdSettings.setValue(QStringLiteral("."), description);
    progIdSettings.setValue(QStringLiteral("DefaultIcon/."), exePath() + QStringLiteral(",0"));
    progIdSettings.setValue(QStringLiteral("shell/open/command/."), openCommand());
    if (video) {
        progIdSettings.setValue(QStringLiteral("shell/play/command/."), openCommand());
        progIdSettings.setValue(QStringLiteral("shell/play/."), QStringLiteral("播放(&P)"));
    }
    progIdSettings.setValue(QStringLiteral("shell/edit/command/."), openCommand());
    progIdSettings.sync();
}

void FileAssociation::registerApplicationEntry()
{
    QSettings appSettings(applicationKey(exeName()), QSettings::NativeFormat);
    appSettings.setValue(QStringLiteral("FriendlyAppName"), QStringLiteral("Glance"));
    appSettings.setValue(QStringLiteral("ApplicationCompany"), QStringLiteral("Glance"));
    appSettings.setValue(QStringLiteral("shell/open/command/."), openCommand());
    appSettings.sync();
}

int FileAssociation::registerExtensions(const QStringList &suffixes)
{
    QStringList imageSuffixes;
    QStringList videoSuffixes;
    for (const QString &suffix : suffixes) {
        const QString normalized = suffix.startsWith(QLatin1Char('.')) ? suffix.mid(1) : suffix;
        if (normalized.isEmpty())
            continue;
        if (FormatRegistry::kindForSuffix(normalized) == Kind::Video)
            videoSuffixes.append(normalized.toLower());
        else if (FormatRegistry::kindForSuffix(normalized) == Kind::Image)
            imageSuffixes.append(normalized.toLower());
    }

    registerProgId(QString::fromLatin1(kImageProgId), imageDescription(), false);
    registerProgId(QString::fromLatin1(kVideoProgId), videoDescription(), true);
    registerApplicationEntry();

    QSettings appSettings(applicationKey(exeName()), QSettings::NativeFormat);

    auto applySuffix = [&appSettings](const QString &suffix, const QString &progId) {
        QSettings extSettings(classesRoot() + QLatin1Char('.') + suffix,
                              QSettings::NativeFormat);
        extSettings.setValue(QStringLiteral("."), progId);
        extSettings.setValue(QStringLiteral("OpenWithProgids/") + progId, QString());
        extSettings.setValue(QStringLiteral("OpenWithList/a"), exeName());
        extSettings.sync();

        appSettings.setValue(QStringLiteral("SupportedTypes/.") + suffix, QString());
    };

    for (const QString &suffix : imageSuffixes)
        applySuffix(suffix, QString::fromLatin1(kImageProgId));
    for (const QString &suffix : videoSuffixes)
        applySuffix(suffix, QString::fromLatin1(kVideoProgId));

    // Registering a subset must not leave stale entries behind.
    QStringList all = FormatRegistry::imageSuffixes();
    all += FormatRegistry::videoSuffixes();
    for (const QString &suffix : all) {
        if (!imageSuffixes.contains(suffix) && !videoSuffixes.contains(suffix))
            appSettings.remove(QStringLiteral("SupportedTypes/.") + suffix);
    }
    appSettings.sync();

    notifyShell();
    return imageSuffixes.size() + videoSuffixes.size();
}

int FileAssociation::registerAll()
{
    QStringList all = FormatRegistry::imageSuffixes();
    all += FormatRegistry::videoSuffixes();
    return registerExtensions(all);
}

QStringList FileAssociation::imageSuffixes() const
{
    return FormatRegistry::imageSuffixes();
}

QStringList FileAssociation::videoSuffixes() const
{
    return FormatRegistry::videoSuffixes();
}

QStringList FileAssociation::registeredSuffixes() const
{
    QStringList result;
    QStringList all = FormatRegistry::imageSuffixes();
    all += FormatRegistry::videoSuffixes();
    for (const QString &suffix : all) {
        if (isRegisteredFor(suffix))
            result.append(suffix);
    }
    return result;
}

int FileAssociation::unregisterExtensions(const QStringList &suffixes)
{
    int removed = 0;
    for (const QString &suffix : suffixes) {
        const QString normalized = suffix.startsWith(QLatin1Char('.')) ? suffix.mid(1) : suffix;
        if (normalized.isEmpty())
            continue;
        QSettings extSettings(classesRoot() + QLatin1Char('.') + normalized,
                              QSettings::NativeFormat);
        const QString current = extSettings.value(QStringLiteral(".")).toString();
        const bool ours = current == QLatin1String(kImageProgId)
            || current == QLatin1String(kVideoProgId);
        if (ours)
            extSettings.remove(QStringLiteral("."));
        extSettings.remove(QStringLiteral("OpenWithProgids/") + QString::fromLatin1(kImageProgId));
        extSettings.remove(QStringLiteral("OpenWithProgids/") + QString::fromLatin1(kVideoProgId));
        if (isOurOpenWithEntry(extSettings.value(QStringLiteral("OpenWithList/a")).toString()))
            extSettings.remove(QStringLiteral("OpenWithList/a"));
        extSettings.sync();

        for (const QString &key : QStringList(staleApplicationKeys()) << applicationKey(exeName())) {
            QSettings appSettings(key, QSettings::NativeFormat);
            appSettings.remove(QStringLiteral("SupportedTypes/.") + normalized);
            appSettings.sync();
        }
        if (ours)
            ++removed;
    }
    notifyShell();
    return removed;
}

bool FileAssociation::unregisterAll()
{
    QStringList all = FormatRegistry::imageSuffixes();
    all += FormatRegistry::videoSuffixes();

    for (const QString &suffix : all) {
        QSettings extSettings(classesRoot() + QLatin1Char('.') + suffix,
                              QSettings::NativeFormat);
        const QString current = extSettings.value(QStringLiteral(".")).toString();
        if (current == QLatin1String(kImageProgId) || current == QLatin1String(kVideoProgId))
            extSettings.remove(QStringLiteral("."));
        extSettings.remove(QStringLiteral("OpenWithProgids/") + QString::fromLatin1(kImageProgId));
        extSettings.remove(QStringLiteral("OpenWithProgids/") + QString::fromLatin1(kVideoProgId));
        if (isOurOpenWithEntry(extSettings.value(QStringLiteral("OpenWithList/a")).toString()))
            extSettings.remove(QStringLiteral("OpenWithList/a"));
        extSettings.sync();
    }

    QSettings imageProgId(classesRoot() + QString::fromLatin1(kImageProgId),
                          QSettings::NativeFormat);
    imageProgId.remove(QStringLiteral(""));
    QSettings videoProgId(classesRoot() + QString::fromLatin1(kVideoProgId),
                          QSettings::NativeFormat);
    videoProgId.remove(QStringLiteral(""));

    for (const QString &key : QStringList(staleApplicationKeys()) << applicationKey(exeName())) {
        QSettings appSettings(key, QSettings::NativeFormat);
        appSettings.clear();
        appSettings.sync();
    }
    notifyShell();
    return true;
}

bool FileAssociation::isRegisteredFor(const QString &suffix) const
{
    const QString normalized = suffix.startsWith(QLatin1Char('.')) ? suffix.mid(1) : suffix;
    QSettings extSettings(classesRoot() + QLatin1Char('.') + normalized,
                          QSettings::NativeFormat);
    const QString progId = progIdForSuffix(normalized);
    return extSettings.value(QStringLiteral(".")).toString() == progId
        || extSettings.value(QStringLiteral("OpenWithProgids/") + progId).isValid();
}

bool FileAssociation::isDefaultFor(const QString &suffix) const
{
    const QString normalized = suffix.startsWith(QLatin1Char('.')) ? suffix.mid(1) : suffix;
    const QString progId = progIdForSuffix(normalized);

    // Windows 10/11 keeps the real default in the per-extension UserChoice key.
    QSettings userChoice(QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\"
                                        "CurrentVersion\\Explorer\\FileExts\\.")
                             + normalized,
                         QSettings::NativeFormat);
    const QString chosen = userChoice.value(QStringLiteral("UserChoice/ProgId")).toString();
    if (!chosen.isEmpty()) {
        return chosen == progId
            || chosen.compare(QStringLiteral("Applications\\") + exeName(), Qt::CaseInsensitive) == 0
            || chosen.compare(QStringLiteral("Applications\\") + QLatin1String(kLegacyExeName),
                              Qt::CaseInsensitive) == 0;
    }

    QSettings extSettings(classesRoot() + QLatin1Char('.') + normalized,
                          QSettings::NativeFormat);
    return extSettings.value(QStringLiteral(".")).toString() == progId;
}

void FileAssociation::openDefaultAppsSettings()
{
    QDesktopServices::openUrl(QUrl(QStringLiteral("ms-settings:defaultapps")));
}

void FileAssociation::refreshRegisteredPaths()
{
    const QString commandKey = QStringLiteral("shell/open/command/.");
    QSettings imageProgId(classesRoot() + QString::fromLatin1(kImageProgId),
                          QSettings::NativeFormat);
    QSettings videoProgId(classesRoot() + QString::fromLatin1(kVideoProgId),
                          QSettings::NativeFormat);
    const bool hasImage = imageProgId.contains(commandKey);
    const bool hasVideo = videoProgId.contains(commandKey);
    if (!hasImage && !hasVideo)
        return;

    QStringList staleKeys;
    for (const QString &key : staleApplicationKeys()) {
        if (!QSettings(key, QSettings::NativeFormat).allKeys().isEmpty())
            staleKeys << key;
    }
    const bool missingApp = !QSettings(applicationKey(exeName()), QSettings::NativeFormat)
                                 .contains(commandKey);
    const bool imageStale = hasImage
        && (imageProgId.value(commandKey).toString() != openCommand()
            || imageProgId.value(QStringLiteral(".")).toString() != imageDescription());
    const bool videoStale = hasVideo
        && (videoProgId.value(commandKey).toString() != openCommand()
            || videoProgId.value(QStringLiteral(".")).toString() != videoDescription());
    if (staleKeys.isEmpty() && !missingApp && !imageStale && !videoStale)
        return;

    if (hasImage)
        registerProgId(QString::fromLatin1(kImageProgId), imageDescription(), false);
    if (hasVideo)
        registerProgId(QString::fromLatin1(kVideoProgId), videoDescription(), true);
    registerApplicationEntry();

    QSettings currentApp(applicationKey(exeName()), QSettings::NativeFormat);
    for (const QString &key : staleKeys) {
        QSettings staleApp(key, QSettings::NativeFormat);
        staleApp.beginGroup(QStringLiteral("SupportedTypes"));
        const QStringList supported = staleApp.childKeys();
        staleApp.endGroup();
        for (const QString &type : supported)
            currentApp.setValue(QStringLiteral("SupportedTypes/") + type, QString());
        staleApp.clear();
        staleApp.sync();
    }
    currentApp.sync();

    QStringList all = FormatRegistry::imageSuffixes();
    all += FormatRegistry::videoSuffixes();
    for (const QString &suffix : all) {
        QSettings extSettings(classesRoot() + QLatin1Char('.') + suffix, QSettings::NativeFormat);
        const QString openWith = extSettings.value(QStringLiteral("OpenWithList/a")).toString();
        if (isOurOpenWithEntry(openWith) && openWith != exeName()) {
            extSettings.setValue(QStringLiteral("OpenWithList/a"), exeName());
            extSettings.sync();
        }
    }
    notifyShell();
}

void FileAssociation::notifyShell()
{
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}

} // namespace pv
