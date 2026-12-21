#include "code/fmlist.h"
#include "code/fm.h"

#include <MauiKit4/Core/mauimodel.h>

#include <QAbstractItemModelTester>
#include <QPersistentModelIndex>
#include <QSignalSpy>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

class ListingLifetimeTest : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void initialListingSortsWithoutRowMoves()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = QUrl::fromLocalFile(directory.path());
        FMList list;
        list.setAutoLoad(false);
        list.componentComplete();
        list.setPath(path.toString());
        list.setFoldersFirst(true);
        list.setSortBy(FMList::SORTBY::LABEL);
        auto *fm = list.findChild<FM *>();
        QVERIFY(fm);
        MauiModel model;
        model.setList(&list);
        QAbstractItemModelTester tester(model.sourceModel(), QAbstractItemModelTester::FailureReportingMode::Fatal);
        QSignalSpy moves(&list, &MauiList::preItemMoved);

        // Exercise completion deterministically, independent of filesystem enumeration order.
        constexpr int entryCount = 4096;
        FMH::MODEL_LIST entries;
        for (int i = entryCount - 1; i >= 0; --i)
        {
            const auto name = QString::number(i).rightJustified(4, QLatin1Char('0'));
            entries.append(FMH::MODEL {
                {FMH::MODEL_KEY::PATH, QUrl::fromLocalFile(directory.filePath(name)).toString()},
                {FMH::MODEL_KEY::LABEL, name},
                {FMH::MODEL_KEY::MIME, i % 2 == 0 ? QStringLiteral("inode/directory") : QStringLiteral("text/plain")}
            });
        }
        Q_EMIT fm->pathContentItemsReady({path, entries});
        QCOMPARE(list.getCount(), entryCount);
        Q_EMIT fm->pathContentReady(path);
        QCOMPARE(list.getCount(), entryCount);
        QCOMPARE(moves.count(), 0);
        for (int row = 0; row < entryCount; ++row)
        {
            const int number = row < entryCount / 2 ? row * 2 : (row - entryCount / 2) * 2 + 1;
            QCOMPARE(list.getItem(row).value(FMH::MODEL_KEY::LABEL),
                     QString::number(number).rightJustified(4, QLatin1Char('0')));
        }

        // Later additions must retain the existing rows, including persistent indexes.
        QPersistentModelIndex kept(model.sourceModel()->index(0, 0));
        QSignalSpy resets(model.sourceModel(), &QAbstractItemModel::modelReset);
        auto added = list.getItem(0);
        added[FMH::MODEL_KEY::LABEL] = QStringLiteral("0000-new");
        added[FMH::MODEL_KEY::PATH] = QUrl::fromLocalFile(directory.filePath(QStringLiteral("0000-new"))).toString();
        Q_EMIT fm->pathContentItemsReady({path, {added}});
        Q_EMIT fm->pathContentReady(path);
        QCOMPARE(list.getCount(), entryCount + 1);
        QVERIFY(kept.isValid());
        QCOMPARE(kept.data(FMH::MODEL_KEY::LABEL).toString(), QStringLiteral("0000"));
        QCOMPARE(resets.count(), 0);
        QCOMPARE(list.getItem(1).value(FMH::MODEL_KEY::LABEL), QStringLiteral("0000-new"));
    }

    void destinationSortDoesNotMoveOutgoingRows()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QDir parent(directory.path());
        QVERIFY(parent.mkdir(QStringLiteral("videos")));
        for (const auto &name : {QStringLiteral("a"), QStringLiteral("b")})
        {
            QFile file(parent.filePath(QStringLiteral("videos/") + name));
            QVERIFY(file.open(QIODevice::WriteOnly));
            const QByteArray data = name == QStringLiteral("a") ? QByteArray("a") : QByteArray("bb");
            QCOMPARE(file.write(data), data.size());
        }
        FMList list;
        list.setSortBy(FMList::LABEL);
        list.componentComplete();
        list.setPath(QUrl::fromLocalFile(parent.filePath(QStringLiteral("videos"))).toString());
        QTRY_COMPARE(list.getStatus().m_code, PathStatus::READY);
        QCOMPARE(list.getCount(), 2);
        QCOMPARE(list.getItem(0).value(FMH::MODEL_KEY::LABEL), QStringLiteral("a"));
        QSignalSpy moves(&list, &MauiList::preItemMoved);
        connect(&list, &FMList::pathNameChanged, &list, [&list]() { list.setSortBy(FMList::SIZE); });
        list.setPath(QUrl::fromLocalFile(directory.path()).toString());
        QCOMPARE(moves.count(), 0);
        QTRY_COMPARE(list.getCount(), 1);
        QCOMPARE(list.getSortBy(), FMList::SIZE);
        QCOMPARE(list.getItem(0).value(FMH::MODEL_KEY::LABEL), QStringLiteral("videos"));
    }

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
