// The Git menu: reading git's output, and in a real repository the menu,
// the change bar against the last commit, commit, history, blame, compare, stage, discard,
// branches, push/fetch to a local "server". Skipped without git. Never uses the user's git
// configuration.
#include "TestUtil.h"

#include "app/AppSettings.h"
#include "app/ComparePage.h"
#include "app/Git.h"
#include "app/GitActions.h"
#include <wplus/GitConfigSafety.h>
#include "app/MainWindow.h"
#include "core/Document.h"
#include "editor/EditorView.h"

#include <QDialog>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QTabWidget>
#include <QMenuBar>
#include <QProcess>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using namespace wplus;

namespace {

using Kind = EditorView::VersionChange::Kind;

// Runs git synchronously for the test's own setup.
QByteArray git(const QString &folder, const QStringList &arguments)
{
    QProcess process;
    process.setWorkingDirectory(folder);
    process.start(Git::executable(), arguments);
    process.waitForFinished(20000);
    if (process.exitCode() != 0)
        qWarning("git %s: %s", qPrintable(arguments.join(' ')), process.readAllStandardError().constData());
    return process.readAllStandardOutput();
}

template <typename T>
T waitFor(std::function<void(std::function<void(const T &)>)> call)
{
    std::optional<T> out;
    call([&](const T &value) { out = value; });
    (void)QTest::qWaitFor([&] { return out.has_value(); }, 20000);
    return out.value_or(T{});
}

Git::Result waitResult(std::function<void(GitActions::Done)> call)
{
    return waitFor<Git::Result>([&](std::function<void(const Git::Result &)> done) { call(done); });
}

} // namespace

class TestGit : public QObject
{
    Q_OBJECT

    QTemporaryDir m_home;

private slots:
    void initTestCase()
    {
        // No system or user configuration: name, e-mail and the branch name come from here.
        qputenv("GIT_CONFIG_NOSYSTEM", "1");
        qputenv("GIT_CONFIG_GLOBAL", m_home.filePath("gitconfig").toUtf8());
        QFile config(m_home.filePath("gitconfig"));
        QVERIFY(config.open(QIODevice::WriteOnly));
        config.write("[user]\n\tname = Test\n\temail = test@example.invalid\n[init]\n\tdefaultBranch = main\n[commit]\n\tgpgsign = false\n");
    }

    void parsers()
    {
        static const char kStatus[] = " M a.json\0?? new.txt\0R  b.txt\0old.txt\0UU c.txt\0A  d.txt\0";
        const auto status = Git::parseStatus(QByteArray(kStatus, sizeof(kStatus) - 1));
        QCOMPARE(status.size(), size_t(5));
        QCOMPARE(status[0].path, QStringLiteral("a.json"));
        QVERIFY(!status[0].staged());
        QVERIFY(status[1].untracked());
        QCOMPARE(status[2].oldPath, QStringLiteral("old.txt"));
        QVERIFY(status[3].conflicted());
        QVERIFY(status[4].staged());

        static const char kLog[] = "abc\x1f" "ab\x1fJana M\xc3\xbcller\x1f" "2026-11-18T10:00:00+01:00\x1f" "Fix it\0"
                                   "\ndef\x1f" "de\x1f" "Ben\x1f" "2026-11-17T09:00:00+01:00\x1f" "Start\0";
        const auto log = Git::parseLog(QByteArray(kLog, sizeof(kLog) - 1));
        QCOMPARE(log.size(), size_t(2));
        QCOMPARE(log[0].author, QStringLiteral("Jana Müller"));
        QCOMPARE(log[0].date.date(), QDate(2026, 11, 18));
        QCOMPARE(log[1].subject, QStringLiteral("Start"));

        const QByteArray hash(40, 'a');
        const auto blame = Git::parseBlame(hash + " 1 1 2\nauthor Ann\nauthor-time 1700000000\nsummary First\nfilename x\n\tline one\n"
                                           + hash + " 2 2\n\tline two\n" + QByteArray(40, '0') + " 3 3 1\nauthor Not Committed Yet\n"
                                           "summary Version of x\nfilename x\n\tmine\n");
        QCOMPARE(blame.size(), size_t(3));
        QCOMPARE(blame[1].commit.author, QStringLiteral("Ann")); // the header comes only once per commit
        QCOMPARE(blame[1].line, qint64(1));
        QCOMPARE(blame[1].text, QByteArray("line two"));
        QVERIFY(blame[2].uncommitted());

        const auto branches = Git::parseBranches("*\x1frefs/heads/main\x1forigin/main\x1f" "ahead 1\n"
                                                 " \x1frefs/heads/feature\x1f\x1f\n"
                                                 " \x1frefs/remotes/origin/HEAD\x1f\x1f\n"
                                                 " \x1frefs/remotes/origin/main\x1f\x1f\n");
        QCOMPARE(branches.size(), size_t(3));
        QVERIFY(branches[0].current);
        QCOMPARE(branches[0].track, QStringLiteral("ahead 1"));
        QVERIFY(branches[2].remote);
        QCOMPARE(branches[2].name, QStringLiteral("origin/main"));

        // The web page of a remote, issue links.
        QCOMPARE(Git::webAddress("git@github.com:owner/repo.git"), QStringLiteral("https://github.com/owner/repo"));
        QCOMPARE(Git::webAddress("https://user@git.example.org/team/app.git\n"), QStringLiteral("https://git.example.org/team/app"));
        QCOMPARE(Git::webAddress("ssh://git@gitlab.example.org:22/group/app"), QStringLiteral("https://gitlab.example.org/group/app"));
        QVERIFY(Git::webAddress("/srv/server.git").isEmpty());
        const auto issues = Git::issueReferences("Fix login (#12), see PROJ-7 and #12 again; not a#3 or path/#4",
                                                 "https://github.com/o/r", "https://jira.example.com/browse/%1");
        QCOMPARE(issues.size(), size_t(2));
        QCOMPARE(issues[0].text, QStringLiteral("#12"));
        QCOMPARE(issues[0].url, QStringLiteral("https://github.com/o/r/issues/12"));
        QCOMPARE(issues[1].url, QStringLiteral("https://jira.example.com/browse/PROJ-7"));
        QVERIFY(Git::issueReferences("PROJ-7", {}, {}).front().url.isEmpty());
    }

