#pragma once

#include "fmstatic.h"
#include <QDebug>
#include <QElapsedTimer>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QLoggingCategory>
#include <QPointer>
#include <QThread>
#include <QWindow>
#include <QThreadPool>
#include <QUrl>

namespace BrowsingTrace
{
inline constexpr bool fileLoggingEnabled = false;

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

inline QByteArray viewContext()
{
    // Only read window properties on the GUI thread, before dispatching the write.
    if (!QCoreApplication::instance() || QThread::currentThread() != QCoreApplication::instance()->thread()
        || !qobject_cast<QGuiApplication *>(QCoreApplication::instance()))
        return {};

    static QPointer<QWindow> browser;
    auto *focus = QGuiApplication::focusWindow();
    if (focus && focus != browser && focus->property("fileBrowsingTabCount").isValid())
        browser = focus;
    if (!browser)
    {
        const auto windows = QGuiApplication::topLevelWindows();
        for (auto *window : windows)
            if (window->property("fileBrowsingTabCount").isValid())
            {
                browser = window;
                break;
            }
    }
    if (!browser)
        return {};

    const int tabs = browser->property("fileBrowsingTabCount").toInt();
    const int panes = browser->property("fileBrowsingPaneCount").toInt();
    return " tabs=" + QByteArray::number(tabs) + " panes=" + QByteArray::number(panes)
        + (panes > 1 ? " view=split" : panes == 1 ? " view=single" : " view=none");
}

// Keep the measurement stream separate from diagnostic messages, which can contain URLs.
inline void record(QByteArray data)
{
    if (!fileLoggingEnabled)
        return;

    struct Writer : QThreadPool
    {
        Writer() { setMaxThreadCount(1); }
    };
    static Writer writer;
    static const auto path = QDir::home().filePath(QStringLiteral("index-filebrowsing.log"));
    const auto context = viewContext();
    if (!context.isEmpty())
    {
        const auto firstLine = data.indexOf('\n');
        data.insert(firstLine < 0 ? data.size() : firstLine, context);
    }
    const QByteArray line = QByteArray::number(now()) + "ms " + data + '\n';
    writer.start([line, fileName = path] {
        QFile file(fileName);
        if (file.open(QIODevice::WriteOnly | QIODevice::Append, QFileDevice::ReadOwner | QFileDevice::WriteOwner))
            file.write(line);
        else
            qWarning("Cannot open file browsing performance log");
    });
}

// Linux accounts storage I/O for the whole process, independently of job progress.
struct ProcessIo
{
    qint64 readBytes = -1;
    qint64 writtenBytes = -1;

    ProcessIo()
    {
#ifdef Q_OS_LINUX
        if (!fileLoggingEnabled)
            return;
        QFile counters(QStringLiteral("/proc/self/io"));
        if (counters.open(QIODevice::ReadOnly))
        {
            const auto lines = counters.readAll().split('\n');
            for (const auto &line : lines)
            {
                if (line.startsWith("read_bytes: "))
                    readBytes = line.mid(12).toLongLong();
                else if (line.startsWith("write_bytes: "))
                    writtenBytes = line.mid(13).toLongLong();
            }
        }
#endif
    }

    QByteArray ratesSince(const ProcessIo &previous, qint64 us) const
    {
        if (us <= 0 || previous.readBytes < 0 || previous.writtenBytes < 0
            || readBytes < previous.readBytes || writtenBytes < previous.writtenBytes)
            return {};
        return " process_read_bytes_per_second=" + QByteArray::number((readBytes - previous.readBytes) * 1e6 / us, 'f', 0)
            + " process_write_bytes_per_second=" + QByteArray::number((writtenBytes - previous.writtenBytes) * 1e6 / us, 'f', 0);
    }
};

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
        : m_name(name), m_owner(owner), m_start(fileLoggingEnabled || watchingPaste || category().isInfoEnabled() ? now() : -1)
    {
        if (fileLoggingEnabled)
            record(QByteArray("begin ") + name + (rows < 0 ? QByteArray() : " rows=" + QByteArray::number(rows)));
        if (category().isInfoEnabled())
            qCInfo(category) << m_start << "begin" << name << owner << location(url) << "rows" << rows;
    }

    ~Stage()
    {
        if (m_start < 0)
            return;
        const auto elapsed = now() - m_start;
        if (fileLoggingEnabled)
            record(QByteArray("end ") + m_name + " elapsed_ms=" + QByteArray::number(elapsed));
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
