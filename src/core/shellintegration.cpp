#include "shellintegration.h"

#include "formatregistry.h"
#include "platformutils.h"
#include "wicdecoder.h"

#include <QClipboard>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHash>
#include <QImage>
#include <QImageReader>
#include <QMimeData>
#include <QPainter>
#include <QPointer>
#include <QPrintDialog>
#include <QPrinter>
#include <QProcess>
#include <QQuickWindow>
#include <QUrl>
#include <QWindow>
#include <QAbstractNativeEventFilter>
#include <QtQml/qqmlengine.h>

#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <shellapi.h>

namespace pv {

namespace {

// A frameless window is created as WS_POPUP, which the window manager will not
// resize from the left or top edge. The right and bottom edges go through
// startSystemResize(); the others are resized here, tracking the pointer in
// screen coordinates so the window moving away from the pointer cannot feed back
// into the calculation.

QImage loadFullImage(const QString &path)
{
    QImageReader reader(path);
    reader.setAutoTransform(true);
    QImage image = reader.read();
    if (image.isNull()) {
        // Fallback for formats only the system codecs understand (HEIC, RAW...).
        image = decodeWithWic(path, QSize()).image;
    }
    return image;
}

} // namespace

ShellIntegration::ShellIntegration(QObject *parent)
    : QObject(parent)
{
}

ShellIntegration *ShellIntegration::instance()
{
    static ShellIntegration *s_instance = new ShellIntegration;
    return s_instance;
}

ShellIntegration *ShellIntegration::create(QQmlEngine *, QJSEngine *)
{
    ShellIntegration *shell = instance();
    QQmlEngine::setObjectOwnership(shell, QQmlEngine::CppOwnership);
    return shell;
}

int ShellIntegration::deleteToRecycleBin(const QStringList &paths)
{
    if (paths.isEmpty())
        return 0;

    QStringList nativePaths;
    nativePaths.reserve(paths.size());
    for (const QString &path : paths)
        nativePaths.append(QDir::toNativeSeparators(path));

    std::wstring buffer;
    for (const QString &path : nativePaths) {
        buffer.append(reinterpret_cast<const wchar_t *>(path.utf16()));
        buffer.push_back(L'\0');
    }
    buffer.push_back(L'\0');

    SHFILEOPSTRUCTW operation = {};
    operation.wFunc = FO_DELETE;
    operation.pFrom = buffer.c_str();
    operation.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;

    const int result = SHFileOperationW(&operation);
    if (result != 0 || operation.fAnyOperationsAborted)
        return 0;
    return paths.size();
}

bool ShellIntegration::copyToClipboard(const QStringList &paths)
{
    if (paths.isEmpty())
        return false;

    auto *mime = new QMimeData;
    QList<QUrl> urls;
    urls.reserve(paths.size());
    for (const QString &path : paths)
        urls.append(QUrl::fromLocalFile(path));
    mime->setUrls(urls);

    if (paths.size() == 1 && FormatRegistry::kindForPath(paths.first()) == Kind::Image) {
        const QImage image = loadFullImage(paths.first());
        if (!image.isNull())
            mime->setImageData(image);
    }

    QGuiApplication::clipboard()->setMimeData(mime);
    return true;
}

bool ShellIntegration::setWallpaper(const QString &path)
{
    if (!QFileInfo::exists(path))
        return false;
    const QString native = QDir::toNativeSeparators(path);
    const BOOL ok = SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0,
                                          const_cast<wchar_t *>(
                                              reinterpret_cast<const wchar_t *>(native.utf16())),
                                          SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
    return ok != FALSE;
}

void ShellIntegration::revealInExplorer(const QString &path)
{
    if (path.isEmpty())
        return;
    const QString native = QDir::toNativeSeparators(path);
    if (QFileInfo(path).isDir())
        QProcess::startDetached(QStringLiteral("explorer.exe"), { native });
    else
        QProcess::startDetached(QStringLiteral("explorer.exe"),
                                { QStringLiteral("/select,") + native });
}

void ShellIntegration::openWithDialog(const QString &path)
{
    const QString native = QDir::toNativeSeparators(path);
    ShellExecuteW(nullptr, L"openas", reinterpret_cast<LPCWSTR>(native.utf16()), nullptr, nullptr,
                  SW_SHOWNORMAL);
}

void ShellIntegration::openWithDefaultApp(const QString &path)
{
    const QString native = QDir::toNativeSeparators(path);
    ShellExecuteW(nullptr, L"open", reinterpret_cast<LPCWSTR>(native.utf16()), nullptr, nullptr,
                  SW_SHOWNORMAL);
}

void ShellIntegration::openFolder(const QString &path)
{
    if (path.isEmpty())
        return;
    const QString native = QDir::toNativeSeparators(path);
    ShellExecuteW(nullptr, L"open", reinterpret_cast<LPCWSTR>(native.utf16()), nullptr, nullptr,
                  SW_SHOWNORMAL);
}

void ShellIntegration::showProperties(const QString &path)
{
    if (path.isEmpty())
        return;
    const QString native = QDir::toNativeSeparators(path);
    SHELLEXECUTEINFOW info = {};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_INVOKEIDLIST;
    info.lpVerb = L"properties";
    info.lpFile = reinterpret_cast<LPCWSTR>(native.utf16());
    info.nShow = SW_SHOWNORMAL;
    ShellExecuteExW(&info);
}

void ShellIntegration::printImage(const QString &path)
{
    const QImage image = loadFullImage(path);
    if (image.isNull())
        return;

    QPrinter printer(QPrinter::HighResolution);
    printer.setDocName(QFileInfo(path).fileName());

    QPrintDialog dialog(&printer);
    if (dialog.exec() != QDialog::Accepted)
        return;

    QPainter painter(&printer);
    const QRectF page = printer.pageRect(QPrinter::DevicePixel);
    const QSizeF scaled = QSizeF(image.size()).scaled(page.size(), Qt::KeepAspectRatio);
    const QRectF target(QPointF((page.width() - scaled.width()) / 2.0,
                                (page.height() - scaled.height()) / 2.0),
                        scaled);
    painter.drawImage(target, image);
}

void ShellIntegration::applyWindowTheme(bool dark)
{
    m_dark = dark;
    // 20 == DWMWA_USE_IMMERSIVE_DARK_MODE on Windows 10 2004+, 19 == the older
    // id; 33 == DWMWA_WINDOW_CORNER_PREFERENCE, 34 == DWMWA_BORDER_COLOR.
    const QWindowList windows = QGuiApplication::topLevelWindows();
    for (QWindow *window : windows) {
        if (!window || !window->isVisible())
            continue;
        // The corner preference has to follow the window state: a maximised or
        // full screen window covers the screen, so rounded corners would leave
        // the desktop visible in them.
        applyWindowChrome(window);
        if (!window->property("glanceChromeHooked").toBool()) {
            window->setProperty("glanceChromeHooked", true);
            QObject::connect(window, &QWindow::windowStateChanged, this,
                             [this, window]() { applyWindowChrome(window); });
        }
    }
}

void ShellIntegration::applyWindowChrome(QWindow *window)
{
    if (!window || !window->isVisible())
        return;
    const HWND handle = reinterpret_cast<HWND>(window->winId());
    if (!handle)
        return;

    const BOOL value = m_dark ? TRUE : FALSE;
    const DWORD cornerPreference = (window->windowState()
                                    & (Qt::WindowMaximized | Qt::WindowFullScreen))
                                   ? 1 /* DWMWCP_DONOTROUND */
                                   : 2 /* DWMWCP_ROUND */;
    const COLORREF borderColor = m_dark ? RGB(58, 58, 58) : RGB(214, 214, 214);

    DwmSetWindowAttribute(handle, 20, &value, sizeof(value));
    DwmSetWindowAttribute(handle, 19, &value, sizeof(value));
    DwmSetWindowAttribute(handle, 33, &cornerPreference, sizeof(cornerPreference));
    DwmSetWindowAttribute(handle, 34, &borderColor, sizeof(borderColor));
}

void ShellIntegration::startSystemMove(QQuickWindow *window)
{
    if (window)
        window->startSystemMove();
}

void ShellIntegration::startSystemResize(QQuickWindow *window, int edges)
{
    if (window)
        window->startSystemResize(Qt::Edges(edges));
}

void ShellIntegration::beginManualResize(QQuickWindow *window, int edges,
                                         const QPoint &cursorGlobal)
{
    if (!window || edges == 0)
        return;
    m_resizeWindow = window;
    m_resizeEdges = edges;
    m_resizeCursor = cursorGlobal;
    m_resizeStart = window->geometry();
    if (!m_resizeTimer) {
        m_resizeTimer = new QTimer(this);
        m_resizeTimer->setInterval(10);
        QObject::connect(m_resizeTimer, &QTimer::timeout, this, [this]() {
            // The button going up ends the drag, wherever the pointer is.
            if (!(GetAsyncKeyState(VK_LBUTTON) & 0x8000)) {
                endManualResize();
                return;
            }
            POINT cursor;
            if (!GetCursorPos(&cursor))
                return;
            const qreal dpr = m_resizeWindow ? m_resizeWindow->devicePixelRatio() : 1.0;
            updateManualResizeCursor(QPoint(qRound(cursor.x / dpr), qRound(cursor.y / dpr)));
        });
    }
    m_resizeTimer->start();
}

void ShellIntegration::updateManualResizeCursor(const QPoint &cursorGlobal)
{
    if (!m_resizeWindow)
        return;
    const QRect start = m_resizeStart;
    const QPoint delta = cursorGlobal - m_resizeCursor;
    const QSize minimum = m_resizeWindow->minimumSize();
    const int minWidth = qMax(1, minimum.width());
    const int minHeight = qMax(1, minimum.height());

    QRect target = start;
    if (m_resizeEdges & 1) {
        // The right edge stays put while the left one follows the pointer.
        const int width = qMax(minWidth, start.width() - delta.x());
        target.setLeft(start.right() - width + 1);
    } else if (m_resizeEdges & 4) {
        target.setWidth(qMax(minWidth, start.width() + delta.x()));
    }
    if (m_resizeEdges & 2) {
        const int height = qMax(minHeight, start.height() - delta.y());
        target.setTop(start.bottom() - height + 1);
    } else if (m_resizeEdges & 8) {
        target.setHeight(qMax(minHeight, start.height() + delta.y()));
    }
    if (target != m_resizeWindow->geometry())
        m_resizeWindow->setGeometry(target);
}

void ShellIntegration::watchResizeRelease()
{
    if (!m_releaseTimer) {
        m_releaseTimer = new QTimer(this);
        m_releaseTimer->setInterval(30);
        QObject::connect(m_releaseTimer, &QTimer::timeout, this, [this]() {
            if (GetAsyncKeyState(VK_LBUTTON) & 0x8000)
                return;
            m_releaseTimer->stop();
            emit resizeFinished();
        });
    }
    m_releaseTimer->start();
}

void ShellIntegration::endManualResize()
{
    if (m_resizeTimer)
        m_resizeTimer->stop();
    m_resizeWindow = nullptr;
    m_resizeEdges = 0;
}

void ShellIntegration::showSystemMenu(QQuickWindow *window, qreal x, qreal y)
{
    if (!window)
        return;
    const HWND handle = reinterpret_cast<HWND>(window->winId());
    const HMENU menu = GetSystemMenu(handle, FALSE);
    if (!menu) {
        qWarning() << "Unable to obtain the window system menu:" << GetLastError();
        return;
    }
    const bool maximized = window->windowState() == Qt::WindowMaximized;
    EnableMenuItem(menu, SC_RESTORE, MF_BYCOMMAND | (maximized ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(menu, SC_MAXIMIZE, MF_BYCOMMAND | (maximized ? MF_GRAYED : MF_ENABLED));
    EnableMenuItem(menu, SC_MOVE, MF_BYCOMMAND | (maximized ? MF_GRAYED : MF_ENABLED));
    EnableMenuItem(menu, SC_SIZE, MF_BYCOMMAND | (maximized ? MF_GRAYED : MF_ENABLED));
    POINT position{qRound(x * window->devicePixelRatio()),
                   qRound(y * window->devicePixelRatio())};
    if (!ClientToScreen(handle, &position)) {
        qWarning() << "Unable to position the window system menu:" << GetLastError();
        return;
    }
    const UINT command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                       position.x, position.y, 0, handle, nullptr);
    if (command)
        PostMessageW(handle, WM_SYSCOMMAND, command, 0);
}

QString ShellIntegration::fileTypeName(const QString &suffix) const
{
    const QString s = suffix.toLower();
    static const QHash<QString, QString> names = {
        { QStringLiteral("jpg"), QStringLiteral("JPEG 鍥剧墖") },
        { QStringLiteral("jpeg"), QStringLiteral("JPEG 鍥剧墖") },
        { QStringLiteral("png"), QStringLiteral("PNG 鍥剧墖") },
        { QStringLiteral("apng"), QStringLiteral("APNG 鍔ㄧ敾") },
        { QStringLiteral("gif"), QStringLiteral("GIF 鍥剧墖") },
        { QStringLiteral("bmp"), QStringLiteral("BMP 鍥剧墖") },
        { QStringLiteral("webp"), QStringLiteral("WebP 鍥剧墖") },
        { QStringLiteral("tif"), QStringLiteral("TIFF 鍥剧墖") },
        { QStringLiteral("tiff"), QStringLiteral("TIFF 鍥剧墖") },
        { QStringLiteral("svg"), QStringLiteral("SVG 鍥剧墖") },
        { QStringLiteral("heic"), QStringLiteral("HEIF 鍥剧墖") },
        { QStringLiteral("heif"), QStringLiteral("HEIF 鍥剧墖") },
        { QStringLiteral("avif"), QStringLiteral("AVIF 鍥剧墖") },
        { QStringLiteral("ico"), QStringLiteral("鍥炬爣") },
        { QStringLiteral("mp4"), QStringLiteral("MP4 瑙嗛") },
        { QStringLiteral("m4v"), QStringLiteral("MP4 瑙嗛") },
        { QStringLiteral("mov"), QStringLiteral("QuickTime 瑙嗛") },
        { QStringLiteral("mkv"), QStringLiteral("Matroska 瑙嗛") },
        { QStringLiteral("webm"), QStringLiteral("WebM 瑙嗛") },
        { QStringLiteral("avi"), QStringLiteral("AVI 瑙嗛") },
        { QStringLiteral("wmv"), QStringLiteral("Windows Media 瑙嗛") },
        { QStringLiteral("mpg"), QStringLiteral("MPEG 瑙嗛") },
        { QStringLiteral("mpeg"), QStringLiteral("MPEG 瑙嗛") }
    };
    const auto it = names.constFind(s);
    if (it != names.constEnd())
        return *it;
    if (FormatRegistry::kindForSuffix(s) == Kind::Video)
        return QStringLiteral("瑙嗛鏂囦欢");
    if (FormatRegistry::kindForSuffix(s) == Kind::Image)
        return QStringLiteral("鍥剧墖鏂囦欢");
    return QStringLiteral("鏂囦欢");
}

QString ShellIntegration::formatDuration(qint64 milliseconds) const
{
    if (milliseconds <= 0)
        return QStringLiteral("00:00");
    const qint64 totalSeconds = milliseconds / 1000;
    const qint64 seconds = totalSeconds % 60;
    const qint64 minutes = (totalSeconds / 60) % 60;
    const qint64 hours = totalSeconds / 3600;
    if (hours > 0) {
        return QStringLiteral("%1:%2:%3")
            .arg(hours)
            .arg(minutes, 2, 10, QLatin1Char('0'))
            .arg(seconds, 2, 10, QLatin1Char('0'));
    }
    return QStringLiteral("%1:%2")
        .arg(minutes, 2, 10, QLatin1Char('0'))
        .arg(seconds, 2, 10, QLatin1Char('0'));
}

} // namespace pv