    void inARepository()
    {
        if (Git::executable().isEmpty())
            QSKIP("git is not installed");
        QTemporaryDir dir;
        const QString repo = dir.filePath("repo");
        QDir().mkpath(repo + "/sub");
        git(repo, {"init", "-q"});
        const QByteArray original = "{\n  \"a\": 1,\n  \"b\": 2,\n  \"c\": 3,\n  \"d\": 4\n}\n";
        QFile file(repo + "/sub/data.json");
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(original);
        file.close();
        git(repo, {"add", "."});
        qputenv("GIT_AUTHOR_DATE", "2024-01-02T10:00:00"); // older than the next commits (the blame column's tint)
        git(repo, {"commit", "-q", "-m", "First"});
        qunsetenv("GIT_AUTHOR_DATE");
        // A "server" to push to.
        const QString server = dir.filePath("server.git");
        git(dir.path(), {"init", "-q", "--bare", server});
        git(repo, {"remote", "add", "origin", server});
        git(repo, {"push", "-q", "-u", "origin", "main"});

        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        MainWindow window(&settings);
        GitActions *gitActions = window.gitActions();
        QVERIFY(gitActions);
        // Outside a repository: no menu.
        window.openFiles({test::writeFile(dir, "outside.txt", "x\n")});
        QTest::qWait(200);
        QVERIFY(!gitActions->menu()->menuAction()->isVisible());
        // In it: the menu, the repository's root.
        window.openFiles({repo + "/sub/data.json"});
        EditorView *view = window.currentEditor();
        QTRY_VERIFY(gitActions->menu()->menuAction()->isVisible());
        QCOMPARE(QFileInfo(gitActions->currentRoot()), QFileInfo(repo));

        // The change bar: a line added, one changed, one deleted.
        Document *document = view->document();
        const auto offsetOf = [&](const QByteArray &text) { return qint64(document->read(0, document->size()).indexOf(text)); };
        document->replace(offsetOf("  \"b\": 2"), 8, "  \"b\": 20");     // line 2 changed
        document->replace(offsetOf("  \"d\": 4\n"), 0, "  \"x\": 9,\n"); // a new line 4 (0-based)
        const qint64 c = offsetOf("  \"c\": 3,\n");
        document->replace(c, 10, "");                                      // "c" deleted
        // b changed and c replaced by x: two changed lines next to each other.
        QTRY_COMPARE(view->versionChanges(), (std::vector<EditorView::VersionChange>{{Kind::Modified, 2, 2}}));
        QVERIFY(view->changeBarColor(2).isValid());
        QVERIFY(!view->changeBarColor(0).isValid());

        // Only added, only deleted.
        const QByteArray edited = document->read(0, document->size());
        document->replace(0, 0, "// new\n");
        QTRY_COMPARE(view->versionChanges(), (std::vector<EditorView::VersionChange>{{Kind::Added, 0, 1}, {Kind::Modified, 3, 2}}));
        document->replace(0, 7, "");
        QCOMPARE(document->read(0, document->size()), edited);

        // Commit: the change bar is empty again, the history has two commits.
        QString error;
        QVERIFY(document->save(&error));
        const Git::Result committed = waitResult([&](GitActions::Done done) {
            gitActions->commit({"sub/data.json"}, "Second\n\nwith a body", false, done);
        });
        QVERIFY2(committed.ok(), qPrintable(committed.message()));
        QTRY_VERIFY(view->versionChanges().empty());
        // A line deleted: a red wedge, no colored line.
        document->replace(offsetOf("  \"a\": 1,\n"), 10, "");
        QTRY_COMPARE(view->versionChanges(), (std::vector<EditorView::VersionChange>{{Kind::Deleted, 1, 0}}));
        bool above = false;
        view->changeBarColor(1, &above);
        QVERIFY(above);
        document->replace(offsetOf("  \"b\""), 0, "  \"a\": 1,\n");
        QTRY_VERIFY(view->versionChanges().empty());
        const auto commits = waitFor<std::vector<Git::Commit>>([&](auto done) { gitActions->history(document->filePath(), done); });
        QCOMPARE(commits.size(), size_t(2));
        QCOMPARE(commits.front().subject, QStringLiteral("Second"));

        // Blame: every line with its commit.
        const auto blame = waitFor<std::vector<Git::BlameLine>>([&](auto done) { gitActions->blame(document->filePath(), done); });
        QCOMPARE(qint64(blame.size()), document->lineCount() - 1); // the empty last line is no line for git
        QCOMPARE(blame[2].commit.subject, QStringLiteral("Second"));
        QCOMPARE(blame[1].commit.subject, QStringLiteral("First"));

        // Over a line number: who changed it, when, the commit, the whole message.
        QTRY_VERIFY(view->gutterToolTipAt(2).contains("Second")); // loads blame and the message first
        QTRY_VERIFY(view->gutterToolTipAt(2).contains("with a body"));
        QVERIFY(view->gutterToolTipAt(2).contains("Test"));
        QVERIFY(view->gutterToolTipAt(1).contains("First"));
        document->replace(offsetOf("  \"a\": 1"), 0, "  \"new\": 0,\n"); // not saved, not committed
        QTRY_VERIFY(view->gutterToolTipAt(1).contains("Not committed"));
        QTRY_VERIFY(view->gutterToolTipAt(2).contains("First")); // the line below moved down
        document->replace(offsetOf("  \"new\": 0,\n"), 12, "");

        // The blame column: date and author per line, changed lines empty, a click
        // shows the commit in the history window.
        window.gitActions()->setCurrent(view);
        QAction *annotate = window.findChild<QAction *>("gitAnnotate");
        QTRY_VERIFY(annotate->isEnabled());
        QVERIFY(view->annotationArea().isEmpty());
        const int gutterBefore = view->gutterWidth();
        annotate->trigger();
        QVERIFY(annotate->isChecked());
        QTRY_COMPARE(qint64(view->lineAnnotations().size()), document->lineCount());
        QTRY_COMPARE(view->lineAnnotations()[2].key, blame[2].commit.hash);
        QVERIFY(view->gutterWidth() > gutterBefore);
        QVERIFY(!view->annotationArea().isEmpty());
        QVERIFY(view->lineAnnotations()[2].text.contains("Test"));
        QCOMPARE(view->lineAnnotations()[2].key, blame[2].commit.hash);
        QCOMPARE(view->lineAnnotations()[1].key, blame[1].commit.hash);
        QVERIFY(view->lineAnnotations()[2].age > view->lineAnnotations()[1].age); // "Second" is newer
        document->replace(offsetOf("  \"a\": 1"), 0, "  \"new\": 0,\n");
        QTRY_VERIFY(view->lineAnnotations()[1].key.isEmpty()); // not committed
        QTRY_COMPARE(view->lineAnnotations()[2].key, blame[1].commit.hash); // moved down with its line
        document->replace(offsetOf("  \"new\": 0,\n"), 12, "");
        QTRY_COMPARE(view->lineAnnotations()[2].key, blame[2].commit.hash);
        {
            QMenu menu;
            view->fillContextMenu(&menu, 0);
            QVERIFY(menu.actions().contains(annotate));
        }
        const QPoint cell = view->annotationArea().topLeft() + QPoint(4, 2 * view->lineHeight() + view->lineHeight() / 2);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, cell);
        QDialog *shown = nullptr;
        QTRY_VERIFY((shown = window.findChild<QDialog *>("gitHistoryDialog")));
        QTRY_VERIFY(shown->findChild<QLabel *>("gitHistoryDetails")->text().contains("with a body"));
        shown->close();
        delete shown;
        annotate->trigger();
        QVERIFY(view->lineAnnotations().empty());
        QCOMPARE(view->gutterWidth(), gutterBefore);

