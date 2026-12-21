#pragma once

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
    return url.toString(QUrl::RemoveUserInfo | QUrl::RemoveQuery | QUrl::RemoveFragment);
}

class Stage
{
public:
    Stage(const char *name, const void *owner, const QUrl &url, qsizetype rows = -1)
        : m_name(name), m_owner(owner), m_start(category().isInfoEnabled() ? now() : -1)
    {
        if (m_start >= 0)
            qCInfo(category) << m_start << "begin" << name << owner << location(url) << "rows" << rows;
    }

    ~Stage()
    {
        if (m_start >= 0)
            qCInfo(category) << now() << "end" << m_name << m_owner << "elapsed_ms" << now() - m_start;
    }

private:
    const char *m_name;
    const void *m_owner;
    const qint64 m_start;
};
}
