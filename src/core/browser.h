#pragma once

#include "mediaitem.h"
#include "mediamodel.h"
#include "mediascanner.h"

#include <QObject>
#include <QStringList>
#include <QUrl>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

namespace pv {

class MediaScanner;
class FavoritesManager;

// Owns the current browsing session: the list of directory roots, the scanned
// media model, and the (re)scan lifecycle.
class Browser : public QObject
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(pv::MediaModel *model READ model CONSTANT)
    Q_PROPERTY(QVariantList roots READ roots NOTIFY rootsChanged)
    // Folders opened from outside (Explorer, command line) that are not saved
    // in the folder list; only shown while they are open.
    Q_PROPERTY(QVariantList tempRoots READ tempRoots NOTIFY tempRootsChanged)
    Q_PROPERTY(QString currentFolder READ currentFolder NOTIFY currentFolderChanged)
    Q_PROPERTY(QString title READ title NOTIFY currentFolderChanged)
    Q_PROPERTY(bool showingAllRoots READ showingAllRoots NOTIFY currentFolderChanged)
    Q_PROPERTY(bool currentFolderRecursive READ currentFolderRecursive NOTIFY currentFolderChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(int scannedCount READ scannedCount NOTIFY scannedCountChanged)
    Q_PROPERTY(bool recursive READ recursive WRITE setRecursive NOTIFY recursiveChanged)
    Q_PROPERTY(bool includeHidden READ includeHidden WRITE setIncludeHidden NOTIFY includeHiddenChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusTextChanged)

public:
    explicit Browser(QObject *parent = nullptr);

    static void setInitialPaths(const QStringList &paths);
    // Paths handed over by another process (single instance) are queued here
    // until a window is ready to show them.
    static void postExternalOpen(const QString &path);

    MediaModel *model() const { return m_model; }
    QVariantList roots() const;
    QVariantList tempRoots() const;
    QString currentFolder() const { return m_currentFolder; }
    QString title() const;
    bool showingAllRoots() const { return m_currentFolder.isEmpty(); }
    bool currentFolderRecursive() const;
    bool busy() const { return m_busy; }
    int scannedCount() const { return m_scannedCount; }
    bool recursive() const;
    bool includeHidden() const;
    QString statusText() const { return m_statusText; }

    void setRecursive(bool value);
    void setIncludeHidden(bool value);

    Q_INVOKABLE void restoreSession();
    Q_INVOKABLE void openFolder(const QUrl &url, bool recursive);
    Q_INVOKABLE void openFolderPath(const QString &path, bool recursive);
    Q_INVOKABLE void openFile(const QString &path);
    Q_INVOKABLE void openPathOrFolder(const QString &path);
    // Opening from outside the app: the folder is remembered according to the
    // settings, otherwise it lands in the temporary folder list.
    Q_INVOKABLE void openExternalPath(const QString &path);
    Q_INVOKABLE void removeTempRoot(const QString &path);
    Q_INVOKABLE void promoteTempRoot(const QString &path);
    Q_INVOKABLE void addRoot(const QUrl &url);
    Q_INVOKABLE void addRootPath(const QString &path);
    Q_INVOKABLE void removeRoot(const QString &path);
    // Drag-and-drop reordering of the sidebar folder list.
    Q_INVOKABLE void moveRoot(int from, int to);
    // -1 follows the global setting, 0 is never recursive, 1 always.
    Q_INVOKABLE void setRootRecursion(const QString &path, int mode);
    Q_INVOKABLE int rootRecursion(const QString &path) const;
    // Turns recursion on for the folder being browsed (adds it as a root first
    // when it was opened from outside the sidebar).
    Q_INVOKABLE void includeSubfoldersInCurrentFolder();
    Q_INVOKABLE void showAllRoots();
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void applySort(const QString &key, bool ascending);
    Q_INVOKABLE void setFilterText(const QString &text);
    Q_INVOKABLE void handleDroppedUrls(const QList<QUrl> &urls);
    Q_INVOKABLE QString folderDisplayName(const QString &path) const;
    Q_INVOKABLE bool isFolder(const QString &path) const;
    Q_INVOKABLE QStringList takeInitialPaths();
    Q_INVOKABLE void saveSelectedPath(const QString &path);

signals:
    void rootsChanged();
    void tempRootsChanged();
    void currentFolderChanged();
    void busyChanged();
    void scannedCountChanged();
    void recursiveChanged();
    void includeHiddenChanged();
    void statusTextChanged();
    void viewerRequested(const QString &path);

private:
    struct Root
    {
        QString path;
        // -1: follow the global setting, 0: only this folder, 1: include subfolders.
        int recursion = -1;
    };

    void startScan();
    void updateStatus(const QStringList &failedRoots = {});
    QList<ScanRoot> scanRoots() const;
    bool effectiveRecursion(const Root &root) const;
    int recursionModeForPath(const QString &path) const;
    void loadRoots();
    void saveRoots() const;
    bool addRootInternal(const QString &path);
    bool isSavedRoot(const QString &path) const;
    void flushExternalOpens();

    MediaModel *m_model = nullptr;
    MediaScanner *m_scanner = nullptr;
    QVector<Root> m_roots;
    QStringList m_tempRoots;
    QString m_currentFolder;
    QString m_pendingView;
    QString m_statusText;
    quint64 m_generation = 0;
    int m_scannedCount = 0;
    bool m_busy = false;
    // Set while the browser itself writes the global switch, so the change
    // notification does not restart the scan that is already being started.
    bool m_suppressRescan = false;
};

} // namespace pv
