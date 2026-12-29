#include "code/fileoperation.h"
#include "code/fmstatic.h"

#include <QDir>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

class TransferOwner : public QObject
{
    Q_OBJECT
public:
    bool cancelled = false;
    Q_INVOKABLE void cancel() { cancelled = true; }
};

class FileOperationTest : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void externalTransferLifecycle()
    {
        FileOperation operations;
        TransferOwner first, second;
        const int a = operations.trackTransfer(&first, QStringLiteral("Send"), QStringLiteral("a"), 1, 100);
        const int b = operations.trackTransfer(&second, QStringLiteral("Receive"), QStringLiteral("b"), 1, 200);
        QCOMPARE(operations.activeCount(), 2);
        operations.updateTransfer(b, 50, 200);
        QCOMPARE(operations.operationById(b).value(QStringLiteral("progress")).toInt(), 25);
        operations.cancelOperation(a);
        QVERIFY(first.cancelled);
        QVERIFY(!second.cancelled);
        operations.finishTransfer(a, false, {});
        QCOMPARE(operations.operationCount(), 1);
        operations.finishTransfer(b, true, {});
        QCOMPARE(operations.operationCount(), 0);

        int failed = 0;
        {
            TransferOwner owner;
            failed = operations.trackTransfer(&owner, QStringLiteral("Send"), {}, 1, 0);
            operations.finishTransfer(failed, false, QStringLiteral("Transfer failed."));
        }
        QCOMPARE(operations.activeCount(), 0);
        QCOMPARE(operations.operationById(failed).value(QStringLiteral("error")).toString(), QStringLiteral("Transfer failed."));
        operations.clearOperation(failed);
        {
            TransferOwner owner;
            operations.trackTransfer(&owner, QStringLiteral("Receive"), {}, 1, 100);
        }
        QCOMPARE(operations.operationCount(), 0);
    }

    void multiplePastedFilesShareOneSequentialCopy()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QVERIFY(QDir(directory.path()).mkdir(QStringLiteral("destination")));
        const QUrl destination = QUrl::fromLocalFile(directory.filePath(QStringLiteral("destination")));
        const QStringList names{QStringLiteral("first.bin"), QStringLiteral("second.bin"), QStringLiteral("third.bin")};
        QList<QUrl> sources;
        const QByteArray content(2 * 1024 * 1024, 'a');
        for (const auto &name : names)
        {
            QFile source(directory.filePath(name));
            QVERIFY(source.open(QIODevice::WriteOnly));
            QCOMPARE(source.write(content), qint64(content.size()));
            source.close();
            sources.append(QUrl::fromLocalFile(source.fileName()));
        }

        auto *operations = FileOperation::instance();
        QSignalSpy added(operations, &FileOperation::operationAdded);
        QSignalSpy started(operations, &FileOperation::started);
        QSignalSpy completed(operations, &FileOperation::finished);
        int completedItems = 0;
        bool sequential = true;
        const auto connection = connect(operations, &FileOperation::itemFinished, this,
            [&](const QString &, const QString &, const QString &) {
                ++completedItems;
                // Before the next source starts, it has neither an output nor a partial output.
                for (int i = completedItems; i < names.size(); ++i)
                {
                    const auto path = directory.filePath(QStringLiteral("destination/") + names.at(i));
                    sequential = sequential && !QFile::exists(path) && !QFile::exists(path + QStringLiteral(".part"));
                }
            });

        const bool accepted = FMStatic::paste(sources, destination, false);
        QTRY_COMPARE(completed.count(), 1);
        disconnect(connection);
        QVERIFY(accepted);
        QCOMPARE(added.count(), 1);
        QCOMPARE(started.count(), 1);
        QCOMPARE(started.first().at(0).toString(), QStringLiteral("paste"));
        QCOMPARE(started.first().at(1).toInt(), sources.size());
        QVERIFY(completed.first().at(0).toBool());
        QCOMPARE(completedItems, names.size());
        QVERIFY(sequential);
        QCOMPARE(operations->activeCount(), 0);
        for (const auto &name : names)
        {
            QFile copied(directory.filePath(QStringLiteral("destination/") + name));
            QVERIFY(copied.open(QIODevice::ReadOnly));
            QCOMPARE(copied.readAll(), content);
        }
        operations->clearOperation(added.first().at(0).toInt());
    }

    void emptyPasteDoesNotCreateAnOperation()
    {
        QTemporaryDir directory;
        auto *operations = FileOperation::instance();
        QSignalSpy added(operations, &FileOperation::operationAdded);
        QVERIFY(!FMStatic::paste({}, QUrl::fromLocalFile(directory.path()), false));
        QCOMPARE(added.count(), 0);
    }
};

QTEST_GUILESS_MAIN(FileOperationTest)
#include "fileoperationtest.moc"
