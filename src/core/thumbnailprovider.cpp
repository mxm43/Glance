#include "thumbnailprovider.h"

#include "formatregistry.h"
#include "mfthumbnail.h"
#include "platformutils.h"
#include "wicdecoder.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QImage>
#include <QImageReader>
#include <QSaveFile>
#include <QSet>
#include <QThread>
#include <QThreadPool>
#include <QUrl>
#include <QtQml/qqmlengine.h>

namespace pv {

namespace {

// Thumbnail requests that may wait for a worker; older ones are dropped.
constexpr qsizetype kMaxQueued = 240;

bool keepsAlpha(const QString &suffix)
{
    static const QSet<QString> formats = {
        QStringLiteral("png"), QStringLiteral("gif"), QStringLiteral("webp"),
        QStringLiteral("svg"), QStringLiteral("svgz"), QStringLiteral("ico"),
        QStringLiteral("cur"), QStringLiteral("tga"), QStringLiteral("apng")
    };
    return formats.contains(suffix);
}

QImage decodeImage(const QString &path, int size, QSize *dimensions)
{
    QSize fullSize;
    QImage image;

    QImageReader reader(path);
    reader.setAutoTransform(true);
    if (reader.canRead()) {
        const QSize sourceSize = reader.size();
        if (sourceSize.isValid()) {
            fullSize = sourceSize;
            if (sourceSize.width() > size || sourceSize.height() > size)
                reader.setScaledSize(sourceSize.scaled(size, size, Qt::KeepAspectRatio));
        }
        image = reader.read();
        // reader.size() is the stored size; report the displayed one.
        if (fullSize.isValid() && (reader.transformation() & QImageIOHandler::TransformationRotate90))
            fullSize.transpose();
    }

    if (image.isNull()) {
        // HEIC/HEIF, AVIF and camera RAW are handled by the Windows codecs.
        const WicDecodeResult wic = decodeWithWic(path, QSize(size, size));
        image = wic.image;
        if (fullSize.isEmpty())
            fullSize = wic.fullSize;
    }

    if (dimensions)
        *dimensions = fullSize;
    return image;
}

class ThumbTask : public QRunnable
{
public:
    ThumbTask(ThumbnailProvider *provider, QString path, QString suffix, int size, QString outFile)
        : m_provider(provider)
        , m_path(std::move(path))
        , m_suffix(std::move(suffix))
        , m_size(size)
        , m_outFile(std::move(outFile))
    {
    }

    void run() override
    {
        QSize dimensions;
        QImage image;

        if (FormatRegistry::kindForSuffix(m_suffix) == Kind::Video)
            image = decodeVideoFrame(m_path, QSize(m_size, m_size), &dimensions, 1500);
        else
            image = decodeImage(m_path, m_size, &dimensions);

        bool ok = false;
        if (!image.isNull()) {
            if (image.width() > m_size || image.height() > m_size) {
                image = image.scaled(m_size, m_size, Qt::KeepAspectRatio,
                                     Qt::SmoothTransformation);
            }
            // Written to a temporary file and renamed once complete: the UI
            // treats an existing cache file as ready and must never get a
            // half-written one (it would fail to decode and blank the tile).
            QSaveFile file(m_outFile);
            const QByteArray format = QFileInfo(m_outFile).suffix().toLatin1();
            ok = file.open(QIODevice::WriteOnly) && image.save(&file, format.constData())
                 && file.commit();
        }

        QMetaObject::invokeMethod(
            m_provider,
            [p = m_provider, task = this, path = m_path, size = m_size, outFile = m_outFile,
             dimensions, ok]() {
                p->complete(path, size, outFile, dimensions, ok);
                p->finished(task);
            },
            Qt::QueuedConnection);
    }

private:
    ThumbnailProvider *m_provider;
    QString m_path;
    QString m_suffix;
    int m_size;
    QString m_outFile;
};

} // namespace

ThumbnailProvider::ThumbnailProvider(QObject *parent)
    : QObject(parent)
{
    m_cacheDir = dataDirectory() + QStringLiteral("/thumbs");
    m_pool = new QThreadPool(this);
    const int cores = QThread::idealThreadCount();
    m_pool->setMaxThreadCount(qBound(2, cores > 0 ? cores - 1 : 2, 8));
    m_pool->setExpiryTimeout(15000);
}

ThumbnailProvider *ThumbnailProvider::instance()
{
    static ThumbnailProvider *s_instance = new ThumbnailProvider;
    return s_instance;
}

ThumbnailProvider *ThumbnailProvider::create(QQmlEngine *, QJSEngine *)
{
    ThumbnailProvider *provider = instance();
    QQmlEngine::setObjectOwnership(provider, QQmlEngine::CppOwnership);
    return provider;
}

QString ThumbnailProvider::cacheFile(const QString &path, const QDateTime &modified,
                                     int size) const
{
    const QString key = QStringLiteral("%1|%2|%3")
                            .arg(path, QString::number(modified.toMSecsSinceEpoch()),
                                 QString::number(size));
    const QByteArray hash = QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha1).toHex();
    const QString ext = keepsAlpha(QFileInfo(path).suffix().toLower())
        ? QStringLiteral("png")
        : QStringLiteral("jpg");
    return QStringLiteral("%1/%2/%3.%4")
        .arg(m_cacheDir, QString::number(size), QString::fromLatin1(hash), ext);
}