        // The history window: details and a preview of the selected version; what a commit
        // changed side by side.
        window.gitActions()->setCurrent(view);
        window.findChild<QAction *>("gitHistory")->trigger();
        QDialog *historyDialog = nullptr;
        QTRY_VERIFY((historyDialog = window.findChild<QDialog *>("gitHistoryDialog")));
        QTRY_VERIFY(historyDialog->findChild<QLabel *>("gitHistoryDetails")->text().contains("with a body"));
        EditorView *preview = nullptr;
        QTRY_VERIFY((preview = historyDialog->findChild<EditorView *>("gitHistoryPreview")));
        QVERIFY(preview->document()->isReadOnly());
        QVERIFY(preview->document()->read(0, preview->document()->size()).contains("\"b\": 20"));
        QCOMPARE(preview->versionChanges(), (std::vector<EditorView::VersionChange>{{Kind::Modified, 2, 2}})); // what "Second" changed
        const int before = window.findChild<QTabWidget *>()->count();
        historyDialog->findChild<QPushButton *>("gitComparePrevious")->click();
        QTRY_VERIFY(window.findChild<QTabWidget *>()->count() > before);
        historyDialog->close();
        // Back to the document.
        window.openFiles({repo + "/sub/data.json"});

        // Compare with the first commit: a compare tab with the old version on the left.
        const int tabs = window.findChild<QTabWidget *>()->count();
        gitActions->compareWithRevision(view, commits.back().hash);
        QTRY_VERIFY(window.findChild<ComparePage *>());
        QTRY_VERIFY(window.findChild<QTabWidget *>()->count() > tabs);

