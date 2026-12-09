// Macros in the window: recording, playing back, saved macros in the Macro menu by
// scope, programs with their output, the project folder in the folder tree.
#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/DocumentPage.h"
#include "app/FolderPanel.h"
#include "app/MacroController.h"
#include "app/MacroDialogs.h"
#include "app/MainWindow.h"
#include "app/SearchController.h"
#include "app/ShortcutMap.h"
#include "core/Document.h"
#include "core/Macro.h"
#include "editor/EditorView.h"

#include <QAction>
#include <QComboBox>
#include <QLineEdit>
#include <QListWidget>
#include <QMenuBar>
#include <QPlainTextEdit>
#include <QSettings>
#include <QStatusBar>
#include <QTest>

using namespace wplus;

namespace {

struct Window
{
    QTemporaryDir dir;
    std::unique_ptr<AppSettings> settings;
    std::unique_ptr<MainWindow> window;

    Window()
    {
        settings = std::make_unique<AppSettings>(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings->values();
        values.restoreSession = false;
        // LF on every system (Windows would type CRLF), so the comparisons hold everywhere.
        values.newDocumentLineEnding = Document::LineEnding::LF;
        settings->setValues(values);
        window = std::make_unique<MainWindow>(settings.get());
    }
};

QByteArray textOf(EditorView *view)
{
    return view->document()->read(0, view->document()->size());
}

QAction *action(MainWindow &window, const QString &id)
{
    for (QAction *a : window.findChildren<QAction *>())
        if (a->objectName() == id)
            return a;
    return nullptr;
}

QMenu *macroMenu(MainWindow &window)
{
    return window.menuBar()->findChild<QMenu *>(QStringLiteral("macroMenu"));
}

QStringList macroEntries(MainWindow &window)
{
    window.rebuildMacroMenu();
    QStringList ids;
    for (QAction *a : macroMenu(window)->actions())
        if (a->objectName().startsWith(QLatin1String("macro:")))
            ids << a->objectName();
    return ids;
}

MacroStep text(const QString &value)
{
    MacroStep step;
    step.kind = MacroStep::Kind::Text;
    step.text = value;
    return step;
}

MacroStep key(const QString &name)
{
    MacroStep step;
    step.kind = MacroStep::Kind::Key;
    step.name = name;
    return step;
}

MacroStep run(const QString &command, bool stopOnError = true)
{
    MacroStep step;
    step.kind = MacroStep::Kind::Run;
    step.text = command;
    step.saveAll = false;
    step.stopOnError = stopOnError;
    return step;
}

QString cmake()
{
    return QLatin1Char('"') + QStringLiteral(WPLUS_TEST_CMAKE) + QLatin1Char('"');
}

} // namespace

class MacroWindowTest : public QObject
{
    Q_OBJECT

private slots:
    void recordAndPlayBack();
    void searchesAreRecordedWithTheirSettings();
    void untilTheEndOfTheFile();
    void savedMacrosByScope();
    void theMacroDialogPicksThePlace();
    void programsWriteToTheOutput();
    void outputLinesOpenFiles();
    void theFolderTreeStartsInTheProject();
};

void MacroWindowTest::recordAndPlayBack()
{
    Window w;
    MainWindow &window = *w.window;
    window.newDocument();
    EditorView *editor = window.currentEditor();
    QVERIFY(editor);
    MacroController *macros = window.macroController();
    QVERIFY(macros);
    QVERIFY(!action(window, "macroPlay")->isEnabled());

    action(window, "macroRecord")->trigger();
    QVERIFY(macros->isRecording());
    QVERIFY(window.statusBar()->findChild<QWidget *>("macroRecordingLabel")->isVisibleTo(window.statusBar()));
    QTest::keyClicks(editor, "hello world");
    QTest::keyClick(editor, Qt::Key_Home);
    QTest::keyClick(editor, Qt::Key_End, Qt::ShiftModifier);
    action(window, "upperCase")->trigger();
    QTest::keyClick(editor, Qt::Key_End);
    QTest::keyClick(editor, Qt::Key_Return);
    action(window, "macroRecord")->trigger(); // the same command stops (it is not recorded itself)
    QVERIFY(!macros->isRecording());
    QCOMPARE(textOf(editor), QByteArray("HELLO WORLD\n"));

    const std::vector<MacroStep> &steps = macros->recorded();
    QCOMPARE(steps.size(), size_t(6));
    QCOMPARE(steps[0].kind, MacroStep::Kind::Text);
    QCOMPARE(steps[0].text, QStringLiteral("hello world"));
    QCOMPARE(steps[1].name, QStringLiteral("Home"));
    QCOMPARE(steps[2].name, QStringLiteral("Shift+End"));
    QCOMPARE(steps[3].kind, MacroStep::Kind::Command);
    QCOMPARE(steps[3].name, QStringLiteral("upperCase"));
    QCOMPARE(steps[5].name, QStringLiteral("Return"));
    QVERIFY(action(window, "macroPlay")->isEnabled());
    QVERIFY(action(window, "macroSave")->isEnabled());

    // Played on another document: the same result, one undo step.
    window.newDocument();
    EditorView *second = window.currentEditor();
    QVERIFY(second != editor);
    action(window, "macroPlay")->trigger();
    QTRY_VERIFY(!macros->isPlaying());
    QCOMPARE(textOf(second), QByteArray("HELLO WORLD\n"));
    second->document()->undo();
    QCOMPARE(textOf(second), QByteArray());

    // Three times in a row.
    Macro macro;
    macro.name = QStringLiteral("x");
    macro.steps = {text(QStringLiteral("ab")), key(QStringLiteral("Left")), text(QStringLiteral("-"))};
    window.playMacro(macro, 3);
    QTRY_VERIFY(!macros->isPlaying());
    QCOMPARE(textOf(second), QByteArray("a-a-a-bbb"));

    // A command that does not exist stops the macro with a message.
    MacroStep missing;
    missing.kind = MacroStep::Kind::Command;
    missing.name = QStringLiteral("noSuchCommand");
    macro.steps = {text(QStringLiteral("1")), missing, text(QStringLiteral("2"))};
    window.playMacro(macro);
    QTRY_VERIFY(!macros->isPlaying());
    QVERIFY(textOf(second).contains("1"));
    QVERIFY(!textOf(second).contains("2"));
    QVERIFY2(window.statusBar()->currentMessage().contains(QLatin1String("noSuchCommand")),
             qPrintable(window.statusBar()->currentMessage()));
}

void MacroWindowTest::searchesAreRecordedWithTheirSettings()
{
    Window w;
    MainWindow &window = *w.window;
    window.newDocument();
    EditorView *editor = window.currentEditor();
    editor->pasteText(QStringLiteral("cat dog cat"));
    auto *search = window.findChild<SearchController *>();
    QVERIFY(search);
    MacroController *macros = window.macroController();
    macros->startRecording();
    MacroStep replace;
    replace.kind = MacroStep::Kind::Search;
    replace.searchOp = MacroStep::SearchOp::ReplaceAll;
    replace.query = {QStringLiteral("c(a)t"), SearchQuery::Mode::Regex, true, false};
    replace.replacement = QStringLiteral("b$1t");
    search->perform(replace); // as if from the dialog
    QTRY_COMPARE(textOf(editor), QByteArray("bat dog bat"));
    macros->stopRecording();
    QCOMPARE(macros->recorded().size(), size_t(1));
    const MacroStep &recorded = macros->recorded().front();
    QCOMPARE(recorded.kind, MacroStep::Kind::Search);
    QCOMPARE(recorded.searchOp, MacroStep::SearchOp::ReplaceAll);
    QCOMPARE(recorded.query.pattern, QStringLiteral("c(a)t"));
    QCOMPARE(recorded.query.mode, SearchQuery::Mode::Regex);
    QCOMPARE(recorded.replacement, QStringLiteral("b$1t"));

    window.newDocument();
    EditorView *other = window.currentEditor();
    other->pasteText(QStringLiteral("cat cut cat"));
    action(window, "macroPlay")->trigger();
    QTRY_COMPARE(textOf(other), QByteArray("bat cut bat"));
}

void MacroWindowTest::untilTheEndOfTheFile()
{
    Window w;
    MainWindow &window = *w.window;
    window.newDocument();
    EditorView *editor = window.currentEditor();
    editor->pasteText(QStringLiteral("a\nb\nc"));
    editor->setSelection(0, 0);
    Macro macro;
    macro.name = QStringLiteral("bullet");
    macro.steps = {key(QStringLiteral("Home")), text(QStringLiteral("- ")), key(QStringLiteral("Down"))};
    window.playMacro(macro, 1000, true);
    QTRY_VERIFY(!window.macroController()->isPlaying());
    // the last line: Down does not move, the round stops there
    QCOMPARE(textOf(editor), QByteArray("- a\n- b\n- c"));
}

void MacroWindowTest::savedMacrosByScope()
{
    Window w;
    MainWindow &window = *w.window;
    QDir().mkpath(w.dir.filePath("proj/.git"));
    QDir().mkpath(w.dir.filePath("proj/src"));
    QDir().mkpath(w.dir.filePath("other"));
    const QString inProject = test::writeFile(w.dir, "proj/src/a.txt", "a");
    const QString elsewhere = test::writeFile(w.dir, "other/b.txt", "b");
    MacroStore *store = window.macroStore();
    QVERIFY(store);
    QVERIFY(store->folder().startsWith(w.dir.path())); // in w+'s data folder, never in the project
    QCOMPARE(window.projectFolderOf(inProject), QDir::cleanPath(w.dir.filePath("proj")));

    Macro global;
    global.name = QStringLiteral("Stamp");
    global.steps = {text(QStringLiteral("[G]"))};
    Macro project = global;
    project.name = QStringLiteral("Mark");
    project.scope = MacroScope::Project;
    project.path = window.projectFolderOf(inProject);
    project.steps = {text(QStringLiteral("[P]"))};
    Macro file = global;
    file.name = QStringLiteral("Only A");
    file.scope = MacroScope::File;
    file.path = inProject;
    QVERIFY(store->save(global));
    QVERIFY(store->save(project));
    QVERIFY(store->save(file));

    window.openFiles({inProject});
    QCOMPARE(macroEntries(window), (QStringList{file.commandId(), project.commandId(), global.commandId()}));
    window.openFiles({elsewhere});
    QCOMPARE(macroEntries(window), QStringList{global.commandId()});
    // switching tabs follows
    window.openFiles({inProject});
    QCOMPARE(macroEntries(window).size(), 3);

    // Run from the menu; a shortcut of the user's reaches it (ShortcutMap, by id).
    EditorView *editor = window.currentEditor();
    editor->setSelection(0, 0);
    action(window, project.commandId())->trigger();
    QTRY_VERIFY(!window.macroController()->isPlaying());
    QCOMPARE(textOf(editor), QByteArray("[P]a"));
    AppSettingsValues values = w.settings->values();
    values.shortcuts.insert(project.commandId(), QStringLiteral("Ctrl+Alt+M"));
    w.settings->setValues(values);
    window.rebuildMacroMenu();
    QCOMPARE(action(window, project.commandId())->shortcut(), QKeySequence(QStringLiteral("Ctrl+Alt+M")));
    // and in the command palette's list
    bool listed = false;
    for (const ShortcutMap::Command &command : ShortcutMap::commands(window.menuBar()))
        listed |= command.id == project.commandId();
    QVERIFY(listed);
}

void MacroWindowTest::theMacroDialogPicksThePlace()
{
    QTemporaryDir dir;
    QDir().mkpath(dir.filePath("proj/src"));
    MacroDialog::Context context;
    context.file = dir.filePath("proj/src/a.cpp");
    context.projectFolder = dir.filePath("proj");
    Macro macro;
    macro.steps = {text(QStringLiteral("x")), run(QStringLiteral("make"))};
    MacroDialog dialog(macro, {}, context);
    QCOMPARE(dialog.stepList()->count(), 2);
    QCOMPARE(dialog.stepList()->item(1)->text(), QStringLiteral("Run: make"));
    QComboBox *scope = dialog.scopeBox();
    scope->setCurrentIndex(scope->findData(int(MacroScope::Project)));
    QCOMPARE(QDir::fromNativeSeparators(dialog.pathEdit()->text()), dir.filePath("proj"));
    QVERIFY(dialog.pathEdit()->isEnabled());
    scope->setCurrentIndex(scope->findData(int(MacroScope::Folder)));
    QCOMPARE(QDir::fromNativeSeparators(dialog.pathEdit()->text()), dir.filePath("proj/src"));
    scope->setCurrentIndex(scope->findData(int(MacroScope::File)));
    QCOMPARE(QDir::fromNativeSeparators(dialog.pathEdit()->text()), dir.filePath("proj/src/a.cpp"));
    QVERIFY(!dialog.pathEdit()->isEnabled());
    scope->setCurrentIndex(scope->findData(int(MacroScope::Global)));
    QVERIFY(dialog.pathEdit()->text().isEmpty());
    dialog.nameEdit()->setText(QStringLiteral(" Build "));
    const Macro result = dialog.macro();
    QCOMPARE(result.name, QStringLiteral("Build"));
    QCOMPARE(result.scope, MacroScope::Global);
    QCOMPARE(result.steps.size(), size_t(2));
}

void MacroWindowTest::programsWriteToTheOutput()
{
    Window w;
    MainWindow &window = *w.window;
    QDir().mkpath(w.dir.filePath("proj/.git"));
    QDir().mkpath(w.dir.filePath("proj/src"));
    const QString file = test::writeFile(w.dir, "proj/src/main.c", "int main;");
    window.openFiles({file});
    EditorView *editor = window.currentEditor();
    MacroController *macros = window.macroController();
    const QHash<QString, QString> vars = macros->variables();
    QCOMPARE(vars.value("FILE_NAME"), QStringLiteral("main.c"));
    QCOMPARE(vars.value("FILE_BASE"), QStringLiteral("main"));
    QCOMPARE(QDir::fromNativeSeparators(vars.value("PROJECT_DIR")), QDir::cleanPath(w.dir.filePath("proj")));
    QCOMPARE(vars.value("LINE"), QStringLiteral("1"));

    Macro macro;
    macro.name = QStringLiteral("Build");
    macro.steps = {run(cmake() + QStringLiteral(" -E echo built-$(FILE_BASE)")), text(QStringLiteral("//ok\n"))};
    editor->setSelection(0, 0);
    window.playMacro(macro);
    QVERIFY(macros->isPlaying()); // the program runs asynchronously
    QTRY_VERIFY_WITH_TIMEOUT(!macros->isPlaying(), 20000);
    OutputPanel *output = window.outputPanel();
    QVERIFY(output);
    const QString log = output->text()->toPlainText();
    QVERIFY2(log.contains(QLatin1String("built-main")), qPrintable(log));
    QVERIFY2(log.contains(QLatin1String("Exit code 0")), qPrintable(log));
    QCOMPARE(QDir::cleanPath(output->folder()), QDir::cleanPath(w.dir.filePath("proj"))); // $(PROJECT_DIR)
    // the macro went on after the program (a file without line breaks types the system's: CRLF on Windows)
    QVERIFY2(textOf(editor).startsWith("//ok\n") || textOf(editor).startsWith("//ok\r\n"), textOf(editor).constData());

    // A failing program stops the macro (unless told otherwise).
    macro.steps = {run(cmake() + QStringLiteral(" -E false")), text(QStringLiteral("never"))};
    window.playMacro(macro);
    QTRY_VERIFY_WITH_TIMEOUT(!macros->isPlaying(), 20000);
    QVERIFY(!textOf(editor).contains("never"));
    QVERIFY(output->text()->toPlainText().contains(QLatin1String("Exit code 1")));
    macro.steps = {run(cmake() + QStringLiteral(" -E false"), false), text(QStringLiteral("anyway"))};
    window.playMacro(macro);
    QTRY_VERIFY_WITH_TIMEOUT(!macros->isPlaying(), 20000);
    QVERIFY(textOf(editor).contains("anyway"));
    // A program that does not exist.
    macro.steps = {run(QStringLiteral("wplus-no-such-program-xyz")), text(QStringLiteral("no"))};
    window.playMacro(macro);
    QTRY_VERIFY_WITH_TIMEOUT(!macros->isPlaying(), 20000);
    QVERIFY(output->text()->toPlainText().contains(QLatin1String("could not be started")));

    // Save first: the modified document is written before the program runs.
    macro.steps = {run(cmake() + QStringLiteral(" -E echo saved"))};
    macro.steps.front().saveAll = true;
    QVERIFY(editor->document()->isModified());
    window.playMacro(macro);
    QTRY_VERIFY_WITH_TIMEOUT(!macros->isPlaying(), 20000);
    QVERIFY(!editor->document()->isModified());
    QVERIFY(test::readFile(file).startsWith("//ok\n") || test::readFile(file).startsWith("//ok\r\n"));
}

void MacroWindowTest::outputLinesOpenFiles()
{
    QTemporaryDir dir;
    QDir().mkpath(dir.filePath("src"));
    const QString file = test::writeFile(dir, "src/a.cpp", "x\ny\nz\n");
    const QString folder = dir.path();
    auto location = OutputPanel::locationIn(QStringLiteral("src/a.cpp:2:3: error: oops"), folder);
    QVERIFY(location);
    QCOMPARE(location->file, QDir::cleanPath(file));
    QCOMPARE(location->line, 2);
    QCOMPARE(location->column, 3);
    location = OutputPanel::locationIn(QStringLiteral("  src/a.cpp(3): error C2065: 'y'"), folder);
    QVERIFY(location);
    QCOMPARE(location->line, 3);
    location = OutputPanel::locationIn(QStringLiteral("2>src/a.cpp(1,4): warning C4100"), folder);
    QVERIFY(location);
    QCOMPARE(location->column, 4);
    location = OutputPanel::locationIn(QStringLiteral("  File \"src/a.cpp\", line 3, in <module>"), folder);
    QVERIFY(location);
    QCOMPARE(location->line, 3);
    QVERIFY(!OutputPanel::locationIn(QStringLiteral("missing.cpp:1:1: error"), folder));
    QVERIFY(!OutputPanel::locationIn(QStringLiteral("Building target x"), folder));

    // In the window: the file opens at the line.
    Window w;
    MainWindow &window = *w.window;
    OutputPanel *panel = window.showOutputPanel();
    emit panel->openRequested(file, 3, 1);
    EditorView *editor = window.currentEditor();
    QVERIFY(editor);
    QVERIFY(editor->document()->filePath().endsWith(QLatin1String("a.cpp")));
    QCOMPARE(editor->caretPosition(), 4);
}

void MacroWindowTest::theFolderTreeStartsInTheProject()
{
    Window w;
    MainWindow &window = *w.window;
    QDir().mkpath(w.dir.filePath("proj/.git"));
    QDir().mkpath(w.dir.filePath("proj/src/deep"));
    const QString file = test::writeFile(w.dir, "proj/src/deep/a.txt", "a");
    window.openFiles({file});
    action(window, "folderTree")->trigger();
    auto *panel = window.findChild<FolderPanel *>();
    QVERIFY(panel);
    QCOMPARE(QDir::cleanPath(panel->root()), QDir::cleanPath(w.dir.filePath("proj")));
    panel->setRoot(w.dir.filePath("proj/src/deep"));
    panel->showCurrentProject();
    QCOMPARE(QDir::cleanPath(panel->root()), QDir::cleanPath(w.dir.filePath("proj")));
}

QTEST_MAIN(MacroWindowTest)
#include "tst_macrowindow.moc"
