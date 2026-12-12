#pragma once

#include "mediaitem.h"

#include <QDateTime>
#include <QList>
#include <QObject>
#include <QPair>
#include <QSet>
#include <QSize>
#include <QString>
#include <QtQml/qqmlregistration.h>

class QQmlEngine;
class QJSEngine;
class QRunnable;
class QThreadPool;

namespace pv {

// Generates and caches thumbnails off the GUI thread. Grid and filmstrip
// delegates request an URL; generation results are announced through
// thumbnailReady() so the model can refresh the affected rows.
class ThumbnailProvider : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

public:
    static constexpr int kGridSize = 320;
    static constexpr int kFilmstripSize = 128;

    static ThumbnailProvider *instance();
    static ThumbnailProvider *create(QQmlEngine *engine, QJSEngine *jsEngine);

    // An empty result means "not ready"; generation is queued unless only a
    // cached thumbnail is wanted (fallbacks must not double the work).
    QString urlFor(const QString &path, const QString &suffix, const QDateTime &modified,
                   int size, bool generate = true);
    Q_INVOKABLE QString url(const QString &path, int size = kGridSize);

    void complete(const QString &path, int size, const QString &outFile, const QSize &dimensions,
                  bool ok);
    // Called on the GUI thread once a generation task has run.
    void finished(QRunnable *task);

    static QImage renderMedia(const QString &path, const QString &suffix, int size,
                              QSize *dimensions);

signals:
    void thumbnailReady(const QString &path, int size, const QString &url,
                        const QSize &dimensions);

private:
    explicit ThumbnailProvider(QObject *parent = nullptr);

    void schedule(const QString &path, const QString &suffix, const QDateTime &modified, int size);
    QString cacheFile(const QString &path, const QDateTime &modified, int size) const;

    QString m_cacheDir;
    QThreadPool *m_pool = nullptr;
    QSet<QString> m_pending;
    QHash<QString, QString> m_urlCache;
    // Tasks not finished yet, oldest first, with the file each one writes.
    QList<QPair<QRunnable *, QString>> m_tasks;
    // Requests made in the same pass of the event loop share a priority (and
    // keep their order); later passes come first, so the tiles on screen now
    // never wait behind the ones a long scroll or timeline drag passed by.
    int m_epoch = 0;
    bool m_epochPending = false;
};

} // namespace pv