        // Discard: an unsaved change and the file go back to the last commit.
        document->replace(0, 0, "garbage");
        QVERIFY(document->save(&error));
        document->replace(0, 0, "more");
        const Git::Result discarded = waitResult([&](GitActions::Done done) { gitActions->discard(document->filePath(), done); });
        QVERIFY2(discarded.ok(), qPrintable(discarded.message()));
        QCOMPARE(document->read(0, document->size()), QByteArray("{\n  \"a\": 1,\n  \"b\": 20,\n  \"d\": 4\n}\n").replace("\"d\": 4", "\"x\": 9,\n  \"d\": 4"));
        QVERIFY(!document->isModified());

        // Stage and unstage.
        document->replace(0, 0, "\n");
        QVERIFY(document->save(&error));
        QVERIFY(waitResult([&](GitActions::Done done) { gitActions->stage(document->filePath(), true, done); }).ok());
        auto status = waitFor<std::vector<Git::StatusEntry>>([&](auto done) { gitActions->status(done); });
        QCOMPARE(status.size(), size_t(1));
        QVERIFY(status.front().staged());
        QVERIFY(waitResult([&](GitActions::Done done) { gitActions->stage(document->filePath(), false, done); }).ok());
        status = waitFor<std::vector<Git::StatusEntry>>([&](auto done) { gitActions->status(done); });
        QVERIFY(!status.front().staged());

        // Push to the server, fetch from it.
        QVERIFY(waitResult([&](GitActions::Done done) { gitActions->commit({"sub/data.json"}, "Third", false, done); }).ok());
        const Git::Result pushed = waitResult([&](GitActions::Done done) { gitActions->remote("push", done); });
        QVERIFY2(pushed.ok(), qPrintable(pushed.message()));
        QCOMPARE(git(server, {"log", "-1", "--format=%s"}).trimmed(), QByteArray("Third"));
        QVERIFY(waitResult([&](GitActions::Done done) { gitActions->remote("fetch", done); }).ok());

