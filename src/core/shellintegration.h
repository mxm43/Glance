#pragma once

#include <QObject>
#include <QPointer>
#include <QRect>
#include <QTimer>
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
    // Resizing from the left or the top edge: a frameless window is a WS_POPUP,
    // which the window manager will not resize from those sides. The pointer is
    // followed in screen coordinates for the duration of the drag.
    Q_INVOKABLE void beginManualResize(QQuickWindow *window, int edges,
                                       const QPoint &cursorGlobal);
    Q_INVOKABLE void updateManualResizeCursor(const QPoint &cursorGlobal);
    Q_INVOKABLE void endManualResize();
    // Watches the mouse button after a resize started, however it is performed
    // (the window manager takes the pointer for the native edges, so the QML
    // grip never sees the release), and reports it.
    Q_INVOKABLE void watchResizeRelease();
    Q_INVOKABLE void showSystemMenu(QQuickWindow *window, qreal x, qreal y);
    Q_INVOKABLE QString fileTypeName(const QString &suffix) const;
    Q_INVOKABLE QString formatDuration(qint64 milliseconds) const;

signals:
    // The resize drag ended: the window is at its final size.
    void resizeFinished();

private:
    explicit ShellIntegration(QObject *parent = nullptr);

    // Re-applies the native window frame for one window; also called whenever
    // the window is maximised or restored, because a maximised window keeps
    // square corners.
    void applyWindowChrome(QWindow *window);

    bool m_dark = false;

    QPointer<QQuickWindow> m_resizeWindow;
    QTimer *m_resizeTimer = nullptr;
    int m_resizeEdges = 0;
    QPoint m_resizeCursor;
    QRect m_resizeStart;
    QTimer *m_releaseTimer = nullptr;
};

} // namespace pv
