#include "fileassociation.h"

#include "formatregistry.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QDebug>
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
const QString kCapabilitiesPath = QStringLiteral("Software\\Glance\\Capabilities");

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

// Executable a "shell/open/command" value points at.
QString commandExePath(const QString &command)
{
    if (command.startsWith(QLatin1Char('"'))) {
        const int end = command.indexOf(QLatin1Char('"'), 1);
        if (end > 1)
            return command.mid(1, end - 1);
    }
    const int space = command.indexOf(QLatin1Char(' '));
    return space > 0 ? command.left(space) : command;
}

// A registration needs repairing only when its executable is gone (the portable
// folder was moved or deleted) or still names the pre-rebrand binary.
bool commandIsStale(const QString &command)
{
    const QString registered = commandExePath(command);
    if (registered.isEmpty() || !QFileInfo::exists(registered))
        return true;
    return QFileInfo(registered).fileName().compare(QLatin1String(kLegacyExeName),
                                                    Qt::CaseInsensitive) == 0;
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

bool FileAssociation::registerProgId(const QString &progId, const QString &description,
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
    if (progIdSettings.status() != QSettings::NoError) {
        setLastError(QStringLiteral("无法注册 Glance 的文件打开命令，请检查当前用户的注册表权限"));
        return false;
    }
    return true;
}

bool FileAssociation::registerApplicationEntry()
{
    QSettings appSettings(applicationKey(exeName()), QSettings::NativeFormat);
    appSettings.setValue(QStringLiteral("FriendlyAppName"), QStringLiteral("Glance"));
    appSettings.setValue(QStringLiteral("ApplicationCompany"), QStringLiteral("Glance"));
    appSettings.setValue(QStringLiteral("shell/open/command/."), openCommand());
    appSettings.sync();
    if (appSettings.status() != QSettings::NoError) {
        setLastError(QStringLiteral("无法注册 Glance 的应用信息，请检查当前用户的注册表权限"));
        return false;
    }
    return true;
}

void FileAssociation::setLastError(const QString &error)
{
    if (m_lastError == error)
        return;
    m_lastError = error;
    if (!error.isEmpty())
        qWarning().noquote() << error;
    emit lastErrorChanged();
}

bool FileAssociation::updateDefaultApplication(const QStringList &suffixes)
{
    QSettings capabilities(QStringLiteral("HKEY_CURRENT_USER\\") + kCapabilitiesPath,
                           QSettings::NativeFormat);
    QSettings applications(QStringLiteral("HKEY_CURRENT_USER\\Software\\RegisteredApplications"),
                           QSettings::NativeFormat);
    capabilities.clear();
    if (suffixes.isEmpty()) {
        applications.remove(QStringLiteral("Glance"));
    } else {
        capabilities.setValue(QStringLiteral("ApplicationName"), QStringLiteral("Glance"));
        capabilities.setValue(QStringLiteral("ApplicationDescription"),
                              QStringLiteral("Glance 图片与视频浏览器"));
        capabilities.setValue(QStringLiteral("ApplicationIcon"), exePath() + QStringLiteral(",0"));
        for (const QString &suffix : suffixes)
            capabilities.setValue(QStringLiteral("FileAssociations/.") + suffix,
                                  progIdForSuffix(suffix));
        applications.setValue(QStringLiteral("Glance"), kCapabilitiesPath);
    }
    capabilities.sync();
    applications.sync();
    if (capabilities.status() != QSettings::NoError || applications.status() != QSettings::NoError) {
        setLastError(QStringLiteral("无法更新 Windows 默认应用注册，请检查当前用户的注册表权限"));
        return false;
    }
    return true;
}

int FileAssociation::registerExtensions(const QStringList &suffixes)
{
    setLastError({});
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

    if (!registerProgId(QString::fromLatin1(kImageProgId), imageDescription(), false)
        || !registerProgId(QString::fromLatin1(kVideoProgId), videoDescription(), true)
        || !registerApplicationEntry())
        return -1;

    QSettings appSettings(applicationKey(exeName()), QSettings::NativeFormat);

    auto applySuffix = [&appSettings](const QString &suffix, const QString &progId) {
        QSettings extSettings(classesRoot() + QLatin1Char('.') + suffix,
                              QSettings::NativeFormat);
        extSettings.setValue(QStringLiteral("."), progId);
        extSettings.setValue(QStringLiteral("OpenWithProgids/") + progId, QString());
        extSettings.setValue(QStringLiteral("OpenWithList/a"), exeName());
        extSettings.sync();
        if (extSettings.status() != QSettings::NoError)
            return false;

        appSettings.setValue(QStringLiteral("SupportedTypes/.") + suffix, QString());
        return true;
    };

    for (const QString &suffix : imageSuffixes) {
        if (!applySuffix(suffix, QString::fromLatin1(kImageProgId))) {
            setLastError(QStringLiteral("无法保存 .%1 的文件关联").arg(suffix));
            return -1;
        }
    }
    for (const QString &suffix : videoSuffixes) {
        if (!applySuffix(suffix, QString::fromLatin1(kVideoProgId))) {
            setLastError(QStringLiteral("无法保存 .%1 的文件关联").arg(suffix));
            return -1;
        }
    }

    // Registering a subset must not leave stale entries behind.
    QStringList all = FormatRegistry::imageSuffixes();
    all += FormatRegistry::videoSuffixes();
    for (const QString &suffix : all) {
        if (!imageSuffixes.contains(suffix) && !videoSuffixes.contains(suffix))
            appSettings.remove(QStringLiteral("SupportedTypes/.") + suffix);
    }
    appSettings.sync();
    if (appSettings.status() != QSettings::NoError) {
        setLastError(QStringLiteral("无法保存 Glance 支持的文件格式"));
        return -1;
    }

    QStringList selected = imageSuffixes;
    selected += videoSuffixes;
    if (!updateDefaultApplication(selected))
        return -1;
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
    setLastError({});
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
        if (extSettings.status() != QSettings::NoError) {
            setLastError(QStringLiteral("无法移除 .%1 的文件关联").arg(normalized));
            return -1;
        }

        for (const QString &key : QStringList(staleApplicationKeys()) << applicationKey(exeName())) {
            QSettings appSettings(key, QSettings::NativeFormat);
            appSettings.remove(QStringLiteral("SupportedTypes/.") + normalized);
            appSettings.sync();
            if (appSettings.status() != QSettings::NoError) {
                setLastError(QStringLiteral("无法移除 Glance 支持的文件格式"));
                return -1;
            }
        }
        if (ours)
            ++removed;
    }
    if (!updateDefaultApplication(registeredSuffixes()))
        return -1;
    notifyShell();
    return removed;
}

