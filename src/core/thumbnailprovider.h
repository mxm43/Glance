#pragma once

#include "mediaitem.h"

#include <QDateTime>
#include <QObject>
#include <QSet>
#include <QSize>
#include <QString>
#include <QtQml/qqmlregistration.h>

class QQmlEngine;
class QJSEngine;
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

    QString urlFor(const QString &path, const QString &suffix, const QDateTime &modified,
                   int size);
    Q_INVOKABLE QString url(const QString &path, int size = kGridSize);

    void complete(const QString &path, int size, const QString &outFile, const QSize &dimensions,
                  bool ok);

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
};

} // namespace pv
