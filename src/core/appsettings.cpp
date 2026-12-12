#include "appsettings.h"
#include "platformutils.h"

#include <QGuiApplication>
#include <QFontDatabase>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStyleHints>
#include <QtQml/qqmlengine.h>

namespace pv {

namespace {

QString key(const char *name)
{
    return QString::fromLatin1(name);
}

} // namespace

AppSettings::AppSettings(QObject *parent)
    : QObject(parent)
    , m_settings()
{
    m_portable = m_settings.value(key("app/portable"), false).toBool();

    QStyleHints *hints = QGuiApplication::styleHints();
    connect(hints, &QStyleHints::colorSchemeChanged, this, [this]() {
        if (themeMode() == QLatin1String("system"))
            emit darkChanged();
    });
}

AppSettings *AppSettings::instance()
{
    static AppSettings *s_instance = new AppSettings;
    return s_instance;
}

AppSettings *AppSettings::create(QQmlEngine *, QJSEngine *)
{
    AppSettings *settings = instance();
    QQmlEngine::setObjectOwnership(settings, QQmlEngine::CppOwnership);
    return settings;
}

QString AppSettings::themeMode() const
{
    return m_settings.value(key("appearance/theme"), QStringLiteral("system")).toString();
}

void AppSettings::setThemeMode(const QString &mode)
{
    if (themeMode() == mode)
        return;
    m_settings.setValue(key("appearance/theme"), mode);
    emit themeModeChanged();
    emit darkChanged();
}

bool AppSettings::isDark() const
{
    const QString mode = themeMode();
    if (mode == QLatin1String("dark"))
        return true;
    if (mode == QLatin1String("light"))
        return false;
    return QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
}

bool AppSettings::includeHidden() const
{
    return m_settings.value(key("browser/includeHidden"), false).toBool();
}

void AppSettings::setIncludeHidden(bool value)
{
    if (includeHidden() == value)
        return;
    m_settings.setValue(key("browser/includeHidden"), value);
    emit includeHiddenChanged();
}

bool AppSettings::recursive() const
{
    return m_settings.value(key("browser/recursive"), false).toBool();
}

void AppSettings::setRecursive(bool value)
{
    if (recursive() == value)
        return;
    m_settings.setValue(key("browser/recursive"), value);
    emit recursiveChanged();
}

int AppSettings::slideshowIntervalMs() const
{
    return m_settings.value(key("slideshow/interval"), 4000).toInt();
}

void AppSettings::setSlideshowIntervalMs(int value)
{
    value = qBound(1000, value, 60000);
    if (slideshowIntervalMs() == value)
        return;
    m_settings.setValue(key("slideshow/interval"), value);
    emit slideshowIntervalChanged();
}

bool AppSettings::showFilmstrip() const
{
    return m_settings.value(key("viewer/filmstrip"), true).toBool();
}

void AppSettings::setShowFilmstrip(bool value)
{
    if (showFilmstrip() == value)
        return;
    m_settings.setValue(key("viewer/filmstrip"), value);
    emit showFilmstripChanged();
}

int AppSettings::videoVolume() const
{
    return m_settings.value(key("viewer/volume"), 80).toInt();
}

void AppSettings::setVideoVolume(int value)
{
    // Up to 200%: above 100% the samples are amplified in software.
    value = qBound(0, value, 200);
    if (videoVolume() == value)
        return;
    m_settings.setValue(key("viewer/volume"), value);
    emit videoVolumeChanged();
}

// One of "stop", "loop", "nextVideo", "next".
QString AppSettings::videoEndAction() const
{
    const QString stored = m_settings.value(key("viewer/videoEndAction")).toString();
    if (stored == QLatin1String("stop") || stored == QLatin1String("loop")
        || stored == QLatin1String("nextVideo") || stored == QLatin1String("next"))
        return stored;
    // Migrate the old boolean loop switch.
    return m_settings.value(key("viewer/loop"), false).toBool() ? QStringLiteral("loop")
                                                                 : QStringLiteral("stop");
}

void AppSettings::setVideoEndAction(const QString &value)
{
    if (videoEndAction() == value)
        return;
    m_settings.setValue(key("viewer/videoEndAction"), value);
    emit videoEndActionChanged();
}

QString AppSettings::sortKey() const
{
    return m_settings.value(key("browser/sortKey"), QStringLiteral("name")).toString();
}

void AppSettings::setSortKey(const QString &value)
{
    if (sortKey() == value)
        return;
    m_settings.setValue(key("browser/sortKey"), value);
    emit sortChanged();
}

bool AppSettings::sortAscending() const
{
    return m_settings.value(key("browser/sortAscending"), true).toBool();
}

void AppSettings::setSortAscending(bool value)
{
    if (sortAscending() == value)
        return;
    m_settings.setValue(key("browser/sortAscending"), value);
    emit sortChanged();
}

bool AppSettings::groupByDate() const
{
    return groupMode() == QLatin1String("date");
}

QString AppSettings::groupMode() const
{
    const QString stored = m_settings.value(key("browser/groupMode")).toString();
    if (stored == QLatin1String("none") || stored == QLatin1String("date")
        || stored == QLatin1String("type"))
        return stored;
    // Older builds only stored the date toggle.
    return m_settings.value(key("browser/groupByDate"), false).toBool()
        ? QStringLiteral("date") : QStringLiteral("none");
}

void AppSettings::setGroupByDate(bool value)
{
    setGroupMode(value ? QStringLiteral("date") : QStringLiteral("none"));
}

void AppSettings::setGroupMode(const QString &mode)
{
    const QString normalized = mode == QLatin1String("date") || mode == QLatin1String("type")
        ? mode : QStringLiteral("none");
    if (groupMode() == normalized)
        return;
    const bool wasDate = groupByDate();
    m_settings.setValue(key("browser/groupMode"), normalized);
    emit groupModeChanged();
    if (wasDate != groupByDate())
        emit groupByDateChanged();
}

int AppSettings::thumbRowHeight() const
{
    return qBound(120, m_settings.value(key("browser/thumbRowHeight"), 200).toInt(), 360);
}

void AppSettings::setThumbRowHeight(int value)
{
    value = qBound(120, value, 360);
    if (thumbRowHeight() == value)
        return;
    m_settings.setValue(key("browser/thumbRowHeight"), value);
    emit thumbRowHeightChanged();
}

int AppSettings::sidebarWidth() const
{
    return qBound(170, m_settings.value(key("appearance/sidebarWidth"), 220).toInt(), 460);
}

void AppSettings::setSidebarWidth(int value)
{
    value = qBound(170, value, 460);
    if (sidebarWidth() == value)
        return;
    m_settings.setValue(key("appearance/sidebarWidth"), value);
    emit sidebarWidthChanged();
}

bool AppSettings::sidebarPinned() const
{
    return m_settings.value(key("appearance/sidebarPinned"), false).toBool();
}

void AppSettings::setSidebarPinned(bool value)
{
    if (sidebarPinned() == value)
        return;
    m_settings.setValue(key("appearance/sidebarPinned"), value);
    emit sidebarPinnedChanged();
}

bool AppSettings::openInNewWindow() const
{
    return m_settings.value(key("startup/openInNewWindow"), false).toBool();
}

void AppSettings::setOpenInNewWindow(bool value)
{
    if (openInNewWindow() == value)
        return;
    m_settings.setValue(key("startup/openInNewWindow"), value);
    emit openInNewWindowChanged();
}

bool AppSettings::rememberOpenedFolder() const
{
    return m_settings.value(key("startup/rememberOpenedFolder"), true).toBool();
}

void AppSettings::setRememberOpenedFolder(bool value)
{
    if (rememberOpenedFolder() == value)
        return;
    m_settings.setValue(key("startup/rememberOpenedFolder"), value);
    emit rememberOpenedFolderChanged();
}

QVariantList AppSettings::loadRoots() const
{
    const QString json = m_settings.value(key("browser/roots")).toString();
    QVariantList roots;
    if (json.isEmpty())
        return roots;

    const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8());
    const QJsonArray array = doc.array();
    for (const QJsonValue &value : array) {
        const QJsonObject object = value.toObject();
        const QString path = object.value(QStringLiteral("path")).toString();
        if (path.isEmpty())
            continue;
        QVariantMap root;
        root.insert(QStringLiteral("path"), path);
        // Three-state recursion: -1 follows the global switch, 0/1 override it.
        // Older builds only stored a boolean that was always written as false
        // (it did not express a per-folder choice), so it maps to "follow the
        // global setting" rather than to an explicit "not recursive".
        root.insert(QStringLiteral("recursion"),
                    object.contains(QStringLiteral("recursion"))
                        ? qBound(-1, object.value(QStringLiteral("recursion")).toInt(-1), 1)
                        : -1);
        root.insert(QStringLiteral("recursive"),
                    root.value(QStringLiteral("recursion")).toInt() > 0);
        roots.append(root);
    }
    return roots;
}

