#include "thumbnailer.h"

#ifdef KIO_AVAILABLE
#include <KIO/PreviewJob>
#include <KFileItem>
#endif

#include <QCache>
#include <QFileInfo>
#include <QDateTime>
#include <QHash>
#include <QSharedPointer>
#include <QFutureWatcher>
#include <QGuiApplication>
#include <QImageReader>
#include <QUrlQuery>
#include <QMutexLocker>
#include <QPointer>
#include <QThread>
#include <QtConcurrentRun>

#include <algorithm>
#include <utility>

namespace
{
#ifdef KIO_AVAILABLE
QCache<QString, KFileItem> s_listingItems(8192);
QMutex s_listingMutex;
#endif

struct PreparedSource
{
    QString cacheKey;
    qint64 decodedBytes = 0;
#ifdef KIO_AVAILABLE
    KFileItem item;
#endif
};

struct ThumbnailRequest
{
    QString key;
    QString id;
    QSize size;
    bool preview = false;
    bool priority = false;
    qreal devicePixelRatio = 1;
    QList<QPointer<AsyncImageResponse>> consumers;
#ifdef KIO_AVAILABLE
    KFileItem item;
    QPointer<KIO::PreviewJob> job;
#endif
    QString cacheKey;
    qint64 decodedBytes = 0;
    qint64 reservedBytes = 0;
};
using Request = QSharedPointer<ThumbnailRequest>;

class ThumbnailService : public QObject
{
public:
    explicit ThumbnailService(QObject *parent) : QObject(parent) {}

    void acquire(const QString &id, const QSize &size, const QPointer<AsyncImageResponse> &response)
    {
        if (!response)
            return;
        const bool preview = id.startsWith(QStringLiteral("preview/"));
        const bool priority = preview || id.startsWith(QStringLiteral("priority/"));
        QString sourceId = preview ? id.mid(8) : priority ? id.mid(9) : id;
        QString revision;
        if (sourceId.startsWith(QStringLiteral("item?")))
        {
            const QUrlQuery query(sourceId.mid(5));
            revision = query.queryItemValue(QStringLiteral("revision"));
            sourceId = query.queryItemValue(QStringLiteral("url"), QUrl::FullyDecoded);
        }
        const QString key = (preview ? QStringLiteral("preview/") : QString()) + sourceId + QLatin1Char('|') + QString::number(size.width())
            + QLatin1Char('x') + QString::number(size.height())
            + QLatin1Char('|') + QString::number(qApp->devicePixelRatio())
            + QLatin1Char('|') + revision;
        auto request = m_requests.value(key);
        if (!request)
        {
            // Bound queued work as well as the active decoders. A new preview can
            // displace a queued thumbnail; normal scrolling releases old consumers.
            if (m_pending.size() >= 1024)
            {
                if (!priority)
                {
                    response->complete({});
                    return;
                }
                finish(m_pending.takeLast(), {});
            }
            request = Request::create();
            request->key = key;
            request->id = sourceId;
            request->size = size;
            request->preview = preview;
            request->priority = priority;
            request->devicePixelRatio = qApp->devicePixelRatio();
            m_requests.insert(key, request);
            if (priority)
                m_pending.prepend(request);
            else
                m_pending.append(request);
        }
        if (priority && !request->priority)
        {
            request->priority = true;
            if (m_pending.removeAll(request))
                m_pending.prepend(request);
        }
        request->consumers.append(response);
        connect(response, &QObject::destroyed, this, [this]() { release(); });
        pump();
    }

    void release()
    {
        const auto requests = m_requests.values();
        for (const auto &request : requests)
        {
            request->consumers.removeIf([](const auto &consumer) { return consumer.isNull(); });
            if (!request->consumers.isEmpty())
                continue;
            m_pending.removeAll(request);
            if (m_ready.removeAll(request))
                --m_active;
#ifdef KIO_AVAILABLE
            if (request->job)
            {
                request->job->disconnect(this);
                request->job->kill();
                request->job = nullptr;
                releaseDecode(request);
                --m_active;
            }
#endif
            m_requests.remove(request->key);
        }
        pump();
    }

