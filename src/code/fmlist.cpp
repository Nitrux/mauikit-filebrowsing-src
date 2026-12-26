/*
 * <one line to give the program's name and a brief idea of what it does.>
 * Copyright (C) 2018  camilo higuita <milo.h@aol.com>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "fmlist.h"
#include "browsingtrace_p.h"
#include "fm.h"
#include "tagging.h"

#ifdef KIO_AVAILABLE
#include <KIO/FileSystemFreeSpaceJob>
#include <sys/stat.h>
#endif

#ifdef COMPONENT_SYNCING
#include "syncing.h"
#endif

#if defined(Q_OS_LINUX) && defined(KIO_AVAILABLE)
#include <QCache>
#include <QMutexLocker>
#include <cerrno>
#include <dirent.h>
#endif

#include <QDebug>
#include <QDirIterator>
#include <QFuture>
#include <QThread>
#include <QtConcurrent/QtConcurrentRun>
#include <QtConcurrent>

#include <QClipboard>
#include <QGuiApplication>
#include <QRegularExpression>

#include <KLocalizedString>

namespace
{
#if defined(Q_OS_LINUX) && defined(KIO_AVAILABLE)
struct FolderCount
{
    struct stat metadata;
    QString count;

    bool matches(const struct stat &other) const
    {
        return metadata.st_dev == other.st_dev && metadata.st_ino == other.st_ino
            && metadata.st_mtim.tv_sec == other.st_mtim.tv_sec && metadata.st_mtim.tv_nsec == other.st_mtim.tv_nsec
            && metadata.st_ctim.tv_sec == other.st_ctim.tv_sec && metadata.st_ctim.tv_nsec == other.st_ctim.tv_nsec;
    }
};

// Called only by the folder count worker. A null result uses the Qt fallback.
QString localFolderCount(const QString &path, const QAtomicInt &cancel)
{
    static QCache<QString, FolderCount> cache(512);
    static QMutex mutex;
    const auto encoded = QFile::encodeName(path);
    DIR *dir = ::opendir(encoded.constData());
    if (!dir)
        return {};

    FolderCount result;
    const int fd = ::dirfd(dir);
    bool cacheable = ::fstat(fd, &result.metadata) == 0;
    if (cacheable)
    {
        QMutexLocker locker(&mutex);
        if (const auto *cached = cache.object(path); cached && cached->matches(result.metadata))
            result.count = cached->count;
    }
    if (!result.count.isNull())
    {
        qCInfo(BrowsingTrace::category) << BrowsingTrace::now() << "count cache hit" << path;
        ::closedir(dir);
        return result.count;
    }

    quint64 count = 0;
    while (!cancel.loadRelaxed())
    {
        errno = 0;
        const auto *entry = ::readdir(dir);
        if (!entry)
        {
            if (!errno)
                result.count = QString::number(count);
            break;
        }
        if (entry->d_name[0] == '.')
            continue;
        if (entry->d_type == DT_REG || entry->d_type == DT_DIR)
            ++count;
        else if (entry->d_type == DT_UNKNOWN || entry->d_type == DT_LNK)
        {
            // A link target can change without changing the containing directory.
            cacheable = false;
            struct stat target;
            if (::fstatat(fd, entry->d_name, &target, 0) == 0 && (S_ISREG(target.st_mode) || S_ISDIR(target.st_mode)))
                ++count;
        }
    }
    struct stat after;
    cacheable = cacheable && !result.count.isNull() && ::fstat(fd, &after) == 0 && result.matches(after);
    ::closedir(dir);
    if (cacheable)
    {
        QMutexLocker locker(&mutex);
        cache.insert(path, new FolderCount(result));
    }
    return result.count;
}
#endif

#ifdef KIO_AVAILABLE
// Measure the logical size used by KIO's Trash limit without following symlinks.
qint64 trashEntrySize(const QString &path)
{
    const QFileInfo info(path);
    if (!info.exists())
        return 0;
    if (info.isSymLink())
    {
        struct stat entry;
        return ::lstat(QFile::encodeName(path).constData(), &entry) == 0 ? entry.st_size : -1;
    }
    if (info.isFile())
        return info.size();
    if (!info.isDir())
        return 0;

    qint64 size = 0;
    QDirIterator entries(path, QDirIterator::NoIteratorFlags);
    while (entries.hasNext())
    {
        entries.next();
        if (entries.fileName() == QLatin1String(".") || entries.fileName() == QLatin1String(".."))
            continue;
        const qint64 entrySize = trashEntrySize(entries.filePath());
        if (entrySize < 0)
            return -1;
        size += entrySize;
    }
    return size;
}
#endif

QList<QUrl> normalizeUrls(const QStringList &urls)
{
    QList<QUrl> normalizedUrls;
    normalizedUrls.reserve(urls.size());

    for (const auto &url : urls) {
        normalizedUrls << QUrl::fromUserInput(url, QStringLiteral("/"), QUrl::AssumeLocalFile);
    }

    return normalizedUrls;
}

QList<QUrl> parseClipboardUrlList(const QString &data)
{
    QList<QUrl> urls;

    const auto entries = data.split(QRegularExpression(QStringLiteral("[,\r\n]")), Qt::SkipEmptyParts);
    urls.reserve(entries.size());

    for (const auto &entry : entries) {
        const auto candidate = entry.trimmed();

        if (candidate.isEmpty() || candidate == QStringLiteral("copy") || candidate == QStringLiteral("cut") || candidate.startsWith(QLatin1Char('#')))
            continue;

        const auto url = QUrl::fromUserInput(candidate, QStringLiteral("/"), QUrl::AssumeLocalFile);

        if (!url.isValid())
            continue;

        if (url.isLocalFile()) {
            if (!FMH::fileExists(url))
                continue;
        } else if (url.scheme().isEmpty()) {
            continue;
        }

        urls << url;
    }

    return urls;
}

QList<QUrl> clipboardUrls(const QMimeData *mimeData)
{
    if (mimeData->hasUrls())
        return mimeData->urls();

    if (mimeData->hasFormat(QStringLiteral("x-special/gnome-copied-files")))
        return parseClipboardUrlList(QString::fromUtf8(mimeData->data(QStringLiteral("x-special/gnome-copied-files"))));

    if (mimeData->hasFormat(QStringLiteral("text/uri-list")))
        return parseClipboardUrlList(QString::fromUtf8(mimeData->data(QStringLiteral("text/uri-list"))));

    return {};
}

bool clipboardCutOperation(const QMimeData *mimeData)
{
    const QByteArray kdeCutData = mimeData->data(QStringLiteral("application/x-kde-cutselection"));
    if (!kdeCutData.isEmpty())
        return kdeCutData.at(0) == '1';

    if (mimeData->hasFormat(QStringLiteral("x-special/gnome-copied-files"))) {
        const auto payload = QString::fromUtf8(mimeData->data(QStringLiteral("x-special/gnome-copied-files")));
        const auto firstLine = payload.section(QLatin1Char('\n'), 0, 0).trimmed();
        return firstLine == QStringLiteral("cut");
    }

    return false;
}

QUrl normalizedPath(QUrl path)
{
    if (!path.isLocalFile())
    {
        path.setUserName(QString());
        path.setPassword(QString());
    }

    return path.adjusted(QUrl::NormalizePathSegments | QUrl::StripTrailingSlash);
}

bool belongsToPath(const FMH::MODEL &item, const QUrl &path)
{
    const auto itemPath = QUrl(item.value(FMH::MODEL_KEY::PATH));
    if (!itemPath.isValid() || itemPath.isEmpty())
        return false;

    const auto itemParent = itemPath.adjusted(QUrl::RemoveFilename | QUrl::NormalizePathSegments | QUrl::StripTrailingSlash);
    return normalizedPath(itemParent) == normalizedPath(path);
}

FMH::MODEL_LIST contentForPath(const FMH::MODEL_LIST &content, const QUrl &path)
{
    FMH::MODEL_LIST filtered;
    filtered.reserve(content.size());

    for (const auto &item : content) {
        if (belongsToPath(item, path))
            filtered << item;
    }

    return filtered;
}
}

FMList::FMList(QObject *parent)
    : MauiList(parent)
    , fm(new FM(this))
{
    m_tagging = Tagging::getInstance();
    qRegisterMetaType<FMList *>("const FMList*"); // this is needed for QML to know of FMList in the search method
    connect(QGuiApplication::clipboard(), &QClipboard::dataChanged, this, &FMList::clipboardChanged);
    connect(this->fm, &FM::cloudServerContentReady, [this](FMStatic::PATH_CONTENT res) {
        if (!m_active)
            return;
        if (this->path == res.path) {
            this->assignList(res.content);
        }
    });

    connect(this->fm, &FM::pathContentReady, [this](QUrl path) {
        if (!m_active)
            return;
        if (normalizedPath(path) != normalizedPath(this->path))
            return;

        BrowsingTrace::Stage ready("pathContentReady", this, path, list.size());
        if (m_collectingRefresh)
        {
            m_collectingRefresh = false;
            assignList(contentForPath(m_refreshContent, this->path));
            m_refreshContent.clear();
        }
        else
            assignList(contentForPath(this->list, this->path), m_listingComplete);
        m_listingComplete = true;
    });

    connect(this->fm, &FM::pathContentItemsChanged, [this](QVector<QPair<FMH::MODEL, FMH::MODEL>> res)
    {
        if (!m_active)
            return;
        for (const auto &item : std::as_const(res))
        {
            const auto index = this->indexOf(FMH::MODEL_KEY::PATH, item.first[FMH::MODEL_KEY::PATH]);

            if (index >= this->list.size() || index < 0)
                return;

            auto &current = this->list[index];
            QVector<int> changedRoles;
            for (auto it = item.second.constBegin(); it != item.second.constEnd(); ++it)
            {
                if (current.value(it.key()) != it.value())
                    changedRoles << it.key();
            }

            if (changedRoles.isEmpty())
                continue;

            ++m_folderCountRevisions[item.second.value(FMH::MODEL_KEY::PATH)];
            current = item.second;
            Q_EMIT this->updateModel(index, changedRoles);
        }
    });

    connect(this->fm, &FM::pathRedirected, this, [this](const QUrl &from, const QUrl &to) {
        this->redirectPath(from, to);
    });

    connect(this->fm, &FM::pathContentItemsReady, [this](FMStatic::PATH_CONTENT res) {
        if (!m_active)
            return;
        if (normalizedPath(res.path) != normalizedPath(this->path))
            return;

        BrowsingTrace::Stage stage("filter and append", this, res.path, res.content.size());
        const auto content = contentForPath(res.content, this->path);
        if (m_collectingRefresh)
            m_refreshContent.append(content);
        else if (!content.isEmpty())
            this->appendToList(content);
    });

    connect(this->fm, &FM::pathContentItemsRemoved, [this](FMStatic::PATH_CONTENT res) {
        if (!m_active)
            return;
        if (normalizedPath(res.path) != normalizedPath(this->path))
            return;

        if (res.path.isLocalFile() && !FMH::fileExists(res.path)) {
            this->clear();
            this->setStatus({PathStatus::STATUS_CODE::ERROR, i18n("Error"), i18n("This URL cannot be listed"), QStringLiteral("documentinfo"), true, false});
            return;
        }

        for (const auto &item : std::as_const(res.content)) {
            const auto index = this->indexOf(FMH::MODEL_KEY::PATH, item[FMH::MODEL_KEY::PATH]);
            this->remove(index);
        }

        this->setStatus(this->emptyStateStatus());
    });

    connect(this->fm, &FM::warningMessage, [this](const QString &message) {
        Q_EMIT this->warning(message);
    });

    connect(this->fm, &FM::authenticationError, [this]() {
        Q_EMIT this->authenticationError();
    });

    connect(this->fm, &FM::loadProgress, [this](const int &percent) {
        Q_EMIT this->progress(percent);
    });

    connect(this->fm, &FM::pathContentChanged, [this](const QUrl &path) {
        if (!m_active)
            return;
        if (path != this->path)
            return;
        assignList(this->list);
    });

    connect(this->fm, &FM::newItem, [this](const FMH::MODEL &item, const QUrl &url) {
        if (this->path == url) {
            Q_EMIT this->preItemAppended();
            this->list << item;
            Q_EMIT this->postItemAppended();
            Q_EMIT this->countChanged();
        }
    });

    connect(m_tagging, &Tagging::urlTagged, [this](QString, QString tag)
    {
        if(this->getPathType() == FMList::PATHTYPE::TAGS_PATH)
        {
            const auto url = this->path.toString();
            if(url.endsWith(tag))
            {
                this->refresh();
            }
        }
    });

    connect(m_tagging, &Tagging::tagged, [this](QVariantMap)
    {
        if(this->pathType == PATHTYPE::TAGS_PATH)
        {
            this->refresh();
        }
    });

    connect(m_tagging, &Tagging::tagRemoved, [this](QString)
    {
        if(this->pathType == PATHTYPE::TAGS_PATH)
        {
            this->refresh();
        }
    });
}

FMList::~FMList()
{
    this->cancelSearch();
    if (m_folderCountCancel)
        m_folderCountCancel->storeRelaxed(1);
    m_tagging->disconnect();
    m_tagging = nullptr;
}

void FMList::assignList(const FMH::MODEL_LIST &list, bool preserveRows)
{
    // A destination's sort settings can change before pathChanged starts its listing.
    // The current rows still belong to the directory we are leaving.
    if (&list == &this->list && m_autoLoad && !m_listingPath.isEmpty() && m_listingPath != path)
    {
        qCInfo(BrowsingTrace::category) << BrowsingTrace::now() << "skipped outgoing sort" << this << "rows" << list.size();
        return;
    }
    BrowsingTrace::Stage stage("assignList", this, path, list.size());
    auto sorted = list;
    sortItems(sorted, static_cast<FMH::MODEL_KEY>(this->sort), foldersFirst);
    qCInfo(BrowsingTrace::category) << BrowsingTrace::now() << "sorted" << this << "sortBy" << sort << "preserveRows" << preserveRows;
    if (sorted == this->list)
    {
        setStatus(emptyStateStatus());
        return;
    }
    if (preserveRows)
        reconcileItems(this->list, sorted, FMH::MODEL_KEY::PATH);
    else
    {
        // Initial batches arrive unsorted; moving each row makes sorting quadratic.
        Q_EMIT preListChanged();
        this->list = std::move(sorted);
        Q_EMIT postListChanged();
        Q_EMIT countChanged();
    }
    setStatus(emptyStateStatus());
}

PathStatus FMList::emptyStateStatus() const
{
    if (!this->list.isEmpty()) {
        return {PathStatus::STATUS_CODE::READY, QStringLiteral(""), QStringLiteral(""), QStringLiteral(""), false, true};
    }

    if (this->pathType == FMList::PATHTYPE::TRASH_PATH) {
        return {PathStatus::STATUS_CODE::READY,
                i18n("Trash is empty"),
                i18n("Items you delete will appear here."),
                QStringLiteral("trash-empty"),
                true,
                true};
    }

    return {PathStatus::STATUS_CODE::READY,
            i18n("Nothing here!"),
            i18n("This place seems to be empty."),
            QStringLiteral("folder-add"),
            true,
            true};
}

void FMList::appendToList(const FMH::MODEL_LIST &list)
{
    BrowsingTrace::Stage stage("appendToList", this, path, list.size());
    Q_EMIT this->preItemsAppended(list.size());
    this->list << list;
    Q_EMIT this->postItemAppended();
    Q_EMIT this->countChanged();
}

void FMList::clear()
{
    BrowsingTrace::Stage stage("clear", this, path, list.size());
    cancelSearch();
    ++m_folderCountGeneration;
    if (m_folderCountCancel)
        m_folderCountCancel->storeRelaxed(1);
    m_folderCountQueue.clear();
    m_folderCountRevisions.clear();
    Q_EMIT this->preListChanged();
    FMH::MODEL_LIST retired;
    retired.swap(this->list);
    Q_EMIT this->postListChanged();
    Q_EMIT this->countChanged();
    if (!retired.isEmpty())
        (void)QtConcurrent::run([retired = std::move(retired)]() mutable { retired.clear(); });
}

FMH::MODEL_LIST FMList::getTagContent(const QString &tag, const QStringList &filters)
{
    if (tag.isEmpty()) {
        return m_tagging->getTags();
    } else {
        FMH::MODEL_LIST content;
        const auto urls = m_tagging->getTagUrls(tag, filters, false);
        for (const auto &url : urls) {
            content << FMStatic::getFileInfoModel(url);
        }

        return content;
    }
}

void FMList::setList()
{
    if(this->path.isEmpty() || !m_active || !m_autoLoad || m_suppressReload)
    {
        return;
    }

    BrowsingTrace::Stage listing("setList", this, path, list.size());
    qCInfo(BrowsingTrace::category) << BrowsingTrace::now() << "listing" << this << "fm" << fm
                                   << "previous" << BrowsingTrace::location(m_listingPath);
    const bool refresh = !m_listingPath.isEmpty()
        && normalizedPath(m_listingPath) == normalizedPath(path)
        && pathType != PATHTYPE::TAGS_PATH && pathType != PATHTYPE::CLOUD_PATH;
    // Stop the preceding enumeration before collecting the next snapshot.
    {
        BrowsingTrace::Stage suspend("suspendListing", this, m_listingPath);
        fm->suspendListing();
    }
    m_refreshContent.clear();
    m_collectingRefresh = refresh;
    m_listingComplete = false;
    m_listingPath = path;
    if (refresh)
    {
        cancelSearch();
        ++m_folderCountGeneration;
        if (m_folderCountCancel)
            m_folderCountCancel->storeRelaxed(1);
        m_folderCountQueue.clear();
    }
    else
        this->clear();

    switch (this->pathType)
    {
    case FMList::PATHTYPE::TAGS_PATH:
        this->assignList(getTagContent(this->path.fileName(), QStringList() << this->filters << FMStatic::FILTER_LIST[static_cast<FMStatic::FILTER_TYPE>(this->filterType)]));
        break; // SYNC

    case FMList::PATHTYPE::CLOUD_PATH:
        this->fm->getCloudServerContent(this->path, this->filters, this->cloudDepth);
        break; // ASYNC

    default: {
        if (FMStatic::isPrivateLocation(path)) {
            const auto types = FMStatic::FILTER_LIST[static_cast<FMStatic::FILTER_TYPE>(filterType)];
            const auto patterns = m_mergeFilters ? filters + types : (filters.isEmpty() ? types : filters);
            const auto requested = path;
            const auto generation = ++m_privateGeneration;
            auto *watcher = new QFutureWatcher<FMH::MODEL_LIST>(this);
            connect(watcher, &QFutureWatcher<FMH::MODEL_LIST>::finished, this, [this, watcher, requested, generation] {
                watcher->deleteLater();
                if (!m_active || path != requested || generation != m_privateGeneration)
                    return;
                m_collectingRefresh = false;
                m_listingComplete = true;
                assignList(watcher->result());
            });
            watcher->setFuture(QtConcurrent::run([requested, showHidden = hidden, dirs = onlyDirs, patterns] {
                return FMStatic::privateItems(requested, showHidden, dirs, patterns);
            }));
            break;
        }
        const bool exists = this->path.isLocalFile() ? FMH::fileExists(this->path) : true;
        if (!exists)
        {
            m_collectingRefresh = false;
            if (refresh)
                assignList({});
            this->setStatus({PathStatus::STATUS_CODE::ERROR, i18n("Error"), i18n("This URL cannot be listed"), QStringLiteral("documentinfo"), this->list.isEmpty(), exists});
        }
        else {
            const auto _filters = m_mergeFilters ? QStringList() << this->filters << FMStatic::FILTER_LIST[static_cast<FMStatic::FILTER_TYPE>(this->filterType)] : this->filters.isEmpty() ?  FMStatic::FILTER_LIST[static_cast<FMStatic::FILTER_TYPE>(this->filterType)] : this->filters;
            this->fm->getPathContent(this->path, this->hidden, this->onlyDirs, _filters);
        }
        break; // ASYNC
    }
    }
}

void FMList::setMergeFilters(bool value)
{
    if(value == m_mergeFilters)
        return;

    m_mergeFilters = value;
    Q_EMIT mergeFiltersChanged();
}

bool FMList::mergeFilters() const
{
    return m_mergeFilters;
}

void FMList::reset()
{
    this->setList();
}

const FMH::MODEL_LIST &FMList::items() const
{
    return this->list;
}

FMList::SORTBY FMList::getSortBy() const
{
    return this->sort;
}

void FMList::setSortBy(const FMList::SORTBY &key)
{
    if (this->sort == key)
        return;

    this->sort = key;
    Q_EMIT this->sortByChanged();
}

void FMList::sortList()
{
    invalidateLookupIndexes();
    sortItems(list, static_cast<FMH::MODEL_KEY>(sort), foldersFirst);
}

void FMList::sortItems(FMH::MODEL_LIST &items, FMH::MODEL_KEY key, bool foldersFirst)
{
    auto it = items.begin();

    // Parse each distinct timestamp once, using the same reference time for every comparison.
    QHash<QString, qint64> ages;
    if (key == FMH::MODEL_KEY::ADDDATE || key == FMH::MODEL_KEY::MODIFIED || key == FMH::MODEL_KEY::DATE)
    {
        const auto now = QDateTime::currentDateTime();
        for (const auto &item : std::as_const(items))
        {
            const auto date = item.value(key);
            if (!ages.contains(date))
                ages.insert(date, QDateTime::fromString(date, Qt::TextDate).secsTo(now));
        }
    }

    const auto sortFunc = [key, &ages](const FMH::MODEL &e1, const FMH::MODEL &e2) -> bool
    {
        switch (key) {
        case FMH::MODEL_KEY::SIZE: {
            if (e1[key].toDouble() > e2[key].toDouble())
                return true;
            break;
        }

        case FMH::MODEL_KEY::ADDDATE:
        case FMH::MODEL_KEY::MODIFIED:
        case FMH::MODEL_KEY::DATE:
            return ages.value(e1[key]) < ages.value(e2[key]);

        case FMH::MODEL_KEY::MIME:
        case FMH::MODEL_KEY::LABEL: {
            const auto str1 = QString(e1[key]).toLower();
            const auto str2 = QString(e2[key]).toLower();

            if (str1 < str2)
                return true;
            break;
        }

        default:
            if (e1[key] < e2[key])
                return true;
        }

        return false;
    };

    if (foldersFirst) {

        it = std::partition(items.begin(),
                            items.end(),
                            [](const FMH::MODEL &e1) -> bool {
            return e1[FMH::MODEL_KEY::MIME] == QStringLiteral("inode/directory");
        });

        if(items.begin() != it)
        {
            std::sort(items.begin(), it, sortFunc);
        }
    }

    if(it != items.end())
    {
        std::sort(it, items.end(), sortFunc);
    }
}

QString FMList::getPathName() const
{
    return this->pathName;
}

QString FMList::getPath() const
{
    return this->path.toString();
}

void FMList::applyPath(const QUrl &path_, bool addToHistory, bool emitPathChange)
{
    if (this->path == path_)
        return;

    BrowsingTrace::Stage navigation("applyPath", this, path_, list.size());
    cancelSearch();
    this->path = path_;

    if (addToHistory)
        m_navHistory.appendPath(this->path);

    this->setStatus({PathStatus::STATUS_CODE::LOADING, i18n("Loading content"), i18n("Almost ready!"), QStringLiteral("view-refresh"), true, false});

    const auto __scheme = this->path.scheme();
    if (this->path.isLocalFile()) {
        this->pathName = QDir(this->path.toLocalFile()).dirName();
    } else {
        this->pathName = this->path.fileName();
        if (this->pathName.isEmpty())
            this->pathName = this->path.host();
    }

    if (__scheme == FMStatic::PATHTYPE_SCHEME[FMStatic::PATHTYPE_KEY::CLOUD_PATH]) {
        this->pathType = FMList::PATHTYPE::CLOUD_PATH;

    } else if (__scheme == FMStatic::PATHTYPE_SCHEME[FMStatic::PATHTYPE_KEY::APPS_PATH]) {
        this->pathType = FMList::PATHTYPE::APPS_PATH;

    } else if (__scheme == FMStatic::PATHTYPE_SCHEME[FMStatic::PATHTYPE_KEY::TAGS_PATH]) {
        this->pathType = FMList::PATHTYPE::TAGS_PATH;
        this->pathName = this->path.path();

    } else if (__scheme == FMStatic::PATHTYPE_SCHEME[FMStatic::PATHTYPE_KEY::TRASH_PATH]) {
        this->pathType = FMList::PATHTYPE::TRASH_PATH;
        this->pathName = QStringLiteral("Trash");

    } else if (__scheme == FMStatic::PATHTYPE_SCHEME[FMStatic::PATHTYPE_KEY::PLACES_PATH]) {
        this->pathType = FMList::PATHTYPE::PLACES_PATH;

    } else if (__scheme == FMStatic::PATHTYPE_SCHEME[FMStatic::PATHTYPE_KEY::MTP_PATH]) {
        this->pathType = FMList::PATHTYPE::MTP_PATH;

    } else if (__scheme == FMStatic::PATHTYPE_SCHEME[FMStatic::PATHTYPE_KEY::FISH_PATH]) {
        this->pathType = FMList::PATHTYPE::FISH_PATH;

    } else if (__scheme == QStringLiteral("smb")
               || __scheme == QStringLiteral("ftp")
               || __scheme == QStringLiteral("ftps")
               || __scheme == QStringLiteral("sftp")
               || __scheme == QStringLiteral("afc")
               || __scheme == QStringLiteral("dav")
               || __scheme == QStringLiteral("davs")) {
        this->pathType = FMList::PATHTYPE::REMOTE_PATH;

    } else if (__scheme == FMStatic::PATHTYPE_SCHEME[FMStatic::PATHTYPE_KEY::REMOTE_PATH]) {
        this->pathType = FMList::PATHTYPE::REMOTE_PATH;

    } else if (__scheme == FMStatic::PATHTYPE_SCHEME[FMStatic::PATHTYPE_KEY::DRIVES_PATH]) {
        this->pathType = FMList::PATHTYPE::DRIVES_PATH;
    } else {
        this->pathType = FMList::PATHTYPE::OTHER_PATH;
    }

    if (!this->path.isLocalFile() && this->pathName.isEmpty()) {
        if (this->pathType == FMList::PATHTYPE::REMOTE_PATH) {
            this->pathName = i18n("Remote");
        } else if (this->pathType == FMList::PATHTYPE::MTP_PATH) {
            this->pathName = i18n("Drives");
        }
    }

    Q_EMIT this->pathNameChanged();
    Q_EMIT this->pathTypeChanged();

    if (emitPathChange)
        Q_EMIT this->pathChanged();
}

void FMList::setPath(const QString &path)
{
    QUrl path_ = QUrl::fromUserInput(path.simplified(), QStringLiteral("/"), QUrl::AssumeLocalFile).adjusted(QUrl::PreferLocalFile | QUrl::StripTrailingSlash | QUrl::NormalizePathSegments);
    if (!path_.isLocalFile())
    {
        path_.setUserName(QString());
        path_.setPassword(QString());
    }
    this->applyPath(path_, true, true);
}

void FMList::redirectPath(const QUrl &from, const QUrl &to)
{
    QUrl safeFrom = from;
    if (!safeFrom.isLocalFile())
    {
        safeFrom.setUserName(QString());
        safeFrom.setPassword(QString());
    }

    QUrl safeTo = to;
    if (!safeTo.isLocalFile())
    {
        safeTo.setUserName(QString());
        safeTo.setPassword(QString());
    }

    if (this->path != safeFrom || this->path == safeTo)
        return;

    m_suppressReload = true;
    m_navHistory.replaceLastPath(safeFrom, safeTo);
    this->applyPath(safeTo, false, true);
    m_suppressReload = false;
    QMetaObject::invokeMethod(this, [this]() { this->setList(); }, Qt::QueuedConnection);
}

FMList::PATHTYPE FMList::getPathType() const
{
    return this->pathType;
}

QStringList FMList::getFilters() const
{
    return this->filters;
}

void FMList::setFilters(const QStringList &filters)
{
    if (this->filters == filters)
        return;

    this->filters = filters;

    Q_EMIT this->filtersChanged();
}

void FMList::resetFilters()
{
    this->setFilters(QStringList());
}

FMList::FILTER FMList::getFilterType() const
{
    return this->filterType;
}

void FMList::setFilterType(const FMList::FILTER &type)
{
    if (this->filterType == type)
        return;

    this->filterType = type;

    Q_EMIT this->filterTypeChanged();
}

void FMList::resetFilterType()
{
    this->setFilterType(FMList::FILTER::NONE);
}

bool FMList::getHidden() const
{
    return this->hidden;
}

void FMList::setHidden(const bool &state)
{
    if (this->hidden == state)
        return;

    this->hidden = state;
    Q_EMIT this->hiddenChanged();
}

bool FMList::getOnlyDirs() const
{
    return this->onlyDirs;
}

void FMList::setOnlyDirs(const bool &state)
{
    if (this->onlyDirs == state)
        return;

    this->onlyDirs = state;

    Q_EMIT this->onlyDirsChanged();
}

void FMList::refresh()
{
    Q_EMIT this->pathChanged();
}

void FMList::clearContents()
{
    this->clear();
    this->setStatus(this->emptyStateStatus());
}

void FMList::createDir(const QString &name)
{
    if(m_readOnly)
        return;

    if (this->pathType == FMList::PATHTYPE::CLOUD_PATH) {
#ifdef COMPONENT_SYNCING
        this->fm->createCloudDir(QString(this->path.toString()).replace(FMStatic::PATHTYPE_SCHEME[FMStatic::PATHTYPE_KEY::CLOUD_PATH] + "/" + this->fm->sync->getUser(), ""), name);
#endif
    } else {
        FMStatic::createDir(this->path, name);
    }
}

void FMList::createFile(const QString& name)
{
    if(m_readOnly)
        return;

    FMStatic::createFile(this->path, name);
}

void FMList::renameFile(const QString& url, const QString& newName)
{
    if(m_readOnly)
        return;

    FMStatic::rename(QUrl(url), newName);
}

void FMList::moveToTrash(const QStringList& urls)
{
    if(m_readOnly)
        return;

    FMStatic::moveToTrash(normalizeUrls(urls));
}

void FMList::checkTrashSize(const QStringList &urls)
{
    checkTrashSizeAt(urls, 0);
}

void FMList::checkTrashSizeAt(const QStringList &urls, int index)
{
#ifdef KIO_AVAILABLE
    const auto sources = normalizeUrls(urls);
    while (index < sources.size() && !sources.at(index).isLocalFile())
        ++index;
    if (index < sources.size())
    {
        const QString path = sources.at(index).toLocalFile();
        QUrl trashUrl;
        trashUrl.setScheme(QStringLiteral("trash"));
        // The Trash worker resolves the appropriate Trash and its configured limit
        // from the original local path, including files on removable drives.
        trashUrl.setPath(path);
        auto *spaceJob = KIO::fileSystemFreeSpace(trashUrl);
        spaceJob->setUiDelegate(nullptr);
        spaceJob->setUiDelegateExtension(nullptr);
        connect(spaceJob, &KJob::result, this, [this, urls, index, path, spaceJob]() {
            if (spaceJob->error())
            {
                checkTrashSizeAt(urls, index + 1);
                return;
            }
            const auto capacity = spaceJob->size();
            auto *watcher = new QFutureWatcher<qint64>(this);
            connect(watcher, &QFutureWatcher<qint64>::finished, this, [this, urls, index, capacity, watcher]() {
                const qint64 size = watcher->result();
                watcher->deleteLater();
                if (size >= 0 && static_cast<quint64>(size) >= capacity)
                    Q_EMIT trashSizeChecked(urls, true);
                else
                    checkTrashSizeAt(urls, index + 1);
            });
            watcher->setFuture(QtConcurrent::run([path]() { return trashEntrySize(path); }));
        });
        return;
    }
#else
    Q_UNUSED(index)
#endif
    Q_EMIT trashSizeChecked(urls, false);
}

void FMList::restoreFromTrash(const QStringList &urls)
{
    if (m_readOnly)
        return;

    FMStatic::restoreFromTrash(normalizeUrls(urls));
}

void FMList::removeFiles(const QStringList& urls)
{
    if(m_readOnly)
        return;

    FMStatic::removeFiles(QUrl::fromStringList(urls));
}

void FMList::createSymlink(const QString& url)
{
    if(m_readOnly)
        return;

    FMStatic::createSymlink(QUrl(url), this->path);
}

bool FMList::saveImageFile(const QImage& image)
{
    QString fileName = QString(QStringLiteral("%1/pasted_image-0.%2")).arg(path.toLocalFile(), QStringLiteral("png"));

    int idx = 1;
    while ( QFile::exists( fileName ) )
    {
        fileName = QString(QStringLiteral("%1/pasted_image-%2.%3")).arg(path.toLocalFile(), QString::number(idx), QStringLiteral("png"));
        idx++;
    }

    return image.save(fileName);
}

bool FMList::saveTextFile(const QString& data, const QString &format)
{
    QString fileName = QString(QStringLiteral("%1/pasted_text-0.%2")).arg(path.toLocalFile(), format);

    int idx = 1;
    while ( QFile::exists( fileName ) )
    {
        fileName = QString(QStringLiteral("%1/pasted_text-%2.%3")).arg(path.toLocalFile(), QString::number(idx), format);
        idx++;
    }

    QFile file(fileName);

    if (file.open(QIODevice::ReadWrite))
    {
        QTextStream out(&file);
        out << data;
        file.close();
        return true;
    }

    return false;
}

void FMList::paste()
{
    const auto pasteStart = BrowsingTrace::now();
    if(m_readOnly)
    {
        qWarning() << "FMList::paste aborted because destination is read-only" << BrowsingTrace::location(this->path);
        return;
    }

    const QMimeData *mimeData = QGuiApplication::clipboard()->mimeData();

    if(!mimeData)
    {
        qWarning() << "Could not get mime data from the clipboard";
        return;
    }

    const auto urls = clipboardUrls(mimeData);
    const auto cut = clipboardCutOperation(mimeData);
    if (FMStatic::isPrivateLocation(path)) {
        if (!urls.isEmpty())
            FMStatic::paste(urls, path, cut);
        return;
    }

    if (mimeData->hasImage())
    {
        saveImageFile(qvariant_cast<QImage>(mimeData->imageData()));
    } else if (!urls.isEmpty())
    {
        if (cut) {
            qInfo() << "cut paste files" << urls.size() << "clipboard_read_ms" << BrowsingTrace::now() - pasteStart;
            this->fm->paste(urls, this->path, true);
            const auto clearStart = BrowsingTrace::now();
            QGuiApplication::clipboard()->clear();
            const auto end = BrowsingTrace::now();
            qInfo() << "cut paste clipboard_clear_ms" << end - clearStart << "enqueue_and_clipboard_ms" << end - pasteStart;
        } else {
            this->fm->paste(urls, this->path, false);
        }

    } else if (mimeData->hasText())
    {
        saveTextFile(mimeData->text(), QStringLiteral("txt"));
    } else
    {
        qWarning() << "Unexpected mime type from clipboard content for performing a paste";
    }
}

int FMList::clipboardFilesCount() const
{
    if(clipboardHasContent())
    {
        const QMimeData *mimeData = QGuiApplication::clipboard()->mimeData();
        if (!mimeData)
            return 0;

        const auto urls = clipboardUrls(mimeData);

        if(!urls.isEmpty())
            return urls.size();

        if(mimeData->hasImage() || mimeData->hasText())
        {
            return 1;
        }
    }

    return 0;
}

bool FMList::clipboardHasContent() const
{
    const QMimeData *mimeData = QGuiApplication::clipboard()->mimeData();

    if(!mimeData)
    {
        qWarning() << "Could not get mime data from the clipboard";
        return false;
    }

    return !clipboardUrls(mimeData).isEmpty() || mimeData->hasImage() || mimeData->hasText();
}


void FMList::copyInto(const QStringList &urls)
{
    if(m_readOnly)
    {
        qWarning() << "FMList::copyInto aborted because destination is read-only" << BrowsingTrace::location(this->path);
        return;
    }

    this->fm->copy(normalizeUrls(urls), this->path);
}

void FMList::cutInto(const QStringList &urls)
{
    if(m_readOnly)
    {
        qWarning() << "FMList::cutInto aborted because destination is read-only" << BrowsingTrace::location(this->path);
        return;
    }

    this->fm->cut(normalizeUrls(urls), this->path);
}

void FMList::setDirIcon(const int &index, const QString &iconName)
{
    if (index >= this->list.size() || index < 0)
        return;

    const auto path = QUrl(this->list.at(index)[FMH::MODEL_KEY::PATH]);

    if (FMStatic::isPrivateLocation(path) || !FMStatic::isDir(path))
        return;

    FMStatic::setDirConf(QUrl(path.toString() + QStringLiteral("/.directory")), QStringLiteral("Desktop Entry"), QStringLiteral("Icon"), iconName);

    this->list[index][FMH::MODEL_KEY::ICON] = iconName;
    Q_EMIT this->updateModel(index, QVector<int> {FMH::MODEL_KEY::ICON});
}

const QUrl FMList::getParentPath()
{
    switch (this->pathType)
    {
    case FMList::PATHTYPE::PLACES_PATH:
        return FMStatic::parentDir(this->path);
    default:
        if (this->pathType == FMList::PATHTYPE::REMOTE_PATH) {
            QUrl parent = this->path;
            QString parentPath = parent.path();
            while (parentPath.length() > 1 && parentPath.endsWith(QLatin1Char('/')))
                parentPath.chop(1);

            if (parentPath.isEmpty() || parentPath == QStringLiteral("/"))
                return parent;

            const auto separator = parentPath.lastIndexOf(QLatin1Char('/'));
            parent.setPath(separator <= 0 ? QStringLiteral("/") : parentPath.left(separator));
            return parent;
        }

        return this->previousPath();
    }
}

const QUrl FMList::posteriorPath()
{
    const auto url = m_navHistory.getPosteriorPath();

    if (url.isEmpty())
        return this->path;

    return url;
}

const QUrl FMList::previousPath()
{
    const auto url = m_navHistory.getPreviousPath();

    if (url.isEmpty())
        return this->path;

    return url;
}

void FMList::navigateBack()
{
    const auto url = this->previousPath();
    if (!url.isEmpty() && url != this->path)
        this->applyPath(url, false, true);
}

void FMList::navigateForward()
{
    const auto url = this->posteriorPath();
    if (!url.isEmpty() && url != this->path)
        this->applyPath(url, false, true);
}

bool FMList::getFoldersFirst() const
{
    return this->foldersFirst;
}

void FMList::setFoldersFirst(const bool &value)
{
    if (this->foldersFirst == value)
        return;

    this->foldersFirst = value;
    Q_EMIT this->foldersFirstChanged();
    assignList(this->list);
}

void FMList::componentComplete()
{
    connect(this, &FMList::pathChanged, this, &FMList::setList);
    connect(this, &FMList::filtersChanged, this, &FMList::setList);
    connect(this, &FMList::filterTypeChanged, this, &FMList::setList);
    connect(this, &FMList::hiddenChanged, this, &FMList::setList);
    connect(this, &FMList::onlyDirsChanged, this, &FMList::setList);

    connect(this, &FMList::sortByChanged, [this]()
    {
        if(this->list.size() > 0)
        {
            assignList(this->list);
        }
    });

    if(!this->path.isEmpty() && this->path.isValid())
    {
        this->setList();
    }
}

void FMList::cancelSearch()
{
    if (m_searchCancel)
        m_searchCancel->storeRelaxed(1);
    m_searchCancel.clear();
    m_searchWatcher = nullptr;
}

void FMList::search(const QString &query, bool recursive)
{
    cancelSearch();
    if (path.isEmpty())
    {
        setStatus({PathStatus::ERROR, i18n("Error"), i18n("No path to perform the search"), QStringLiteral("document-info"), true, false});
        return;
    }

    m_searchCancel = QSharedPointer<QAtomicInt>::create(0);
    if (!path.isLocalFile() || !recursive)
    {
        filterContent(query, path);
        return;
    }

    const auto cancelToken = m_searchCancel;
    const auto searchPath = path;
    const auto searchHidden = hidden;
    const auto searchOnlyDirs = onlyDirs;
    const auto searchFilters = filters;
    auto *watcher = new QFutureWatcher<FMStatic::PATH_CONTENT>(this);
    m_searchWatcher = watcher;
    connect(watcher, &QFutureWatcher<FMStatic::PATH_CONTENT>::finished, this, [this, watcher, cancelToken, searchPath]() {
        if (!cancelToken->loadRelaxed() && m_searchCancel == cancelToken && path == searchPath)
            assignList(watcher->result().content);
        if (m_searchCancel == cancelToken)
            m_searchCancel.clear();
        if (m_searchWatcher == watcher)
            m_searchWatcher = nullptr;
        watcher->deleteLater();
    });
    watcher->setFuture(QtConcurrent::run([query, searchPath, searchHidden, searchOnlyDirs, searchFilters, cancelToken]() {
        FMStatic::PATH_CONTENT result;
        result.path = searchPath;
        result.content = FMStatic::search(query, searchPath, searchHidden, searchOnlyDirs, searchFilters,
                                         [cancelToken]() { return cancelToken->loadRelaxed(); });
        return result;
    }));
}

void FMList::filterContent(const QString &query, const QUrl &filterPath)
{
    const auto cancelToken = m_searchCancel;
    const auto content = list;
    auto *watcher = new QFutureWatcher<FMStatic::PATH_CONTENT>(this);
    m_searchWatcher = watcher;
    connect(watcher, &QFutureWatcher<FMStatic::PATH_CONTENT>::finished, this, [this, watcher, cancelToken, filterPath]() {
        if (!cancelToken->loadRelaxed() && m_searchCancel == cancelToken && path == filterPath)
            assignList(watcher->result().content);
        if (m_searchCancel == cancelToken)
            m_searchCancel.clear();
        if (m_searchWatcher == watcher)
            m_searchWatcher = nullptr;
        watcher->deleteLater();
    });
    watcher->setFuture(QtConcurrent::run([query, filterPath, content, cancelToken]() {
        FMStatic::PATH_CONTENT result;
        result.path = filterPath;
        for (const auto &item : content)
        {
            if (cancelToken->loadRelaxed())
                break;
            if (item[FMH::MODEL_KEY::LABEL].contains(query, Qt::CaseInsensitive)
                || item[FMH::MODEL_KEY::SUFFIX].contains(query, Qt::CaseInsensitive)
                || item[FMH::MODEL_KEY::MIME].contains(query, Qt::CaseInsensitive))
                result.content << item;
        }
        return result;
    }));
}

void FMList::requestFolderCount(const QUrl &url)
{
    if (!m_active || !url.isLocalFile())
        return;
    const auto index = indexOf(FMH::MODEL_KEY::PATH, url.toString());
    if (index < 0 || index >= list.size())
        return;
    const auto &item = list.at(index);
    if (item.value(FMH::MODEL_KEY::IS_DIR) != QStringLiteral("true")
        || !item.value(FMH::MODEL_KEY::COUNT).isEmpty()
        || m_folderCountQueue.contains(url) || m_countingFolder == url)
        return;
    m_folderCountQueue.prepend(url);
    if (m_folderCountQueue.size() > 512)
        m_folderCountQueue.removeLast();
    startFolderCount();
}

void FMList::startFolderCount()
{
    if (m_folderCountWatcher || m_folderCountQueue.isEmpty())
        return;
    const auto url = m_folderCountQueue.takeFirst();
    const auto index = indexOf(FMH::MODEL_KEY::PATH, url.toString());
    if (index < 0 || index >= list.size())
    {
        startFolderCount();
        return;
    }
    const auto revision = m_folderCountRevisions.value(url.toString());
    m_countingFolder = url;
    const auto generation = m_folderCountGeneration;
    const auto cancelToken = QSharedPointer<QAtomicInt>::create(0);
    m_folderCountCancel = cancelToken;
    auto *watcher = new QFutureWatcher<QString>(this);
    m_folderCountWatcher = watcher;
    const auto queued = BrowsingTrace::category().isInfoEnabled() ? BrowsingTrace::now() : -1;
    qCInfo(BrowsingTrace::category) << queued << "count queued" << this << BrowsingTrace::location(url)
                                   << "remaining" << m_folderCountQueue.size();
    connect(watcher, &QFutureWatcher<QString>::finished, this, [this, watcher, url, generation, revision]() {
        qCInfo(BrowsingTrace::category) << BrowsingTrace::now() << "count delivered" << this << BrowsingTrace::location(url)
                                       << "entries" << watcher->result() << "obsolete" << (generation != m_folderCountGeneration);
        bool retry = false;
        if (generation == m_folderCountGeneration)
        {
            const auto index = indexOf(FMH::MODEL_KEY::PATH, url.toString());
            if (index >= 0 && index < list.size())
            {
                if (m_folderCountRevisions.value(url.toString()) == revision)
                {
                    list[index][FMH::MODEL_KEY::COUNT] = watcher->result();
                    Q_EMIT updateModel(index, {FMH::MODEL_KEY::COUNT});
                }
                else
                    retry = true;
            }
        }
        m_folderCountWatcher = nullptr;
        m_countingFolder = QUrl();
        watcher->deleteLater();
        if (retry || generation != m_folderCountGeneration)
            requestFolderCount(url);
        startFolderCount();
    });
    watcher->setFuture(QtConcurrent::run([url, cancelToken, queued]() {
        BrowsingTrace::Stage scan("folder count", cancelToken.data(), url);
        qCInfo(BrowsingTrace::category) << BrowsingTrace::now() << "count worker wait_ms" << BrowsingTrace::now() - queued;
#if defined(Q_OS_LINUX) && defined(KIO_AVAILABLE)
        if (cancelToken->loadRelaxed())
            return QString();
        const auto cached = localFolderCount(url.toLocalFile(), *cancelToken);
        if (!cached.isNull() || cancelToken->loadRelaxed())
            return cached;
#endif
        QDirIterator iterator(url.toLocalFile(), QDir::AllEntries | QDir::NoDotAndDotDot);
        quint64 count = 0;
        while (!cancelToken->loadRelaxed() && iterator.hasNext())
        {
            iterator.next();
            ++count;
        }
        if (cancelToken->loadRelaxed())
            return QString();
#ifndef KIO_AVAILABLE
        count += 2; // Preserve the fallback model's existing dot-entry count.
#endif
        return QString::number(count);
    }));
}

int FMList::getCloudDepth() const
{
    return this->cloudDepth;
}

void FMList::setCloudDepth(const int &value)
{
    if (this->cloudDepth == value)
        return;

    this->cloudDepth = value;

    Q_EMIT this->cloudDepthChanged();
}

PathStatus FMList::getStatus() const
{
    return this->m_status;
}

void FMList::setStatus(const PathStatus &status)
{
    BrowsingTrace::Stage stage("statusChanged", this, path, list.size());
    qCInfo(BrowsingTrace::category) << BrowsingTrace::now() << "status" << this << status.m_code;
    this->m_status = status;
    Q_EMIT this->statusChanged();
}

void FMList::remove(const int &index)
{
    if (index >= this->list.size() || index < 0)
        return;

    Q_EMIT this->preItemRemoved(index);
    this->list.remove(index);
    Q_EMIT this->postItemRemoved();
    Q_EMIT this->countChanged();
}

int FMList::indexOfName(const QString& query)
{
    const auto it = std::find_if(this->items().constBegin(), this->items().constEnd(), [query](const FMH::MODEL &item) -> bool {
        return item[FMH::MODEL_KEY::LABEL].startsWith(query, Qt::CaseInsensitive);
    });

    if (it != this->items().constEnd())
        return (std::distance(this->items().constBegin(), it));
    else
        return -1;
}

void FMList::setActive(bool active)
{
    if (active == m_active)
        return;
    m_active = active;
    if (!active)
    {
        cancelSearch();
        ++m_folderCountGeneration;
        if (m_folderCountCancel)
            m_folderCountCancel->storeRelaxed(1);
        m_folderCountQueue.clear();
        m_collectingRefresh = false;
        m_refreshContent.clear();
        fm->suspendListing();
    }
    Q_EMIT activeChanged();
    if (active)
        setList();
}

bool FMList::getAutoLoad() const
{
    return m_autoLoad;
}

void FMList::setAutoLoad(bool value)
{
    if(value == m_autoLoad)
    {
        return;
    }

    m_autoLoad = value;
    Q_EMIT autoLoadChanged();
}

bool FMList::readOnly() const
{
    return m_readOnly;
}

void FMList::setReadOnly(bool value)
{
    if(m_readOnly == value)
        return;

    m_readOnly = value;
    Q_EMIT readOnlyChanged();
}

int FMList::indexOfFile(const QString& url)
{
    const auto it = std::find_if(this->items().constBegin(), this->items().constEnd(), [url](const FMH::MODEL &item) -> bool {
        return item[FMH::MODEL_KEY::URL] == url;
    });

    if (it != this->items().constEnd())
        return (std::distance(this->items().constBegin(), it));
    else
        return -1;
}