        // Branches: a new one, then back; the document follows the file.
        QVERIFY(waitResult([&](GitActions::Done done) { gitActions->switchBranch("feature", true, done); }).ok());
        auto branches = waitFor<std::vector<Git::Branch>>([&](auto done) { gitActions->branches(done); });
        QVERIFY(std::any_of(branches.begin(), branches.end(), [](const Git::Branch &b) { return b.name == "feature" && b.current; }));
        document->replace(0, 0, "feature\n");
        QVERIFY(document->save(&error));
        QVERIFY(waitResult([&](GitActions::Done done) { gitActions->commit({"sub/data.json"}, "On feature", false, done); }).ok());
        QVERIFY(waitResult([&](GitActions::Done done) { gitActions->switchBranch("main", false, done); }).ok());
        QTRY_VERIFY(!document->read(0, document->size()).startsWith("feature")); // reloaded from disk
        QVERIFY(gitActions->runner()->waitForAll(5000));
    }

    // Both switched off in the preferences: no menu, no marks.
    void switchedOff()
    {
        if (Git::executable().isEmpty())
            QSKIP("git is not installed");
        QTemporaryDir dir;
        git(dir.path(), {"init", "-q"});
        const QString path = test::writeFile(dir, "a.txt", "one\n");
        git(dir.path(), {"add", "."});
        git(dir.path(), {"commit", "-q", "-m", "x"});
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.gitEnabled = false;
        values.gitChangeBar = false;
        settings.setValues(values);
        MainWindow window(&settings);
        window.openFiles({path});
        window.currentEditor()->document()->replace(0, 0, "zero\n");
        QTest::qWait(600);
        QVERIFY(!window.gitActions()->menu()->menuAction()->isVisible());
        QVERIFY(window.currentEditor()->versionChanges().empty());
    }

    // Which entries of `git config --show-scope` would start programs.
    void unsafeConfigEntries()
    {
        const QByteArray output = "local\tcore.fsmonitor true\n"
                                  "global\tfilter.lfs.clean git-lfs clean -- %f\n"
                                  "local\tfilter.evil.clean sh -c x\n"
                                  "worktree\tdiff.pdf.textconv pdftotext\n"
                                  "command\tcore.fsmonitor run-this\n"
                                  "core.fsmonitor ./hook\n"; // --local of an older git: no scope
        QCOMPARE(unsafeGitConfigKeys(output), (QStringList{"filter.evil.clean", "diff.pdf.textconv", "core.fsmonitor"}));
        QVERIFY(unsafeGitConfigKeys("").isEmpty());
    }

    // A repository from elsewhere whose .git/config names a program for core.fsmonitor: git starts
    // it for `status`, which w+ runs by itself. Protected, nothing runs there.
    void repositoryConfigurationStartsNothing()
    {
        if (Git::executable().isEmpty())
            QSKIP("git is not installed");
        QTemporaryDir dir;
        git(dir.path(), {"init", "-q"});
        test::writeFile(dir, "a.txt", "one\n");
        git(dir.path(), {"config", "core.fsmonitor", "echo x > fsmonitor-ran"});
        const QString marker = dir.filePath("fsmonitor-ran");
        const auto status = [&](Git::Runner &runner) {
            std::optional<Git::Result> out;
            runner.run(dir.path(), {"status", "--porcelain"}, [&](const Git::Result &result) { out = result; });
            (void)QTest::qWaitFor([&] { return out.has_value(); }, 20000);
            return out.value_or(Git::Result{});
        };

        Git::Runner runner;
        QVERIFY(runner.isProtected());
        QSignalSpy blocked(&runner, &Git::Runner::blocked);
        const Git::Result refused = status(runner);
        QVERIFY(!refused.ok());
        QVERIFY2(refused.message().contains("core.fsmonitor"), qPrintable(refused.message()));
        QCOMPARE(blocked.count(), 1);
        QVERIFY(!QFileInfo::exists(marker));
        status(runner); // checked once: no second signal
        QCOMPARE(blocked.count(), 1);

        // Switched off: as before, git starts the program (what the protection is about).
        runner.setProtected(false);
        status(runner);
        QVERIFY(QFileInfo::exists(marker));

        // A clean repository runs normally under protection.
        QTemporaryDir clean;
        git(clean.path(), {"init", "-q"});
        Git::Runner protectedRunner;
        std::optional<Git::Result> out;
        protectedRunner.run(clean.path(), {"status", "--porcelain"}, [&](const Git::Result &result) { out = result; });
        QTRY_VERIFY(out.has_value());
        QVERIFY2(out->ok(), qPrintable(out->message()));
    }
};

QTEST_MAIN(TestGit)
#include "tst_git.moc"