QString ThumbnailProvider::urlFor(const QString &path, const QString &suffix,
                                  const QDateTime &modified, int size, bool generate)
{
    if (path.isEmpty())
        return QString();

    if (size <= 0)
        size = kGridSize;

    const QString cacheKey = path + QLatin1Char('|') + QString::number(size) + QLatin1Char('|')
        + QString::number(modified.toMSecsSinceEpoch());

    const auto cached = m_urlCache.constFind(cacheKey);
    if (cached != m_urlCache.constEnd())
        return *cached;

    const QString file = cacheFile(path, modified, size);
    if (!m_pending.contains(file) && QFileInfo::exists(file)) {
        const QString readyUrl = QUrl::fromLocalFile(file).toString();
        m_urlCache.insert(cacheKey, readyUrl);
        return readyUrl;
    }

    if (generate)
        schedule(path, suffix.isEmpty() ? QFileInfo(path).suffix().toLower() : suffix, modified,
                 size);
    return QString();
}

QString ThumbnailProvider::url(const QString &path, int size)
{
    const QFileInfo info(path);
    return urlFor(path, info.suffix().toLower(), info.lastModified(), size);
}

void ThumbnailProvider::schedule(const QString &path, const QString &suffix,
                                 const QDateTime &modified, int size)
{
    const QString outFile = cacheFile(path, modified, size);
    if (m_pending.contains(outFile))
        return;

    QDir().mkpath(QFileInfo(outFile).absolutePath());

    if (!m_epochPending) {
        m_epochPending = true;
        QMetaObject::invokeMethod(this, [this]() {
            m_epochPending = false;
            ++m_epoch;
        }, Qt::QueuedConnection);
    }

    m_pending.insert(outFile);
    auto *task = new ThumbTask(this, path, suffix, size, outFile);
    // Owned here: deleted once finished or dropped, so a pointer in m_tasks
    // always names a live task.
    task->setAutoDelete(false);
    m_tasks.append({ task, outFile });
    m_pool->start(task, m_epoch);

    // Drop the oldest requests that have not started: their tiles are long gone
    // (scrolled or jumped past). A tile still on screen asks again the next time
    // any thumbnail completes.
    for (qsizetype i = 0; m_tasks.size() > kMaxQueued && i < m_tasks.size();) {
        QRunnable *old = m_tasks.at(i).first;
        if (old != task && m_pool->tryTake(old)) {
            m_pending.remove(m_tasks.at(i).second);
            m_tasks.removeAt(i);
            delete old;
        } else {
            ++i;
        }
    }
}

void ThumbnailProvider::finished(QRunnable *task)
{
    for (qsizetype i = 0; i < m_tasks.size(); ++i) {
        if (m_tasks.at(i).first == task) {
            m_tasks.removeAt(i);
            break;
        }
    }
    delete task;
}

void ThumbnailProvider::complete(const QString &path, int size, const QString &outFile,
                                 const QSize &dimensions, bool ok)
{
    m_pending.remove(outFile);
    if (!ok) {
        emit thumbnailReady(path, size, QString(), dimensions);
        return;
    }

    m_urlCache.clear();
    emit thumbnailReady(path, size, QUrl::fromLocalFile(outFile).toString(), dimensions);
}

QImage ThumbnailProvider::renderMedia(const QString &path, const QString &suffix, int size,
                                      QSize *dimensions)
{
    if (FormatRegistry::kindForSuffix(suffix) == Kind::Video)
        return decodeVideoFrame(path, QSize(size, size), dimensions, 1500);
    return decodeImage(path, size, dimensions);
}

} // namespace pv

