#include "GitTools.h"

#include "Tools.h"

#include <wplus/GitConfigSafety.h>

#include <QProcess>
#include <QProcessEnvironment>
#include <QStandardPaths>
#include <QTimer>

namespace assistant {

GitRunner::GitRunner() = default;

GitRunner::~GitRunner()
{
    *m_alive = false;
    for (const QPointer<QProcess> &process : m_running) {
        if (QProcess *p = process.data()) {
            p->disconnect();
            p->kill();
            p->waitForFinished(2000);
            delete p;
        }
    }
}

bool GitRunner::isSafeRevision(const QString &revision)
{
    if (revision.isEmpty() || revision.startsWith(QLatin1Char('-')) || revision.size() > 200)
        return false;
    for (const QChar c : revision) {
        if (c.isSpace() || c.category() == QChar::Other_Control)
            return false;
    }
    return true;
}

void GitRunner::run(const QString &folder, const QStringList &arguments, const QByteArray &input,
                    std::function<void(const ToolResult &)> done)
{
    const QString program = m_program.isEmpty() ? QStandardPaths::findExecutable(QStringLiteral("git")) : m_program;
    if (program.isEmpty()) {
        done({QStringLiteral("git is not installed (not found on PATH)."), true});
        return;
    }
    const QStringList base{QStringLiteral("-C"), folder, QStringLiteral("--no-pager"),
                           QStringLiteral("-c"), QStringLiteral("core.fsmonitor=false"),
                           QStringLiteral("-c"), QStringLiteral("core.quotepath=false"),
                           QStringLiteral("-c"), QStringLiteral("color.ui=false")};
    auto command = [this, program, folder, all = base + arguments, input, done] {
        execute(program, folder, all, input, [done](const Raw &raw) {
            if (!raw.problem.isEmpty()) {
                done({raw.problem, true});
                return;
            }
            if (raw.exitCode != 0) {
                const QString message = QString::fromUtf8(raw.errors).trimmed();
                done({message.isEmpty() ? QStringLiteral("git failed (exit code %1).").arg(raw.exitCode) : message, true});
                return;
            }
            QString text = QString::fromUtf8(raw.output);
            if (text.size() > kMaxOutput || raw.cut) {
                text.truncate(kMaxOutput);
                text += QStringLiteral("\n[... output cut: ask for less, e.g. one file, fewer commits or lines]");
            }
            done({text.trimmed().isEmpty() ? QStringLiteral("(no output)") : text});
        });
    };
    if (!m_protected) {
        command();
        return;
    }
    // First the repository's own configuration: programs it names (filters, text conversion,
    // gpg) would start even for status or blame.
    auto checked = [done, command](const Raw &raw) {
        if (!raw.problem.isEmpty()) {
            done({raw.problem, true});
            return;
        }
        const QStringList keys = wplus::unsafeGitConfigKeys(raw.output);
        if (!keys.isEmpty()) {
            done({QStringLiteral("git was not run: this repository's own configuration (.git/config) would start programs (%1). "
                                 "The user can allow it in the assistant's settings.")
                      .arg(keys.join(QStringLiteral(", "))),
                  true});
            return;
        }
        command();
    };
    const QString pattern = QString::fromLatin1(wplus::kUnsafeGitConfigPattern);
    execute(program, folder,
            base + QStringList{QStringLiteral("config"), QStringLiteral("--show-scope"), QStringLiteral("--includes"),
                               QStringLiteral("--get-regexp"), pattern},
            {}, [this, program, folder, base, pattern, checked](const Raw &raw) {
                if (raw.exitCode != 129) { // 0: entries, 1: none
                    checked(raw);
                    return;
                }
                // git before 2.26 knows no --show-scope: the repository's own entries only.
                execute(program, folder,
                        base + QStringList{QStringLiteral("config"), QStringLiteral("--local"), QStringLiteral("--includes"),
                                           QStringLiteral("--get-regexp"), pattern},
                        {}, checked);
            });
}

void GitRunner::execute(const QString &program, const QString &folder, const QStringList &arguments, const QByteArray &input,
                        std::function<void(const Raw &)> finished)
{
    // Finished processes are gone from the list.
    std::erase_if(m_running, [](const QPointer<QProcess> &p) { return p.isNull(); });

    auto *process = new QProcess;
    m_running.emplace_back(process);
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("GIT_OPTIONAL_LOCKS"), QStringLiteral("0")); // status does not write the index
    environment.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
    environment.insert(QStringLiteral("GIT_PAGER"), QStringLiteral("cat"));
    environment.remove(QStringLiteral("GIT_EXTERNAL_DIFF"));
    process->setProcessEnvironment(environment);
    process->setWorkingDirectory(folder);

    struct State
    {
        Raw raw;
        bool reported = false;
    };
    auto state = std::make_shared<State>();
    constexpr qsizetype kMaxBytes = qsizetype(kMaxOutput) * 4;
    const std::weak_ptr<bool> alive = m_alive;
    auto report = [state, alive, finished] {
        if (state->reported || !alive.lock())
            return;
        state->reported = true;
        finished(state->raw);
    };
    QObject::connect(process, &QProcess::readyReadStandardOutput, process, [process, state] {
        const QByteArray chunk = process->readAllStandardOutput();
        if (state->raw.output.size() < kMaxBytes)
            state->raw.output += chunk;
        else
            state->raw.cut = true; // read on, so git does not block on a full pipe
    });
    QObject::connect(process, &QProcess::readyReadStandardError, process, [process, state] {
        const QByteArray chunk = process->readAllStandardError();
        if (state->raw.errors.size() < 8192)
            state->raw.errors += chunk;
    });
    QObject::connect(process, &QProcess::errorOccurred, process, [process, state, report](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            state->raw.problem = QStringLiteral("git could not be started: %1").arg(process->errorString());
            report();
            process->deleteLater();
        }
    });
    QObject::connect(process, &QProcess::finished, process, [process, state, report](int exitCode, QProcess::ExitStatus status) {
        process->deleteLater();
        state->raw.output += process->readAllStandardOutput();
        state->raw.exitCode = status == QProcess::NormalExit ? exitCode : -1;
        report();
    });
    QTimer::singleShot(m_timeout, process, [process, state, report, timeout = m_timeout] {
        state->raw.problem = QStringLiteral("git took longer than %1 s and was stopped.").arg(timeout / 1000);
        report();
        process->kill();
    });
    process->start(program, arguments);
    if (!input.isNull() && process->state() != QProcess::NotRunning) {
        process->write(input);
        process->closeWriteChannel();
    } else if (process->state() != QProcess::NotRunning) {
        process->closeWriteChannel();
    }
}

} // namespace assistant
