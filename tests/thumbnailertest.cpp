#include "code/thumbnailer.h"
#include "code/fmstatic.h"

#include <QGuiApplication>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <QPointer>
#include <QFile>
#include <memory>

class ThumbnailerTest : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void loaderCancellationBeforeAcquisition()
    {
        Thumbnailer provider;
        QPointer<QQuickImageResponse> response;
        int completions = 0;
        std::unique_ptr<QThread> loader(QThread::create([&]() {
            response = provider.requestImageResponse(QStringLiteral("preview/file:///missing.png"), {});
            connect(response.data(), &QQuickImageResponse::finished, response.data(), [&]() {
                ++completions;
                response->deleteLater();
            }, Qt::DirectConnection);
            response->cancel();
            response->cancel();
        }));
        loader->start();
        loader->wait();

        // The service event loop has not yet processed the acquisition.
        QCOMPARE(completions, 0);
        QVERIFY(response);
        QCOMPARE(response->thread(), QThread::currentThread());
        QTRY_VERIFY(response.isNull());
        QCOMPARE(completions, 1);
    }

    void cancelledConsumerDoesNotCancelSharedPreview()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath(QStringLiteral("image.png"));
        QImage image(64, 48, QImage::Format_RGB32);
        image.fill(Qt::red);
        QVERIFY(image.save(path));
        Thumbnailer provider;
        const auto id = QStringLiteral("preview/") + QUrl::fromLocalFile(path).toString();
        std::unique_ptr<QQuickImageResponse> first(provider.requestImageResponse(id, {}));
        std::unique_ptr<QQuickImageResponse> second(provider.requestImageResponse(id, {}));
        QSignalSpy firstFinished(first.get(), &QQuickImageResponse::finished);
        QSignalSpy secondFinished(second.get(), &QQuickImageResponse::finished);
        first->cancel();
        QTRY_COMPARE(secondFinished.count(), 1);
        QCOMPARE(firstFinished.count(), 1);
        std::unique_ptr<QQuickTextureFactory> texture(second->textureFactory());
        QVERIFY(texture);
        QCOMPARE(texture->image().size(), image.size());
        QCOMPARE(texture->image().pixelColor(0, 0), image.pixelColor(0, 0));
    }

    void deletedConsumerDoesNotRetainWork()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto id = QStringLiteral("preview/") + QUrl::fromLocalFile(directory.filePath(QStringLiteral("missing.png"))).toString();
        Thumbnailer provider;
        auto *response = provider.requestImageResponse(id, {});
        delete response;
        QCoreApplication::processEvents();
        // Exercise another request after the destroyed consumer was released.
        std::unique_ptr<QQuickImageResponse> next(provider.requestImageResponse(id, {}));
        QSignalSpy finished(next.get(), &QQuickImageResponse::finished);
        QTRY_COMPARE(finished.count(), 1);
        std::unique_ptr<QQuickTextureFactory> texture(next->textureFactory());
        QVERIFY(!texture || texture->image().isNull());
    }

    void sourceRevisionInvalidatesDecodedPreview()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath(QStringLiteral("image.png"));
        QImage image(64, 48, QImage::Format_RGB32);
        image.fill(Qt::red);
        QVERIFY(image.save(path));
        Thumbnailer provider;
        const auto id = QStringLiteral("preview/") + QUrl::fromLocalFile(path).toString();
        std::unique_ptr<QQuickImageResponse> first(provider.requestImageResponse(id, {}));
        QSignalSpy firstFinished(first.get(), &QQuickImageResponse::finished);
        QTRY_COMPARE(firstFinished.count(), 1);
        image = QImage(96, 80, QImage::Format_RGB32);
        image.fill(Qt::blue);
        QVERIFY(image.save(path));
        std::unique_ptr<QQuickImageResponse> second(provider.requestImageResponse(id, {}));
        QSignalSpy secondFinished(second.get(), &QQuickImageResponse::finished);
        QTRY_COMPARE(secondFinished.count(), 1);
        std::unique_ptr<QQuickTextureFactory> texture(second->textureFactory());
        QVERIFY(texture);
        QCOMPARE(texture->image().size(), image.size());
        QCOMPARE(texture->image().pixelColor(0, 0), image.pixelColor(0, 0));
    }

    void listingDefersCountsWithoutChangingMetadataApi()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QFile file(directory.filePath(QStringLiteral("entry")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        const auto url = QUrl::fromLocalFile(directory.path());
        const auto deferred = FMStatic::getFileInfoModel(url, false);
        const auto complete = FMStatic::getFileInfoModel(url);
        QVERIFY(deferred.value(FMH::MODEL_KEY::COUNT).isEmpty());
        QVERIFY(!complete.value(FMH::MODEL_KEY::COUNT).isEmpty());
        QCOMPARE(deferred.value(FMH::MODEL_KEY::PATH), complete.value(FMH::MODEL_KEY::PATH));
    }
};

int main(int argc, char **argv)
{
    QGuiApplication application(argc, argv);
    ThumbnailerTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "thumbnailertest.moc"