    void cancel(AsyncImageResponse *response)
    {
        for (const auto &request : std::as_const(m_requests))
            request->consumers.removeIf([response](const auto &consumer) { return !consumer || consumer.data() == response; });
        release();
    }

private:
    void pump()
    {
        startReadyDecodes();
        const int limit = std::clamp(QThread::idealThreadCount() / 4, 2, 6);
        while (m_active < limit && !m_pending.isEmpty())
        {
            const auto request = m_pending.takeFirst();
            if (request->consumers.isEmpty())
            {
                m_requests.remove(request->key);
                continue;
            }
            ++m_active;
            const QString sourceId = request->id;
            const QUrl url = QUrl::fromUserInput(sourceId, QStringLiteral("/"), QUrl::AssumeLocalFile);
#ifdef KIO_AVAILABLE
            KFileItem listingItem;
            if (!request->preview)
            {
                QMutexLocker locker(&s_listingMutex);
                if (const auto *item = s_listingItems.object(url.toString(QUrl::FullyEncoded)))
                    listingItem = *item;
            }
#endif
            auto *watcher = new QFutureWatcher<PreparedSource>(this);
            connect(watcher, &QFutureWatcher<PreparedSource>::finished, this, [this, watcher, request]() {
                const auto source = watcher->result();
                watcher->deleteLater();
                if (m_requests.value(request->key) != request || request->consumers.isEmpty())
                {
                    --m_active;
                    pump();
                    return;
                }
                request->cacheKey = source.cacheKey;
                if (const auto *image = m_cache.object(source.cacheKey))
                {
                    --m_active;
                    const QImage cached = *image;
                    finish(request, cached);
                    pump();
                    return;
                }
                request->decodedBytes = source.decodedBytes;
#ifdef KIO_AVAILABLE
                request->item = source.item;
#endif
                m_ready.append(request);
                startReadyDecodes();
            });
            watcher->setFuture(QtConcurrent::run([url, sourceId, request
#ifdef KIO_AVAILABLE
                                                  , listingItem
#endif
                                                  ]() {
                PreparedSource result;
                const QFileInfo info(url.toLocalFile());
                result.cacheKey = request->key;
                const qint64 targetWidth = qMax(1, request->size.width());
                const qint64 targetHeight = qMax(1, request->size.height());
                result.decodedBytes = request->size.isValid()
                    ? qMin<qreal>(decodeBudget + 1, qreal(targetWidth) * targetHeight * request->devicePixelRatio * request->devicePixelRatio * 8)
                    : decodeBudget + 1;
                if (request->preview || sourceId.startsWith(QStringLiteral("qrc:/")))
                {
                    QImageReader reader(sourceId.startsWith(QStringLiteral("qrc:/"))
                        ? QStringLiteral(":") + sourceId.mid(4) : url.toLocalFile());
                    const auto dimensions = reader.size();
                    if (request->preview || !request->size.isValid())
                        result.decodedBytes = dimensions.isValid()
                            ? qMin<qreal>(decodeBudget + 1, qreal(dimensions.width()) * dimensions.height() * 8)
                            : decodeBudget + 1;
                }
                if (request->preview || sourceId.startsWith(QStringLiteral("qrc:/")))
                {
                    result.cacheKey += QLatin1Char('|') + QString::number(info.size())
                        + QLatin1Char('|') + QString::number(info.lastModified().toMSecsSinceEpoch());
                    return result;
                }
#ifdef KIO_AVAILABLE
                result.item = listingItem.isNull() ? KFileItem(url) : listingItem;
                // KFileItem may resolve missing facts here, away from the GUI thread.
                result.cacheKey += QLatin1Char('|') + QString::number(result.item.size())
                    + QLatin1Char('|') + QString::number(result.item.time(KFileItem::ModificationTime).toMSecsSinceEpoch());
#else
                result.cacheKey += QLatin1Char('|') + QString::number(info.size())
                    + QLatin1Char('|') + QString::number(info.lastModified().toMSecsSinceEpoch());
#endif
                return result;
            }));
        }
    }

    static constexpr qint64 decodeBudget = 64 * 1024 * 1024;

    void releaseDecode(const Request &request)
    {
        m_decodingBytes -= request->reservedBytes;
        request->reservedBytes = 0;
    }

    void startReadyDecodes()
    {
        while (!m_ready.isEmpty())
        {
            const auto request = m_ready.first();
            const auto cost = qMax<qint64>(1, request->decodedBytes);
            // A full-resolution preview larger than the budget runs alone.
            if (m_decodingBytes > 0 && cost > decodeBudget - m_decodingBytes)
                return;
            m_ready.removeFirst();
            request->reservedBytes = cost;
            m_decodingBytes += cost;
            startDecode(request);
        }
    }

