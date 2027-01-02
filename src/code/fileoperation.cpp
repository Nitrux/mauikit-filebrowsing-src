#include "fileoperation.h"
#include "browsingtrace_p.h"

#include <QDir>
#include <QPointer>
#include <QRegularExpression>
#include <QScopedValueRollback>

#if defined(Q_OS_UNIX)
#include <fcntl.h>
#include <unistd.h>
#endif

#ifdef KIO_AVAILABLE
#include <KIO/CopyJob>
#include <KIO/DeleteJob>
#include <KIO/Global>
#include <KIO/Job>
#include <KIO/RestoreJob>
#include <KJob>
#include <QDirIterator>
#include <QSet>
#include <QFileInfo>
#include <QTimer>
#include <QFutureWatcher>
#include <QtConcurrentRun>
#endif

#include <QVariantMap>
#include <utility>
#include <optional>

namespace
{
QString displayUrl(const QUrl &url)
{
    if (url.isLocalFile())
        return url.toLocalFile();

    QUrl safeUrl = url;
    safeUrl.setUserName(QString());
    safeUrl.setPassword(QString());
    return safeUrl.toDisplayString();
}

QString sanitizedErrorMessage(QString message)
{
    static const QRegularExpression userInfoPattern(QStringLiteral(R"(([A-Za-z][A-Za-z0-9+.-]*://)[^/@\s]+@)"));
    message.replace(userInfoPattern, QStringLiteral("\\1"));
    return message;
}

QString sourceNameForUrls(const QList<QUrl> &urls)
{
    if (urls.size() != 1)
        return {};

    const auto name = urls.constFirst().fileName();
    return name.isEmpty() ? displayUrl(urls.constFirst()) : name;
}

#ifdef KIO_AVAILABLE
// Scan independently of KIO. A move or deletion can finish before the scan.
QByteArray sourceCounts(const QList<QUrl> &urls, int id, bool batch)
{
    qint64 files = 0;
    qint64 directories = 0;
    qint64 bytes = 0;
    bool partial = false;
    const auto count = [&](const QFileInfo &entry) {
        if (entry.isSymLink())
            ++files;
        else if (entry.isFile())
        {
            ++files;
            bytes += entry.size();
        }
        else if (entry.isDir())
        {
            ++directories;
            if (!entry.isReadable())
                partial = true;
        }
        else
            partial = true;
    };

    for (const auto &url : urls)
    {
        if (!url.isLocalFile())
        {
            partial = true;
            continue;
        }
        QFileInfo root(url.toLocalFile());
        count(root);
        if (root.isSymLink() || !root.isDir())
            continue;
        QDirIterator entries(root.filePath(), QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
                             QDirIterator::Subdirectories);
        while (entries.hasNext())
        {
            entries.next();
            count(entries.fileInfo());
        }
        root.refresh();
        if (!root.isDir())
            partial = true;
    }
    return QByteArray(batch ? "source_counts batch=" : "source_counts id=") + QByteArray::number(id) + " recursive_files=" + QByteArray::number(files)
        + " directories=" + QByteArray::number(directories) + " total_bytes=" + QByteArray::number(bytes)
        + (partial ? " partial=true" : " partial=false");
}

void measureSources(QObject *owner, const QList<QUrl> &urls, int id, bool batch = false)
{
    if (!BrowsingTrace::fileLoggingEnabled)
        return;
    auto *counts = new QFutureWatcher<QByteArray>(owner);
    QObject::connect(counts, &QFutureWatcher<QByteArray>::finished, owner, [counts] {
        BrowsingTrace::record(counts->result());
        counts->deleteLater();
    });
    counts->setFuture(QtConcurrent::run(sourceCounts, urls, id, batch));
}

struct LocalCopyChunk
{
    qint64 bytes = 0;
    bool finished = false;
    QString error;
};

bool openLocalFileWithoutFollowingSymlink(QFile &file, const QString &path, QIODevice::OpenMode mode, bool createNew)
{
#if defined(Q_OS_UNIX) && defined(O_NOFOLLOW)
    int flags = (mode & QIODevice::WriteOnly) ? O_RDWR : O_RDONLY;
    flags |= O_NOFOLLOW;
#ifdef O_CLOEXEC
    flags |= O_CLOEXEC;
#endif
    if (createNew)
        flags |= O_CREAT | O_EXCL;

    const QByteArray encodedPath = QFile::encodeName(path);
    const int descriptor = ::open(encodedPath.constData(), flags, 0600);
    if (descriptor < 0)
        return false;

    if (!file.open(descriptor, mode, QFileDevice::AutoCloseHandle))
    {
        ::close(descriptor);
        return false;
    }

    return true;
#else
    file.setFileName(path);
    return file.open(mode);
#endif
}

bool hasLocalPartialCopy(const QUrl &source, const QUrl &destination)
{
    if (!source.isLocalFile() || !destination.isLocalFile())
        return false;

    const QFileInfo sourceInfo(source.toLocalFile());
    if (sourceInfo.fileName().isEmpty())
        return false;

    const QDir destinationDir(destination.toLocalFile());
    return QFileInfo::exists(destinationDir.filePath(sourceInfo.fileName() + QStringLiteral(".part")));
}

void suspendKioCopyJob(KJob *job)
{
    if (job)
        job->suspend();
}

void disableKioUi(KJob *job)
{
    if (!job)
        return;

    job->setUiDelegate(nullptr);
    if (auto *kioJob = qobject_cast<KIO::Job *>(job))
        kioJob->setUiDelegateExtension(nullptr);
}
#endif

}

struct FileOperation::Operation
{
    bool isPasteMove() const
    {
        return kind == QStringLiteral("move") && operation == QStringLiteral("paste");
    }

    const qint64 queuedAt = BrowsingTrace::now();
    QElapsedTimer transfer;
    qint64 sampleUs = 0;
    qulonglong sampleBytes = 0;
    qulonglong resumedBytes = 0;
    std::optional<BrowsingTrace::ProcessIo> ioBaseline;
    std::optional<BrowsingTrace::ProcessIo> previousIo;

    void sampleTransfer(const BrowsingTrace::ProcessIo &current)
    {
        if (!transfer.isValid() || processedBytes < resumedBytes || !previousIo)
            return;
        const auto elapsed = transfer.nsecsElapsed() / 1000;
        const auto interval = elapsed - sampleUs;
        const auto bytes = processedBytes - resumedBytes;
        if (interval <= 0 || bytes < sampleBytes)
            return;
        BrowsingTrace::record("transfer id=" + QByteArray::number(id)
                              + " interval_us=" + QByteArray::number(interval)
                              + " bytes_per_second=" + QByteArray::number((bytes - sampleBytes) * 1e6 / interval, 'f', 0)
                              + current.ratesSince(*previousIo, interval));
        previousIo = current;
        sampleUs = elapsed;
        sampleBytes = bytes;
    }

    void measure(const char *state) const
    {
        if (!BrowsingTrace::fileLoggingEnabled)
            return;
        // Only kind comes from the fixed operation dispatch table. Never log caller labels.
        const QByteArray action = operation == QStringLiteral("rename") ? QByteArray("rename") : kind.toLatin1();
        QByteArray rates;
        if (pasteId)
            rates = " batch=" + QByteArray::number(pasteId);
        if (transfer.isValid())
        {
            const auto us = transfer.nsecsElapsed() / 1000;
            rates += " transfer_us=" + QByteArray::number(us);
            if (!active && ioBaseline && previousIo)
                rates += previousIo->ratesSince(*ioBaseline, sampleUs);
            if (!active && us > 0 && processedBytes >= resumedBytes)
                rates += " average_bytes_per_second=" + QByteArray::number((processedBytes - resumedBytes) * 1000000.0 / us, 'f', 0);
        }
        BrowsingTrace::record("operation=" + action + " state=" + state
                              + " id=" + QByteArray::number(id) + " items=" + QByteArray::number(itemCount)
                              + " processed_bytes=" + QByteArray::number(processedBytes)
                              + " total_bytes=" + QByteArray::number(totalBytes)
                              + " elapsed_ms=" + QByteArray::number(BrowsingTrace::now() - queuedAt) + rates);
    }

