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
    void finished(quint64 generation, int total, const QStringList &failedRoots);

private:
    class Worker;
    Worker *m_worker = nullptr;
    QThread *m_thread = nullptr;
};

} // namespace pv