    void startDecode(const Request &request)
    {
    if (request->preview || request->id.startsWith(QStringLiteral("qrc:/")))
    {
        auto *decoder = new QFutureWatcher<QImage>(this);
        connect(decoder, &QFutureWatcher<QImage>::finished, this, [this, decoder, request]() {
            const auto image = decoder->result();
            decoder->deleteLater();
            releaseDecode(request);
            --m_active;
            finish(request, image);
            pump();
        });
        const QString sourceId = request->id;
        decoder->setFuture(QtConcurrent::run([sourceId, request]() {
            const QUrl url(sourceId);
            QImageReader reader(sourceId.startsWith(QStringLiteral("qrc:/"))
                                    ? QStringLiteral(":") + sourceId.mid(4) : url.toLocalFile());
            reader.setAutoTransform(true);
            if (!request->preview && request->size.isValid() && reader.size().isValid())
                reader.setScaledSize(reader.size().scaled(request->size, Qt::KeepAspectRatio));
            QImage image = reader.read();
            if (!request->preview && !image.isNull())
                image = image.scaled(request->size, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            return image;
        }));
        return;
    }
#ifdef KIO_AVAILABLE
    static const QStringList plugins = KIO::PreviewJob::availablePlugins();
    auto *job = new KIO::PreviewJob({request->item}, request->size, &plugins);
    request->job = job;
    job->setDevicePixelRatio(request->devicePixelRatio);
    job->setUiDelegate(nullptr);
    job->setUiDelegateExtension(nullptr);
    connect(job, &KIO::PreviewJob::generated, this, [this, request](const KFileItem &, const QImage &image) {
        finish(request, image);
    });
    connect(job, &KJob::result, this, [this, request]() {
        request->job = nullptr;
        releaseDecode(request);
        --m_active;
        finish(request, {});
        pump();
    });
    job->start();
#else
    releaseDecode(request);
    --m_active;
    finish(request, {});
    pump();
#endif
    }

    void finish(const Request &request, const QImage &image)
    {
        // A generated image can be followed by the job's terminal result.
        if (m_requests.value(request->key) != request)
            return;
        if (!image.isNull())
        {
            const auto cost = std::max<qint64>(1, (image.sizeInBytes() + 1023) / 1024);
            if (cost <= m_cache.maxCost())
                m_cache.insert(request->cacheKey, new QImage(image), static_cast<int>(cost));
        }
        m_requests.remove(request->key);
        for (const auto &consumer : std::as_const(request->consumers))
            if (consumer)
                consumer->complete(image);
    }

    QHash<QString, Request> m_requests;
    QList<Request> m_pending;
    QList<Request> m_ready;
    qint64 m_decodingBytes = 0;
    QCache<QString, QImage> m_cache{64 * 1024};
    int m_active = 0;
};

ThumbnailService *service()
{
    // Constructed by the image provider on the application thread; workers only
    // reach the service through queued calls.
    static auto *instance = new ThumbnailService(qApp);
    return instance;
}
}

Thumbnailer::Thumbnailer()
{
    service();
}

#ifdef KIO_AVAILABLE
void Thumbnailer::rememberItem(const KFileItem &item)
{
    QMutexLocker locker(&s_listingMutex);
    s_listingItems.insert(item.mostLocalUrl().toString(QUrl::FullyEncoded), new KFileItem(item));
}
#endif

QQuickImageResponse *Thumbnailer::requestImageResponse(const QString &id, const QSize &requestedSize)
{
    auto *response = new AsyncImageResponse;
    const QPointer<AsyncImageResponse> guard(response);
    const bool preview = id.startsWith(QStringLiteral("preview/"));
    const QSize size = preview ? requestedSize :
        ((requestedSize.width() > 0 && requestedSize.height() > 0)
             ? requestedSize.boundedTo(QSize(2048, 2048)) : QSize(64, 64));
    auto *scheduler = service();
    QMetaObject::invokeMethod(scheduler, [scheduler, id, size, guard]() { scheduler->acquire(id, size, guard); }, Qt::QueuedConnection);
    return response;
}

QQuickTextureFactory *AsyncImageResponse::textureFactory() const
{
    QMutexLocker locker(&m_mutex);
    return QQuickTextureFactory::textureFactoryForImage(m_image);
}

void AsyncImageResponse::cancel()
{
    auto *scheduler = service();
    const QPointer<AsyncImageResponse> guard(this);
    QMetaObject::invokeMethod(scheduler, [scheduler, guard]() {
        if (guard)
            scheduler->cancel(guard.data());
        else
            scheduler->release();
    }, Qt::QueuedConnection);
    complete({});
}

void AsyncImageResponse::complete(const QImage &image)
{
    {
        QMutexLocker locker(&m_mutex);
        if (m_done)
            return;
        m_done = true;
        m_image = image;
    }
    Q_EMIT finished();
}
