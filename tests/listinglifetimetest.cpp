#include "code/fmlist.h"
#include "code/fm.h"

#include <MauiKit4/Core/mauimodel.h>

#include <QAbstractItemModelTester>
#include <QItemSelectionModel>
#include <QPersistentModelIndex>
#include <QSignalSpy>
#include <QDateTime>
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
    void initialListingSortsWithoutRowMoves_data()
    {
        QTest::addColumn<bool>("alreadyListed");
        QTest::newRow("initial listing") << false;
        QTest::newRow("copy into an empty directory") << true;
    }

    void initialListingSortsWithoutRowMoves()
    {
        QFETCH(bool, alreadyListed);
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

        if (alreadyListed)
            Q_EMIT fm->pathContentReady(path);
        QSignalSpy insertions(model.sourceModel(), &QAbstractItemModel::rowsInserted);
        QSignalSpy initialResets(model.sourceModel(), &QAbstractItemModel::modelReset);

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
        QCOMPARE(insertions.count(), 1);
        if (alreadyListed)
            QCOMPARE(initialResets.count(), 0);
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
        QCOMPARE(moves.count(), 0);
        QVERIFY(kept.isValid());
        QCOMPARE(kept.data(FMH::MODEL_KEY::LABEL).toString(), QStringLiteral("0000"));
        QCOMPARE(resets.count(), 0);
        QCOMPARE(list.getItem(1).value(FMH::MODEL_KEY::LABEL), QStringLiteral("0000-new"));
    }

    void sortLoadedDirectoryByDate()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = QUrl::fromLocalFile(directory.path());
        FMList list;
        list.setAutoLoad(false);
        list.componentComplete();
        list.setPath(path.toString());
        list.setSortBy(FMList::LABEL);
        auto *fm = list.findChild<FM *>();
        QVERIFY(fm);
        // The base model only advertises editable items. Enable Qt selection for this test.
        struct SelectableModel : MauiModel
        {
            Qt::ItemFlags flags(const QModelIndex &index) const override
            {
                return index.isValid() ? Qt::ItemIsEnabled | Qt::ItemIsSelectable : Qt::NoItemFlags;
            }
        } model;
        model.setList(&list);

        constexpr int count = 6844;
        const auto start = QDateTime::fromSecsSinceEpoch(1700000000, Qt::UTC);
        FMH::MODEL_LIST entries;
        for (int i = 0; i < count; ++i)
        {
            const auto name = QString::number(i).rightJustified(4, QLatin1Char('0'));
            entries.append(FMH::MODEL {
                {FMH::MODEL_KEY::PATH, QUrl::fromLocalFile(directory.filePath(name)).toString()},
                {FMH::MODEL_KEY::LABEL, name},
                {FMH::MODEL_KEY::MIME, QStringLiteral("text/plain")},
                {FMH::MODEL_KEY::MODIFIED, start.addSecs(i).toString(Qt::TextDate)}
            });
        }
        Q_EMIT fm->pathContentItemsReady({path, entries});
        Q_EMIT fm->pathContentReady(path);
        auto *source = model.sourceModel();
        QPersistentModelIndex first(source->index(0, 0));
        QPersistentModelIndex last(model.index(count - 1, 0));
        QItemSelectionModel selection(&model);
        selection.setCurrentIndex(model.index(1, 0), QItemSelectionModel::Select);
        selection.select(model.index(count - 1, 0), QItemSelectionModel::Select);
        QSignalSpy layouts(source, &QAbstractItemModel::layoutChanged);
        QSignalSpy resets(source, &QAbstractItemModel::modelReset);
        QSignalSpy moves(&list, &MauiList::preItemMoved);

        list.setSortBy(FMList::MODIFIED);
        QCOMPARE(layouts.count(), 1);
        QCOMPARE(first.row(), count - 1);
        QCOMPARE(last.row(), 0);
        QCOMPARE(selection.currentIndex(), model.index(count - 2, 0));
        QCOMPARE(selection.selectedIndexes().size(), 2);
        QVERIFY(selection.isSelected(model.index(count - 2, 0)));
        QVERIFY(selection.isSelected(model.index(0, 0)));
        for (int row = 0; row < count; ++row)
            QCOMPARE(list.getItem(row), entries.at(count - row - 1));
        list.setSortBy(FMList::LABEL);
        QCOMPARE(layouts.count(), 2);
        QCOMPARE(resets.count(), 0);
        QCOMPARE(moves.count(), 0);
        QCOMPARE(first.row(), 0);
        QCOMPARE(last.row(), count - 1);
        QCOMPARE(selection.currentIndex(), model.index(1, 0));
        QVERIFY(selection.isSelected(model.index(1, 0)));
        QVERIFY(selection.isSelected(model.index(count - 1, 0)));
        QCOMPARE(list.items(), entries);

        // A copy into a directory of files with identical MIME types should
        // leave all existing rows in place, even across repeated completions.
        list.setSortBy(FMList::MIME);
        QCOMPARE(layouts.count(), 2);
        auto copy = entries.first();
        copy[FMH::MODEL_KEY::PATH] = QUrl::fromLocalFile(directory.filePath(QStringLiteral("copy"))).toString();
        copy[FMH::MODEL_KEY::LABEL] = QStringLiteral("copy");
        Q_EMIT fm->pathContentItemsReady({path, {copy}});
        Q_EMIT fm->pathContentReady(path);
        Q_EMIT fm->pathContentReady(path);
        QCOMPARE(moves.count(), 0);
        QCOMPARE(first.row(), 0);
        QCOMPARE(list.getItem(count), copy);
    }

    void completionReordersChangedSortKeys()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = QUrl::fromLocalFile(directory.path());
        FMList list;
        list.setAutoLoad(false);
        list.componentComplete();
        list.setPath(path.toString());
        list.setSortBy(FMList::SIZE);
        auto *fm = list.findChild<FM *>();
        QVERIFY(fm);
        const FMH::MODEL first{{FMH::MODEL_KEY::PATH, QUrl::fromLocalFile(directory.filePath("a")).toString()},
                               {FMH::MODEL_KEY::SIZE, QStringLiteral("2")}};
        const FMH::MODEL second{{FMH::MODEL_KEY::PATH, QUrl::fromLocalFile(directory.filePath("b")).toString()},
                                {FMH::MODEL_KEY::SIZE, QStringLiteral("1")}};
        Q_EMIT fm->pathContentItemsReady({path, {first, second}});
        Q_EMIT fm->pathContentReady(path);
        Q_EMIT fm->pathContentReady(path);
        QCOMPARE(list.getItem(0), first);
        auto changed = second;
        changed[FMH::MODEL_KEY::SIZE] = QStringLiteral("3");
        Q_EMIT fm->pathContentItemsChanged({{second, changed}});
        Q_EMIT fm->pathContentReady(path);
        QCOMPARE(list.getItem(0), changed);
        QCOMPARE(list.getItem(1), first);
    }

    void batchRemovalKeepsSurvivingRows()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = QUrl::fromLocalFile(directory.path());
        FMList list;
        list.setAutoLoad(false);
        list.componentComplete();
        list.setPath(path.toString());
        list.setSortBy(FMList::LABEL);
        auto *fm = list.findChild<FM *>();
        QVERIFY(fm);
        MauiModel model;
        model.setList(&list);
        constexpr int count = 5710;
        FMH::MODEL_LIST entries;
        for (int i = 0; i < count + 2; ++i)
        {
            const auto name = QString::number(i).rightJustified(4, QLatin1Char('0'));
            entries.append(FMH::MODEL{{FMH::MODEL_KEY::PATH, QUrl::fromLocalFile(directory.filePath(name)).toString()},
                                      {FMH::MODEL_KEY::LABEL, name}});
        }
        Q_EMIT fm->pathContentItemsReady({path, entries});
        Q_EMIT fm->pathContentReady(path);
        auto *source = model.sourceModel();
        QPersistentModelIndex kept(source->index(count + 1, 0));
        QSignalSpy removals(source, &QAbstractItemModel::rowsRemoved);
        QSignalSpy counts(&list, &MauiList::countChanged);
        const auto removed = entries.mid(1, count);
        Q_EMIT fm->pathContentItemsRemoved({path, removed});
        QCOMPARE(removals.count(), 1);
        QCOMPARE(counts.count(), 1);
        QCOMPARE(list.getCount(), 2);
        QCOMPARE(kept.row(), 1);
        QCOMPARE(list.getItem(1), entries.last());
        Q_EMIT fm->pathContentItemsRemoved({path, removed});
        QCOMPARE(removals.count(), 1);
        QCOMPARE(counts.count(), 1);
        Q_EMIT fm->pathContentItemsRemoved({path, {entries.last(), entries.first()}});
        QCOMPARE(removals.count(), 2);
        QCOMPARE(list.getCount(), 0);
        QVERIFY(!kept.isValid());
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
