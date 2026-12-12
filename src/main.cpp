#include "core/appsettings.h"
#include "core/browser.h"
#include "core/fileassociation.h"
#include "core/platformutils.h"
#include "core/systemimageprovider.h"

#include <QCommandLineParser>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QIcon>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSettings>
#include <QWindow>

#include <windows.h>
#include <shellapi.h>
#include <shobjidl.h>

namespace {

const char *kOpenServerName = "PicViewer.OpenPath";

// Both logo variants ship as vectors so the taskbar stays crisp at any DPI.
QIcon themedAppIcon(bool dark)
{
    return QIcon(dark ? QStringLiteral(":/qt/qml/PicViewer/resources/icons/glance-dark.svg")
                      : QStringLiteral(":/qt/qml/PicViewer/resources/icons/glance-light.svg"));
}

void applyAppIcon(bool dark)
{
    const QIcon icon = themedAppIcon(dark);
    QGuiApplication::setWindowIcon(icon);
    const QList<QWindow *> windows = QGuiApplication::topLevelWindows();
    for (QWindow *window : windows)
        window->setIcon(icon);
}

// Hands paths to the window that is already running. Returns true when the
// running window accepted them, so this process can exit right away.
bool forwardToRunningWindow(const QStringList &paths)
{
    if (paths.isEmpty())
        return false;
    QLocalSocket socket;
    socket.connectToServer(QString::fromLatin1(kOpenServerName));
    if (!socket.waitForConnected(600))
        return false;
    // Explorer granted this process the foreground right when the user
    // double-clicked, and it is about to exit. Pass that right on so the
    // running window may raise itself instead of only flashing in the taskbar.
    AllowSetForegroundWindow(ASFW_ANY);
    socket.write(paths.join(QLatin1Char('\n')).toUtf8());
    socket.flush();
    socket.waitForBytesWritten(600);
    socket.disconnectFromServer();
    return true;
}

// Brings the already running window back to the front for a handed-over path.
// The permission comes from forwardToRunningWindow() in the other process.
void raiseMainWindow(QQmlApplicationEngine &engine)
{
    const QList<QObject *> roots = engine.rootObjects();
    for (QObject *object : roots) {
        auto *window = qobject_cast<QWindow *>(object);
        if (!window)
            continue;
        if (window->visibility() == QWindow::Minimized)
            window->showNormal();
        window->raise();
        window->requestActivate();
        return;
    }
}

} // namespace

int main(int argc, char *argv[])
{
    QGuiApplication::setHighDpiScaleFactorRoundingPolicy(
        Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);

    QGuiApplication app(argc, argv);
    // Organization/application names stay "PicViewer" so existing settings and
    // data directories keep working after the rebrand to "Glance".
    QCoreApplication::setOrganizationName(QStringLiteral("PicViewer"));
    QCoreApplication::setOrganizationDomain(QStringLiteral("picviewer.github.io"));
    QCoreApplication::setApplicationName(QStringLiteral("PicViewer"));
    QCoreApplication::setApplicationVersion(QStringLiteral(PICVIEWER_VERSION));
    QGuiApplication::setApplicationDisplayName(QStringLiteral("Glance"));

    if (pv::isPortable()) {
        // Portable build: keep the INI next to the executable.
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                           QCoreApplication::applicationDirPath());
    }

    // AppSettings picks up the settings backend on construction, so this has to
    // come after the portable path above.
    applyAppIcon(pv::AppSettings::instance()->isDark());
    QObject::connect(pv::AppSettings::instance(), &pv::AppSettings::darkChanged, &app,
                     []() { applyAppIcon(pv::AppSettings::instance()->isDark()); });

    SetCurrentProcessExplicitAppUserModelID(L"Glance.Viewer");

    QQuickStyle::setStyle(QStringLiteral("Basic"));

    QStringList initialPaths;
    const QStringList arguments = QCoreApplication::arguments();
    for (int i = 1; i < arguments.size(); ++i) {
        const QString argument = arguments.at(i);
        if (argument.isEmpty() || argument.startsWith(QLatin1Char('-')))
            continue;
        initialPaths << QDir::fromNativeSeparators(argument);
    }
    pv::Browser::setInitialPaths(initialPaths);

    // Reuse the running window unless the settings ask for a new one.
    if (!initialPaths.isEmpty() && !pv::AppSettings::instance()->openInNewWindow()
        && forwardToRunningWindow(initialPaths)) {
        return 0;
    }

    // Listen for later opens; only the first process owns the name, and the
    // failure is harmless in the "new window" mode.
    QQmlApplicationEngine engine;
    // HEIC/HEIF, AVIF and RAW have no Qt image plugin, so the viewer loads them
    // through the Windows codecs instead of a file:// source.
    engine.addImageProvider(QStringLiteral("system"),
                            new pv::SystemImageProvider);
    auto *openServer = new QLocalServer(&app);
    openServer->listen(QString::fromLatin1(kOpenServerName));
    QObject::connect(openServer, &QLocalServer::newConnection, openServer,
                     [openServer, &engine]() {
        const auto handlePath = [&engine](const QString &path) {
            if (path.isEmpty())
                return;
            pv::Browser::postExternalOpen(path);
            raiseMainWindow(engine);
        };
        while (QLocalSocket *socket = openServer->nextPendingConnection()) {
            auto *buffer = new QByteArray;
            QObject::connect(socket, &QLocalSocket::readyRead, socket, [socket, buffer, handlePath]() {
                buffer->append(socket->readAll());
                const QList<QByteArray> lines = buffer->split('\n');
                buffer->clear();
                buffer->append(lines.last());
                for (int i = 0; i < lines.size() - 1; ++i)
                    handlePath(QString::fromUtf8(lines.at(i)).trimmed());
            });
            QObject::connect(socket, &QLocalSocket::disconnected, socket,
                             [socket, buffer, handlePath]() {
                                 handlePath(QString::fromUtf8(*buffer).trimmed());
                                 delete buffer;
                                 socket->deleteLater();
                             });
        }
    });

    pv::FileAssociation::instance()->refreshRegisteredPaths();
    QObject::connect(
        &engine, &QQmlApplicationEngine::objectCreationFailed, &app,
        []() { QCoreApplication::exit(1); }, Qt::QueuedConnection);
    engine.loadFromModule("PicViewer", "Main");

    if (engine.rootObjects().isEmpty())
        return 1;

    return app.exec();
}
