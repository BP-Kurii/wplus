#pragma once

#include <QDateTime>
#include <QMutex>
#include <QSet>
#include <QStringList>

#include <atomic>
#include <memory>

namespace wplus::languages {

// The programs in the PATH, for "curl.exe was not found" hints and for
// completion. Built on a worker thread the first time a script is analysed and kept for
// a few minutes; the GUI thread only takes what is there and never waits.
class ProgramIndex
{
public:
    struct Programs
    {
        QSet<QString> files;    // file names; lower case on Windows ("curl.exe")
        QSet<QString> names;    // without a PATHEXT extension on Windows ("curl")
        QStringList display;    // the names, sorted, for completion
        QStringList extensions; // PATHEXT, lower case (".exe", ".bat" ...); empty elsewhere
        QDateTime built;
    };

    static ProgramIndex &instance();

    // The index; `build` (worker threads only) builds or refreshes it first if needed.
    std::shared_ptr<const Programs> programs(bool build);
    // Whether `name` (with or without an extension) is a program in the PATH.
    bool contains(const QString &name);
    // For tests: use these folders instead of the PATH (empty: the PATH again).
    void setSearchPath(const QStringList &folders);

private:
    std::shared_ptr<const Programs> scan() const;

    QMutex m_mutex;
    std::shared_ptr<const Programs> m_programs;
    QStringList m_searchPath;
    bool m_customPath = false;
};

} // namespace wplus::languages
