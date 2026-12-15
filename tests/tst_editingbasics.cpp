// Basic editor commands of the window that every text editor has: overwrite mode (Insert),
// Reopen Closed Tab, Rename, Insert Date and Time, Full Screen, words and characters in the
// status bar, Tab/Shift+Tab on lines and the line numbers selecting lines.

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/MainWindow.h"
#include "core/Document.h"
#include "editor/EditorView.h"

#include <QAction>
#include <QApplication>
#include <QInputDialog>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QSettings>
#include <QStatusBar>
#include <QTimer>
#include <QtTest>

using namespace wplus;

class TestEditingBasics : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;

    EditorView *open(const QByteArray &text, const QString &name = QStringLiteral("a.txt"))
    {
        m_window->openFiles({test::writeFile(*m_dir, name, text)});
        return m_window->currentEditor();
    }
    QAction *action(const char *name) const
    {
        auto *found = m_window->findChild<QAction *>(QLatin1String(name));
        if (!found)
            qFatal("action %s not found", name);
        return found;
    }
    QString label(const char *name) const { return m_window->statusBar()->findChild<QLabel *>(QLatin1String(name))->text(); }

private slots:
    void init()
    {
        m_dir = std::make_unique<QTemporaryDir>();
        m_settings = std::make_unique<AppSettings>(std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
        m_window = std::make_unique<MainWindow>(m_settings.get());
        m_window->resize(900, 500);
        m_window->show();
        QVERIFY(QTest::qWaitForWindowExposed(m_window.get()));
    }
    void cleanup()
    {
        m_window.reset();
        m_settings.reset();
        m_dir.reset();
    }

    // The View menu fits on a screen (user 2026-12-08): every panel in View > Tool Windows, the
    // editor's parts in View > Show, labels and structures in their own sub-menu; the settings
    // profiles moved into the preferences.
    void viewMenuIsShortAndOrdered()
    {
        QMenu *tools = m_window->findChild<QMenu *>(QStringLiteral("toolWindowsMenu"));
        QVERIFY(tools);
        for (const char *id : {"outline", "folderTree", "folderComparison", "spellingIssues", "syntaxIssues", "logFilter",
                               "logStatistics", "toggleInspector", "stringsPanel", "disassemblyPanel", "histogramPanel",
                               "patchesPanel", "characterTable", "clipboardHistory", "calculator"})
            QVERIFY2(tools->actions().contains(action(id)), id);
        // The data inspector with the other hex view panels.
        const QList<QAction *> order = tools->actions();
        QCOMPARE(order.indexOf(action("toggleInspector")) + 1, order.indexOf(action("stringsPanel")));
        QMenu *show = m_window->findChild<QMenu *>(QStringLiteral("showMenu"));
        QVERIFY(show && show->actions().contains(action("toggleLineNumbers")) && show->actions().contains(action("toggleMinimap")));
        QMenu *labels = m_window->findChild<QMenu *>(QStringLiteral("labelsMenu"));
        QVERIFY(labels && labels->actions().contains(action("loadLabels")) && labels->actions().contains(action("applyStructure")));
        QVERIFY(!m_window->findChild<QAction *>(QStringLiteral("settingsProfiles")));
        // The View menu itself: no panel directly in it, and short enough for a 1080p screen.
        QMenu *view = nullptr;
        for (QAction *top : m_window->menuBar()->actions())
            if (top->menu() && top->menu()->actions().contains(tools->menuAction()))
                view = top->menu();
        QVERIFY(view);
        QVERIFY(!view->actions().contains(action("outline")));
        QVERIFY(!view->actions().contains(action("toggleInspector")));
        const QList<QAction *> top = view->actions();
        const auto entries = std::count_if(top.begin(), top.end(), [](QAction *a) { return !a->isSeparator(); });
        QVERIFY2(entries <= 22, qPrintable(QString::number(entries)));
        // The formatted view (rendered Markdown) or the raw text: a view mode of its own, not part of
        // Word Wrap, with a shortcut (user 2026-12-15).
        QVERIFY(top.contains(action("toggleAutoFormat")));
        QCOMPARE(action("toggleAutoFormat")->shortcut(), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_M));
        for (QAction *entry : top)
            if (entry->menu() && entry->menu()->actions().contains(action("wrapOff")))
                QVERIFY(!entry->menu()->actions().contains(action("toggleAutoFormat")));
    }

    // Insert switches every editor of the window; the status bar says which mode is on.
    void overwriteModeForTheWholeWindow()
    {
        EditorView *first = open("abc");
        EditorView *second = open("xyz", QStringLiteral("b.txt"));
        QCOMPARE(label("editModeLabel"), MainWindow::tr("INS"));
        QTest::keyClick(second, Qt::Key_Insert);
        QVERIFY(second->overwriteMode());
        QVERIFY(first->overwriteMode());
        QCOMPARE(label("editModeLabel"), MainWindow::tr("OVR"));
        QTest::keyClicks(second, QStringLiteral("Q"));
        QCOMPARE(second->document()->read(0, 3), QByteArray("Qyz"));
    }

    void reopenClosedTab()
    {
        QVERIFY(!action("reopenClosedTab")->isEnabled());
        EditorView *view = open("one\ntwo\nthree");
        const QString path = view->document()->filePath();
        view->setSelection(6, 6);
        action("close")->trigger();
        QVERIFY(!m_window->currentEditor() || m_window->currentEditor()->document()->filePath() != path);
        QVERIFY(action("reopenClosedTab")->isEnabled());
        QCOMPARE(action("reopenClosedTab")->shortcut(), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_T));
        action("reopenClosedTab")->trigger();
        QCOMPARE(m_window->currentEditor()->document()->filePath(), path);
        QCOMPARE(m_window->currentEditor()->caretPosition(), 6);
        QVERIFY(!action("reopenClosedTab")->isEnabled());
    }

    // Rename (tab menu): the file on disk, unsaved changes stay unsaved.
    void renameKeepsChanges()
    {
        EditorView *view = open("text", QStringLiteral("old.txt"));
        QTest::keyClicks(view, QStringLiteral("new "));
        QTimer::singleShot(0, this, [] {
            auto *dialog = qobject_cast<QInputDialog *>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            dialog->setTextValue(QStringLiteral("renamed.md"));
            dialog->accept();
        });
        QMetaObject::invokeMethod(m_window.get(), "renameTab", Q_ARG(int, 0));
        QCOMPARE(QFileInfo(view->document()->filePath()).fileName(), QStringLiteral("renamed.md"));
        QVERIFY(!QFileInfo::exists(m_dir->filePath("old.txt")));
        QCOMPARE(test::readFile(m_dir->filePath("renamed.md")), QByteArray("text"));
        QVERIFY(view->document()->isModified());
    }

    void insertDateAndTime()
    {
        EditorView *view = open("");
        action("insertDateIso")->trigger();
        const QByteArray text = view->document()->read(0, 100);
        QVERIFY2(QDateTime::fromString(QString::fromLatin1(text), QStringLiteral("yyyy-MM-dd HH:mm")).isValid(), text.constData());
        action("insertDateOnly")->trigger();
        QVERIFY(view->document()->read(0, 100).endsWith(QDate::currentDate().toString(Qt::ISODate).toLatin1()));
    }

    void fullScreen()
    {
        QCOMPARE(action("fullScreen")->shortcut(), QKeySequence(Qt::Key_F11));
        action("fullScreen")->trigger();
        QTRY_VERIFY(m_window->isFullScreen());
        action("fullScreen")->trigger();
        QTRY_VERIFY(!m_window->isFullScreen());
    }

    // Words and characters (without line breaks) beside the lines, updated after edits.
    void wordsAndCharactersInTheStatusBar()
    {
        EditorView *view = open("Hello world,\nsecond line here.\n");
        QTRY_VERIFY(label("linesLabel").contains(MainWindow::tr("%1 words | %2 characters").arg(5).arg(29)));
        view->setSelection(0, 0);
        QTest::keyClicks(view, QStringLiteral("new "));
        QTRY_VERIFY(label("linesLabel").contains(MainWindow::tr("%1 words | %2 characters").arg(6).arg(33)));
    }

    void newCommandsAreInTheMenus()
    {
        for (const char *name : {"deleteLines", "reverseLines", "indentLines", "outdentLines", "titleCase", "invertCase",
                                 "goToMatchingBracket", "selectToMatchingBracket", "findSelectedNext", "insertDateLong"})
            QVERIFY2(action(name), name);
        QCOMPARE(action("deleteLines")->shortcut(), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_K));
        QCOMPARE(action("goToMatchingBracket")->shortcut(), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_B));
        EditorView *view = open("a\nb\n");
        view->setSelection(0, 3);
        action("indentLines")->trigger();
        QVERIFY(view->document()->read(0, 100).startsWith(" "));
    }

    // The line numbers select lines in every kind of document (structure formats have a fold margin).
    void lineNumbersSelectLinesInStructuredFiles()
    {
        EditorView *view = open("{\n  \"a\": [\n    1\n  ]\n}\n", QStringLiteral("b.json"));
        const int y = view->rowHeightOfLine(0) * 3 / 2;
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, QPoint(view->gutterWidth() / 2, y));
        QCOMPARE(view->selectionStart(), 2);
        QCOMPARE(view->selectionEnd(), 11);
    }
};

QTEST_MAIN(TestEditingBasics)
#include "tst_editingbasics.moc"
