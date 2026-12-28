#include "thumbnailer.h"
#include "browsingtrace_p.h"

#ifdef KIO_AVAILABLE
#include <KIO/PreviewJob>
#include <KFileItem>
#include <QCryptographicHash>
#include <QStandardPaths>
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
#include <QTimer>
#include <QThreadPool>
#include <QtConcurrentRun>

#include <algorithm>
#include <utility>

namespace
{
#ifdef KIO_AVAILABLE
QCache<QString, KFileItem> s_listingItems(8192);
QMutex s_listingMutex;

// Read the shared freedesktop cache. Leave generation and cache policy to KIO.
QImage cachedThumbnail(const QFileInfo &info, const QSize &size, qreal ratio)
{
    if (!info.isFile() || !info.isReadable())
        return {};
    const QSize target = size * ratio;
    const int extent = qMax(target.width(), target.height());
    if (extent > 1024)
        return {};
    const auto canonical = info.canonicalFilePath();
    if (canonical.isEmpty())
        return {};
    const auto uri = QUrl::fromLocalFile(canonical).toEncoded();
    const auto name = QCryptographicHash::hash(uri, QCryptographicHash::Md5).toHex();
    const auto root = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
    if (root.isEmpty())
        return {};
    const auto folder = extent <= 128 ? QStringLiteral("normal") : extent <= 256 ? QStringLiteral("large")
                      : extent <= 512 ? QStringLiteral("x-large") : QStringLiteral("xx-large");
    QImageReader reader(root + QStringLiteral("/thumbnails/") + folder + QLatin1Char('/')
                        + QString::fromLatin1(name) + QStringLiteral(".png"), "png");
    const auto dimensions = reader.size();
    if (dimensions.isEmpty() || dimensions.width() > 1024 || dimensions.height() > 1024)
        return {};
    auto image = reader.read();
    const auto bytes = image.text(QStringLiteral("Thumb::Size"));
    if (image.isNull() || image.text(QStringLiteral("Thumb::URI")) != QString::fromUtf8(uri)
        || image.text(QStringLiteral("Thumb::MTime")) != QString::number(info.lastModified().toSecsSinceEpoch())
        || (!bytes.isEmpty() && bytes != QString::number(info.size())))
        return {};
    if (image.width() > target.width() || image.height() > target.height())
        image = image.scaled(target, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    image.setDevicePixelRatio(ratio);
    return image;
}
#endif

QCache<QString, QImage> s_cache{64 * 1024};
QMutex s_cacheMutex;

struct PreparedSource
{
    QImage cached;
    bool diskHit = false;
    QString cacheKey;
    qint64 decodedBytes = 0;
#ifdef KIO_AVAILABLE
    KFileItem item;
#endif
};

struct ThumbnailRequest
{
    qint64 started = BrowsingTrace::now();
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
    explicit ThumbnailService(QObject *parent) : QObject(parent)
    {
        if (!BrowsingTrace::category().isInfoEnabled())
            return;

        auto *heartbeat = new QTimer(this);
        const auto start = BrowsingTrace::now();
        qCInfo(BrowsingTrace::category) << start << "UI heartbeat started; timestamps in ms";
        connect(heartbeat, &QTimer::timeout, this, [this, last = start, reported = start]() mutable {
            const auto now = BrowsingTrace::now();
            const auto gap = now - last;
            last = now;
            if (gap >= 500)
                qCInfo(BrowsingTrace::category) << now << "UI STALL heartbeat_gap_ms" << gap << "previous_ms" << now - gap;
            if (now - reported < 2000 && gap < 500)
                return;
            auto *pool = QThreadPool::globalInstance();
            qCInfo(BrowsingTrace::category) << now << "UI heartbeat interval_ms" << now - reported
                << "pool" << pool->activeThreadCount() << "/" << pool->maxThreadCount()
                << "thumbnails pending" << m_pending.size() << "ready" << m_ready.size()
                << "active" << m_active << "decoding" << m_running << "reserved_bytes" << m_decodingBytes
                << "requested" << m_stats.requested << "memory_hits" << m_stats.memory << "disk_hits" << m_stats.disk
                << "KIO_batches" << m_stats.batches << "canceled" << m_stats.canceled << "failed" << m_stats.failed;
            m_stats = {};
            reported = now;
        });
        heartbeat->start(250);
    }

    void acquire(const QString &id, const QSize &size, const QPointer<AsyncImageResponse> &response)
    {
        if (!response)
            return;
        if (BrowsingTrace::category().isInfoEnabled())
            ++m_stats.requested;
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
        const auto url = sourceId.startsWith(QLatin1Char('/')) ? QUrl::fromLocalFile(sourceId) : QUrl(sourceId);
        if (FMStatic::isPrivateLocation(url, true)) {
            response->complete(QImage());
            return;
        }
        const QString key = (preview ? QStringLiteral("preview/") : QString()) + sourceId + QLatin1Char('|') + QString::number(size.width())
            + QLatin1Char('x') + QString::number(size.height())
            + QLatin1Char('|') + QString::number(qApp->devicePixelRatio())
            + QLatin1Char('|') + revision;
        auto request = m_requests.value(key);
        if (!request)
        {
#ifdef KIO_AVAILABLE
            // Listing revisions already contain the modification time and size.
            // A return visit can skip the worker queue and all file metadata reads.
            const auto separator = revision.lastIndexOf(QLatin1Char('-'));
            if (!preview && separator > 0)
            {
                const auto cacheKey = key + QLatin1Char('|') + revision.mid(separator + 1)
                    + QLatin1Char('|') + revision.left(separator);
                QImage image;
                {
                    QMutexLocker locker(&s_cacheMutex);
                    if (const auto *cached = s_cache.object(cacheKey))
                        image = *cached;
                }
                if (!image.isNull())
                {
                    if (BrowsingTrace::category().isInfoEnabled())
                        ++m_stats.memory;
                    response->complete(image);
                    return;
                }
            }
#endif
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
            if (m_ready.removeAll(request))
                m_ready.prepend(request);
        }
        response->requestKey = key;
        request->consumers.append(response);
        connect(response, &QObject::destroyed, this, [this, key]() {
            release(key, nullptr);
        });
        pump();
    }

    void cancel(AsyncImageResponse *response)
    {
        release(response->requestKey, response);
    }

private:
    void release(const QString &key, AsyncImageResponse *response)
    {
        const auto request = m_requests.value(key);
        if (!request)
            return;
        request->consumers.removeIf([response](const auto &consumer) {
            return !consumer || consumer.data() == response;
        });
        if (!request->consumers.isEmpty())
            return;

        if (BrowsingTrace::category().isInfoEnabled())
            ++m_stats.canceled;
        m_requests.remove(key);
        if (m_ready.removeAll(request))
            --m_active;
#ifdef KIO_AVAILABLE
        if (request->job)
        {
            auto *job = request->job.data();
            request->job = nullptr;
            releaseDecode(request);
            --m_active;
            if (--m_jobConsumers[job] == 0)
            {
                m_jobConsumers.remove(job);
                job->disconnect(this);
                const auto started = BrowsingTrace::category().isInfoEnabled() ? BrowsingTrace::now() : -1;
                job->kill();
                if (started >= 0 && BrowsingTrace::now() - started >= 100)
                    qCInfo(BrowsingTrace::category) << BrowsingTrace::now() << "slow KIO preview kill elapsed_ms"
                        << BrowsingTrace::now() - started;
                --m_running;
            }
        }
#endif
        // A view reset can discard hundreds of responses in one event loop turn.
        if (!m_pruneScheduled)
        {
            m_pruneScheduled = true;
            QMetaObject::invokeMethod(this, [this]() {
                m_pruneScheduled = false;
                m_pending.removeIf([](const Request &entry) { return entry->consumers.isEmpty(); });
                pump();
            }, Qt::QueuedConnection);
        }
    }

    struct {
        int requested = 0;
        int memory = 0;
        int disk = 0;
        int batches = 0;
        int canceled = 0;
        int failed = 0;
    } m_stats;
    bool m_pruneScheduled = false;
#ifdef KIO_AVAILABLE
    QHash<KIO::PreviewJob *, qsizetype> m_jobConsumers;
#endif
    const int m_limit = std::clamp(QThread::idealThreadCount() / 2, 3, 8);
    int m_running = 0;
    static constexpr int batchSize = 4;

    void pump()
    {
        startReadyDecodes();
        while (m_active < m_limit * batchSize && !m_pending.isEmpty())
        {
            const auto request = m_pending.takeFirst();
            if (request->consumers.isEmpty())
                continue;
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
                if (!source.cached.isNull())
                {
                    --m_active;
                    if (BrowsingTrace::category().isInfoEnabled())
                        ++(source.diskHit ? m_stats.disk : m_stats.memory);
                    finish(request, source.cached);
                    pump();
                    return;
                }
                request->decodedBytes = source.decodedBytes;
#ifdef KIO_AVAILABLE
                request->item = source.item;
#endif
                if (request->priority)
                    m_ready.prepend(request);
                else
                    m_ready.append(request);
                QMetaObject::invokeMethod(this, [this]() { startReadyDecodes(); }, Qt::QueuedConnection);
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
#ifdef KIO_AVAILABLE
                if (!request->preview && !sourceId.startsWith(QStringLiteral("qrc:/")))
                {
                    result.item = listingItem.isNull() ? KFileItem(url) : listingItem;
                    // KFileItem may resolve missing facts here, away from the GUI thread.
                    result.cacheKey += QLatin1Char('|') + QString::number(result.item.size())
                        + QLatin1Char('|') + QString::number(result.item.time(KFileItem::ModificationTime).toMSecsSinceEpoch());
                }
                else
#endif
                {
                    result.cacheKey += QLatin1Char('|') + QString::number(info.size())
                        + QLatin1Char('|') + QString::number(info.lastModified().toMSecsSinceEpoch());
                }
                {
                    QMutexLocker locker(&s_cacheMutex);
                    if (const auto *cached = s_cache.object(result.cacheKey))
                        result.cached = *cached;
                }
#ifdef KIO_AVAILABLE
                if (result.cached.isNull() && !request->preview && url.isLocalFile())
                {
                    result.cached = cachedThumbnail(info, request->size, request->devicePixelRatio);
                    result.diskHit = !result.cached.isNull();
                }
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
        while (m_running < m_limit && !m_ready.isEmpty())
        {
            const auto request = m_ready.first();
            const auto cost = qMax<qint64>(1, request->decodedBytes);
            // A full-resolution preview larger than the budget runs alone.
            if (m_decodingBytes > 0 && cost > decodeBudget - m_decodingBytes)
                return;
            m_ready.removeFirst();
            request->reservedBytes = cost;
            m_decodingBytes += cost;
            ++m_running;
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
            --m_running;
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
    QList<Request> batch{request};
    KFileItemList items{request->item};
    // Keep separate jobs available for parallel decoding on a cold cache.
    while (batch.size() < batchSize && m_ready.size() > m_limit - m_running)
    {
        const auto next = m_ready.first();
        if (next->item.isNull() || next->size != request->size || next->priority != request->priority
            || next->devicePixelRatio != request->devicePixelRatio || items.contains(next->item)
            || next->decodedBytes > decodeBudget - m_decodingBytes)
            break;
        m_ready.removeFirst();
        next->reservedBytes = next->decodedBytes;
        m_decodingBytes += next->reservedBytes;
        batch.append(next);
        items.append(next->item);
    }
    const auto started = BrowsingTrace::category().isInfoEnabled() ? BrowsingTrace::now() : -1;
    if (started >= 0)
        ++m_stats.batches;
    auto *job = new KIO::PreviewJob(items, request->size, &plugins);
    m_jobConsumers.insert(job, batch.size());
    for (const auto &entry : batch)
        entry->job = job;
    job->setDevicePixelRatio(request->devicePixelRatio);
    job->setUiDelegate(nullptr);
    job->setUiDelegateExtension(nullptr);
    connect(job, &KIO::PreviewJob::generated, this, [this, batch](const KFileItem &item, const QImage &image) {
        for (const auto &entry : batch)
            if (entry->job && entry->item == item)
            {
                --m_jobConsumers[entry->job.data()];
                entry->job = nullptr;
                releaseDecode(entry);
                --m_active;
                finish(entry, image);
                break;
            }
    });
    connect(job, &KJob::result, this, [this, batch, job, started]() {
        if (started >= 0 && BrowsingTrace::now() - started >= 1000)
            qCInfo(BrowsingTrace::category) << BrowsingTrace::now() << "slow KIO preview batch elapsed_ms"
                << BrowsingTrace::now() - started << "items" << batch.size() << "first"
                << BrowsingTrace::location(batch.first()->item.url());
        m_jobConsumers.remove(job);
        --m_running;
        for (const auto &entry : batch)
        {
            if (!entry->job)
                continue;
            entry->job = nullptr;
            releaseDecode(entry);
            --m_active;
            finish(entry, {});
        }
        pump();
    });
    job->start();
    if (started >= 0 && BrowsingTrace::now() - started >= 100)
        qCInfo(BrowsingTrace::category) << BrowsingTrace::now() << "slow KIO preview startup elapsed_ms"
            << BrowsingTrace::now() - started;
#else
    --m_running;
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
        BrowsingTrace::record(QByteArray(request->preview ? "preview" : "thumbnail")
                              + " elapsed_ms=" + QByteArray::number(BrowsingTrace::now() - request->started)
                              + (image.isNull() ? " success=false" : " success=true"));
        if (!image.isNull())
        {
            const auto cost = std::max<qint64>(1, (image.sizeInBytes() + 1023) / 1024);
            QMutexLocker locker(&s_cacheMutex);
            if (cost <= s_cache.maxCost())
                s_cache.insert(request->cacheKey, new QImage(image), static_cast<int>(cost));
        }
        if (image.isNull() && BrowsingTrace::category().isInfoEnabled())
            ++m_stats.failed;
        m_requests.remove(request->key);
        for (const auto &consumer : std::as_const(request->consumers))
            if (consumer)
                consumer->complete(image);
    }

    QHash<QString, Request> m_requests;
    QList<Request> m_pending;
    QList<Request> m_ready;
    qint64 m_decodingBytes = 0;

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
    auto *scheduler = service();
    auto *response = new AsyncImageResponse;
    // Qt Quick may request images on its loader thread. Keep deleteLater()
    // serialized with acquire(), cancellation and delivery on the service thread.
    response->moveToThread(scheduler->thread());
    const QPointer<AsyncImageResponse> guard(response);
    const bool preview = id.startsWith(QStringLiteral("preview/"));
    const QSize size = preview ? requestedSize :
        ((requestedSize.width() > 0 && requestedSize.height() > 0)
             ? requestedSize.boundedTo(QSize(2048, 2048)) : QSize(64, 64));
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
    QMutexLocker locker(&m_mutex);
    if (m_done || m_cancelled)
        return;
    m_cancelled = true;
    auto *scheduler = service();
    QMetaObject::invokeMethod(this, [this, scheduler]() {
        scheduler->cancel(this);
        complete({});
    }, Qt::QueuedConnection);
}

void AsyncImageResponse::complete(const QImage &image)
{
    {
        QMutexLocker locker(&m_mutex);
        if (m_done)
            return;
        m_done = true;
        if (!m_cancelled)
            m_image = image;
    }
    Q_EMIT finished();
}
