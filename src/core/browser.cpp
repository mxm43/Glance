#include "browser.h"

#include "appsettings.h"
#include "formatregistry.h"
#include "mediaindex.h"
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
    // The index was emptied in the settings: list the folder from scratch.
    connect(MediaIndex::instance(), &MediaIndex::cleared, this, &Browser::refresh);
    connect(m_scanner, &MediaScanner::itemsUpdated, this,
            [this](quint64 generation, const MediaItemList &items) {
                if (generation == m_generation)
                    m_model->updateItems(items);
            });
    connect(m_scanner, &MediaScanner::itemsRemoved, this,
            [this](quint64 generation, const QStringList &paths) {
                if (generation != m_generation)
                    return;
                m_model->removePaths(paths);
                m_scannedCount = qMax(0, m_scannedCount - int(paths.size()));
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
    m_model->setGroupMode(settings->groupMode());

    connect(settings, &AppSettings::sortChanged, this, [this, settings]() {
        m_model->setSortKey(settings->sortKey());
        m_model->setSortAscending(settings->sortAscending());
    });
    connect(settings, &AppSettings::groupModeChanged, this, [this, settings]() {
        m_model->setGroupMode(settings->groupMode());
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
    m_folderOrder.clear();
    syncFolderOrder();
    emit rootsChanged();
    emit folderOrderChanged();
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

    registerExternalFolder(folder);

    if (info.isDir())
        openFolderPath(folder, recursive());
    else
        openFile(info.absoluteFilePath());
}

void Browser::registerExternalFolder(const QString &folder)
{
    if (AppSettings::instance()->rememberOpenedFolder()) {
        // Saved in the folder list, exactly like folders added through the UI.
        addRootInternal(folder);
        return;
    }
    if (isSavedRoot(folder))
        return;
    for (const QString &temp : std::as_const(m_tempRoots)) {
        if (temp.compare(folder, Qt::CaseInsensitive) == 0)
            return;
    }
    m_tempRoots.append(folder);
    syncFolderOrder();
    emit tempRootsChanged();
    emit folderOrderChanged();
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

QVariantList Browser::folderRows() const
{
    QVariantList list;
    list.reserve(m_folderOrder.size());
    for (const QString &path : m_folderOrder) {
        const bool pinned = isSavedRoot(path);
        QVariantMap map;
        map.insert(QStringLiteral("path"), path);
        map.insert(QStringLiteral("name"), folderDisplayName(path));
        map.insert(QStringLiteral("exists"), QFileInfo(path).isDir());
        map.insert(QStringLiteral("pinned"), pinned);
        list.append(map);
    }
    return list;
}

// Keeps the visual order and the two lists telling the same story: entries that
// are no longer in either list leave the order, and what is left follows the
// order, so the saved list keeps the order the user arranged.
void Browser::syncFolderOrder()
{
    QStringList known;
    known.reserve(m_roots.size() + m_tempRoots.size());
    for (const Root &root : std::as_const(m_roots))
        known.append(root.path);
    for (const QString &temp : std::as_const(m_tempRoots))
        known.append(temp);

    const auto indexOf = [&known](const QString &path) {
        for (int i = 0; i < known.size(); ++i) {
            if (known.at(i).compare(path, Qt::CaseInsensitive) == 0)
                return i;
        }
        return -1;
    };

    QStringList order;
    order.reserve(known.size());
    for (const QString &path : std::as_const(m_folderOrder)) {
        const int index = indexOf(path);
        if (index >= 0 && !order.contains(known.at(index), Qt::CaseInsensitive))
            order.append(known.at(index));
    }
    // Anything the order did not know about yet goes to the end, saved folders
    // first, so a newly added folder shows up where it is expected.
    for (const Root &root : std::as_const(m_roots)) {
        if (!order.contains(root.path, Qt::CaseInsensitive))
            order.append(root.path);
    }
    for (const QString &temp : std::as_const(m_tempRoots)) {
        if (!order.contains(temp, Qt::CaseInsensitive))
            order.append(temp);
    }
    m_folderOrder = order;

    // The saved list follows the visual order, so a drag between a saved and a
    // temporary folder is still remembered for the saved one.
    QVector<Root> roots;
    roots.reserve(m_roots.size());
    for (const QString &path : std::as_const(m_folderOrder)) {
        for (const Root &root : std::as_const(m_roots)) {
            if (root.path.compare(path, Qt::CaseInsensitive) != 0)
                continue;
            bool taken = false;
            for (const Root &already : std::as_const(roots)) {
                if (already.path.compare(root.path, Qt::CaseInsensitive) == 0) {
                    taken = true;
                    break;
                }
            }
            // Copying the struct keeps the recursion setting with the entry.
            if (!taken)
                roots.append(root);
            break;
        }
    }
    if (roots.size() == m_roots.size())
        m_roots = roots;

    QStringList temp;
    temp.reserve(m_tempRoots.size());
    for (const QString &path : std::as_const(m_folderOrder)) {
        for (const QString &entry : std::as_const(m_tempRoots)) {
            if (entry.compare(path, Qt::CaseInsensitive) == 0
                    && !temp.contains(entry, Qt::CaseInsensitive)) {
                temp.append(entry);
                break;
            }
        }
    }
    if (temp.size() == m_tempRoots.size())
        m_tempRoots = temp;
}

void Browser::publishFolders()
{
    syncFolderOrder();
    saveRoots();
    emit rootsChanged();
    emit tempRootsChanged();
    emit folderOrderChanged();
    if (showingAllRoots())
        startScan();
}

void Browser::moveFolderRow(int from, int to)
{
    syncFolderOrder();
    const int count = m_folderOrder.size();
    if (from < 0 || from >= count || to < 0 || to >= count || from == to)
        return;
    m_folderOrder.move(from, to);
    publishFolders();
}

void Browser::removeTempRoot(const QString &path)
{
    const QString cleaned = QDir::cleanPath(QDir::fromNativeSeparators(path));
    for (int i = 0; i < m_tempRoots.size(); ++i) {
        if (m_tempRoots.at(i).compare(cleaned, Qt::CaseInsensitive) != 0)
            continue;
        m_tempRoots.removeAt(i);
        syncFolderOrder();
        emit tempRootsChanged();
        emit folderOrderChanged();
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

void Browser::demoteRoot(const QString &path)
{
    const QString cleaned = QDir::cleanPath(QDir::fromNativeSeparators(path));
    int index = -1;
    for (int i = 0; i < m_roots.size(); ++i) {
        if (m_roots.at(i).path.compare(cleaned, Qt::CaseInsensitive) == 0) {
            index = i;
            break;
        }
    }
    if (index < 0)
        return;

    m_roots.removeAt(index);
    bool known = false;
    for (const QString &temp : std::as_const(m_tempRoots)) {
        if (temp.compare(cleaned, Qt::CaseInsensitive) == 0) {
            known = true;
            break;
        }
    }
    if (!known)
        m_tempRoots.append(cleaned);

    // It keeps its place in the list and stays browsable; it just stops being
    // one of the saved folders.
    syncFolderOrder();
    saveRoots();
    emit rootsChanged();
    emit tempRootsChanged();
    emit folderOrderChanged();

    // The folder no longer belongs to "所有文件夹".
    if (showingAllRoots())
        startScan();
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
    syncFolderOrder();
    saveRoots();
    emit rootsChanged();
    emit folderOrderChanged();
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

void Browser::browseFolder(const QUrl &url)
{
    browseFolderPath(localPath(url));
}

void Browser::browseFolderPath(const QString &path)
{
    const QString cleaned = QDir::cleanPath(QDir::fromNativeSeparators(path));
    if (cleaned.isEmpty() || !QFileInfo(cleaned).isDir())
        return;
    openFolderPath(cleaned, recursive());
    // An already saved folder stays as it is; anything else only joins the
    // unpinned part of the list, where the pin button can pick it up.
    if (isSavedRoot(cleaned))
        return;
    bool known = false;
    for (const QString &temp : std::as_const(m_tempRoots)) {
        if (temp.compare(cleaned, Qt::CaseInsensitive) == 0) {
            known = true;
            break;
        }
    }
    if (known)
        return;
    m_tempRoots.append(cleaned);
    syncFolderOrder();
    emit tempRootsChanged();
    emit folderOrderChanged();
}

void Browser::removeRoot(const QString &path)
{
    const QString cleaned = QDir::cleanPath(QDir::fromNativeSeparators(path));
    for (int i = 0; i < m_roots.size(); ++i) {
        if (m_roots.at(i).path.compare(cleaned, Qt::CaseInsensitive) == 0) {
            m_roots.removeAt(i);
            syncFolderOrder();
            saveRoots();
            emit rootsChanged();
            emit folderOrderChanged();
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
    // The saved order is part of the folder list order now, so a move between
    // two saved folders goes through the same path as a drag in the sidebar.
    syncFolderOrder();
    const auto visualIndex = [this](const QString &path) {
        for (int i = 0; i < m_folderOrder.size(); ++i) {
            if (m_folderOrder.at(i).compare(path, Qt::CaseInsensitive) == 0)
                return i;
        }
        return -1;
    };
    const int visualFrom = visualIndex(m_roots.at(from).path);
    const int visualTo = visualIndex(m_roots.at(to).path);
    if (visualFrom < 0 || visualTo < 0)
        return;
    moveFolderRow(visualFrom, visualTo);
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

    // Dropped folders join the temporary area (or the saved list, when the
    // settings ask for it) and the first one is opened.
    if (!folders.isEmpty()) {
        for (const QString &folder : folders)
            registerExternalFolder(folder);
        openFolderPath(folders.first(), recursive());
        return;
    }
    if (!files.isEmpty())
        openExternalPath(files.first());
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
    // A scan of the previous roots may still be walking a huge (or slow,
    // network) folder. The scanner has a single worker, so without this the
    // new scan only starts after that one finishes and the view keeps spinning.
    m_scanner->cancel();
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