bool FileAssociation::unregisterAll()
{
    setLastError({});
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
        if (extSettings.status() != QSettings::NoError) {
            setLastError(QStringLiteral("无法移除 .%1 的文件关联").arg(suffix));
            return false;
        }
    }

    QSettings imageProgId(classesRoot() + QString::fromLatin1(kImageProgId),
                          QSettings::NativeFormat);
    imageProgId.remove(QStringLiteral(""));
    QSettings videoProgId(classesRoot() + QString::fromLatin1(kVideoProgId),
                          QSettings::NativeFormat);
    videoProgId.remove(QStringLiteral(""));
    imageProgId.sync();
    videoProgId.sync();
    if (imageProgId.status() != QSettings::NoError || videoProgId.status() != QSettings::NoError) {
        setLastError(QStringLiteral("无法移除 Glance 的文件打开命令"));
        return false;
    }

    for (const QString &key : QStringList(staleApplicationKeys()) << applicationKey(exeName())) {
        QSettings appSettings(key, QSettings::NativeFormat);
        appSettings.clear();
        appSettings.sync();
        if (appSettings.status() != QSettings::NoError) {
            setLastError(QStringLiteral("无法移除 Glance 的应用信息"));
            return false;
        }
    }
    if (!updateDefaultApplication({}))
        return false;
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

bool FileAssociation::openDefaultAppsSettings()
{
    setLastError({});
    if (QDesktopServices::openUrl(
            QUrl(QStringLiteral("ms-settings:defaultapps?registeredAppUser=Glance"))))
        return true;
    setLastError(QStringLiteral("无法打开 Windows 默认应用设置，请手动打开「设置 → 应用 → 默认应用」"));
    return false;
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
    const bool imagePathStale = hasImage
        && commandIsStale(imageProgId.value(commandKey).toString());
    const bool videoPathStale = hasVideo
        && commandIsStale(videoProgId.value(commandKey).toString());
    const bool imageLabelStale = hasImage
        && imageProgId.value(QStringLiteral(".")).toString() != imageDescription();
    const bool videoLabelStale = hasVideo
        && videoProgId.value(QStringLiteral(".")).toString() != videoDescription();
    QSettings applications(QStringLiteral("HKEY_CURRENT_USER\\Software\\RegisteredApplications"),
                           QSettings::NativeFormat);
    if (applications.value(QStringLiteral("Glance")).toString() != kCapabilitiesPath) {
        if (!updateDefaultApplication(registeredSuffixes()))
            return;
    }
    if (staleKeys.isEmpty() && !missingApp && !imagePathStale && !videoPathStale
        && !imageLabelStale && !videoLabelStale)
        return;

    if (imagePathStale
        && !registerProgId(QString::fromLatin1(kImageProgId), imageDescription(), false))
        return;
    if (videoPathStale
        && !registerProgId(QString::fromLatin1(kVideoProgId), videoDescription(), true))
        return;
    // A stale label is only cosmetic: refresh the text without touching the
    // command, so a second copy does not take the associations over.
    if (imageLabelStale && !imagePathStale) {
        imageProgId.setValue(QStringLiteral("."), imageDescription());
        imageProgId.sync();
    }
    if (videoLabelStale && !videoPathStale) {
        videoProgId.setValue(QStringLiteral("."), videoDescription());
        videoProgId.sync();
    }
    if (!registerApplicationEntry())
        return;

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
    if (!updateDefaultApplication(registeredSuffixes()))
        return;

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