void AppSettings::saveRoots(const QVariantList &roots)
{
    QJsonArray array;
    for (const QVariant &entry : roots) {
        QVariantMap map = entry.toMap();
        QJsonObject object;
        object.insert(QStringLiteral("path"), map.value(QStringLiteral("path")).toString());
        object.insert(QStringLiteral("recursion"),
                      map.value(QStringLiteral("recursion"), -1).toInt());
        // Kept for older builds that only understand the boolean.
        object.insert(QStringLiteral("recursive"),
                      map.value(QStringLiteral("recursive")).toBool());
        array.append(object);
    }
    m_settings.setValue(key("browser/roots"),
                        QString::fromUtf8(QJsonDocument(array).toJson(QJsonDocument::Compact)));
}

void AppSettings::saveLastSession(const QString &folder, const QString &selectedPath)
{
    m_settings.setValue(key("session/folder"), folder);
    m_settings.setValue(key("session/selected"), selectedPath);
}

bool AppSettings::isCollectionExpanded(int id) const
{
    if (id <= 0)
        return false;
    const QStringList ids =
        m_settings.value(key("favorites/expandedCollections")).toStringList();
    return ids.contains(QString::number(id));
}

void AppSettings::setCollectionExpanded(int id, bool expanded)
{
    if (id <= 0)
        return;
    QStringList ids = m_settings.value(key("favorites/expandedCollections")).toStringList();
    const QString value = QString::number(id);
    if (ids.contains(value) == expanded)
        return;
    if (expanded)
        ids.append(value);
    else
        ids.removeAll(value);
    m_settings.setValue(key("favorites/expandedCollections"), ids);
}

QVariantMap AppSettings::lastSession() const
{
    QVariantMap map;
    map.insert(QStringLiteral("folder"), m_settings.value(key("session/folder")).toString());
    map.insert(QStringLiteral("selected"), m_settings.value(key("session/selected")).toString());
    return map;
}

QString AppSettings::iconFont() const
{
    static const QString family = []() {
        const QStringList families = QFontDatabase::families();
        if (families.contains(QStringLiteral("Segoe Fluent Icons")))
            return QStringLiteral("Segoe Fluent Icons");
        if (families.contains(QStringLiteral("Segoe MDL2 Assets")))
            return QStringLiteral("Segoe MDL2 Assets");
        return QStringLiteral("Segoe UI Symbol");
    }();
    return family;
}

} // namespace pv
