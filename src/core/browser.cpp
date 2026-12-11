#include "browser.h"

#include "appsettings.h"
#include "formatregistry.h"
#include "mediamodel.h"
#include "mediascanner.h"
#include "platformutils.h"

#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <QUrl>

namespace pv {

namespace {

QStringList s_initialPaths;
// Paths sent by a second process before/after the window exists.
QStringList s_pendingExternal;
Browser *s_externalTarget = nullptr;

} // namespace

Browser::Browser(QObject *parent)
    : QObject(parent)
{
    qRegisterMetaType<MediaItemList>("pv::MediaItemList");
    if (!s_externalTarget)
        s_externalTarget = this;

    m_model = new MediaModel(this);
    m_scanner = new MediaScanner(this);

    connect(m_scanner, &MediaScanner::batchReady, this,
            [this](quint64 generation, const MediaItemList &items) {
                if (generation != m_generation)
                    return;
                m_model->appendItems(items);
                m_scannedCount += items.size();
                emit scannedCountChanged();
            });

    connect(m_scanner, &MediaScanner::finished, this,
            [this](quint64 generation, int total, const QStringList &failedRoots) {
                if (generation != m_generation)
                    return;
                Q_UNUSED(total)
                m_model->finishScan();
                m_busy = false;
                emit busyChanged();
                updateStatus(failedRoots);

                if (!m_pendingView.isEmpty()) {
                    const QString pending = m_pendingView;
                    m_pendingView.clear();
                    emit viewerRequested(pending);
                }
            });

    AppSettings *settings = AppSettings::instance();
    m_model->setSortKey(settings->sortKey());
    m_model->setSortAscending(settings->sortAscending());
    m_model->setGroupByDate(settings->groupByDate());

    connect(settings, &AppSettings::sortChanged, this, [this, settings]() {
        m_model->setSortKey(settings->sortKey());
        m_model->setSortAscending(settings->sortAscending());
    });
    connect(settings, &AppSettings::groupByDateChanged, this, [this, settings]() {
        m_model->setGroupByDate(settings->groupByDate());
    });
    // The switches in the settings dialog write to AppSettings directly, so the
    // view must refresh itself when they change.
    connect(settings, &AppSettings::recursiveChanged, this, [this]() {
        if (!m_suppressRescan)
            startScan();
    });
    connect(settings, &AppSettings::includeHiddenChanged, this, [this]() {
        if (!m_suppressRescan)
            startScan();
    });

    loadRoots();
}

void Browser::setInitialPaths(const QStringList &paths)
{
    s_initialPaths = paths;
}

QStringList Browser::takeInitialPaths()
{
    const QStringList paths = s_initialPaths;
    s_initialPaths.clear();
    return paths;
}

void Browser::postExternalOpen(const QString &path)
{
    if (path.isEmpty())
        return;
    s_pendingExternal.append(path);
    if (s_externalTarget)
        s_externalTarget->flushExternalOpens();
}

void Browser::flushExternalOpens()
{
    if (s_pendingExternal.isEmpty())
        return;
    const QStringList paths = s_pendingExternal;
    s_pendingExternal.clear();
    for (const QString &path : paths)
        openExternalPath(path);
}

void Browser::loadRoots()
{
    m_roots.clear();
    const QVariantList saved = AppSettings::instance()->loadRoots();
    for (const QVariant &entry : saved) {
        const QVariantMap map = entry.toMap();
        Root root;
        root.path = QDir::cleanPath(QDir::fromNativeSeparators(
            map.value(QStringLiteral("path")).toString()));
        // Older builds stored a boolean that was always written as false, so it
        // carries no user intent: those folders follow the global setting now.
        root.recursion = map.contains(QStringLiteral("recursion"))
                             ? map.value(QStringLiteral("recursion")).toInt()
                             : -1;
        if (!root.path.isEmpty())
            m_roots.append(root);
    }

    if (m_roots.isEmpty()) {
        const QString pictures = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
        if (!pictures.isEmpty() && QFileInfo(pictures).isDir())
            m_roots.append({ QDir::cleanPath(pictures), -1 });
    }
    emit rootsChanged();
}

void Browser::saveRoots() const
{
    QVariantList list;
    list.reserve(m_roots.size());
    for (const Root &root : m_roots) {
        QVariantMap map;
        map.insert(QStringLiteral("path"), root.path);
        map.insert(QStringLiteral("recursion"), root.recursion);
        map.insert(QStringLiteral("recursive"), effectiveRecursion(root));
        list.append(map);
    }
    AppSettings::instance()->saveRoots(list);
}

QVariantList Browser::roots() const
{
    QVariantList list;
    list.reserve(m_roots.size());
    for (const Root &root : m_roots) {
        QVariantMap map;
        map.insert(QStringLiteral("path"), root.path);
        map.insert(QStringLiteral("name"), folderDisplayName(root.path));
        map.insert(QStringLiteral("recursive"), effectiveRecursion(root));
        map.insert(QStringLiteral("recursionMode"), root.recursion);
        map.insert(QStringLiteral("exists"), QFileInfo(root.path).isDir());
        list.append(map);
    }
    return list;
}

QString Browser::folderDisplayName(const QString &path) const
{
    const QFileInfo info(path);
    const QString name = info.fileName();
    if (!name.isEmpty())
        return name;
    const QString absolute = info.absoluteFilePath();
    return absolute.isEmpty() ? path : absolute;
}

bool Browser::isFolder(const QString &path) const
{
    return QFileInfo(path).isDir();
}

bool Browser::recursive() const
{
    return AppSettings::instance()->recursive();
}

bool Browser::includeHidden() const
{
    return AppSettings::instance()->includeHidden();
}

void Browser::setRecursive(bool value)
{
    if (recursive() == value)
        return;
    // The connection in the constructor restarts the scan.
    AppSettings::instance()->setRecursive(value);
    emit recursiveChanged();
}

void Browser::setIncludeHidden(bool value)
{
    if (includeHidden() == value)
        return;
    AppSettings::instance()->setIncludeHidden(value);
    emit includeHiddenChanged();
}

QString Browser::title() const
{
    if (showingAllRoots())
        return QStringLiteral("所有文件夹");
    return folderDisplayName(m_currentFolder);
}

void Browser::restoreSession()
{
    const QStringList initial = takeInitialPaths();
    if (!initial.isEmpty()) {
        for (const QString &path : initial)
            openExternalPath(path);
        flushExternalOpens();
        return;
    }

    flushExternalOpens();
    if (!s_pendingExternal.isEmpty())
        return;

    const QVariantMap session = AppSettings::instance()->lastSession();
    const QString folder = session.value(QStringLiteral("folder")).toString();
    if (!folder.isEmpty() && QFileInfo(folder).isDir()) {
        openFolderPath(folder, recursive());
        return;
    }
    if (!m_roots.isEmpty()) {
        openFolderPath(m_roots.first().path, effectiveRecursion(m_roots.first()));
        return;
    }
    showAllRoots();
}

void Browser::openFolder(const QUrl &url, bool recursiveScan)
{
    openFolderPath(localPath(url), recursiveScan);
}

void Browser::openFolderPath(const QString &path, bool recursiveScan)
{
    const QString cleaned = QDir::cleanPath(QDir::fromNativeSeparators(path));
    if (!QFileInfo(cleaned).isDir())
        return;
    m_currentFolder = cleaned;
    // The folder keeps the recursion it had when it was opened: the first time
    // it is opened the current global default is stored for it, so changing the
    // global switch later does not silently change this folder's behaviour.
    bool materialized = false;
    for (Root &root : m_roots) {
        if (root.path.compare(cleaned, Qt::CaseInsensitive) != 0 || root.recursion >= 0)
            continue;
        root.recursion = recursiveScan ? 1 : 0;
        materialized = true;
    }
    if (materialized) {
        saveRoots();
        emit rootsChanged();
    }
    // A folder that is not in the sidebar still follows (and updates) the global
    // default.
    if (recursionModeForPath(cleaned) < 0
        && AppSettings::instance()->recursive() != recursiveScan) {
        m_suppressRescan = true;
        AppSettings::instance()->setRecursive(recursiveScan);
        m_suppressRescan = false;
        emit recursiveChanged();
    }
    AppSettings::instance()->saveLastSession(m_currentFolder, QString());
    emit currentFolderChanged();
    startScan();
}

void Browser::openFile(const QString &path)
{
    const QFileInfo info(path);
    if (!info.exists())
        return;
    if (info.isDir()) {
        openFolderPath(info.absoluteFilePath(), recursive());
        return;
    }
    m_pendingView = info.absoluteFilePath();
    openFolderPath(info.absolutePath(), recursive());
}

void Browser::openPathOrFolder(const QString &path)
{
    openFile(path);
}

void Browser::openExternalPath(const QString &path)
{
    const QFileInfo info(QDir::cleanPath(QDir::fromNativeSeparators(path)));
    if (!info.exists())
        return;

    const QString folder = info.isDir() ? info.absoluteFilePath() : info.absolutePath();
    if (folder.isEmpty())
        return;

    if (AppSettings::instance()->rememberOpenedFolder()) {
        // Saved in the folder list, exactly like folders added through the UI.
        addRootInternal(folder);
    } else if (!isSavedRoot(folder)) {
        bool known = false;
        for (const QString &temp : std::as_const(m_tempRoots)) {
            if (temp.compare(folder, Qt::CaseInsensitive) == 0) {
                known = true;
                break;
            }
        }
        if (!known) {
            m_tempRoots.append(folder);
            emit tempRootsChanged();
        }
    }

    if (info.isDir())
        openFolderPath(folder, recursive());
    else
        openFile(info.absoluteFilePath());
}

bool Browser::isSavedRoot(const QString &path) const
{
    for (const Root &root : m_roots) {
        if (root.path.compare(path, Qt::CaseInsensitive) == 0)
            return true;
    }
    return false;
}

QVariantList Browser::tempRoots() const
{
    QVariantList list;
    list.reserve(m_tempRoots.size());
    for (const QString &path : m_tempRoots) {
        const QFileInfo info(path);
        QVariantMap map;
        map.insert(QStringLiteral("path"), path);
        map.insert(QStringLiteral("name"), info.fileName().isEmpty() ? path : info.fileName());
        map.insert(QStringLiteral("exists"), info.exists());
        list.append(map);
    }
    return list;
}

void Browser::removeTempRoot(const QString &path)
{
    const QString cleaned = QDir::cleanPath(QDir::fromNativeSeparators(path));
    for (int i = 0; i < m_tempRoots.size(); ++i) {
        if (m_tempRoots.at(i).compare(cleaned, Qt::CaseInsensitive) != 0)
            continue;
        m_tempRoots.removeAt(i);
        emit tempRootsChanged();
        return;
    }
}

void Browser::promoteTempRoot(const QString &path)
{
    const QString cleaned = QDir::cleanPath(QDir::fromNativeSeparators(path));
    if (!addRootInternal(cleaned))
        return;
    // It is a normal folder now, so it leaves the temporary area.
    removeTempRoot(cleaned);
}

void Browser::addRoot(const QUrl &url)
{
    addRootPath(localPath(url));
}

bool Browser::addRootInternal(const QString &path)
{
    const QString cleaned = QDir::cleanPath(QDir::fromNativeSeparators(path));
    if (cleaned.isEmpty() || !QFileInfo(cleaned).isDir())
        return false;
    for (const Root &root : m_roots) {
        if (root.path.compare(cleaned, Qt::CaseInsensitive) == 0)
            return false;
    }
    m_roots.append({ cleaned, recursive() ? 1 : 0 });
    saveRoots();
    emit rootsChanged();
    // A folder that was only temporary is saved now, so drop the temp entry.
    for (int i = 0; i < m_tempRoots.size(); ++i) {
        if (m_tempRoots.at(i).compare(cleaned, Qt::CaseInsensitive) == 0) {
            m_tempRoots.removeAt(i);
            emit tempRootsChanged();
            break;
        }
    }
    return true;
}

void Browser::setRootRecursion(const QString &path, int mode)
{
    const QString cleaned = QDir::cleanPath(QDir::fromNativeSeparators(path));
    for (Root &root : m_roots) {
        if (root.path.compare(cleaned, Qt::CaseInsensitive) != 0)
            continue;
        const int clamped = mode < 0 ? -1 : (mode > 0 ? 1 : 0);
        if (root.recursion == clamped)
            return;
        root.recursion = clamped;
        saveRoots();
        emit rootsChanged();
        if (showingAllRoots() || m_currentFolder.compare(cleaned, Qt::CaseInsensitive) == 0)
            emit currentFolderChanged();
        if (showingAllRoots() || m_currentFolder.compare(cleaned, Qt::CaseInsensitive) == 0)
            startScan();
        return;
    }
}

int Browser::rootRecursion(const QString &path) const
{
    return recursionModeForPath(QDir::cleanPath(QDir::fromNativeSeparators(path)));
}

bool Browser::currentFolderRecursive() const
{
    if (m_currentFolder.isEmpty())
        return recursive();
    const int mode = recursionModeForPath(m_currentFolder);
    return mode < 0 ? recursive() : mode > 0;
}

void Browser::includeSubfoldersInCurrentFolder()
{
    if (m_currentFolder.isEmpty()) {
        setRecursive(true);
        return;
    }
    if (recursionModeForPath(m_currentFolder) < 0)
        addRootInternal(m_currentFolder);
    setRootRecursion(m_currentFolder, 1);
}

bool Browser::effectiveRecursion(const Root &root) const
{
    if (root.recursion < 0)
        return recursive();
    return root.recursion > 0;
}

int Browser::recursionModeForPath(const QString &path) const
{
    const QString cleaned = QDir::cleanPath(QDir::fromNativeSeparators(path));
    for (const Root &root : m_roots) {
        if (root.path.compare(cleaned, Qt::CaseInsensitive) == 0)
            return root.recursion;
    }
    return -1;
}

void Browser::addRootPath(const QString &path)
{
    if (!addRootInternal(path))
        return;
    showAllRoots();
}

void Browser::removeRoot(const QString &path)
{
    const QString cleaned = QDir::cleanPath(QDir::fromNativeSeparators(path));
    for (int i = 0; i < m_roots.size(); ++i) {
        if (m_roots.at(i).path.compare(cleaned, Qt::CaseInsensitive) == 0) {
            m_roots.removeAt(i);
            saveRoots();
            emit rootsChanged();
            if (showingAllRoots())
                startScan();
            return;
        }
    }
}

void Browser::moveRoot(int from, int to)
{
    if (from < 0 || from >= m_roots.size() || to < 0 || to >= m_roots.size() || from == to)
        return;
    m_roots.move(from, to);
    saveRoots();
    emit rootsChanged();
    // The order of the roots is also the order of the "所有文件夹" view.
    if (showingAllRoots())
        startScan();
}

void Browser::showAllRoots()
{
    m_currentFolder.clear();
    AppSettings::instance()->saveLastSession(QString(), QString());
    emit currentFolderChanged();
    startScan();
}

void Browser::refresh()
{
    startScan();
}

void Browser::applySort(const QString &key, bool ascending)
{
    AppSettings *settings = AppSettings::instance();
    settings->setSortKey(key);
    settings->setSortAscending(ascending);
    m_model->setSortKey(key);
    m_model->setSortAscending(ascending);
}

void Browser::setFilterText(const QString &text)
{
    m_model->setFilterText(text);
}

void Browser::handleDroppedUrls(const QList<QUrl> &urls)
{
    QStringList folders;
    QStringList files;
    for (const QUrl &url : urls) {
        const QString path = localPath(url);
        const QFileInfo info(path);
        if (info.isDir())
            folders.append(info.absoluteFilePath());
        else if (info.exists())
            files.append(info.absoluteFilePath());
    }

    if (!folders.isEmpty()) {
        for (const QString &folder : folders)
            addRootInternal(folder);
        showAllRoots();
        return;
    }
    if (!files.isEmpty())
        openFile(files.first());
}

void Browser::saveSelectedPath(const QString &path)
{
    AppSettings::instance()->saveLastSession(currentFolder(), path);
}

QList<ScanRoot> Browser::scanRoots() const
{
    if (!m_currentFolder.isEmpty()) {
        const int mode = recursionModeForPath(m_currentFolder);
        return { { m_currentFolder, mode < 0 ? recursive() : mode > 0 } };
    }

    QList<ScanRoot> roots;
    roots.reserve(m_roots.size());
    for (const Root &root : m_roots) {
        if (QFileInfo(root.path).isDir())
            roots.append({ root.path, effectiveRecursion(root) });
    }
    return roots;
}

void Browser::startScan()
{
    ++m_generation;
    const quint64 generation = m_generation;

    m_scannedCount = 0;
    emit scannedCountChanged();
    m_model->clear();
    m_model->setFilterText(QString());

    m_busy = true;
    emit busyChanged();
    m_statusText = QStringLiteral("正在加载…");
    emit statusTextChanged();

    m_scanner->requestScan(generation, scanRoots(), includeHidden());
}

void Browser::updateStatus(const QStringList &failedRoots)
{
    const int count = m_model->count();
    if (!failedRoots.isEmpty()) {
        m_statusText = QStringLiteral("共 %1 个项目 · %2 个文件夹无法访问")
                           .arg(count)
                           .arg(failedRoots.size());
    } else {
        m_statusText = QStringLiteral("共 %1 个项目").arg(count);
    }
    emit statusTextChanged();
}

} // namespace pv
