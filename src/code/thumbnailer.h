#pragma once
#include <QQuickImageProvider>
#include <QMutex>
#include "filebrowsing_export.h"

#ifdef KIO_AVAILABLE
class KFileItem;
#endif

/**
 * @private
 */
class AsyncImageResponse : public QQuickImageResponse
{
public:
    QQuickTextureFactory *textureFactory() const override;
    void cancel() override;
    void complete(const QImage &image);

private:
    mutable QMutex m_mutex;
    QImage m_image;
    bool m_done = false;
};

class FILEBROWSING_EXPORT Thumbnailer : public QQuickAsyncImageProvider
{
public:
    Thumbnailer();
    QQuickImageResponse *requestImageResponse(const QString &id, const QSize &requestedSize) override;
#ifdef KIO_AVAILABLE
    static void rememberItem(const KFileItem &item);
#endif
};