    int id = 0;
    int pasteId = 0;
    QString kind;
    QPointer<QObject> transferOwner;
    QString operation;
    QList<QUrl> urls;
    QUrl destinationUrl;
    QString targetName;
    QString sourceName;
    QString destination;
    int itemCount = 0;

    bool started = false;
    bool active = false;
    bool finished = false;
    bool failed = false;
    bool cancelRequested = false;
    bool paused = false;
    bool pauseSupported = false;
    bool conflictPending = false;
    bool overwriteExisting = false;
    QUrl conflictDestination;
    int progress = 0;
    qulonglong processedBytes = 0;
    qulonglong totalBytes = 0;
    qulonglong speed = 0;
    QString errorMessage;

#ifdef KIO_AVAILABLE
    KJob *job = nullptr;
    QTimer *localTimer = nullptr;
    QFutureWatcher<LocalCopyChunk> *localWatcher = nullptr;
    QTimer *pauseTimer = nullptr;
    QFile localSource;
    QFile localDestination;
    QElapsedTimer localElapsed;
    QUrl localSourceUrl;
    QList<QUrl> localCopySources;
    QList<QString> localCopyDestinations;
    int localSourceIndex = 0;
    qulonglong localCompletedBytes = 0;
    QElapsedTimer sourceTimer;
    qulonglong localCurrentSourceSize = 0;
    qulonglong sourceResumedBytes = 0;
    QString localDestinationPath;
    QString localTemporaryPath;
    bool localCopyActive = false;
#endif
};

FileOperation *FileOperation::s_instance = nullptr;

FileOperation::FileOperation(QObject *parent)
    : QObject(parent)
{
    s_instance = this;
#ifdef KIO_AVAILABLE
    auto *samples = new QTimer(this);
    samples->setInterval(250);
    connect(this, &FileOperation::started, samples, [samples] {
        if (BrowsingTrace::fileLoggingEnabled && !samples->isActive())
            samples->start();
    });
    connect(samples, &QTimer::timeout, this, [this, samples] {
        const BrowsingTrace::ProcessIo current;
        bool running = false;
        for (auto *operation : std::as_const(m_operations))
            if (operation->active)
            {
                running = true;
                operation->sampleTransfer(current);
            }
        if (!running)
            samples->stop();
    });

    m_pasteNotificationTimer = new QTimer(this);
    m_pasteNotificationTimer->setSingleShot(true);
    connect(m_pasteNotificationTimer, &QTimer::timeout, this, [this] {
        BrowsingTrace::Stage stage("paste queue notification", this, {}, m_operations.size());
        Q_EMIT operationsChanged();
        Q_EMIT queueChanged();
    });
#endif
}

FileOperation::~FileOperation()
{
    for (auto *operation : std::as_const(m_operations))
    {
#ifdef KIO_AVAILABLE
        if (operation->localTimer)
            operation->localTimer->stop();
        if (operation->localWatcher)
            operation->localWatcher->waitForFinished();
        if (operation->pauseTimer)
            operation->pauseTimer->stop();
        operation->localSource.close();
        operation->localDestination.close();
#endif
        delete operation;
    }

    if (s_instance == this)
        s_instance = nullptr;
}

FileOperation *FileOperation::instance()
{
    if (!s_instance)
        s_instance = new FileOperation;

    return s_instance;
}

bool FileOperation::startCopy(const QList<QUrl> &urls, const QUrl &destination, const QString &operation)
{
    return instance()->enqueueOperation(QStringLiteral("copy"), operation, urls, destination);
}

bool FileOperation::startMove(const QList<QUrl> &urls, const QUrl &destination, const QString &operation)
{
    return instance()->enqueueOperation(QStringLiteral("move"), operation, urls, destination);
}

bool FileOperation::startPasteMoves(const QList<QUrl> &urls, const QUrl &destination)
{
    auto *manager = instance();
    const int pasteId = urls.size() > 1 ? manager->m_nextId : 0;
#ifdef KIO_AVAILABLE
    if (pasteId && urls.constFirst().isLocalFile())
        measureSources(manager, urls, pasteId, true);
#endif
    BrowsingTrace::PasteStats stats;
    QScopedValueRollback<BrowsingTrace::PasteStats *> scope(BrowsingTrace::pasteStats, &stats);
    const auto start = BrowsingTrace::now();
    qsizetype processed = 0;
    bool started = false;
    for (const QUrl &url : urls)
    {
        started = manager->enqueueOperation(QStringLiteral("move"), QStringLiteral("paste"), {url}, destination, pasteId) || started;
        if (++processed % 100 == 0 || processed == urls.size())
        {
            const auto now = BrowsingTrace::now();
            qInfo() << now << "cut paste" << processed << "of" << urls.size()
                << "elapsed_ms" << now - start << "conflicts" << stats.conflicts
                << "scheduling_ms" << stats.schedulingMs << "notifications" << stats.notifications
                << "notification_ms" << stats.notificationMs << "snapshots" << stats.snapshots
                << "rows" << stats.rows << "snapshot_ms" << stats.snapshotMs;
        }
    }
    return started;
}

bool FileOperation::startDelete(const QList<QUrl> &urls)
{
    return instance()->enqueueOperation(QStringLiteral("delete"), QStringLiteral("delete"), urls, {});
}

bool FileOperation::startTrash(const QList<QUrl> &urls)
{
    return instance()->enqueueOperation(QStringLiteral("trash"), QStringLiteral("trash"), urls, {});
}

bool FileOperation::startRestore(const QList<QUrl> &urls)
{
    for (const QUrl &url : urls)
    {
        // KIO restores whole trash entries using their recorded original paths.
        if (url.scheme() != QStringLiteral("trash") || url.path().split(QLatin1Char('/'), Qt::SkipEmptyParts).size() != 1)
            return false;
    }
    return instance()->enqueueOperation(QStringLiteral("restore"), QStringLiteral("restore"), urls, {});
}

bool FileOperation::enqueueOperation(const QString &kind, const QString &operationName, const QList<QUrl> &urls, const QUrl &destination, int pasteId)
{
    if (urls.isEmpty() || ((kind != QStringLiteral("delete") && kind != QStringLiteral("trash") && kind != QStringLiteral("restore")) && destination.isEmpty()))
        return false;

#ifndef KIO_AVAILABLE
    Q_UNUSED(kind)
    Q_UNUSED(pasteId)
    Q_UNUSED(operationName)
    Q_UNUSED(urls)
    Q_UNUSED(destination)
    return false;
#else
    for (const auto *existing : std::as_const(m_operations))
    {
        if (existing->finished || existing->kind != kind || existing->destinationUrl != destination || existing->urls.size() != urls.size())
            continue;

        bool sameSources = true;
        for (const QUrl &url : urls)
        {
            if (!existing->urls.contains(url))
            {
                sameSources = false;
                break;
            }
        }

        if (sameSources)
            return false;
    }

    auto *operation = new Operation;
    operation->id = m_nextId++;
    operation->pasteId = pasteId;
    operation->kind = kind;
    operation->operation = operationName;
    operation->urls = urls;
    operation->destinationUrl = destination;
    operation->destination = destination.isEmpty() ? QString() : displayUrl(destination);
    operation->itemCount = urls.count();
    operation->measure("queued");
    if (!pasteId && (kind == QStringLiteral("delete") || kind == QStringLiteral("move"))
        && operationName != QStringLiteral("rename") && urls.constFirst().isLocalFile())
        measureSources(this, urls, operation->id);
    operation->sourceName = sourceNameForUrls(urls);
    const auto first = operation->isPasteMove() ? m_operations.size() : 0;
    m_operations.append(operation);

    if (BrowsingTrace::pasteStats && !BrowsingTrace::watchingPaste)
        watchPaste();

    notifyOperationsChanged(operation->isPasteMove());
    Q_EMIT operationAdded(operation->id);
    const auto start = BrowsingTrace::pasteStats ? BrowsingTrace::now() : 0;
    // Appending a move cannot unblock earlier targets. Fall back to the full
    // queue if a synchronous signal handler changed the append position.
    startPendingOperations(m_operations.value(first) == operation ? first : 0);
    if (auto *stats = BrowsingTrace::pasteStats)
        stats->schedulingMs += BrowsingTrace::now() - start;
    return true;
#endif
}

