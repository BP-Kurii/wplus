#include "GitTools.h"

#include "Tools.h"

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
    QStringList all{QStringLiteral("-C"), folder, QStringLiteral("--no-pager"),
                    QStringLiteral("-c"), QStringLiteral("core.fsmonitor=false"),
                    QStringLiteral("-c"), QStringLiteral("core.quotepath=false"),
                    QStringLiteral("-c"), QStringLiteral("color.ui=false")};
    all += arguments;

    struct State
    {
        QByteArray output;
        QByteArray errors;
        bool cut = false;
        bool reported = false;
    };
    auto state = std::make_shared<State>();
    constexpr qsizetype kMaxBytes = qsizetype(kMaxOutput) * 4;
    const std::weak_ptr<bool> alive = m_alive;
    auto report = [state, alive, done](const ToolResult &result) {
        if (state->reported || !alive.lock())
            return;
        state->reported = true;
        done(result);
    };
    QObject::connect(process, &QProcess::readyReadStandardOutput, process, [process, state] {
        const QByteArray chunk = process->readAllStandardOutput();
        if (state->output.size() < kMaxBytes)
            state->output += chunk;
        else
            state->cut = true; // read on, so git does not block on a full pipe
    });
    QObject::connect(process, &QProcess::readyReadStandardError, process, [process, state] {
        const QByteArray chunk = process->readAllStandardError();
        if (state->errors.size() < 8192)
            state->errors += chunk;
    });
    QObject::connect(process, &QProcess::errorOccurred, process, [process, report](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            report({QStringLiteral("git could not be started: %1").arg(process->errorString()), true});
            process->deleteLater();
        }
    });
    QObject::connect(process, &QProcess::finished, process, [process, state, report](int exitCode, QProcess::ExitStatus status) {
        process->deleteLater();
        state->output += process->readAllStandardOutput();
        if (status != QProcess::NormalExit || exitCode != 0) {
            const QString message = QString::fromUtf8(state->errors).trimmed();
            report({message.isEmpty() ? QStringLiteral("git failed (exit code %1).").arg(exitCode) : message, true});
            return;
        }
        QString text = QString::fromUtf8(state->output);
        if (text.size() > kMaxOutput || state->cut) {
            text.truncate(kMaxOutput);
            text += QStringLiteral("\n[... output cut: ask for less, e.g. one file, fewer commits or lines]");
        }
        report({text.trimmed().isEmpty() ? QStringLiteral("(no output)") : text});
    });
    QTimer::singleShot(m_timeout, process, [process, report, timeout = m_timeout] {
        report({QStringLiteral("git took longer than %1 s and was stopped.").arg(timeout / 1000), true});
        process->kill();
    });
    process->start(program, all);
    if (!input.isNull() && process->state() != QProcess::NotRunning) {
        process->write(input);
        process->closeWriteChannel();
    } else if (process->state() != QProcess::NotRunning) {
        process->closeWriteChannel();
    }
}

} // namespace assistant
