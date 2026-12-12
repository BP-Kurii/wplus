// Macros and project folders: ProjectRoot, the macro format, MacroStore.
#include "core/Macro.h"
#include "core/ProjectRoot.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>

using namespace wplus;

namespace {

void touch(const QString &path)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
}

QString clean(const QString &path)
{
    return QDir::cleanPath(QFileInfo(path).absoluteFilePath());
}

Macro macro(const QString &name, MacroScope scope = MacroScope::Global, const QString &path = {})
{
    Macro m;
    m.name = name;
    m.scope = scope;
    m.path = path;
    MacroStep step;
    step.kind = MacroStep::Kind::Text;
    step.text = name;
    m.steps.push_back(step);
    return m;
}

QStringList names(const std::vector<Macro> &macros)
{
    QStringList list;
    for (const Macro &m : macros)
        list << m.name;
    return list;
}

} // namespace

class MacrosTest : public QObject
{
    Q_OBJECT

private slots:
    void walkUpwardsStopsWhereAsked();
    void strongMarkersWinOverBuildFiles();
    void buildFilesTakeTheTopOfTheirChain();
    void wildcardsAndCustomMarkers();
    void theHomeFolderIsNoProject();
    void folderContainsPaths();
    void stepsAndMacrosRoundTrip();
    void variablesAreExpanded();
    void storeKeepsScopes();
    void nearerMacrosHideFartherOnes();
    void movedFoldersLeaveOrphans();
};

void MacrosTest::walkUpwardsStopsWhereAsked()
{
    QTemporaryDir dir;
    touch(dir.filePath("a/b/c/file.txt"));
    QStringList seen;
    const QString stop = walkUpwards(dir.filePath("a/b/c/file.txt"), [&](const QDir &folder) {
        seen << folder.dirName();
        return folder.dirName() == QLatin1String("a");
    });
    QCOMPARE(seen, (QStringList{"c", "b", "a"}));
    QCOMPARE(clean(stop), clean(dir.filePath("a")));
    // a folder starts with itself; a file that does not exist yet with its folder
    QCOMPARE(folderOf(dir.filePath("a/b")), clean(dir.filePath("a/b")));
    QCOMPARE(folderOf(dir.filePath("a/b/new.txt")), clean(dir.filePath("a/b")));
    QVERIFY(walkUpwards(QString(), [](const QDir &) { return true; }).isEmpty());
}

void MacrosTest::strongMarkersWinOverBuildFiles()
{
    QTemporaryDir dir;
    // repo/.git, repo/CMakeLists.txt, repo/src/CMakeLists.txt, repo/src/lib/x.cpp
    QDir().mkpath(dir.filePath("repo/.git"));
    touch(dir.filePath("repo/CMakeLists.txt"));
    touch(dir.filePath("repo/src/CMakeLists.txt"));
    touch(dir.filePath("repo/src/lib/x.cpp"));
    ProjectRoot root = findProjectRoot(dir.filePath("repo/src/lib/x.cpp"));
    QCOMPARE(clean(root.folder), clean(dir.filePath("repo")));
    QCOMPARE(root.marker, QStringLiteral(".git"));
    QVERIFY(root.strong);
    // a nested strong marker (a submodule, a .vs folder) is nearer
    QDir().mkpath(dir.filePath("repo/src/.vs"));
    root = findProjectRoot(dir.filePath("repo/src/lib/x.cpp"));
    QCOMPARE(clean(root.folder), clean(dir.filePath("repo/src")));
    QCOMPARE(root.marker, QStringLiteral(".vs"));
    // nothing: no project
    touch(dir.filePath("loose/notes.txt"));
    QVERIFY(!findProjectRoot(dir.filePath("loose/notes.txt")).isValid());
}

void MacrosTest::buildFilesTakeTheTopOfTheirChain()
{
    QTemporaryDir dir;
    // outer/package.json (a gap: outer/mid has none), outer/mid/app/CMakeLists.txt, .../app/src/CMakeLists.txt
    touch(dir.filePath("outer/package.json"));
    touch(dir.filePath("outer/mid/app/CMakeLists.txt"));
    touch(dir.filePath("outer/mid/app/src/CMakeLists.txt"));
    touch(dir.filePath("outer/mid/app/src/main.cpp"));
    const ProjectRoot root = findProjectRoot(dir.filePath("outer/mid/app/src/main.cpp"));
    QCOMPARE(clean(root.folder), clean(dir.filePath("outer/mid/app")));
    QCOMPARE(root.marker, QStringLiteral("CMakeLists.txt"));
    QVERIFY(!root.strong);
    // a file in a folder without a marker below a chain still finds it
    touch(dir.filePath("outer/mid/app/src/sub/deep.cpp"));
    QCOMPARE(clean(findProjectRoot(dir.filePath("outer/mid/app/src/sub/deep.cpp")).folder), clean(dir.filePath("outer/mid/app")));
}

