#pragma once

#include <QObject>
#include <QSettings>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

class QQmlEngine;
class QJSEngine;

namespace pv {

// Thin, QML friendly wrapper around QSettings. Also resolves the effective
// light/dark appearance from the Windows system theme.
class AppSettings : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    Q_PROPERTY(QString themeMode READ themeMode WRITE setThemeMode NOTIFY themeModeChanged)
    Q_PROPERTY(bool dark READ isDark NOTIFY darkChanged)
    Q_PROPERTY(bool includeHidden READ includeHidden WRITE setIncludeHidden NOTIFY includeHiddenChanged)
    Q_PROPERTY(bool recursive READ recursive WRITE setRecursive NOTIFY recursiveChanged)
    Q_PROPERTY(int slideshowIntervalMs READ slideshowIntervalMs WRITE setSlideshowIntervalMs
                   NOTIFY slideshowIntervalChanged)
    Q_PROPERTY(bool showFilmstrip READ showFilmstrip WRITE setShowFilmstrip NOTIFY showFilmstripChanged)
    Q_PROPERTY(int videoVolume READ videoVolume WRITE setVideoVolume NOTIFY videoVolumeChanged)
    Q_PROPERTY(QString videoEndAction READ videoEndAction WRITE setVideoEndAction NOTIFY videoEndActionChanged)
    Q_PROPERTY(QString sortKey READ sortKey WRITE setSortKey NOTIFY sortChanged)
    Q_PROPERTY(bool sortAscending READ sortAscending WRITE setSortAscending NOTIFY sortChanged)
    Q_PROPERTY(bool groupByDate READ groupByDate WRITE setGroupByDate NOTIFY groupByDateChanged)
    // "none", "date" or "type".
    Q_PROPERTY(QString groupMode READ groupMode WRITE setGroupMode NOTIFY groupModeChanged)
    Q_PROPERTY(int thumbRowHeight READ thumbRowHeight WRITE setThumbRowHeight
                   NOTIFY thumbRowHeightChanged)
    Q_PROPERTY(bool sidebarPinned READ sidebarPinned WRITE setSidebarPinned
                   NOTIFY sidebarPinnedChanged)
    // Width of the open sidebar, dragged by its right edge.
    Q_PROPERTY(int sidebarWidth READ sidebarWidth WRITE setSidebarWidth
                   NOTIFY sidebarWidthChanged)
    // Opening a file from Explorer: a new window or the running one, and whether
    // its folder joins the saved folder list or only the temporary one.
    Q_PROPERTY(bool openInNewWindow READ openInNewWindow WRITE setOpenInNewWindow
                   NOTIFY openInNewWindowChanged)
    Q_PROPERTY(bool rememberOpenedFolder READ rememberOpenedFolder
                   WRITE setRememberOpenedFolder NOTIFY rememberOpenedFolderChanged)
    Q_PROPERTY(bool portableMode READ portableMode CONSTANT)
    Q_PROPERTY(QString iconFont READ iconFont CONSTANT)

public:
    static AppSettings *instance();
    static AppSettings *create(QQmlEngine *engine, QJSEngine *jsEngine);

    QString themeMode() const;
    bool isDark() const;
    bool includeHidden() const;
    bool recursive() const;
    int slideshowIntervalMs() const;
    bool showFilmstrip() const;
    int videoVolume() const;
    QString videoEndAction() const;
    QString sortKey() const;
    bool sortAscending() const;
    bool groupByDate() const;
    QString groupMode() const;
    int thumbRowHeight() const;
    bool sidebarPinned() const;
    int sidebarWidth() const;
    bool openInNewWindow() const;
    bool rememberOpenedFolder() const;
    bool portableMode() const { return m_portable; }
    QString iconFont() const;

    Q_INVOKABLE QVariantList loadRoots() const;
    Q_INVOKABLE void saveRoots(const QVariantList &roots);
    Q_INVOKABLE void saveLastSession(const QString &folder, const QString &selectedPath);
    // Favourite collections the user left expanded, so the tree comes back the
    // way it was left.
    Q_INVOKABLE bool isCollectionExpanded(int id) const;
    Q_INVOKABLE void setCollectionExpanded(int id, bool expanded);
    Q_INVOKABLE QVariantMap lastSession() const;
    Q_INVOKABLE void setThemeMode(const QString &mode);

public slots:
    void setIncludeHidden(bool value);
    void setRecursive(bool value);
    void setSlideshowIntervalMs(int value);
    void setShowFilmstrip(bool value);
    void setVideoVolume(int value);
    void setVideoEndAction(const QString &value);
    void setSortKey(const QString &key);
    void setSortAscending(bool value);
    void setGroupByDate(bool value);
    void setGroupMode(const QString &mode);
    void setThumbRowHeight(int value);
    void setSidebarPinned(bool value);
    void setSidebarWidth(int value);
    void setOpenInNewWindow(bool value);
    void setRememberOpenedFolder(bool value);

signals:
    void themeModeChanged();
    void darkChanged();
    void includeHiddenChanged();
    void recursiveChanged();
    void slideshowIntervalChanged();
    void showFilmstripChanged();
    void videoVolumeChanged();
    void videoEndActionChanged();
    void sortChanged();
    void groupByDateChanged();
    void groupModeChanged();
    void thumbRowHeightChanged();
    void sidebarPinnedChanged();
    void sidebarWidthChanged();
    void openInNewWindowChanged();
    void rememberOpenedFolderChanged();

private:
    explicit AppSettings(QObject *parent = nullptr);

    mutable QSettings m_settings;
    bool m_portable = false;
};

} // namespace pv
