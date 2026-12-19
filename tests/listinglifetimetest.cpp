#include "code/fmlist.h"

#include <MauiKit4/Core/mauimodel.h>

#include <QAbstractItemModelTester>
#include <QPersistentModelIndex>
#include <QSignalSpy>
#include <QFile>
#include <QGuiApplication>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

class ListingLifetimeTest : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void refreshPreservesExistingRows()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QFile file(directory.filePath(QStringLiteral("kept.txt")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("kept");
        file.close();
        FMList list;
        list.componentComplete();
        list.setPath(QUrl::fromLocalFile(directory.path()).toString());
        QTRY_COMPARE(list.getCount(), 1);
        MauiModel model;
        model.setList(&list);
        auto *source = model.sourceModel();
        QAbstractItemModelTester tester(source, QAbstractItemModelTester::FailureReportingMode::Fatal);
        QPersistentModelIndex kept(source->index(0, 0));
        QSignalSpy resets(source, &QAbstractItemModel::modelReset);
        file.setFileName(directory.filePath(QStringLiteral("added.txt")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("added");
        file.close();
        list.refresh();
        QVERIFY(kept.isValid());
        QTRY_COMPARE(list.getCount(), 2);
        QVERIFY(kept.isValid());
        QCOMPARE(kept.data(FMH::MODEL_KEY::NAME).toString(), QStringLiteral("kept.txt"));
        QCOMPARE(resets.count(), 0);
        list.setActive(false);
    }

    void resumeDuringEnumerationDoesNotDuplicateRows()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        for (int i = 0; i < 50; ++i)
        {
            QFile file(directory.filePath(QString::number(i) + QStringLiteral(".txt")));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("text");
        }
        FMList list;
        list.componentComplete();
        list.setPath(QUrl::fromLocalFile(directory.path()).toString());
        list.setActive(false);
        list.setActive(true);
        QTRY_COMPARE(list.getCount(), 50);
        QTest::qWait(200);
        QCOMPARE(list.getCount(), 50);
        list.setActive(false);
    }

    void inactiveListingRefreshesOnReturn()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto first = directory.filePath(QStringLiteral("first.txt"));
        QFile file(first);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("first");
        file.close();
        FMList list;
        list.setActive(false);
        list.componentComplete();
        list.setPath(QUrl::fromLocalFile(directory.path()).toString());
        QCOMPARE(list.getCount(), 0);
        list.setActive(true);
        QTRY_COMPARE(list.getCount(), 1);
        list.setActive(false);
        file.setFileName(directory.filePath(QStringLiteral("second.txt")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("second");
        file.close();
        QTest::qWait(200);
        QCOMPARE(list.getCount(), 1);
        list.setActive(true);
        QTRY_COMPARE(list.getCount(), 2);
        list.setActive(false);
    }
};

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    QStandardPaths::setTestModeEnabled(true);
    ListingLifetimeTest test;
    return QTest::qExec(&test, argc, argv);
}
#include "listinglifetimetest.moc"