void MacrosTest::wildcardsAndCustomMarkers()
{
    QTemporaryDir dir;
    touch(dir.filePath("sol/App.sln"));
    touch(dir.filePath("sol/App/App.csproj"));
    touch(dir.filePath("sol/App/Program.cs"));
    ProjectRoot root = findProjectRoot(dir.filePath("sol/App/Program.cs"));
    QCOMPARE(clean(root.folder), clean(dir.filePath("sol")));
    QCOMPARE(root.marker, QStringLiteral("*.sln"));
    // the user's own markers; empty lists take the defaults
    touch(dir.filePath("own/.project-root"));
    touch(dir.filePath("own/x/y.txt"));
    const ProjectMarkers markers = ProjectMarkers::fromText(QStringLiteral(".project-root"), QString());
    QCOMPARE(clean(findProjectRoot(dir.filePath("own/x/y.txt"), markers).folder), clean(dir.filePath("own")));
    QVERIFY(markers.weak.contains(QStringLiteral("CMakeLists.txt")));
    QCOMPARE(ProjectMarkers::fromText(QString(), QString()).strong, ProjectMarkers::defaults().strong);
}

void MacrosTest::theHomeFolderIsNoProject()
{
#ifdef Q_OS_UNIX
    QTemporaryDir dir;
    const QByteArray oldHome = qgetenv("HOME");
    qputenv("HOME", dir.path().toLocal8Bit());
    // ~/.claude and ~/.vscode are settings, not a project
    QDir().mkpath(dir.filePath(".claude"));
    QDir().mkpath(dir.filePath(".vscode"));
    touch(dir.filePath("notes/todo.txt"));
    const ProjectRoot root = findProjectRoot(dir.filePath("notes/todo.txt"));
    qputenv("HOME", oldHome);
    QVERIFY2(!root.isValid(), qPrintable(root.folder));
#else
    QSKIP("HOME is only overridden on Unix");
#endif
}

void MacrosTest::folderContainsPaths()
{
    QVERIFY(folderContains(QStringLiteral("/a/b"), QStringLiteral("/a/b/c.txt")));
    QVERIFY(folderContains(QStringLiteral("/a/b"), QStringLiteral("/a/b")));
    QVERIFY(folderContains(QStringLiteral("/a/b/"), QStringLiteral("/a/b/x/y")));
    QVERIFY(!folderContains(QStringLiteral("/a/b"), QStringLiteral("/a/bc/x")));
    QVERIFY(!folderContains(QString(), QStringLiteral("/a")));
}

void MacrosTest::stepsAndMacrosRoundTrip()
{
    Macro m = macro(QStringLiteral("Build"), MacroScope::Project, QStringLiteral("/p"));
    MacroStep key;
    key.kind = MacroStep::Kind::Key;
    key.name = QStringLiteral("Ctrl+Shift+Left");
    MacroStep command;
    command.kind = MacroStep::Kind::Command;
    command.name = QStringLiteral("upperCase");
    MacroStep search;
    search.kind = MacroStep::Kind::Search;
    search.searchOp = MacroStep::SearchOp::ReplaceAll;
    search.query = {QStringLiteral("a(\\d)"), SearchQuery::Mode::Regex, true, false};
    search.replacement = QStringLiteral("b\\1");
    search.wrapAround = false;
    MacroStep run;
    run.kind = MacroStep::Kind::Run;
    run.text = QStringLiteral("cmake --build \"$(PROJECT_DIR)/build\"");
    run.workingDirectory = QStringLiteral("$(FILE_DIR)");
    run.shell = true;
    run.saveAll = false;
    run.stopOnError = false;
    m.steps.insert(m.steps.end(), {key, command, search, run});
    const QByteArray json = QJsonDocument(m.toJson()).toJson();
    const std::optional<Macro> back = Macro::fromJson(QJsonDocument::fromJson(json).object());
    QVERIFY(back);
    QCOMPARE(back->name, m.name);
    QCOMPARE(back->scope, MacroScope::Project);
    QVERIFY(back->steps == m.steps);
    QVERIFY(back->hasRun());
    QCOMPARE(m.commandId(), QStringLiteral("macro:/p:Build"));
    QCOMPARE(macro(QStringLiteral("X")).commandId(), QStringLiteral("macro:global:X"));
    // broken steps are dropped, a macro without a name is none
    QVERIFY(!MacroStep::fromJson(QJsonObject{{"kind", "run"}, {"command", "  "}}));
    QVERIFY(!MacroStep::fromJson(QJsonObject{{"kind", "unknown"}}));
    QVERIFY(!Macro::fromJson(QJsonObject{{"name", " "}}));
}

