#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QObject>
#include <QString>
#include <QStringList>

#include <functional>
#include <vector>

namespace wplus {

// Git through the installed `git` program: finding it and the repository of a
// file, running commands without blocking, and reading their output. No Git library.
namespace Git {

// The git program (PATH, and on Windows the usual install folders), empty if there is none.
// Looked up once; call it off the GUI thread the first time (findExecutable walks PATH).
QString executable();
void setExecutableForTests(const QString &path); // "" again: look it up

// The top folder of the repository that holds `filePath` (a folder with `.git`, a folder or a
// file for worktrees and submodules), or empty. Only looks at the file system.
QString repositoryRoot(const QString &filePath);

struct Result
{
    int exitCode = -1; // -1: git could not be started or was stopped
    QByteArray output;
    QByteArray errors;
    bool ok() const { return exitCode == 0; }
    // The message to show for a failure: git's own text, or why it did not run.
    QString message() const;
};

// One file of `git status --porcelain=v1 -z`.
struct StatusEntry
{
    QString path;     // relative to the repository root, '/' separated
    QString oldPath;  // renames: where it came from
    char index = ' '; // X: the staged state (M A D R C U ?)
    char worktree = ' '; // Y: the state in the working folder
    bool untracked() const { return index == '?'; }
    bool conflicted() const;
    bool staged() const { return index != ' ' && index != '?'; }
};
std::vector<StatusEntry> parseStatus(const QByteArray &porcelainZ);

struct Commit
{
    QString hash;
    QString shortHash;
    QString author;
    QString email;
    QDateTime date;
    QString subject;
};
// The log format used by w+: `--format=` + kLogFormat, records separated by NUL.
inline constexpr char kLogFormat[] = "%H%x1f%h%x1f%an%x1f%aI%x1f%s%x00";
std::vector<Commit> parseLog(const QByteArray &output);

// One line of `git blame --porcelain`.
struct BlameLine
{
    Commit commit;
    qint64 line = 0; // 0-based in the current file
    QByteArray text;
    bool uncommitted() const; // the hash is all zeros
};
std::vector<BlameLine> parseBlame(const QByteArray &porcelain);

struct Branch
{
    QString name;
    bool current = false;
    bool remote = false;
    QString upstream; // e.g. origin/main
    QString track;    // e.g. "ahead 2, behind 1"
};
// `git for-each-ref` with kBranchFormat over refs/heads and refs/remotes.
inline constexpr char kBranchFormat[] = "%(HEAD)%1f%(refname)%1f%(upstream:short)%1f%(upstream:track,nobracket)";
std::vector<Branch> parseBranches(const QByteArray &output);

// The web page of a repository from its remote address ("git@github.com:o/r.git",
// "https://host/o/r.git", "ssh://git@host:22/o/r"), or empty.
QString webAddress(const QString &remote);

// Issue references in a commit message: "#123" and keys like "ABC-123", each once, in order.
struct IssueReference
{
    QString text; // as written: "#123", "ABC-123"
    QString url;  // empty when unknown
};
// `web`: the repository's web page (GitHub, GitLab, Gitea/Gogs: <web>/issues/<n>);
// `keyUrl`: an address with %1 for keys like ABC-123 (e.g. Jira), may be empty.
std::vector<IssueReference> issueReferences(const QString &message, const QString &web, const QString &keyUrl);

// Runs git commands in a repository without blocking: each call starts a process and calls back
// on the GUI thread. Output is read as it comes; LC_ALL=C for parseable text, no terminal
// prompts (credentials come from git's credential manager).
class Runner : public QObject
{
    Q_OBJECT

public:
    explicit Runner(QObject *parent = nullptr);
    ~Runner() override;

    using Done = std::function<void(const Result &)>;
    void run(const QString &root, const QStringList &arguments, Done done, const QByteArray &input = {});
    // Waits for all running commands (tests, closing the window).
    bool waitForAll(int timeoutMs);
    int running() const { return m_running; }

signals:
    void busyChanged(bool busy);

private:
    int m_running = 0;
};

} // namespace Git

} // namespace wplus
