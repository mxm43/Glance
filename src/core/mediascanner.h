#pragma once

#include "mediaitem.h"

#include <QObject>
#include <QStringList>

class QThread;

namespace pv {

// One directory to scan, with its own recursion flag so folders can differ.
struct ScanRoot
{
    QString path;
    bool recursive = false;
};

// Scans one or more directory roots on a dedicated worker thread and streams
// results to the GUI thread in batches so that huge folders never block the UI.
//
// The last known contents of each root come from MediaIndex and are sent
// first; the folders are then listed again (in parallel) and only the
// differences follow as additions, updates and removals.
class MediaScanner : public QObject
{
    Q_OBJECT
public:
    explicit MediaScanner(QObject *parent = nullptr);
    ~MediaScanner() override;

    // Starts (or restarts) a scan. Results of an older generation are dropped.
    void requestScan(quint64 generation, const QList<ScanRoot> &roots, bool includeHidden);
    void cancel();

signals:
    void batchReady(quint64 generation, const MediaItemList &items);
    // Files whose size or time changed; sizes must be read again.
    void itemsUpdated(quint64 generation, const MediaItemList &items);
    void itemsRemoved(quint64 generation, const QStringList &paths);
    void finished(quint64 generation, int total, const QStringList &failedRoots);

private:
    class Worker;
    Worker *m_worker = nullptr;
    QThread *m_thread = nullptr;
};

} // namespace pv
