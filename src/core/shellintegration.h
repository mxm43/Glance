#pragma once

#include <QObject>
#include <QQuickWindow>
#include <QStringList>
#include <QtQml/qqmlregistration.h>

class QQmlEngine;
class QJSEngine;

namespace pv {

// Windows shell integration: recycle bin, clipboard, wallpaper, "open with",
// printing and native dark title bars. Kept behind a single object so other
// platforms can provide their own implementation later.
class ShellIntegration : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

public:
    static ShellIntegration *instance();
    static ShellIntegration *create(QQmlEngine *engine, QJSEngine *jsEngine);

    Q_INVOKABLE int deleteToRecycleBin(const QStringList &paths);
    Q_INVOKABLE bool copyToClipboard(const QStringList &paths);
    Q_INVOKABLE bool setWallpaper(const QString &path);
    Q_INVOKABLE void revealInExplorer(const QString &path);
    Q_INVOKABLE void openWithDialog(const QString &path);
    Q_INVOKABLE void openWithDefaultApp(const QString &path);
    Q_INVOKABLE void openFolder(const QString &path);
    Q_INVOKABLE void showProperties(const QString &path);
    Q_INVOKABLE void printImage(const QString &path);
    Q_INVOKABLE void applyWindowTheme(bool dark);
    Q_INVOKABLE void startSystemMove(QQuickWindow *window);
    Q_INVOKABLE void startSystemResize(QQuickWindow *window, int edges);
    Q_INVOKABLE void showSystemMenu(QQuickWindow *window, qreal x, qreal y);
    Q_INVOKABLE QString fileTypeName(const QString &suffix) const;
    Q_INVOKABLE QString formatDuration(qint64 milliseconds) const;

private:
    explicit ShellIntegration(QObject *parent = nullptr);
};

} // namespace pv