void FileOperation::startPendingOperations(qsizetype first)
{
#ifndef KIO_AVAILABLE
    Q_UNUSED(first)
#else
    while (true)
    {
        Operation *pending = nullptr;
        for (qsizetype i = first; i < m_operations.size(); ++i)
        {
            auto *operation = m_operations.at(i);
            if (!operation->started && !operation->finished && !operation->conflictPending && !hasActiveConflict(operation))
            {
                pending = operation;
                break;
            }
        }

        if (!pending)
            return;

        QString errorMessage;
        pending->transfer.invalidate();
        pending->measure("starting");
        if (startOperation(pending, &errorMessage))
            continue;

        if (pending->conflictPending)
        {
            pending->measure("conflict");
            if (auto *stats = BrowsingTrace::pasteStats)
                ++stats->conflicts;
            notifyOperationsChanged(pending->isPasteMove());
            continue;
        }

        pending->started = true;
        pending->finished = true;
        pending->failed = true;
        pending->measure("failed");
        pending->errorMessage = errorMessage.isEmpty() ? QStringLiteral("Could not start the operation") : errorMessage;
        const bool pasteMove = pending->isPasteMove();
        Q_EMIT finished(false, pending->errorMessage);
        notifyOperationsChanged(pasteMove);
    }
#endif
}

bool FileOperation::startOperation(Operation *operation, QString *errorMessage)
{
#ifdef KIO_AVAILABLE

    if (operation->kind == QStringLiteral("copy"))
    {
        if (startLocalCopy(operation))
            return true;

        if (operation->conflictPending)
            return false;

        if (operation->urls.size() == 1 && hasLocalPartialCopy(operation->urls.constFirst(), operation->destinationUrl))
        {
            if (errorMessage)
                *errorMessage = QStringLiteral("Could not resume the partial copy");
            return false;
        }

        bool allLocal = operation->destinationUrl.isLocalFile();
        for (const QUrl &url : operation->urls)
            allLocal = allLocal && url.isLocalFile();
        if (allLocal)
        {
            if (errorMessage)
                *errorMessage = QStringLiteral("Could not safely copy the local files");
            return false;
        }
    }

    if (operation->kind == QStringLiteral("move") && checkLocalMoveConflict(operation))
        return false;

    KIO::JobFlags flags = KIO::HideProgressInfo;
    if (operation->overwriteExisting)
        flags |= KIO::Overwrite;

    KJob *job = nullptr;
    if (operation->kind == QStringLiteral("delete"))
        job = KIO::del(operation->urls, KIO::HideProgressInfo);
    else if (operation->kind == QStringLiteral("trash"))
        job = KIO::trash(operation->urls, KIO::HideProgressInfo);
    else if (operation->kind == QStringLiteral("restore"))
        job = KIO::restoreFromTrash(operation->urls, KIO::HideProgressInfo);
    else if (operation->kind == QStringLiteral("move"))
    {
        QUrl destination = operation->destinationUrl;
        if (operation->operation != QStringLiteral("rename")
                && !operation->targetName.isEmpty() && operation->urls.size() == 1)
        {
            QString path = destination.path();
            if (!path.endsWith(QLatin1Char('/')))
                path += QLatin1Char('/');
            path += operation->targetName;
            destination.setPath(path);
        }
        job = KIO::move(operation->urls, destination, flags);
    }
    else
    {
        QUrl destination = operation->destinationUrl;
        if (!operation->targetName.isEmpty() && operation->urls.size() == 1)
        {
            QString path = destination.path();
            if (!path.endsWith(QLatin1Char('/')))
                path += QLatin1Char('/');
            path += operation->targetName;
            destination.setPath(path);
        }
        job = KIO::copy(operation->urls, destination, flags);
    }

    if (!job)
    {
        if (errorMessage)
            *errorMessage = QStringLiteral("Could not create the file operation");
        return false;
    }

    disableKioUi(job);

    operation->job = job;
    operation->started = true;
    operation->paused = false;
    operation->pauseSupported = true;
    operation->progress = 0;
    operation->processedBytes = 0;
    operation->totalBytes = 0;
    operation->speed = 0;
    setOperationActive(operation, true);

    const bool pasteMove = operation->isPasteMove();
    Q_EMIT started(operation->operation, operation->itemCount, operation->destination);
    notifyOperationsChanged(pasteMove);

    if (auto *copyJob = qobject_cast<KIO::CopyJob *>(job))
    {
        QObject::connect(copyJob, &KIO::CopyJob::copyingDone, this, [this, operation](auto *, const QUrl &from, const QUrl &to, const auto &, bool, bool) {
            if (operation->active)
            {
                BrowsingTrace::Stage stage("KIO itemFinished", this, {});
                Q_EMIT itemFinished(operation->operation, displayUrl(from), displayUrl(to));
            }
        });
    }

    QObject::connect(job, SIGNAL(percentChanged(KJob*, unsigned long)), this, SLOT(onPercent(KJob*, unsigned long)));
    QObject::connect(job, SIGNAL(processedSize(KJob*, qulonglong)), this, SLOT(onProcessedSize(KJob*, qulonglong)));
    QObject::connect(job, SIGNAL(totalSize(KJob*, qulonglong)), this, SLOT(onTotalSize(KJob*, qulonglong)));
    QObject::connect(job, SIGNAL(speed(KJob*, unsigned long)), this, SLOT(onSpeed(KJob*, unsigned long)));
    QObject::connect(job, &KJob::result, this, [this, operation](KJob *finishedJob) {
        finishKioOperation(operation, finishedJob);
    });

    job->start();
    return true;
#else
    Q_UNUSED(operation)
    Q_UNUSED(errorMessage)
    return false;
#endif
}

#ifdef KIO_AVAILABLE
void FileOperation::watchPaste()
{
    BrowsingTrace::watchingPaste = true;
    const auto start = BrowsingTrace::now();
    auto *pulse = new QTimer(this);
    connect(pulse, &QTimer::timeout, this, [this, pulse, start, last = start, report = start, idleSince = qint64(-1)]() mutable {
        const auto now = BrowsingTrace::now();
        const auto gap = now - last;
        last = now;
        int active = 0, queued = 0, conflicts = 0, failed = 0;
        for (const auto *item : std::as_const(m_operations))
        {
            if (!item->isPasteMove())
                continue;
            if (item->active)
                ++active;
            else if (item->conflictPending)
                ++conflicts;
            else if (item->failed)
                ++failed;
            else if (!item->finished)
                ++queued;
        }

        const bool idle = active == 0 && queued == 0;
        if (gap >= 500 || now - report >= 5000 || (idle && idleSince < 0))
        {
            qInfo() << "cut paste" << (idle ? "idle" : "running") << "elapsed_ms" << now - start
                    << "ui_tick_gap_ms" << gap << "active" << active << "queued" << queued
                    << "conflicts" << conflicts << "failed" << failed;
            report = now;
        }

        // Keep measuring delayed directory updates after the last job returns.
        if (!idle)
            idleSince = -1;
        else if (idleSince < 0)
            idleSince = now;
        else if (now - idleSince >= 2000)
        {
            BrowsingTrace::watchingPaste = false;
            pulse->stop();
            pulse->deleteLater();
        }
    });
    pulse->start(100);
}

bool FileOperation::checkLocalMoveConflict(Operation *operation)
{
    if (!operation || operation->kind != QStringLiteral("move") || operation->urls.isEmpty()
            || !operation->destinationUrl.isLocalFile())
        return false;

    if (operation->operation == QStringLiteral("rename"))
    {
        if (operation->urls.size() != 1 || !operation->urls.constFirst().isLocalFile())
            return false;

        const QFileInfo sourceInfo(operation->urls.constFirst().toLocalFile());
        const QFileInfo destinationInfo(operation->destinationUrl.toLocalFile());
        if (!sourceInfo.exists() || !destinationInfo.exists()
                || QDir::cleanPath(sourceInfo.absoluteFilePath()) == QDir::cleanPath(destinationInfo.absoluteFilePath())
                || operation->overwriteExisting)
            return false;

        operation->conflictPending = true;
        operation->conflictDestination = operation->destinationUrl;
        return true;
    }

    const QDir destinationDir(operation->destinationUrl.toLocalFile());
    if (!destinationDir.exists())
        return false;

    for (const QUrl &url : operation->urls)
    {
        if (!url.isLocalFile())
            return false;

        const QFileInfo sourceInfo(url.toLocalFile());
        if (!sourceInfo.exists())
            return false;

        const QFileInfo destinationInfo(destinationDir.filePath(operation->targetName.isEmpty()
                                                                         ? sourceInfo.fileName()
                                                                         : operation->targetName));
        if (destinationInfo.exists() && !operation->overwriteExisting)
        {
            operation->conflictPending = true;
            operation->conflictDestination = QUrl::fromLocalFile(destinationInfo.filePath());
            return true;
        }
    }

    return false;
}

