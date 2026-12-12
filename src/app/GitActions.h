#pragma once

#include "Git.h"

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QTemporaryDir>

#include <memory>

class QAction;
class QMenu;
class QMenuBar;
class QTimer;

namespace wplus {

class Document;
struct TextEncoding;
class EditorView;
class MainWindow;

// The Git menu: only there when the current document lies in a repository
// and git is installed. Repository: status, commit, pull, fetch, push, switch branch. The
// current file: compare with the last commit, history, blame, stage, unstage, discard. The
// change bar of documents in a repository shows the changes against the last commit.
// Everything runs `git` without blocking; repositories are looked up when a document becomes
// active, never at the start.
class GitActions : public QObject
{
    Q_OBJECT

public:
    GitActions(MainWindow *window, QMenuBar *menuBar, QAction *before);
    ~GitActions() override;

    struct Options
    {
        bool enabled = true;   // the menu
        bool changeBar = true; // changes against the last commit
        bool blame = true;     // who changed a line, over its number
        QString issueUrl;      // for keys like ABC-123: an address with %1 (e.g. Jira)
        bool protect = true;   // no git where the repository's own configuration would start programs
    };
    void setOptions(const Options &options);

    // The window's current editor changed (nullptr: none).
    void setCurrent(EditorView *view);
    // A new editor: its change bar follows the repository.
    void addView(EditorView *view);

    QMenu *menu() const { return m_menu; }
    // Git > Show Annotations: the blame column of the current document, also in the
    // editor's context menu.
    QAction *annotateAction() const { return m_annotate; }
    QString currentRoot() const { return m_root; } // the current document's repository, or empty
    Git::Runner *runner() const { return m_runner; }

    // The commands without their dialogs (tests); `done` gets the result.
    using Done = std::function<void(const Git::Result &)>;
    void commit(const QStringList &paths, const QString &text, bool amend, Done done = {});
    void status(std::function<void(const std::vector<Git::StatusEntry> &)> done);
    void history(const QString &filePath, std::function<void(const std::vector<Git::Commit> &)> done);
    void blame(const QString &filePath, std::function<void(const std::vector<Git::BlameLine> &)> done);
    void branches(std::function<void(const std::vector<Git::Branch> &)> done);
    void switchBranch(const QString &name, bool create, Done done = {});
    void stage(const QString &filePath, bool stage, Done done = {});
    void discard(const QString &filePath, Done done = {});
    void remote(const QString &command, Done done = {}); // "pull", "fetch" or "push"
    // Opens a compare tab: `revision` (e.g. "HEAD" or a hash) of the current document's file
    // on the left, the document on the right.
    void compareWithRevision(EditorView *view, const QString &revision);
    // Opens a compare tab of two versions of a file (e.g. "<hash>^" and "<hash>": what a commit
    // changed).
    void compareRevisions(const QString &filePath, const QString &left, const QString &right);
    // Opens a version of the file as a read-only tab.
    void openRevision(const QString &filePath, const QString &revision);
    // A version as a read-only document (in a file of the same name, so its format is found);
    // nullptr if it cannot be read. The caller owns it.
    Document *versionDocument(const QString &filePath, const QString &revision, const QByteArray &bytes, TextEncoding encoding);
    // Reads the file of a version as it is in memory for `encoding`-documents (nullopt: not there).
    void readRevision(const QString &filePath, const QString &revision, std::function<void(std::optional<QByteArray>)> done);

    // Computes the change bar of the current view's document again now (tests).
    void refreshChangeBars();
    // The tooltip over a line number: who changed the line last, when, the commit and
    // its message with issue links. Empty while nothing is known (it is then being loaded).
    QString blameToolTip(EditorView *view, qint64 line);

signals:
    void message(const QString &text);

private:
    struct Tracked; // a document in a repository with its version of the last commit
    void lookUp(EditorView *view);
    void updateMenu();
    void runIn(const QString &root, const QStringList &arguments, Done done, const QByteArray &input = {},
               const QString &progress = {});
    void afterChange(const QString &root, bool filesChanged); // HEAD or files changed by git
    void scheduleDiff(Document *document);
    void computeDiff(Document *document);
    void loadHead(Document *document);
    void loadBlame(const std::shared_ptr<Tracked> &tracked, Document *document);
    void updateAnnotations(Document *document); // the blame column of its views
    void showError(const QString &title, const Git::Result &result);
    bool saveDocumentsIn(const QString &root, const QString &title);
    QString relative(const QString &root, const QString &filePath) const;
    QString rootOf(const QString &filePath); // the repository of a file (cached)
    // Dialogs
    void showStatus();
    void showCommit();
    void showBranches();
    void showHistory(const QString &select = {}); // select: a commit to show first
    void showBlame();

    MainWindow *m_window;
    QMenu *m_menu;
    Git::Runner *m_runner;
    Options m_options;
    QHash<QString, QString> m_messages; // commit hash -> full message ("" while loading)
    QHash<QString, QString> m_webOf;    // repository root -> web address (from origin)
    QPointer<EditorView> m_current;
    QString m_root;
    QHash<QString, QString> m_rootOfFolder; // folder -> repository root ("" none), looked up once
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
    QHash<Document *, std::shared_ptr<Tracked>> m_tracked;
    QList<QPointer<EditorView>> m_views;
    std::unique_ptr<QTemporaryDir> m_versions; // files of old versions for compare tabs
    QAction *m_status = nullptr, *m_commit = nullptr, *m_pull = nullptr, *m_fetch = nullptr, *m_push = nullptr,
            *m_branch = nullptr, *m_compare = nullptr, *m_history = nullptr, *m_blame = nullptr,
            *m_stage = nullptr, *m_unstage = nullptr, *m_discard = nullptr, *m_annotate = nullptr;
};

} // namespace wplus
