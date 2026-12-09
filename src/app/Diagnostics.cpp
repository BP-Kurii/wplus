#include "Diagnostics.h"

#include <QElapsedTimer>
#include <QFile>
#include <QMutex>
#include <QMutexLocker>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace wplus::diagnostics {

namespace {

struct Log
{
    QMutex mutex;
    QElapsedTimer clock;
    QFile file;
    bool open = false;

    Log()
    {
        clock.start();
        const QString path = qEnvironmentVariable("WPLUS_DIAGNOSTICS");
        if (!path.isEmpty()) {
            file.setFileName(path);
            open = file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text);
        }
    }
};

Log &instance()
{
    static Log log;
    return log;
}

} // namespace

bool enabled()
{
    return instance().open;
}

void log(const QString &line)
{
    Log &log = instance();
    if (!log.open)
        return;
    const QMutexLocker locker(&log.mutex);
    log.file.write(QStringLiteral("%1 ms  %2\n").arg(log.clock.elapsed(), 7).arg(line).toUtf8());
    log.file.flush();
}

qint64 msSinceProcessCreation()
{
#ifdef Q_OS_WIN
    FILETIME creation{}, exit{}, kernel{}, user{};
    if (!GetProcessTimes(GetCurrentProcess(), &creation, &exit, &kernel, &user))
        return -1;
    FILETIME now{};
    GetSystemTimeAsFileTime(&now);
    const auto ticks = [](const FILETIME &t) { return (qint64(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
    return (ticks(now) - ticks(creation)) / 10000; // 100 ns units
#else
    return -1;
#endif
}

} // namespace wplus::diagnostics