bool FileOperation::startLocalCopy(Operation *operation)
{
    if (operation->kind != QStringLiteral("copy") || operation->urls.isEmpty())
        return false;

    if (!operation->destinationUrl.isLocalFile())
        return false;

    const QDir destinationDir(operation->destinationUrl.toLocalFile());
    if (!destinationDir.exists())
        return false;

    QList<QUrl> localSources;
    QList<QString> localDestinations;
    QList<QString> localDirectories;
    QSet<QString> destinations;
    QSet<QString> directories;
    qulonglong totalBytes = 0;

    const auto addDirectory = [&localDirectories, &directories](const QString &path) {
        if (directories.contains(path))
            return;
        directories.insert(path);
        localDirectories.append(path);
    };

    const auto requestConflict = [operation](const QString &destination) {
        operation->conflictPending = true;
        operation->conflictDestination = QUrl::fromLocalFile(destination);
    };

    for (const QUrl &url : operation->urls)
    {
        if (!url.isLocalFile())
            return false;

        const QFileInfo sourceInfo(url.toLocalFile());
        if (!sourceInfo.exists() || sourceInfo.isSymLink() || (!sourceInfo.isFile() && !sourceInfo.isDir()))
            return false;

        const QString destinationRoot = destinationDir.filePath(operation->targetName.isEmpty() ? sourceInfo.fileName() : operation->targetName);
        const QFileInfo destinationRootInfo(destinationRoot);
        const QString sourcePath = QDir::cleanPath(sourceInfo.absoluteFilePath());
        const QString destinationPath = QDir::cleanPath(destinationRootInfo.absoluteFilePath());
        if (sourcePath == destinationPath)
        {
            if (!operation->overwriteExisting)
                requestConflict(destinationRoot);
            return false;
        }

        if (sourceInfo.isDir() && destinationPath.startsWith(sourcePath + QDir::separator()))
            return false;

        if (sourceInfo.isDir())
        {
            if (destinationRootInfo.exists() && !destinationRootInfo.isDir())
                return false;

            const auto firstFile = localSources.size();
            addDirectory(destinationRoot);
            const auto firstDirectory = localDirectories.size();
            const QDir sourceDir(sourceInfo.filePath());
            QDirIterator iterator(sourceInfo.filePath(), QDir::AllEntries | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
            while (iterator.hasNext())
            {
                iterator.next();
                const QFileInfo info = iterator.fileInfo();
                if (info.isSymLink() || (!info.isFile() && !info.isDir()))
                    return false;

                const QString destinationPath = QDir(destinationRoot).filePath(sourceDir.relativeFilePath(info.filePath()));
                if (info.isDir())
                {
                    addDirectory(destinationPath);
                    continue;
                }

                if (destinations.contains(destinationPath))
                    return false;

                const QFileInfo destinationInfo(destinationPath);
                const bool temporaryExists = QFileInfo::exists(destinationPath + QStringLiteral(".part"));
                if (destinationInfo.exists() && !destinationInfo.isFile())
                    return false;
                if (destinationInfo.exists() && !temporaryExists && !operation->overwriteExisting)
                {
                    requestConflict(destinationPath);
                    return false;
                }

                localSources.append(QUrl::fromLocalFile(info.filePath()));
                destinations.insert(destinationPath);
                localDestinations.append(destinationPath);
                totalBytes += static_cast<qulonglong>(info.size());
            }
            BrowsingTrace::record("copy_directory id=" + QByteArray::number(operation->id)
                                  + " recursive_files=" + QByteArray::number(localSources.size() - firstFile)
                                  + " subdirectories=" + QByteArray::number(localDirectories.size() - firstDirectory));
            continue;
        }

        if (destinations.contains(destinationRoot))
            return false;

        const bool temporaryExists = QFileInfo::exists(destinationRoot + QStringLiteral(".part"));
        if (destinationRootInfo.exists() && !destinationRootInfo.isFile())
            return false;
        if (destinationRootInfo.exists() && !temporaryExists && !operation->overwriteExisting)
        {
            requestConflict(destinationRoot);
            return false;
        }

        localSources.append(url);
        destinations.insert(destinationRoot);
        localDestinations.append(destinationRoot);
        totalBytes += static_cast<qulonglong>(sourceInfo.size());
    }

    for (const QString &directory : std::as_const(localDirectories))
    {
        if (!QDir().mkpath(directory))
            return false;
    }

    BrowsingTrace::record("copy_plan id=" + QByteArray::number(operation->id)
                          + " files=" + QByteArray::number(localSources.size())
                          + " directories=" + QByteArray::number(localDirectories.size()));
    operation->localCopySources = localSources;
    operation->localCopyDestinations = localDestinations;
    operation->localSourceIndex = 0;
    operation->localCompletedBytes = 0;
    operation->localCurrentSourceSize = 0;
    operation->processedBytes = 0;
    operation->totalBytes = totalBytes;
    operation->progress = 0;
    operation->speed = 0;

    if (!localSources.isEmpty() && !prepareLocalCopySource(operation))
        return false;

    operation->localCopyActive = true;
    operation->started = true;
    setOperationActive(operation, true);
    operation->paused = false;
    operation->pauseSupported = true;

    operation->localTimer = new QTimer(this);
    operation->localTimer->setSingleShot(true);
    QObject::connect(operation->localTimer, &QTimer::timeout, this, [this, operation]() {
        processLocalCopy(operation);
    });

    Q_EMIT started(operation->operation, operation->itemCount, operation->destination);
    notifyOperationsChanged();
    operation->localElapsed.start();
    operation->localTimer->start(0);
    return true;
}

bool FileOperation::prepareLocalCopySource(Operation *operation)
{
    if (operation->localSourceIndex < 0 || operation->localSourceIndex >= operation->localCopySources.size())
        return false;

    operation->sourceTimer.start();
    const QUrl source = operation->localCopySources.at(operation->localSourceIndex);
    const QFileInfo sourceInfo(source.toLocalFile());
    const QString destinationPath = operation->localCopyDestinations.at(operation->localSourceIndex);
    const QString temporaryPath = destinationPath + QStringLiteral(".part");
    const QFileInfo destinationInfo(destinationPath);
    const QFileInfo temporaryInfo(temporaryPath);
    if (temporaryInfo.isSymLink() || destinationInfo.isSymLink())
        return false;
    const bool temporaryExists = temporaryInfo.exists();

    if (destinationInfo.exists() && !temporaryExists && !operation->overwriteExisting)
        return false;

    if (destinationInfo.exists() && (temporaryExists || operation->overwriteExisting) && !QFile::remove(destinationPath))
        return false;

    operation->localSource.close();
    operation->localDestination.close();
    operation->localSource.setFileName(sourceInfo.filePath());
    if (!openLocalFileWithoutFollowingSymlink(operation->localSource, sourceInfo.filePath(), QIODevice::ReadOnly, false))
        return false;

    operation->localDestinationPath = destinationPath;
    operation->localTemporaryPath = temporaryPath;
    operation->localDestination.setFileName(temporaryPath);

    QIODevice::OpenMode destinationMode = QIODevice::ReadWrite;
    if (!temporaryExists)
        destinationMode |= QIODevice::Truncate;

    if (!openLocalFileWithoutFollowingSymlink(operation->localDestination, temporaryPath, destinationMode, !temporaryExists))
    {
        operation->localSource.close();
        return false;
    }

    qint64 partialSize = temporaryExists ? operation->localDestination.size() : 0;
    if (partialSize > sourceInfo.size())
    {
        if (!operation->localDestination.resize(0))
        {
            operation->localSource.close();
            operation->localDestination.close();
            return false;
        }
        partialSize = 0;
    }

    if (!operation->localSource.seek(partialSize) || !operation->localDestination.seek(partialSize))
    {
        operation->localSource.close();
        operation->localDestination.close();
        return false;
    }

    operation->sourceResumedBytes = static_cast<qulonglong>(partialSize);
    operation->resumedBytes += operation->sourceResumedBytes;
    operation->localSourceUrl = source;
    operation->localCurrentSourceSize = static_cast<qulonglong>(sourceInfo.size());
    operation->processedBytes = operation->localCompletedBytes + static_cast<qulonglong>(partialSize);
    operation->progress = operation->totalBytes > 0 ? static_cast<int>((operation->processedBytes * 100) / operation->totalBytes) : 0;
    return true;
}

void FileOperation::processLocalCopy(Operation *operation)
{
    if (!operation->localCopyActive || operation->paused || operation->cancelRequested)
        return;

    if (operation->localSourceIndex >= operation->localCopySources.size())
    {
        finishLocalCopy(operation, true, QString());
        return;
    }

    // QFile reads and writes can block for a long time on slow or removable
    // media. Keep them off the thread that drives the interface.
    auto *watcher = new QFutureWatcher<LocalCopyChunk>(this);
    operation->localWatcher = watcher;
    connect(watcher, &QFutureWatcher<LocalCopyChunk>::finished, this, [this, operation, watcher]() {
        const LocalCopyChunk chunk = watcher->result();
        operation->localWatcher = nullptr;
        watcher->deleteLater();

        if (operation->cancelRequested)
        {
            finishLocalCopy(operation, false, QString());
            return;
        }
        if (!chunk.error.isEmpty())
        {
            finishLocalCopy(operation, false, chunk.error);
            return;
        }
        if (chunk.finished)
        {
            operation->localSource.close();
            operation->localDestination.close();
            if (!QFile::rename(operation->localTemporaryPath, operation->localDestinationPath))
            {
                finishLocalCopy(operation, false, QStringLiteral("Could not finalize the copied file"));
                return;
            }

            const auto us = operation->sourceTimer.nsecsElapsed() / 1000;
            const auto copied = operation->localCurrentSourceSize - operation->sourceResumedBytes;
            BrowsingTrace::record("copy_file id=" + QByteArray::number(operation->id)
                                  + " size_bytes=" + QByteArray::number(operation->localCurrentSourceSize)
                                  + " elapsed_us=" + QByteArray::number(us)
                                  + " average_bytes_per_second=" + QByteArray::number(us > 0 ? copied * 1e6 / us : 0, 'f', 0));
            Q_EMIT itemFinished(operation->operation, displayUrl(operation->localSourceUrl), displayUrl(QUrl::fromLocalFile(operation->localDestinationPath)));
            operation->localCompletedBytes += operation->localCurrentSourceSize;
            ++operation->localSourceIndex;
            if (operation->localSourceIndex >= operation->localCopySources.size())
            {
                finishLocalCopy(operation, true, QString());
                return;
            }
            if (!prepareLocalCopySource(operation))
            {
                finishLocalCopy(operation, false, QStringLiteral("Could not prepare the next file"));
                return;
            }
        }
        else
        {
            operation->processedBytes += static_cast<qulonglong>(chunk.bytes);
            operation->progress = operation->totalBytes > 0 ? static_cast<int>((operation->processedBytes * 100) / operation->totalBytes) : 0;
            const qint64 elapsed = operation->localElapsed.elapsed();
            if (elapsed > 0)
                operation->speed = (operation->processedBytes * 1000) / static_cast<qulonglong>(elapsed);
        }

        notifyOperationsChanged();
        if (!operation->paused)
            operation->localTimer->start(0);
    });

    QFile *source = &operation->localSource;
    QFile *destination = &operation->localDestination;
    watcher->setFuture(QtConcurrent::run([source, destination]() {
        LocalCopyChunk result;
        constexpr qint64 copyChunkSize = 1024 * 1024;
        const QByteArray data = source->read(copyChunkSize);
        if (data.isEmpty())
        {
            if (source->error() != QFile::NoError)
                result.error = source->errorString();
            else if (!destination->flush())
                result.error = destination->errorString();
            else
                result.finished = true;
        }
        else if (destination->write(data) != data.size())
            result.error = destination->errorString();
        else
            result.bytes = data.size();
        return result;
    }));
}

void FileOperation::finishLocalCopy(Operation *operation, bool success, const QString &errorMessage)
{
    if (operation->localTimer)
    {
        operation->localTimer->stop();
        operation->localTimer->deleteLater();
        operation->localTimer = nullptr;
    }

    operation->localSource.close();
    operation->localDestination.close();
    if (!success && !operation->localTemporaryPath.isEmpty())
        QFile::remove(operation->localTemporaryPath);

    operation->localCopyActive = false;
    if (success)
    {
        operation->processedBytes = operation->totalBytes;
        operation->progress = 100;
    }
    finishOperation(operation, success, errorMessage);
}

void FileOperation::finishKioOperation(Operation *operation, KJob *job)
{
    if (!operation || !operation->active)
        return;

    BrowsingTrace::Stage stage("KIO result", this, {}, m_operations.size());
    if (job)
    {
        const auto files = job->totalAmount(KJob::Files);
        const auto directories = job->totalAmount(KJob::Directories);
        if (files || directories)
            BrowsingTrace::record("job_counts id=" + QByteArray::number(operation->id)
                                  + " files=" + QByteArray::number(files)
                                  + " directories=" + QByteArray::number(directories));
    }
    operation->job = nullptr;
    const bool conflict = !operation->cancelRequested && operation->kind != QStringLiteral("delete")
            && operation->kind != QStringLiteral("trash")
            && operation->kind != QStringLiteral("restore")
            && !operation->overwriteExisting
            && job
            && (job->error() == KIO::ERR_FILE_ALREADY_EXIST || job->error() == KIO::ERR_DIR_ALREADY_EXIST);
    if (conflict)
    {
        setOperationActive(operation, false);
        operation->started = false;
        operation->paused = false;
        operation->pauseSupported = false;
        operation->conflictPending = true;
        operation->measure("conflict");
        operation->errorMessage.clear();

        if (operation->operation == QStringLiteral("rename"))
        {
            operation->conflictDestination = operation->destinationUrl;
        }
        else if (!operation->urls.isEmpty())
        {
            QUrl destination = operation->destinationUrl;
            QString path = destination.path();
            if (!path.endsWith(QLatin1Char('/')))
                path += QLatin1Char('/');
            path += operation->targetName.isEmpty() ? operation->urls.constFirst().fileName() : operation->targetName;
            destination.setPath(path);
            operation->conflictDestination = destination;
        }

        notifyOperationsChanged(operation->isPasteMove());
        startPendingOperations();
        return;
    }

    const bool success = !operation->cancelRequested && job && job->error() == 0;
    finishOperation(operation, success, success ? QString() : (job ? sanitizedErrorMessage(job->errorString()) : QString()));
}
#endif

void FileOperation::finishOperation(Operation *operation, bool success, const QString &errorMessage)
{
    if (!operation)
        return;

#ifdef KIO_AVAILABLE
    if (operation->pauseTimer)
    {
        operation->pauseTimer->stop();
        operation->pauseTimer->deleteLater();
        operation->pauseTimer = nullptr;
    }
#endif

    setOperationActive(operation, false);
    operation->finished = true;
    operation->paused = false;
    operation->pauseSupported = false;
    operation->failed = !success && !operation->cancelRequested;
    operation->measure(operation->cancelRequested ? "cancelled" : success ? "completed" : "failed");
    operation->errorMessage = operation->failed ? errorMessage : QString();

    const bool pasteMove = operation->isPasteMove();
    if (success && pasteMove)
    {
        for (const auto &source : std::as_const(operation->urls))
            Q_EMIT pasteMoveFinished(source);
    }
    QStringList removedUrls;
    if (success && (operation->kind == QStringLiteral("trash") || operation->kind == QStringLiteral("delete")))
        removedUrls = QUrl::toStringList(operation->urls);
    const bool remove = success || operation->cancelRequested;
    if (remove)
        removeOperation(operation);

    if (!removedUrls.isEmpty())
        Q_EMIT removalFinished(removedUrls);
    notifyOperationsChanged(pasteMove);
    Q_EMIT finished(success, errorMessage);
    startPendingOperations();
}

void FileOperation::refreshPrimaryOperation()
{
    Operation *primary = primaryOperation();
    setRunning(activeCount() > 0);
    setProgress(primary ? primary->progress : 0);
    setProcessedBytes(primary ? primary->processedBytes : 0);
    setTotalBytes(primary ? primary->totalBytes : 0);
    setSpeed(primary ? primary->speed : 0);
    const QString operationName = primary ? primary->operation : QString();
    if (m_operation != operationName)
    {
        m_operation = operationName;
        Q_EMIT operationChanged();
    }
    const QString destinationName = primary ? primary->destination : QString();
    if (m_destination != destinationName)
    {
        m_destination = destinationName;
        Q_EMIT destinationChanged();
    }
    const QString sourceName = primary ? primary->sourceName : QString();
    if (m_sourceName != sourceName)
    {
        m_sourceName = sourceName;
        Q_EMIT sourceNameChanged();
    }
    setPaused(primary ? primary->paused : false);
    setPauseSupported(primary ? primary->pauseSupported : false);
}

void FileOperation::notifyOperationsChanged(bool pasteMove)
{
    auto *stats = BrowsingTrace::pasteStats;
    const auto start = stats ? BrowsingTrace::now() : 0;
    refreshPrimaryOperation();
#ifdef KIO_AVAILABLE
    // Keep primary state synchronous, but publish one queue snapshot per burst of paste moves.
    if (pasteMove && m_operations.size() > 1)
    {
        if (!m_pasteNotificationTimer->isActive())
            m_pasteNotificationTimer->start(0);
        return;
    }
    m_pasteNotificationTimer->stop();
#else
    Q_UNUSED(pasteMove)
#endif
    Q_EMIT operationsChanged();
    Q_EMIT queueChanged();
    if (stats)
    {
        ++stats->notifications;
        stats->notificationMs += BrowsingTrace::now() - start;
    }
}

void FileOperation::removeOperation(Operation *operation)
{
    if (!operation)
        return;

#ifdef KIO_AVAILABLE
    if (operation->localTimer)
    {
        operation->localTimer->stop();
        operation->localTimer->deleteLater();
        operation->localTimer = nullptr;
    }
    if (operation->pauseTimer)
    {
        operation->pauseTimer->stop();
        operation->pauseTimer->deleteLater();
        operation->pauseTimer = nullptr;
    }
    operation->localSource.close();
    operation->localDestination.close();
#endif
    m_operations.removeOne(operation);
    delete operation;
}

FileOperation::Operation *FileOperation::findOperation(int id) const
{
    for (auto *operation : m_operations)
    {
        if (operation->id == id)
            return operation;
    }
    return nullptr;
}

FileOperation::Operation *FileOperation::primaryOperation() const
{
    for (auto *operation : m_operations)
    {
        if (operation->active)
            return operation;
    }

    for (auto *operation : m_operations)
    {
        if (!operation->finished)
            return operation;
    }

    return m_operations.isEmpty() ? nullptr : m_operations.constFirst();
}

QList<QUrl> FileOperation::operationTargets(const Operation *operation) const
{
    if (!operation)
        return {};

    if (operation->kind == QStringLiteral("delete") || operation->kind == QStringLiteral("trash")
            || operation->kind == QStringLiteral("restore"))
        return operation->urls;

    if (operation->operation == QStringLiteral("rename"))
        return {operation->destinationUrl};

#ifdef KIO_AVAILABLE
    if (operation->active && !operation->localCopyDestinations.isEmpty())
    {
        QList<QUrl> targets;
        for (const QString &path : operation->localCopyDestinations)
            targets.append(QUrl::fromLocalFile(path));
        return targets;
    }
#endif

    QList<QUrl> targets;
    for (const QUrl &url : operation->urls)
    {
        QUrl target = operation->destinationUrl;
        QString path = target.path();
        if (!path.endsWith(QLatin1Char('/')))
            path += QLatin1Char('/');
        path += operation->targetName.isEmpty() ? url.fileName() : operation->targetName;
        target.setPath(path);
        targets.append(target);
    }
    return targets;
}

static QString targetKey(const QUrl &url)
{
    return url.isLocalFile() ? QDir::cleanPath(url.toLocalFile()) : url.toString(QUrl::FullyEncoded);
}

void FileOperation::setOperationActive(Operation *operation, bool active)
{
    if (operation->active == active)
        return;

    // Local copies expose their resolved destinations only while active.
    if (active)
        operation->active = true;
    const auto targets = operationTargets(operation);
    for (const auto &target : targets)
    {
        const QString key = targetKey(target);
        if (active)
            ++m_activeTargets[key];
        else
        {
            auto it = m_activeTargets.find(key);
            if (it != m_activeTargets.end() && --it.value() == 0)
                m_activeTargets.erase(it);
        }
    }
    if (BrowsingTrace::fileLoggingEnabled && !active)
        operation->sampleTransfer(BrowsingTrace::ProcessIo());
    operation->active = active;
    if (BrowsingTrace::fileLoggingEnabled && active)
    {
        operation->ioBaseline.emplace();
        operation->previousIo = operation->ioBaseline;
        operation->sampleUs = 0;
        operation->sampleBytes = 0;
        operation->transfer.start();
        operation->measure("running");
    }
}

bool FileOperation::hasActiveConflict(const Operation *operation) const
{
    if (m_activeTargets.isEmpty())
        return false;

    const auto targets = operationTargets(operation);
    for (const auto &target : targets)
    {
        const QString key = targetKey(target);
        if (m_activeTargets.contains(key))
            return true;

        // Only slash boundaries can end an ancestor. All descendants share
        // one contiguous prefix in the ordered target map.
        for (qsizetype i = key.indexOf(QLatin1Char('/')); i >= 0; i = key.indexOf(QLatin1Char('/'), i + 1))
        {
            if (m_activeTargets.contains(key.left(i)))
                return true;
        }

        const QString prefix = key + QLatin1Char('/');
        const auto it = m_activeTargets.lowerBound(prefix);
        if (it != m_activeTargets.cend() && it.key().startsWith(prefix))
            return true;
    }
    return false;
}

QVariantMap FileOperation::operationMap(const Operation *operation) const
{
    QVariantMap result;
    if (!operation)
        return result;

    QString status = QStringLiteral("finished");
    if (operation->active)
        status = operation->paused ? QStringLiteral("paused") : QStringLiteral("running");
    else if (!operation->started)
        status = QStringLiteral("queued");
    else if (operation->failed)
        status = QStringLiteral("failed");

    result.insert(QStringLiteral("id"), operation->id);
    result.insert(QStringLiteral("kind"), operation->kind);
    result.insert(QStringLiteral("operation"), operation->operation);
    result.insert(QStringLiteral("sourceName"), operation->sourceName);
    result.insert(QStringLiteral("destination"), operation->destination);
    result.insert(QStringLiteral("itemCount"), operation->itemCount);
    result.insert(QStringLiteral("status"), status);
    result.insert(QStringLiteral("active"), operation->active);
    result.insert(QStringLiteral("queued"), !operation->started && !operation->finished);
    result.insert(QStringLiteral("failed"), operation->failed);
    result.insert(QStringLiteral("progress"), operation->progress);
    result.insert(QStringLiteral("processedBytes"), operation->processedBytes);
    result.insert(QStringLiteral("totalBytes"), operation->totalBytes);
    result.insert(QStringLiteral("speed"), operation->speed);
    result.insert(QStringLiteral("paused"), operation->paused);
    result.insert(QStringLiteral("pauseSupported"), operation->pauseSupported);
    result.insert(QStringLiteral("conflictPending"), operation->conflictPending);
    result.insert(QStringLiteral("conflictDestination"), operation->conflictDestination.isEmpty() ? QString() : displayUrl(operation->conflictDestination));
    result.insert(QStringLiteral("error"), operation->errorMessage);
    const bool canMove = !operation->started && !operation->finished;
    result.insert(QStringLiteral("canCancel"), operation->active || canMove);
    result.insert(QStringLiteral("canClear"), !operation->active);
    result.insert(QStringLiteral("canMove"), canMove);
    return result;
}

bool FileOperation::running() const
{
    return activeCount() > 0;
}

int FileOperation::progress() const
{
    return m_progress;
}

qulonglong FileOperation::processedBytes() const
{
    return m_processedBytes;
}

qulonglong FileOperation::totalBytes() const
{
    return m_totalBytes;
}

qulonglong FileOperation::speed() const
{
    return m_speed;
}

QString FileOperation::operation() const
{
    return m_operation;
}

QString FileOperation::destination() const
{
    return m_destination;
}

QString FileOperation::sourceName() const
{
    return m_sourceName;
}

bool FileOperation::paused() const
{
    return m_paused;
}

bool FileOperation::pauseSupported() const
{
    return m_pauseSupported;
}

int FileOperation::activeCount() const
{
    int count = 0;
    for (auto *operation : m_operations)
        count += operation->active ? 1 : 0;
    return count;
}

int FileOperation::queuedCount() const
{
    int count = 0;
    for (auto *operation : m_operations)
        count += !operation->started && !operation->finished ? 1 : 0;
    return count;
}

int FileOperation::operationCount() const
{
    return m_operations.size();
}

QVariantMap FileOperation::operationSnapshot() const
{
    auto *stats = BrowsingTrace::pasteStats;
    const auto start = stats ? BrowsingTrace::now() : 0;
    // Only instantiated delegates need full operation maps.
    QVariantList activeIds, waitingIds, failedIds;
    QVariantMap conflict;
    int maxItems = 0;
    qulonglong maxBytes = 0;
    for (const auto *operation : m_operations)
    {
        (operation->active ? activeIds : waitingIds).append(operation->id);
        if (operation->failed)
            failedIds.append(operation->id);
        if (operation->conflictPending && conflict.isEmpty())
        {
            conflict = operationMap(operation);
            conflict.insert(QStringLiteral("batchPaste"), operation->pasteId != 0);
        }
        maxItems = qMax(maxItems, operation->itemCount);
        maxBytes = qMax(maxBytes, operation->totalBytes);
    }

    if (stats)
    {
        ++stats->snapshots;
        stats->rows += m_operations.size();
        stats->snapshotMs += BrowsingTrace::now() - start;
    }
    return {{QStringLiteral("activeIds"), activeIds},
            {QStringLiteral("waitingIds"), waitingIds},
            {QStringLiteral("failedIds"), failedIds},
            {QStringLiteral("conflict"), conflict},
            {QStringLiteral("maxItems"), maxItems},
            {QStringLiteral("maxBytes"), maxBytes}};
}

QVariantMap FileOperation::operationById(int id) const
{
    return operationMap(findOperation(id));
}

QVariantList FileOperation::operations() const
{
    auto *stats = BrowsingTrace::pasteStats;
    const auto start = stats ? BrowsingTrace::now() : 0;
    QVariantList result;
    for (const auto *operation : m_operations)
        result.append(operationMap(operation));
    if (stats)
    {
        ++stats->snapshots;
        stats->rows += result.size();
        stats->snapshotMs += BrowsingTrace::now() - start;
    }
    return result;
}

QVariantList FileOperation::queuedOperations() const
{
    QVariantList result;
    for (const auto *operation : m_operations)
    {
        if (!operation->started && !operation->finished)
            result.append(operationMap(operation));
    }
    return result;
}

void FileOperation::cancel()
{
    Operation *primary = primaryOperation();
    if (primary && primary->active)
        cancelOperation(primary->id);
}

int FileOperation::trackTransfer(QObject *owner, const QString &title, const QString &sourceName, int itemCount, qulonglong total)
{
    if (!owner || owner->metaObject()->indexOfMethod("cancel()") < 0)
        return 0;

    auto *operation = new Operation;
    const int id = m_nextId++;
    operation->id = id;
    operation->kind = QStringLiteral("external");
    operation->transferOwner = owner;
    operation->operation = title;
    operation->sourceName = sourceName;
    operation->itemCount = itemCount;
    operation->totalBytes = total;
    operation->started = true;
    m_operations.append(operation);
    setOperationActive(operation, true);
    connect(owner, &QObject::destroyed, this, [this, id] {
        finishTransfer(id, false, {});
    });
    notifyOperationsChanged();
    Q_EMIT operationAdded(id);
    return id;
}

void FileOperation::updateTransfer(int id, qulonglong processed, qulonglong total)
{
    auto *operation = findOperation(id);
    if (!operation || !operation->active || !operation->transferOwner)
        return;

    operation->totalBytes = total;
    operation->processedBytes = qMin(processed, total);
    operation->speed = operation->transferOwner->property("bytesPerSecond").toULongLong();
    operation->progress = total ? int(100.0 * operation->processedBytes / total) : 0;
    notifyOperationsChanged();
}

void FileOperation::finishTransfer(int id, bool success, const QString &error)
{
    auto *operation = findOperation(id);
    if (!operation || !operation->active || operation->kind != QStringLiteral("external"))
        return;

    if (!success && error.isEmpty())
        operation->cancelRequested = true;
    finishOperation(operation, success, error);
}

void FileOperation::cancelOperation(int id)
{
    Operation *operation = findOperation(id);
    if (!operation)
        return;

    if (!operation->active)
    {
        if (!operation->finished)
            operation->measure("cancelled");
        removeOperation(operation);
        notifyOperationsChanged();
        startPendingOperations();
        return;
    }

    operation->cancelRequested = true;
    if (operation->transferOwner)
    {
        QMetaObject::invokeMethod(operation->transferOwner.data(), "cancel");
        return;
    }
#ifdef KIO_AVAILABLE
    if (operation->localCopyActive)
    {
        if (operation->localWatcher)
            return;
        finishLocalCopy(operation, false, QString());
        return;
    }

    if (operation->job)
    {
        if (operation->pauseTimer)
            operation->pauseTimer->stop();
        if (operation->job->isSuspended())
            operation->job->resume();
        operation->job->kill(KJob::EmitResult);
    }
#endif
}

void FileOperation::clearOperation(int id)
{
    Operation *operation = findOperation(id);
    if (!operation || operation->active)
        return;

    removeOperation(operation);
    notifyOperationsChanged();
    startPendingOperations();
}

void FileOperation::cancelAll()
{
    cancelOperations(0);
}

void FileOperation::cancelPaste(int operationId)
{
    const auto *operation = findOperation(operationId);
    if (operation && operation->conflictPending && operation->pasteId != 0)
        cancelOperations(operation->pasteId);
}

void FileOperation::cancelOperations(int pasteId)
{
    // Killing a job can synchronously start queued work. Remove waiting items first.
    QList<int> activeOperationIds;
    const auto previousCount = m_operations.size();
    for (qsizetype i = previousCount; i > 0; --i)
    {
        auto *operation = m_operations.at(i - 1);
        if (operation->finished || (pasteId != 0 && operation->pasteId != pasteId))
            continue;
        if (operation->active)
            activeOperationIds.prepend(operation->id);
        else
            removeOperation(operation);
    }

    if (m_operations.size() != previousCount)
        notifyOperationsChanged();

    for (const int id : std::as_const(activeOperationIds))
        cancelOperation(id);
}

bool FileOperation::pause()
{
    Operation *primary = primaryOperation();
    return primary ? pauseOperation(primary->id) : false;
}

bool FileOperation::pauseOperation(int id)
{
    Operation *operation = findOperation(id);
    if (!operation || !operation->active || operation->paused || !operation->pauseSupported)
        return false;

#ifdef KIO_AVAILABLE
    if (operation->localCopyActive)
    {
        operation->localTimer->stop();
        operation->paused = true;
        notifyOperationsChanged();
        return true;
    }

    if (operation->job && operation->job->suspend())
    {
        operation->paused = true;
        if (qobject_cast<KIO::CopyJob *>(operation->job))
        {
            suspendKioCopyJob(operation->job);
            if (!operation->pauseTimer)
            {
                operation->pauseTimer = new QTimer(this);
                operation->pauseTimer->setInterval(1);
                QObject::connect(operation->pauseTimer, &QTimer::timeout, this, [operation]() {
                    if (!operation->active || !operation->paused || !operation->job)
                    {
                        if (operation->pauseTimer)
                            operation->pauseTimer->stop();
                        return;
                    }
                    suspendKioCopyJob(operation->job);
                });
            }
            operation->pauseTimer->start();
        }
        notifyOperationsChanged();
        return true;
    }
#endif
    return false;
}

bool FileOperation::resume()
{
    Operation *primary = primaryOperation();
    return primary ? resumeOperation(primary->id) : false;
}

bool FileOperation::resumeOperation(int id)
{
    Operation *operation = findOperation(id);
    if (!operation || !operation->active || !operation->paused)
        return false;

#ifdef KIO_AVAILABLE
    if (operation->localCopyActive)
    {
        operation->paused = false;
        if (!operation->localWatcher)
            operation->localTimer->start(0);
        notifyOperationsChanged();
        return true;
    }

    if (operation->job && operation->job->resume())
    {
        operation->paused = false;
        if (operation->pauseTimer)
            operation->pauseTimer->stop();
        notifyOperationsChanged();
        return true;
    }
#endif
    return false;
}

bool FileOperation::moveOperationTo(int id, int targetId)
{
    if (id == targetId)
        return false;

    Operation *operation = findOperation(id);
    Operation *target = findOperation(targetId);
    if (!operation || !target || operation->started || operation->finished || target->started || target->finished)
        return false;

    const int index = m_operations.indexOf(operation);
    const int targetIndex = m_operations.indexOf(target);
    if (index < 0 || targetIndex < 0)
        return false;

    m_operations.move(index, targetIndex);
    notifyOperationsChanged();
    return true;
}

void FileOperation::resolveConflict(int id, bool replace)
{
    Operation *operation = findOperation(id);
    if (!operation || operation->active || !operation->conflictPending)
        return;


    if (!replace)
    {
        cancelOperation(id);
        return;
    }

    operation->overwriteExisting = true;
    operation->conflictPending = false;
    operation->conflictDestination.clear();
    notifyOperationsChanged();
    startPendingOperations();
}

QString FileOperation::conflictRenameSuggestion(int id) const
{
#ifdef KIO_AVAILABLE
    const Operation *operation = findOperation(id);
    if (!operation || !operation->conflictPending || operation->urls.size() != 1)
        return {};

    const QString originalName = operation->conflictDestination.fileName();
    if (originalName.isEmpty())
        return {};

    const int dot = originalName.lastIndexOf(QLatin1Char('.'));
    const bool hasExtension = dot > 0;
    const QString baseName = hasExtension ? originalName.left(dot) : originalName;
    const QString extension = hasExtension ? originalName.mid(dot) : QString();
    auto makeCandidate = [&baseName, &extension](int index) {
        const QString suffix = index == 1
                ? QStringLiteral(" (copy)")
                : QStringLiteral(" (copy %1)").arg(index);
        return baseName + suffix + extension;
    };

    QString candidate = makeCandidate(1);
    if (!operation->conflictDestination.isLocalFile())
        return candidate;

    const QDir directory(QFileInfo(operation->conflictDestination.toLocalFile()).absolutePath());
    int index = 1;
    while (QFileInfo::exists(directory.filePath(candidate)))
        candidate = makeCandidate(++index);
    return candidate;
#else
    Q_UNUSED(id)
    return {};
#endif
}

void FileOperation::renameConflict(int id, const QString &name)
{
    Operation *operation = findOperation(id);
    if (!operation || operation->active || !operation->conflictPending
            || (operation->kind != QStringLiteral("copy")
                && operation->kind != QStringLiteral("move"))
            || operation->urls.size() != 1)
        return;

    const QString trimmedName = name.trimmed();
    if (trimmedName.isEmpty() || trimmedName == QStringLiteral(".")
            || trimmedName == QStringLiteral("..") || trimmedName.contains(QLatin1Char('/'))
            || trimmedName.contains(QLatin1Char('\\'))
            || trimmedName.contains(QChar(0))
            || trimmedName.contains(QRegularExpression(QStringLiteral("[\\x00-\\x1F\\x7F]"))))
        return;

    QString resolvedName = trimmedName;
    if (resolvedName == operation->conflictDestination.fileName())
    {
        const QString suggestion = conflictRenameSuggestion(id);
        if (!suggestion.isEmpty())
        {
            resolvedName = suggestion;
        }
    }

    if (operation->operation == QStringLiteral("rename"))
    {
        QString path = operation->destinationUrl.path();
        const int separator = path.lastIndexOf(QLatin1Char('/'));
        if (separator >= 0)
        {
            path = path.left(separator + 1) + resolvedName;
            operation->destinationUrl.setPath(path);
        }
    }
    else
    {
        operation->targetName = resolvedName;
    }
    operation->conflictPending = false;
    operation->conflictDestination.clear();
    notifyOperationsChanged();
    startPendingOperations();
}

#ifdef KIO_AVAILABLE
void FileOperation::onPercent(KJob *job, unsigned long percent)
{
    for (auto *operation : std::as_const(m_operations))
    {
        if (operation->job == job)
        {
            operation->progress = static_cast<int>(percent);
            notifyOperationsChanged(operation->isPasteMove());
            return;
        }
    }
}

void FileOperation::onProcessedSize(KJob *job, qulonglong size)
{
    for (auto *operation : std::as_const(m_operations))
    {
        if (operation->job == job)
        {
            operation->processedBytes = size;
            if (operation->totalBytes > 0)
                operation->progress = static_cast<int>((static_cast<double>(size) / static_cast<double>(operation->totalBytes)) * 100.0);
            notifyOperationsChanged(operation->isPasteMove());
            return;
        }
    }
}

void FileOperation::onTotalSize(KJob *job, qulonglong size)
{
    for (auto *operation : std::as_const(m_operations))
    {
        if (operation->job == job)
        {
            operation->totalBytes = size;
            if (size > 0)
                operation->progress = static_cast<int>((static_cast<double>(operation->processedBytes) / static_cast<double>(size)) * 100.0);
            notifyOperationsChanged(operation->isPasteMove());
            return;
        }
    }
}

void FileOperation::onSpeed(KJob *job, unsigned long speed)
{
    for (auto *operation : std::as_const(m_operations))
    {
        if (operation->job == job)
        {
            operation->speed = speed;
            BrowsingTrace::record("job_speed id=" + QByteArray::number(operation->id)
                                  + " bytes_per_second=" + QByteArray::number(static_cast<qulonglong>(speed)));
            notifyOperationsChanged(operation->isPasteMove());
            return;
        }
    }
}
#endif

void FileOperation::setRunning(bool running)
{
    if (m_running == running)
        return;

    m_running = running;
    Q_EMIT runningChanged();
}

void FileOperation::setProgress(int progress)
{
    progress = qBound(0, progress, 100);
    if (m_progress == progress)
        return;

    m_progress = progress;
    Q_EMIT progressChanged();
}

void FileOperation::setProcessedBytes(qulonglong bytes)
{
    if (m_processedBytes == bytes)
        return;

    m_processedBytes = bytes;
    Q_EMIT processedBytesChanged();
}

void FileOperation::setTotalBytes(qulonglong bytes)
{
    if (m_totalBytes == bytes)
        return;

    m_totalBytes = bytes;
    Q_EMIT totalBytesChanged();
}

void FileOperation::setSpeed(qulonglong bytesPerSecond)
{
    if (m_speed == bytesPerSecond)
        return;

    m_speed = bytesPerSecond;
    Q_EMIT speedChanged();
}

void FileOperation::setPaused(bool paused)
{
    if (m_paused == paused)
        return;

    m_paused = paused;
    Q_EMIT pausedChanged();
}

void FileOperation::setPauseSupported(bool supported)
{
    if (m_pauseSupported == supported)
        return;

    m_pauseSupported = supported;
    Q_EMIT pauseSupportedChanged();
}
