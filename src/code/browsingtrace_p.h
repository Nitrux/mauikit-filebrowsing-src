#pragma once

#include "fmstatic.h"
#include <QDebug>
#include <QElapsedTimer>
#include <QLoggingCategory>
#include <QUrl>

namespace BrowsingTrace
{
inline const QLoggingCategory &category()
{
    static const QLoggingCategory log("mauikit.filebrowsing.performance", QtWarningMsg);
    return log;
}

inline qint64 now()
{
    static const auto clock = [] {
        QElapsedTimer timer;
        timer.start();
        return timer;
    }();
    return clock.elapsed();
}

inline QString location(const QUrl &url)
{
    if (FMStatic::isPrivateLocation(url))
        return QStringLiteral("[private]");
    return url.toString(QUrl::RemoveUserInfo | QUrl::RemoveQuery | QUrl::RemoveFragment);
}

struct PasteStats
{
    qsizetype notifications = 0;
    qsizetype conflicts = 0;
    qsizetype snapshots = 0;
    qint64 rows = 0;
    qint64 notificationMs = 0;
    qint64 snapshotMs = 0;
    qint64 schedulingMs = 0;
};

inline thread_local PasteStats *pasteStats = nullptr;
inline thread_local bool watchingPaste = false;

class Stage
{
public:
    Stage(const char *name, const void *owner, const QUrl &url, qsizetype rows = -1)
        : m_name(name), m_owner(owner), m_start(watchingPaste || category().isInfoEnabled() ? now() : -1)
    {
        if (m_start >= 0)
            qCInfo(category) << m_start << "begin" << name << owner << location(url) << "rows" << rows;
    }

    ~Stage()
    {
        if (m_start < 0)
            return;
        const auto elapsed = now() - m_start;
        if (watchingPaste && elapsed >= 50)
            qInfo() << "cut paste slow stage" << m_name << "elapsed_ms" << elapsed;
        qCInfo(category) << now() << "end" << m_name << m_owner << "elapsed_ms" << elapsed;
    }

private:
    const char *m_name;
    const void *m_owner;
    const qint64 m_start;
};
}