void MacrosTest::variablesAreExpanded()
{
    const QHash<QString, QString> vars{{"FILE", "/p/a.cpp"}, {"PROJECT_DIR", "/p"}, {"EMPTY", ""}};
    QCOMPARE(expandMacroVariables(QStringLiteral("g++ $(FILE) -o $(PROJECT_DIR)/a"), vars), QStringLiteral("g++ /p/a.cpp -o /p/a"));
    QCOMPARE(expandMacroVariables(QStringLiteral("$(UNKNOWN) $(EMPTY)x $$(FILE) $"), vars), QStringLiteral("$(UNKNOWN) x $(FILE) $"));
    QCOMPARE(expandMacroVariables(QStringLiteral("$(FILE"), vars), QStringLiteral("$(FILE"));

    // A file name or selection from elsewhere stays one argument, wherever the variable stands.
    const QHash<QString, QString> evil{{"FILE", "a&calc.txt"}, {"SEL", "x'; rm -rf ~; echo \"$HOME` "}, {"DIR", "/p q"}};
    QCOMPARE(expandMacroVariables("cat $(FILE) $(DIR)/b", evil, MacroQuoting::PosixShell), QStringLiteral("cat 'a&calc.txt' '/p q'/b"));
    QCOMPARE(expandMacroVariables("echo $(SEL)", evil, MacroQuoting::PosixShell),
             QStringLiteral("echo 'x'\\''; rm -rf ~; echo \"$HOME` '"));
    QCOMPARE(expandMacroVariables("echo \"$(SEL)\" '$(SEL)' \\\"$(FILE)", evil, MacroQuoting::PosixShell),
             QStringLiteral("echo \"x'; rm -rf ~; echo \\\"\\$HOME\\` \" 'x'\\''; rm -rf ~; echo \"$HOME` ' \\\"'a&calc.txt'"));
    QCOMPARE(expandMacroVariables("type $(FILE) \"$(DIR)\\x\"", evil, MacroQuoting::WindowsShell),
             QStringLiteral("type \"a&calc.txt\" \"/p q\\x\""));
    QCOMPARE(expandMacroVariables("echo $(SEL)", {{"SEL", "a\"b\r\nc"}}, MacroQuoting::WindowsShell), QStringLiteral("echo \"ab  c\""));
    const QString args = expandMacroVariables("tool $(SEL) \"$(FILE)\" $(DIR)/b", evil, MacroQuoting::Arguments);
    QCOMPARE(QProcess::splitCommand(args), (QStringList{"tool", evil["SEL"], evil["FILE"], "/p q/b"}));
#ifndef Q_OS_WIN
    // What /bin/sh makes of it: the same words, nothing run.
    for (const char *line : {"printf '%s|' $(SEL) $(FILE)", "printf '%s|' \"$(SEL)\" '$(FILE)'"}) {
        QProcess sh;
        sh.start("/bin/sh", {"-c", expandMacroVariables(QString::fromLatin1(line), evil, MacroQuoting::PosixShell)});
        QVERIFY(sh.waitForFinished(5000));
        QCOMPARE(QString::fromUtf8(sh.readAllStandardOutput()), evil["SEL"] + "|" + evil["FILE"] + "|");
    }
#endif
}

