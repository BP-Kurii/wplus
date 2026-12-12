#pragma once

#include <QByteArray>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>

#include <functional>
#include <memory>
#include <vector>

class QProcess;

namespace assistant {

struct ToolResult;

// Read-only git for the model: runs the installed `git` without blocking, never a
// command that changes the repository, its pager, external diff programs, text conversion
// filters or the fsmonitor hook (a repository's configuration could start programs through
// them); no optional locks, no prompts. Output is cut at a limit. Protected (the default), it
// runs nothing in a repository whose own configuration names programs (filters, gpg): see
// wplus/GitConfigSafety.h.
class GitRunner
{
public:
    GitRunner();
    ~GitRunner(); // stops what still runs; their `done` is not called

    // `git -C <folder> <arguments>`; `input` goes to its standard input (blame --contents -).
    void run(const QString &folder, const QStringList &arguments, const QByteArray &input,
             std::function<void(const ToolResult &)> done);
    // For tests: another program than the git on PATH.
    void setProgram(const QString &program) { m_program = program; }
    void setTimeout(int milliseconds) { m_timeout = milliseconds; }
    void setProtected(bool on) { m_protected = on; }
    bool isProtected() const { return m_protected; }

    static constexpr int kMaxOutput = 60000; // characters given to the model

    // A revision from the model: no option ("-..."), no spaces or control characters.
    static bool isSafeRevision(const QString &revision);

private:
    struct Raw
    {
        int exitCode = -1; // -1: crashed or stopped
        QByteArray output;
        QByteArray errors;
        bool cut = false;
        QString problem; // not started, too slow
    };
    void execute(const QString &program, const QString &folder, const QStringList &arguments, const QByteArray &input,
                 std::function<void(const Raw &)> finished);

    QString m_program;
    bool m_protected = true;
    int m_timeout = 30000;
    std::vector<QPointer<QProcess>> m_running;
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
};

} // namespace assistant
