#include "Git.h"

#include "core/ProjectRoot.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QHash>
#include <QMutex>
#include <QPointer>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QUrl>
#include <QStandardPaths>

namespace wplus::Git {

namespace {

QMutex g_mutex;
bool g_looked = false;
QString g_executable;
bool g_override = false;

} // namespace

QString executable()
{
    QMutexLocker lock(&g_mutex);
    if (g_looked || g_override)
        return g_executable;
    g_looked = true;
    g_executable = QStandardPaths::findExecutable(QStringLiteral("git"));
#ifdef Q_OS_WIN
    if (g_executable.isEmpty()) {
        // Git for Windows does not always put itself on PATH.
        for (const QString &folder : {qEnvironmentVariable("ProgramFiles") + QStringLiteral("/Git/cmd"),
                                      qEnvironmentVariable("LOCALAPPDATA") + QStringLiteral("/Programs/Git/cmd")}) {
            const QString candidate = QStandardPaths::findExecutable(QStringLiteral("git"), {folder});
            if (!candidate.isEmpty()) {
                g_executable = candidate;
                break;
            }
        }
    }
#endif
    return g_executable;
}

void setExecutableForTests(const QString &path)
{
    QMutexLocker lock(&g_mutex);
    g_override = !path.isEmpty();
    g_executable = path;
    g_looked = false;
}

QString repositoryRoot(const QString &filePath)
{
    if (filePath.isEmpty())
        return {};
    // A file's folder upward (a folder path is itself, see walkUpwards).
    return walkUpwards(filePath, [](const QDir &dir) { return QFileInfo::exists(dir.filePath(QStringLiteral(".git"))); });
}

QString Result::message() const
{
    if (exitCode == -1 && errors.isEmpty())
        return QCoreApplication::translate("wplus::Git", "git could not be started.");
    const QString text = QString::fromUtf8(errors.isEmpty() ? output : errors).trimmed();
    return text.isEmpty() ? QCoreApplication::translate("wplus::Git", "git ended with code %1.").arg(exitCode) : text;
}

const char kUnsafeConfigPattern[] =
    "^(core\\.fsmonitor|diff\\.external|diff\\..+\\.(textconv|command)|filter\\..+\\.(clean|smudge|process)|gpg\\.program|gpg\\..+\\.program)$";

QStringList unsafeConfigKeys(const QByteArray &output)
{
    static const QSet<QString> kBooleans{QStringLiteral("true"), QStringLiteral("false"), QStringLiteral("yes"), QStringLiteral("no"),
                                         QStringLiteral("on"),   QStringLiteral("off"),   QStringLiteral("1"),   QStringLiteral("0"),
                                         QString()};
    QStringList keys;
    for (const QByteArray &raw : output.split('\n')) {
        QString line = QString::fromUtf8(raw).trimmed();
        if (line.isEmpty())
            continue;
        if (const qsizetype tab = line.indexOf(QLatin1Char('\t')); tab >= 0) {
            const QString scope = line.left(tab);
            if (scope != QLatin1String("local") && scope != QLatin1String("worktree"))
                continue; // the user's own (global, system) or this command's
            line = line.mid(tab + 1);
        }
        const qsizetype space = line.indexOf(QLatin1Char(' '));
        const QString key = (space < 0 ? line : line.left(space)).toLower();
        const QString value = space < 0 ? QString() : line.mid(space + 1).trimmed();
        if (key == QLatin1String("core.fsmonitor") && kBooleans.contains(value.toLower()))
            continue;
        if (!keys.contains(key))
            keys << key;
    }
    return keys;
}

bool StatusEntry::conflicted() const
{
    return index == 'U' || worktree == 'U' || (index == 'A' && worktree == 'A') || (index == 'D' && worktree == 'D');
}

std::vector<StatusEntry> parseStatus(const QByteArray &porcelainZ)
{
    std::vector<StatusEntry> out;
    const QList<QByteArray> parts = porcelainZ.split('\0');
    for (qsizetype i = 0; i < parts.size(); ++i) {
        const QByteArray &part = parts[i];
        if (part.size() < 4 || part[2] != ' ')
            continue;
        StatusEntry entry;
        entry.index = part[0];
        entry.worktree = part[1];
        entry.path = QString::fromUtf8(part.mid(3));
        if ((entry.index == 'R' || entry.index == 'C') && i + 1 < parts.size())
            entry.oldPath = QString::fromUtf8(parts[++i]); // renames: the source follows
        out.push_back(entry);
    }
    return out;
}

std::vector<Commit> parseLog(const QByteArray &output)
{
    std::vector<Commit> out;
    for (const QByteArray &record : output.split('\0')) {
        const QByteArray trimmed = record.trimmed();
        if (trimmed.isEmpty())
            continue;
        const QList<QByteArray> f = trimmed.split('\x1f');
        if (f.size() < 5)
            continue;
        Commit commit;
        commit.hash = QString::fromLatin1(f[0]);
        commit.shortHash = QString::fromLatin1(f[1]);
        commit.author = QString::fromUtf8(f[2]);
        commit.date = QDateTime::fromString(QString::fromLatin1(f[3]), Qt::ISODate);
        commit.subject = QString::fromUtf8(f[4]);
        out.push_back(commit);
    }
    return out;
}

bool BlameLine::uncommitted() const
{
    return !commit.hash.isEmpty() && commit.hash.count(QLatin1Char('0')) == commit.hash.size();
}

std::vector<BlameLine> parseBlame(const QByteArray &porcelain)
{
    std::vector<BlameLine> out;
    QHash<QString, Commit> commits;
    Commit *current = nullptr;
    qint64 finalLine = 0;
    QString hash;
    for (const QByteArray &line : porcelain.split('\n')) {
        if (line.startsWith('\t')) { // the line itself ends a record
            BlameLine blame;
            blame.commit = commits.value(hash);
            blame.line = finalLine - 1;
            blame.text = line.mid(1);
            out.push_back(blame);
            current = nullptr;
            continue;
        }
        if (!current) { // "<hash> <orig> <final> [<count>]"
            const QList<QByteArray> f = line.split(' ');
            if (f.size() < 3 || f[0].size() < 40)
                continue;
            hash = QString::fromLatin1(f[0]);
            finalLine = f[2].toLongLong();
            Commit &commit = commits[hash];
            if (commit.hash.isEmpty()) {
                commit.hash = hash;
                commit.shortHash = hash.left(8);
            }
            current = &commit;
            continue;
        }
        const qsizetype space = line.indexOf(' ');
        const QByteArray key = space < 0 ? line : line.left(space);
        const QByteArray value = space < 0 ? QByteArray() : line.mid(space + 1);
        if (key == "author")
            current->author = QString::fromUtf8(value);
        else if (key == "author-mail")
            current->email = QString::fromUtf8(value).remove(QLatin1Char('<')).remove(QLatin1Char('>'));
        else if (key == "author-time")
            current->date = QDateTime::fromSecsSinceEpoch(value.toLongLong());
        else if (key == "summary")
            current->subject = QString::fromUtf8(value);
    }
    return out;
}

std::vector<Branch> parseBranches(const QByteArray &output)
{
    std::vector<Branch> out;
    for (const QByteArray &line : output.split('\n')) {
        const QList<QByteArray> f = line.split('\x1f');
        if (f.size() < 4)
            continue;
        Branch branch;
        branch.current = f[0].trimmed() == "*";
        const QString ref = QString::fromUtf8(f[1]);
        if (ref.startsWith(QLatin1String("refs/heads/"))) {
            branch.name = ref.mid(11);
        } else if (ref.startsWith(QLatin1String("refs/remotes/"))) {
            branch.name = ref.mid(13);
            branch.remote = true;
            if (branch.name.endsWith(QLatin1String("/HEAD")))
                continue; // origin/HEAD only points to another branch
        } else {
            continue;
        }
        branch.upstream = QString::fromUtf8(f[2]);
        branch.track = QString::fromUtf8(f[3]).trimmed();
        out.push_back(branch);
    }
    return out;
}

QString webAddress(const QString &remote)
{
    QString address = remote.trimmed();
    if (address.isEmpty())
        return {};
    // scp-like: user@host:owner/repo
    static const QRegularExpression scp(QStringLiteral("^(?:[^@/]+@)?([^:/]+):(?!//)(.+)$"));
    if (const QRegularExpressionMatch m = scp.match(address); m.hasMatch() && !address.contains(QLatin1String("://")))
        address = QStringLiteral("https://%1/%2").arg(m.captured(1), m.captured(2));
    QUrl url(address);
    if (!url.isValid() || url.host().isEmpty())
        return {};
    if (url.scheme() != QLatin1String("http") && url.scheme() != QLatin1String("https"))
        url.setScheme(QStringLiteral("https"));
    url.setUserInfo({});
    if (url.scheme() == QLatin1String("https") && (url.port() == 22 || url.port() == 443))
        url.setPort(-1);
    QString path = url.path();
    if (path.endsWith(QLatin1String(".git")))
        path.chop(4);
    while (path.endsWith(QLatin1Char('/')))
        path.chop(1);
    url.setPath(path);
    return url.toString();
}

std::vector<IssueReference> issueReferences(const QString &message, const QString &web, const QString &keyUrl)
{
    std::vector<IssueReference> out;
    QSet<QString> seen;
    // "#123" not inside a word or a path; "ABC-123" in capitals.
    static const QRegularExpression pattern(QStringLiteral("(?<![\\w/&])#(\\d{1,7})\\b|\\b([A-Z][A-Z0-9]{1,9}-\\d{1,7})\\b"));
    for (QRegularExpressionMatchIterator it = pattern.globalMatch(message); it.hasNext();) {
        const QRegularExpressionMatch m = it.next();
        const QString text = m.captured(0);
        if (seen.contains(text))
            continue;
        seen.insert(text);
        IssueReference reference{text, {}};
        if (!m.captured(1).isEmpty() && !web.isEmpty())
            reference.url = web + QStringLiteral("/issues/") + m.captured(1);
        else if (!m.captured(2).isEmpty() && keyUrl.contains(QLatin1String("%1")))
            reference.url = QString(keyUrl).replace(QLatin1String("%1"), m.captured(2));
        out.push_back(reference);
    }
    return out;
}

// ---------------------------------------------------------------- Runner

Runner::Runner(QObject *parent) : QObject(parent) {}

Runner::~Runner()
{
    // Running processes are children: stop them without calling back.
    for (QProcess *process : findChildren<QProcess *>()) {
        process->disconnect();
        process->kill();
        process->waitForFinished(1000);
    }
}

void Runner::setProtected(bool on)
{
    m_protected = on;
}

void Runner::run(const QString &root, const QStringList &arguments, Done done, const QByteArray &input)
{
    if (!m_protected || executable().isEmpty()) {
        start(root, arguments, std::move(done), input);
        return;
    }
    const QString key = QDir::cleanPath(QDir(root).absolutePath());
    const auto go = [this, key, root, arguments, done, input] {
        const QStringList keys = m_unsafe.value(key);
        if (keys.isEmpty() || !m_protected) {
            start(root, arguments, done, input);
            return;
        }
        Result result;
        result.errors = QCoreApplication::translate("wplus::Git",
                                                    "The repository's own configuration would start programs (%1), so w+ does not "
                                                    "run git in it. Preferences > Git can allow it.")
                            .arg(keys.join(QStringLiteral(", ")))
                            .toUtf8();
        QMetaObject::invokeMethod(this, [done, result] { done(result); }, Qt::QueuedConnection);
    };
    if (m_unsafe.contains(key)) {
        go();
        return;
    }
    auto waiting = m_waiting.find(key);
    if (waiting != m_waiting.end()) {
        waiting->push_back(go);
        return;
    }
    m_waiting[key].push_back(go);
    // Reading the configuration starts nothing. --show-scope tells the repository's own
    // entries from the user's (git 2.26+); an older git gets --local instead.
    const auto checked = [this, key](const Result &result) {
        m_unsafe.insert(key, unsafeConfigKeys(result.output));
        if (!m_unsafe.value(key).isEmpty())
            emit blocked(key, m_unsafe.value(key));
        const auto commands = m_waiting.take(key);
        for (const auto &command : commands)
            command();
    };
    const QStringList scoped{QStringLiteral("config"), QStringLiteral("--show-scope"), QStringLiteral("--includes"),
                             QStringLiteral("--get-regexp"), QString::fromLatin1(kUnsafeConfigPattern)};
    start(root, scoped, [this, root, key, checked](const Result &result) {
        if (result.exitCode != 129) { // 0: entries, 1: none
            checked(result);
            return;
        }
        start(root, {QStringLiteral("config"), QStringLiteral("--local"), QStringLiteral("--includes"), QStringLiteral("--get-regexp"),
                     QString::fromLatin1(kUnsafeConfigPattern)},
              checked, {});
    }, {});
}

void Runner::start(const QString &root, const QStringList &arguments, Done done, const QByteArray &input)
{
    const QString git = executable();
    if (git.isEmpty()) {
        Result result;
        result.errors = QCoreApplication::translate("wplus::Git", "git was not found.").toUtf8();
        QMetaObject::invokeMethod(this, [done, result] { done(result); }, Qt::QueuedConnection);
        return;
    }
    auto *process = new QProcess(this);
    process->setWorkingDirectory(root);
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("LC_ALL"), QStringLiteral("C"));
    environment.insert(QStringLiteral("LANGUAGE"), QStringLiteral("C"));
    environment.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0")); // never wait for a terminal
    environment.insert(QStringLiteral("GIT_OPTIONAL_LOCKS"), QStringLiteral("0"));  // status beside other git programs
    process->setProcessEnvironment(environment);
    if (++m_running == 1)
        emit busyChanged(true);
    auto output = std::make_shared<QByteArray>();
    auto errors = std::make_shared<QByteArray>();
    connect(process, &QProcess::readyReadStandardOutput, process, [process, output] { output->append(process->readAllStandardOutput()); });
    connect(process, &QProcess::readyReadStandardError, process, [process, errors] { errors->append(process->readAllStandardError()); });
    auto finish = [this, process, output, errors, done](int exitCode) {
        output->append(process->readAllStandardOutput());
        errors->append(process->readAllStandardError());
        process->disconnect();
        process->deleteLater();
        if (--m_running == 0)
            emit busyChanged(false);
        Result result;
        result.exitCode = exitCode;
        result.output = *output;
        result.errors = *errors;
        done(result);
    };
    connect(process, &QProcess::finished, this, [process, finish](int exitCode, QProcess::ExitStatus status) {
        finish(status == QProcess::NormalExit ? exitCode : -1);
    });
    connect(process, &QProcess::errorOccurred, this, [process, finish](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            finish(-1);
    });
    process->start(git, QStringList{QStringLiteral("-c"), QStringLiteral("color.ui=false"), QStringLiteral("-c"),
                                    QStringLiteral("core.quotepath=false")} + arguments);
    if (!input.isEmpty()) {
        process->write(input);
    }
    process->closeWriteChannel();
}

bool Runner::waitForAll(int timeoutMs)
{
    QElapsedTimer timer;
    timer.start();
    while (m_running > 0 && timer.elapsed() < timeoutMs)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    return m_running == 0;
}

} // namespace wplus::Git