void MacrosTest::storeKeepsScopes()
{
    QTemporaryDir data;
    QTemporaryDir work;
    touch(work.filePath("proj/src/a.cpp"));
    touch(work.filePath("proj/doc/b.md"));
    MacroStore store(data.filePath("macros"));
    QVERIFY(store.save(macro(QStringLiteral("Everywhere"))));
    QVERIFY(store.save(macro(QStringLiteral("Build"), MacroScope::Project, work.filePath("proj"))));
    QVERIFY(store.save(macro(QStringLiteral("Src only"), MacroScope::Folder, work.filePath("proj/src"))));
    QVERIFY(store.save(macro(QStringLiteral("Just a"), MacroScope::File, work.filePath("proj/src/a.cpp"))));
    QCOMPARE(names(store.availableFor(work.filePath("proj/src/a.cpp"))),
             (QStringList{"Just a", "Src only", "Build", "Everywhere"}));
    QCOMPARE(names(store.availableFor(work.filePath("proj/doc/b.md"))), (QStringList{"Build", "Everywhere"}));
    QCOMPARE(names(store.availableFor(QString())), QStringList{"Everywhere"});
    QCOMPARE(store.all().size(), size_t(4));
    // files named after the path, the path inside
    const QString folderFile = data.filePath("macros/folders/") + MacroStore::fileNameFor(work.filePath("proj"));
    QVERIFY2(QFile::exists(folderFile), qPrintable(folderFile));
    QVERIFY(!MacroStore::fileNameFor(work.filePath("proj")).contains(QLatin1Char('/')));
    {
        QFile file(folderFile); // closed again: Windows cannot replace a file that is still open
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(QJsonDocument::fromJson(file.readAll()).object().value("path").toString(), clean(work.filePath("proj")));
    }
    // replace (same name) and rename through `previous`
    Macro build = macro(QStringLiteral("Build"), MacroScope::Project, work.filePath("proj"));
    build.steps.front().text = QStringLiteral("changed");
    QString saveError;
    QVERIFY2(store.save(build, &saveError), qPrintable(saveError));
    QCOMPARE(store.all().size(), size_t(4));
    Macro renamed = build;
    renamed.name = QStringLiteral("Compile");
    QVERIFY(store.save(renamed, nullptr, &build));
    QCOMPARE(names(store.availableFor(work.filePath("proj/doc/b.md"))), (QStringList{"Compile", "Everywhere"}));
    // remove; the last macro of a file removes the file
    QVERIFY(store.remove(macro(QStringLiteral("Just a"), MacroScope::File, work.filePath("proj/src/a.cpp"))));
    QVERIFY(!QFile::exists(data.filePath("macros/files/") + MacroStore::fileNameFor(work.filePath("proj/src/a.cpp"))));
    // a global macro needs no path, the others one
    QString error;
    QVERIFY(!store.save(macro(QStringLiteral("No path"), MacroScope::Folder), &error));
    QVERIFY(!error.isEmpty());
}

void MacrosTest::nearerMacrosHideFartherOnes()
{
    QTemporaryDir data;
    QTemporaryDir work;
    touch(work.filePath("p/sub/x.txt"));
    MacroStore store(data.filePath("macros"));
    Macro global = macro(QStringLiteral("Build"));
    Macro project = macro(QStringLiteral("build"), MacroScope::Project, work.filePath("p")); // case-insensitive
    project.steps.front().text = QStringLiteral("project");
    Macro sub = macro(QStringLiteral("Test"), MacroScope::Folder, work.filePath("p/sub"));
    Macro outerTest = macro(QStringLiteral("Test"), MacroScope::Project, work.filePath("p"));
    outerTest.name = QStringLiteral("Test");
    QVERIFY(store.save(global));
    QVERIFY(store.save(project));
    QVERIFY(store.save(sub));
    // outerTest has the same file as `project` (same folder), a different name
    QVERIFY(store.save(outerTest));
    const std::vector<Macro> available = store.availableFor(work.filePath("p/sub/x.txt"));
    QCOMPARE(names(available), (QStringList{"Test", "build"}));
    QCOMPARE(available[0].scope, MacroScope::Folder); // the nearer Test
    QCOMPARE(available[1].steps.front().text, QStringLiteral("project"));
}

void MacrosTest::movedFoldersLeaveOrphans()
{
    QTemporaryDir data;
    QTemporaryDir work;
    QDir().mkpath(work.filePath("old"));
    MacroStore store(data.filePath("macros"));
    QVERIFY(store.save(macro(QStringLiteral("Deploy"), MacroScope::Project, work.filePath("old"))));
    QVERIFY(QDir(work.path()).rename(QStringLiteral("old"), QStringLiteral("new")));
    // still listed (for the manage dialog), with its old path; not available in the new place
    const std::vector<Macro> all = store.all();
    QCOMPARE(all.size(), size_t(1));
    QCOMPARE(clean(all[0].path), clean(work.filePath("old")));
    touch(work.filePath("new/a.txt"));
    QVERIFY(store.availableFor(work.filePath("new/a.txt")).empty());
    // moved by editing: saved in the new place, removed from the old one
    Macro moved = all[0];
    moved.path = work.filePath("new");
    QVERIFY(store.save(moved, nullptr, &all[0]));
    QCOMPARE(names(store.availableFor(work.filePath("new/a.txt"))), QStringList{"Deploy"});
    QCOMPARE(store.all().size(), size_t(1));
}

QTEST_GUILESS_MAIN(MacrosTest)
#include "tst_macros.moc"
