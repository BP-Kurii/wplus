// Back/forward through the jump history: the history itself, and in the window
// (far moves and tab switches are jumps, edits move the places, compare tabs keep Alt+Left/Right).

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/ComparePage.h"
#include "app/DocumentTabs.h"
#include "app/JumpHistory.h"
#include "app/MainWindow.h"
#include "editor/EditorView.h"

#include <QAction>
#include <QMenu>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using namespace wplus;

class TestJumpHistory : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;

    QAction *action(const char *name) const { return m_window->findChild<QAction *>(QLatin1String(name)); }
    EditorView *open(const char *name, const QByteArray &text)
    {
        m_window->openFiles({test::writeFile(*m_dir, name, text)});
        return m_window->currentEditor();
    }
    static QByteArray lines(int count)
    {
        QByteArray text;
        for (int i = 0; i < count; ++i)
            text += "line " + QByteArray::number(i) + '\n'; // "line 0\n" ... 7 or 8 bytes
        return text;
    }
    static qint64 startOf(EditorView *view, qint64 line) { return view->document()->lineStart(line); }

private slots:
    void init()
    {
        m_dir = std::make_unique<QTemporaryDir>();
        m_settings = std::make_unique<AppSettings>(
            std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
        m_window = std::make_unique<MainWindow>(m_settings.get());
    }
    void cleanup()
    {
        m_window.reset();
        m_settings.reset();
        m_dir.reset();
    }

    void history()
    {
        JumpHistory h;
        QVERIFY(!h.canGoBack());
        h.push({"a", 10});
        h.push({"a", 10}); // the same place once
        h.push({"b", 0});
        QCOMPARE(int(h.backEntries().size()), 2);
        QCOMPARE(h.back({"b", 50}), std::optional<JumpPosition>({"b", 0}));
        QCOMPARE(h.back({"b", 0}), std::optional<JumpPosition>({"a", 10}));
        QVERIFY(!h.canGoBack());
        QCOMPARE(h.forward({"a", 10}), std::optional<JumpPosition>({"b", 0}));
        QCOMPARE(h.forward({"b", 0}), std::optional<JumpPosition>({"b", 50}));
        QVERIFY(!h.canGoForward());
        // A new jump clears Forward.
        h.back({"b", 50});
        h.push({"c", 1});
        QVERIFY(!h.canGoForward());
        // Edits move the places of their tab; removed text moves them to its start.
        JumpHistory e;
        e.push({"a", 100});
        e.push({"a", 20});
        e.push({"b", 100});
        e.edited("a", 10, 0, 5);   // 5 bytes inserted at 10
        e.edited("a", 90, 30, 0);  // 105 lies in the removed part
        QCOMPARE(e.backEntries()[0], (JumpPosition{"a", 90}));
        QCOMPARE(e.backEntries()[1], (JumpPosition{"a", 25}));
        QCOMPARE(e.backEntries()[2], (JumpPosition{"b", 100}));
        e.removeTab("b");
        QCOMPARE(int(e.backEntries().size()), 2);
        // At most kMaxEntries.
        JumpHistory many;
        for (int i = 0; i < JumpHistory::kMaxEntries + 10; ++i)
            many.push({"a", i});
        QCOMPARE(int(many.backEntries().size()), JumpHistory::kMaxEntries);
        QCOMPARE(many.backEntries().front().offset, qint64(10));
    }

    void farMovesAndTabsAreJumps()
    {
        EditorView *a = open("a.txt", lines(200));
        a->setSelection(0, 0);
        QVERIFY(!action("navigateBack")->isEnabled());
        a->setSelection(startOf(a, 5), startOf(a, 5)); // a few lines: no jump
        QVERIFY(!action("navigateBack")->isEnabled());
        a->setSelection(startOf(a, 100), startOf(a, 100));
        QVERIFY(action("navigateBack")->isEnabled());
        QCOMPARE(action("navigateBack")->shortcut(), QKeySequence(Qt::ALT | Qt::Key_Left));

        EditorView *b = open("b.txt", "other\n"); // another tab: a jump from a.txt line 100
        QVERIFY(b != a);
        action("navigateBack")->trigger();
        QCOMPARE(m_window->currentEditor(), a);
        QCOMPARE(a->caretPosition(), startOf(a, 100));
        action("navigateBack")->trigger();
        QCOMPARE(a->caretPosition(), startOf(a, 5));
        QVERIFY(!action("navigateBack")->isEnabled());
        action("navigateForward")->trigger();
        QCOMPARE(a->caretPosition(), startOf(a, 100));
        action("navigateForward")->trigger();
        QCOMPARE(m_window->currentEditor(), b);
        QVERIFY(!action("navigateForward")->isEnabled());
    }

    void placesFollowEdits()
    {
        EditorView *a = open("a.txt", lines(200));
        a->setSelection(startOf(a, 50), startOf(a, 50));
        const qint64 before = a->caretPosition();
        a->setSelection(startOf(a, 150), startOf(a, 150));
        a->document()->insert(0, "inserted\n"); // 9 bytes before both places
        action("navigateBack")->trigger();
        QCOMPARE(a->caretPosition(), before + 9);
    }

    void closedTabsAreSkipped()
    {
        EditorView *a = open("a.txt", lines(50));
        a->setSelection(startOf(a, 20), startOf(a, 20));
        open("b.txt", "b\n");
        EditorView *c = open("c.txt", "c\n"); // history: a:20, b:0
        auto *tabs = m_window->findChild<DocumentTabs *>();
        emit tabs->tabCloseRequested(1); // b.txt
        QCOMPARE(m_window->currentEditor(), c);
        // Back skips the closed tab.
        action("navigateBack")->trigger();
        QCOMPARE(m_window->currentEditor(), a);
        QCOMPARE(a->caretPosition(), startOf(a, 20));
    }

    // In compare tabs Alt+Left/Right copy; the history's commands are off there.
    void compareTabsKeepTheirKeys()
    {
        EditorView *left = open("left.txt", lines(100));
        left->setSelection(startOf(left, 60), startOf(left, 60));
        open("right.txt", "a\nc\n");
        QVERIFY(action("navigateBack")->isEnabled());
        m_window->findChild<DocumentTabs *>()->setCurrentIndex(0);
        auto *compareWith = m_window->findChild<QMenu *>("compareWithMenu");
        emit compareWith->aboutToShow();
        compareWith->findChild<QAction *>("compareWithTab:1")->trigger();
        auto *page = qobject_cast<ComparePage *>(m_window->findChild<DocumentTabs *>()->currentWidget());
        QVERIFY(page);
        QVERIFY(!action("navigateBack")->isEnabled());
        QVERIFY(!action("navigateForward")->isEnabled());
        QVERIFY(action("copyToLeft")->isEnabled());
    }

    // The real keys: Qt runs a shortcut only if exactly one enabled command has it.
    void altLeftReachesTheEnabledCommand()
    {
        m_window->show();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        EditorView *a = open("a.txt", lines(100));
        a->setSelection(0, 0);
        a->setSelection(startOf(a, 80), startOf(a, 80));
        a->setFocus();
        QSignalSpy copied(action("copyToLeft"), &QAction::triggered);
        QTest::keyClick(a, Qt::Key_Left, Qt::AltModifier);
        QCOMPARE(a->caretPosition(), qint64(0));
        QCOMPARE(copied.count(), 0);
        QTest::keyClick(a, Qt::Key_Right, Qt::AltModifier);
        QCOMPARE(a->caretPosition(), startOf(a, 80));
    }
};

QTEST_MAIN(TestJumpHistory)
#include "tst_jumphistory.moc"
