// Programming and script languages: every built-in description loads, detection
// by extension, file name, shebang and first line; highlighting, multi-line comments,
// strings and heredocs, folding by brackets, keyword pairs and indentation, typing help and
// suggestions - in detail for Batch, PowerShell, Shell and NSIS; user descriptions replace
// built-in ones.

#include "app/AppSettings.h"
#include "app/MainWindow.h"
#include "editor/DocumentStructure.h"
#include "editor/EditorView.h"
#include "plugins/languages/LanguagesPlugin.h"
#include "plugins/languages/ProgramIndex.h"
#include "tst_languages_data.h"

#include <QAction>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QTemporaryDir>
#include <QElapsedTimer>
#include <QtTest>

using namespace wplus;
using namespace wplus::languages;

namespace {

const char *kindName(TokenKind kind)
{
    switch (kind) {
    case TokenKind::Keyword: return "kw";
    case TokenKind::Type: return "type";
    case TokenKind::Builtin: return "cmd";
    case TokenKind::Program: return "prog";
    case TokenKind::Variable: return "var";
    case TokenKind::Directive: return "dir";
    case TokenKind::Label: return "label";
    case TokenKind::Operator: return "op";
    case TokenKind::String: return "str";
    case TokenKind::Number: return "num";
    case TokenKind::Comment: return "com";
    case TokenKind::Boolean: return "const";
    case TokenKind::Attribute: return "attr";
    case TokenKind::Bracket: return "br";
    case TokenKind::Key: return "key";
    default: return "other";
    }
}

class Languages
{
public:
    Languages()
    {
        QStringList errors;
        m_all = LanguagesPlugin::loadDescriptions(QString(), &errors);
        m_errors = errors;
    }
    const DescribedLanguage *get(const QString &id) const
    {
        for (const auto &l : m_all)
            if (l->formatId() == id)
                return l.get();
        return nullptr;
    }
    // The language with the highest detection score for a file.
    QString detect(const QString &name, const QByteArray &head = {}) const
    {
        int best = 0;
        QString id;
        for (const auto &l : m_all) {
            const int score = l->detect(name, head);
            if (score > best) {
                best = score;
                id = l->formatId();
            }
        }
        return id;
    }
    std::vector<std::unique_ptr<DescribedLanguage>> m_all;
    QStringList m_errors;
};

QString tokens(const DescribedLanguage *language, const QByteArray &line)
{
    std::vector<Token> out;
    std::unique_ptr<SyntaxHighlighter>(language->createHighlighter())->highlightLine(line, out);
    QStringList list;
    for (const Token &t : out)
        list << QString::fromUtf8(line.mid(t.start, t.length)) + QLatin1Char('=') + QLatin1String(kindName(t.kind));
    return list.join(QLatin1Char(' '));
}

StructureTree analyze(const DescribedLanguage *language, const QByteArray &text)
{
    std::atomic_bool cancelled = false;
    return language->analyze(text, cancelled);
}

// "start line-end line" of every node (0-based), and the text of its name.
QStringList blocks(const StructureTree &tree, const QByteArray &text)
{
    QStringList list;
    for (const StructureNode &n : tree.nodes) {
        const int a = int(text.left(n.start).count('\n'));
        const int b = int(text.left(n.end).count('\n'));
        if (b > a)
            list << QStringLiteral("%1-%2 %3").arg(a).arg(b).arg(n.nameLength > 0 ? QString::fromUtf8(text.mid(n.nameStart, n.nameLength)) : QString());
    }
    return list;
}

QString rangeText(const StructureTree &tree, const QByteArray &text, size_t index)
{
    if (index >= tree.ranges.size())
        return QStringLiteral("<none>");
    return QString::fromUtf8(text.mid(tree.ranges[index].start, tree.ranges[index].end - tree.ranges[index].start));
}

} // namespace

class TestLanguages : public QObject
{
    Q_OBJECT

    Languages m_languages;

private slots:
    void allDescriptionsLoad()
    {
        QVERIFY2(m_languages.m_errors.isEmpty(), qPrintable(m_languages.m_errors.join('\n')));
        QStringList ids;
        for (const auto &l : m_languages.m_all)
            ids << l->formatId();
        for (const char *id : {"batch", "powershell", "shell", "nsis", "php", "javascript", "css", "csharp", "vbnet", "c", "cpp", "go", "typescript",
                               "python", "sql", "java", "rust", "lua", "makefile", "dockerfile", "cmake", "perl", "ruby", "objc", "swift",
                               "pascal", "asm", "latex", "actionscript", "papyrus", "pseudoc"})
            QVERIFY2(ids.contains(QLatin1String(id)), id);
        // Every language highlights a little sample without crashing and finds something.
        for (const auto &l : m_languages.m_all)
            QVERIFY2(!tokens(l.get(), "x = 1 # a \"b\" // c").isEmpty(), qPrintable(l->formatId()));
        // Read on first use: every built-in description is also right beyond its head.
        for (const auto &l : m_languages.m_all)
            QVERIFY2(l->load().isEmpty(), qPrintable(l->formatId() + QStringLiteral(": ") + l->load()));
    }

    void descriptionsAreReadOnFirstUse()
    {
        QStringList errors;
        const auto all = LanguagesPlugin::loadDescriptions(QString(), &errors);
        QVERIFY(errors.isEmpty());
        const auto find = [](const auto &list, const QString &id) -> DescribedLanguage * {
            for (const auto &l : list)
                if (l->formatId() == id)
                    return l.get();
            return nullptr;
        };
        for (const auto &l : all)
            QVERIFY2(!l->isLoaded(), qPrintable(l->formatId()));
        // Finding a language and its embedded languages needs only the head.
        DescribedLanguage *cpp = find(all, QStringLiteral("cpp"));
        DescribedLanguage *php = find(all, QStringLiteral("php"));
        QCOMPARE(cpp->detect(QStringLiteral("a.cpp"), ""), 100);
        QCOMPARE(cpp->formatName(), QStringLiteral("C++"));
        QVERIFY(php->extension(kEmbeddedLanguagesExtension));
        QVERIFY(!cpp->isLoaded());
        QVERIFY(!php->isLoaded());
        // The first use reads the rest, of that language only.
        QVERIFY(!tokens(cpp, "int x = 1; // c").isEmpty());
        QVERIFY(cpp->isLoaded());
        QVERIFY(!php->isLoaded());
        QVERIFY(!find(all, QStringLiteral("python"))->isLoaded());

        // Language packs: a pack replaces a built-in language, the user's own replaces
        // the pack's; a mistake beyond the head of a pack's description shows when it is used.
        QTemporaryDir pack;
        QTemporaryDir own;
        const auto write = [](const QTemporaryDir &dir, const char *name, const QByteArray &json) {
            QFile file(dir.filePath(QString::fromLatin1(name)));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(json);
        };
        write(pack, "batch.json", R"({"id": "batch", "name": "Pack Batch", "extensions": ["bat"]})");
        write(pack, "go.json", R"({"id": "go", "name": "Pack Go", "extensions": ["go"]})");
        write(pack, "broken.json", kBrokenLanguage);
        write(own, "batch.json", R"({"id": "batch", "name": "My Batch", "extensions": ["bat"]})");
        const auto withPack = LanguagesPlugin::loadDescriptions(own.path(), &errors, {pack.path()});
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join('\n'))); // the pack's mistake is not read yet
        QCOMPARE(find(withPack, QStringLiteral("batch"))->formatName(), QStringLiteral("My Batch"));
        QCOMPARE(find(withPack, QStringLiteral("go"))->formatName(), QStringLiteral("Pack Go"));
        QVERIFY(find(withPack, QStringLiteral("batch"))->isLoaded()); // the user's own: read at once
        DescribedLanguage *broken = find(withPack, QStringLiteral("x"));
        QVERIFY(broken);
        QStringList reported;
        broken->setLoadErrorHandler([&reported](const QString &error) { reported << error; });
        tokens(broken, "x = 1"); // colors nothing, never crashes
        analyze(broken, "x = (1");
        QCOMPARE(reported.size(), 1);
        QVERIFY2(reported.first().contains(QStringLiteral("Invalid regular expression")), qPrintable(reported.first()));
        QVERIFY(!broken->load().isEmpty());
    }

    void detection()
    {
        QCOMPARE(m_languages.detect("build.bat"), QStringLiteral("batch"));
        QCOMPARE(m_languages.detect("BUILD.CMD"), QStringLiteral("batch"));
        QCOMPARE(m_languages.detect("deploy.ps1"), QStringLiteral("powershell"));
        QCOMPARE(m_languages.detect("run.sh"), QStringLiteral("shell"));
        QCOMPARE(m_languages.detect("run", "#!/usr/bin/env bash\necho hi\n"), QStringLiteral("shell"));
        QCOMPARE(m_languages.detect("tool", "#!/bin/sh\n"), QStringLiteral("shell"));
        QCOMPARE(m_languages.detect("tool", "#!/usr/bin/env pwsh\n"), QStringLiteral("powershell"));
        QCOMPARE(m_languages.detect("setup.nsi"), QStringLiteral("nsis"));
        QCOMPARE(m_languages.detect("macros.nsh"), QStringLiteral("nsis"));
        QCOMPARE(m_languages.detect("index", "<?php\necho 1;\n"), QStringLiteral("php"));
        QCOMPARE(m_languages.detect("main.h"), QStringLiteral("cpp"));
        QCOMPARE(m_languages.detect("main.c"), QStringLiteral("c"));
        QCOMPARE(m_languages.detect("Makefile"), QStringLiteral("makefile"));
        QCOMPARE(m_languages.detect("CMakeLists.txt"), QStringLiteral("cmake"));
        QCOMPARE(m_languages.detect("Dockerfile"), QStringLiteral("dockerfile"));
        QCOMPARE(m_languages.detect("app.ts"), QStringLiteral("typescript"));
        // Qt's translation files are XML, not TypeScript.
        QVERIFY(m_languages.detect("wplus_de.ts", "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<!DOCTYPE TS>").isEmpty());
        QCOMPARE(m_languages.detect("rules.yar"), QStringLiteral("yara"));
        QCOMPARE(m_languages.detect("rules.YARA"), QStringLiteral("yara"));
        QVERIFY(m_languages.detect("notes.txt").isEmpty());
        QVERIFY(m_languages.detect("data.json").isEmpty()); // left to the JSON format
    }

    // Decompiler output (Ghidra, IDA/Hex-Rays): told by its content even in a .c file; its
    // generated names colored by kind; functions in the outline (with IDA's __usercall).
    void decompiledC()
    {
        const auto readSample = [](const char *name) {
            QFile file(QStringLiteral(WPLUS_SOURCE_DIR "/assets-test/languages/") + QLatin1String(name));
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        };
        const QByteArray ghidra = readSample("ghidra-output.c");
        const QByteArray ida = readSample("ida-output.c");
        QVERIFY(!ghidra.isEmpty() && !ida.isEmpty());
        QCOMPARE(m_languages.detect("out.c", ghidra), QStringLiteral("pseudoc"));
        QCOMPARE(m_languages.detect("program.c", ida), QStringLiteral("pseudoc"));
        QCOMPARE(m_languages.detect("", "void FUN_00401000(void)\n{\n  return;\n}\n"), QStringLiteral("pseudoc")); // pasted
        QCOMPARE(m_languages.detect("main.c", "#include <stdio.h>\nint main(void) { return 0; }\n"), QStringLiteral("c"));
        QCOMPARE(m_languages.detect("undefined.c", "/* undefined behavior */\nint x;\n"), QStringLiteral("c"));
        const DescribedLanguage *pseudo = m_languages.get("pseudoc");
        QVERIFY(pseudo);
        QCOMPARE(tokens(pseudo, "  iVar2 = FUN_00401100(local_28,s_config_ini_00403000,uVar1 & 0xff);"), QStringLiteral("iVar2=var ==op FUN_00401100=attr (=br local_28=var s_config_ini_00403000=const uVar1=var &=op 0xff=num )=br"));
        QCOMPARE(tokens(pseudo, "  undefined4 uVar1; goto LAB_00401090;"), QStringLiteral("undefined4=type uVar1=var goto=kw LAB_00401090=label"));
        QCOMPARE(tokens(pseudo, "int __usercall sub_401200@<eax>(int a1@<ecx>)"), QStringLiteral("int=type __usercall=kw sub_401200=attr @<eax>=attr (=br int=type a1=var @<ecx>=attr )=br"));
        QCOMPARE(tokens(pseudo, "  LODWORD(v3) = HIDWORD(v3) ^ *(_DWORD *)&dword_140003000;"), QStringLiteral("LODWORD=cmd (=br v3=var )=br ==op HIDWORD=cmd (=br v3=var )=br ^=op *=op (=br _DWORD=type *=op )=br &=op dword_140003000=const"));
        const auto functions = [&](const QByteArray &text) {
            QStringList names;
            for (const Symbol &s : analyze(pseudo, text).symbols)
                if (s.kind == Symbol::Kind::Function || s.kind == Symbol::Kind::Method)
                    names << s.name;
            return names;
        };
        QCOMPARE(functions(ghidra), QStringList({"FUN_00401000", "FUN_00401100"}));
        QCOMPARE(functions(ida), QStringList({"main", "sub_140001100", "sub_401200"}));
    }

    // The languages of 2026-11-25: detection, colors, blocks and outline symbols.
    void moreLanguages()
    {
        QCOMPARE(m_languages.detect("main.m"), QStringLiteral("objc"));
        QCOMPARE(m_languages.detect("View.swift"), QStringLiteral("swift"));
        QCOMPARE(m_languages.detect("unit1.pas"), QStringLiteral("pascal"));
        QCOMPARE(m_languages.detect("boot.asm"), QStringLiteral("asm"));
        QCOMPARE(m_languages.detect("paper.tex"), QStringLiteral("latex"));
        QCOMPARE(m_languages.detect("Main.as"), QStringLiteral("actionscript"));
        QCOMPARE(m_languages.detect("MyQuest.psc"), QStringLiteral("papyrus"));
        const auto check = [this](const char *id, const QByteArray &text, const QStringList &expectedBlocks, const QStringList &expectedSymbols) {
            const DescribedLanguage *language = m_languages.get(id);
            QVERIFY2(language, id);
            const StructureTree tree = analyze(language, text);
            QStringList symbols;
            for (const Symbol &s : tree.symbols)
                if (s.kind != Symbol::Kind::Word && s.kind != Symbol::Kind::Variable)
                    symbols << QStringLiteral("%1 %2").arg(int(s.kind)).arg(s.name);
            const QStringList found = blocks(tree, text);
            QVERIFY2(found == expectedBlocks, qPrintable(QStringLiteral("%1 blocks: %2").arg(id, found.join(" | "))));
            QVERIFY2(symbols == expectedSymbols, qPrintable(QStringLiteral("%1 symbols: %2").arg(id, symbols.join(" | "))));
        };
        check("objc", "@interface Greeter : NSObject\n@property (nonatomic) NSString *name;\n- (void)greet:(NSString *)who;\n@end\n",
              {"0-3 @interface Greeter : NSObject"}, {"3 name", "2 greet", "4 Greeter"});
        check("swift", "struct Point {\n    var x: Int\n    func moved(by d: Int) -> Point {\n        return Point(x: x + d)\n    }\n}\n",
              {"0-5 struct Point", "2-4 func moved(by d: Int) -> Point"}, {"3 x", "2 moved", "4 Point"});
        check("pascal", "type\n  TFoo = class\n    procedure Bar;\n  end;\n\nprocedure TFoo.Bar;\nbegin\n  WriteLn('hi');\nend;\n",
              {"1-3 = class", "6-8 begin"}, {"2 Bar", "1 TFoo.Bar"});
        check("asm", "section .text\nglobal _start\n_start:\n    mov eax, 1\n    jmp done\ndone:\n    ret\n", {}, {"1 _start", "1 done"});
        check("latex", "\\section{Intro}\n\\begin{itemize}\n  \\item One % note\n\\end{itemize}\n", {"1-3 \\begin{itemize}"}, {"1 Intro"});
        check("actionscript", "package {\n  public class Main extends Sprite {\n    public function Main():void {\n      trace(\"hi\");\n    }\n  }\n}\n",
              {"0-6 package", "1-5 public class Main extends Sprite", "2-4 public function Main():void"}, {"2 Main", "4 Main"});
        check("papyrus", "Scriptname MyQuest extends Quest\n\nInt Property Count Auto\n\nEvent OnInit()\n  If Count > 0\n    Debug.Trace(\"x\")\n  EndIf\nEndEvent\n",
              {"0-9 Scriptname MyQuest extends Quest", "4-8 Event OnInit()", "5-7 If Count > 0"}, {"3 Count", "2 OnInit", "4 MyQuest"});
        QCOMPARE(tokens(m_languages.get("asm"), "    mov eax, [rbp-8] ; load"), QStringLiteral("mov=cmd eax=var ,=op [=br rbp=var -=op 8=num ]=br ; load=com"));
        QCOMPARE(tokens(m_languages.get("latex"), "\\textbf{50\\%} % done"), QStringLiteral("\\textbf=cmd {=br 50=num \\%=op }=br % done=com"));
        QCOMPARE(tokens(m_languages.get("pascal"), "  if x <> nil then Exit; // done"), QStringLiteral("if=kw <>=op nil=kw then=kw Exit=cmd // done=com"));
        QCOMPARE(tokens(m_languages.get("swift"), "let s = \"Hi \\(name)\""), QStringLiteral("let=kw ==op \"Hi =str \\(name)=var \"=str"));
        QCOMPARE(tokens(m_languages.get("objc"), "NSLog(@\"%@\", self);"), QStringLiteral("NSLog=cmd (=br @\"%@\"=str self=const )=br"));
    }

    // A web page's script on one line (YouTube: 850 KB) must not take minutes: every anchored
    // match used to check the whole line for valid UTF-16 again, quadratic in the line's length
    // (user report 2026-12-15). Linear, 400 KB take well under a second; quadratic, many seconds.
    void longLinesAreLexedInLinearTime()
    {
        QByteArray line = "var ytInitialData = {";
        for (int i = 0; line.size() < 400000; ++i)
            line += "\"key" + QByteArray::number(i) + "\": [1, 2.5, true, null, \"text \\u0041\"], ";
        line += "\"end\": 0};";
        const DescribedLanguage *js = m_languages.get("javascript");
        QElapsedTimer timer;
        timer.start();
        std::vector<Token> out;
        std::unique_ptr<SyntaxHighlighter>(js->createHighlighter())->highlightLine(line, out);
        QVERIFY(out.size() > 50000);
        const StructureTree tree = analyze(js, line + "\n");
        QVERIFY2(timer.elapsed() < 8000, qPrintable(QStringLiteral("%1 ms").arg(timer.elapsed())));
    }

    void batch()
    {
        const DescribedLanguage *b = m_languages.get("batch");
        QCOMPARE(tokens(b, "@echo off"), QStringLiteral("@=dir echo=cmd off=const"));
        QCOMPARE(tokens(b, "rem a comment \"x\""), QStringLiteral("rem a comment \"x\"=com"));
        QCOMPARE(tokens(b, ":: also a comment"), QStringLiteral(":: also a comment=com"));
        QCOMPARE(tokens(b, ":build"), QStringLiteral(":build=label"));
        QCOMPARE(tokens(b, "goto :eof"), QStringLiteral("goto=kw :eof=label"));
        QCOMPARE(tokens(b, "set \"TARGET=%~dp0out\""), QStringLiteral("set=cmd \"=str TARGET=var =%~dp0out\"=str")); // the variable named
        QCOMPARE(tokens(b, "if exist %OUT% (copy !src! %%i)"),
                 QStringLiteral("if=kw exist=kw %OUT%=var (=br copy=prog !src!=var %%i=var )=br"));
        QCOMPARE(tokens(b, "IF NOT ERRORLEVEL 1 EXIT /B 0"), QStringLiteral("IF=kw NOT=kw ERRORLEVEL=kw 1=num EXIT=kw 0=num"));
        const QByteArray script = "@echo off\nif exist x (\n  echo yes\n) else (\n  echo no\n)\n";
        QCOMPARE(blocks(analyze(b, script), script), (QStringList{"1-3 if exist x", "3-5 ) else"}));
    }

    void powershell()
    {
        const DescribedLanguage *p = m_languages.get("powershell");
        QCOMPARE(tokens(p, "$files = Get-ChildItem -Path \"C:\\$name\" -Recurse # all"),
                 QStringLiteral("$files=var ==op Get-ChildItem=cmd -Path=attr \"C:\\=str $name=var \"=str -Recurse=attr # all=com"));
        QCOMPARE(tokens(p, "if ([string]$a -eq 5) { return $true }"),
                 QStringLiteral("if=kw (=br [string]=type $a=var -eq=op 5=num )=br {=br return=kw $true=var }=br"));
        const QByteArray script = "function Test {\n  $s = @\"\n  text $x\n\"@\n  <# block\n  comment #>\n}\n";
        const StructureTree tree = analyze(p, script);
        QCOMPARE(blocks(tree, script), QStringList{"0-6 function Test"});
        QCOMPARE(tree.ranges.size(), size_t(2));
        QVERIFY(rangeText(tree, script, 0).startsWith("@\"\n  text $x\n\"@"));
        QCOMPARE(tree.ranges[0].kind, TokenKind::String);
        QCOMPARE(rangeText(tree, script, 1), QStringLiteral("<# block\n  comment #>"));
        QCOMPARE(tree.ranges[1].kind, TokenKind::Comment);
    }

    void shell()
    {
        const DescribedLanguage *s = m_languages.get("shell");
        QCOMPARE(tokens(s, "if [ \"$1\" = \"x\" ]; then echo ${HOME}; fi # done"),
                 QStringLiteral("if=kw [=br \"=str $1=var \"=str ==op \"x\"=str ]=br ;=op then=kw echo=cmd ${HOME}=var ;=op fi=kw # done=com"));
        QCOMPARE(tokens(s, "ls -la --color=auto"), QStringLiteral("ls=cmd -la=attr --color=attr ==op"));
        const QByteArray script = "for f in *.txt; do\n  if [ -f \"$f\" ]; then\n    cat <<EOF\nname: $f\nEOF\n  fi\ndone\n";
        const StructureTree tree = analyze(s, script);
        QCOMPARE(blocks(tree, script), (QStringList{"0-6 do", "1-5 if [ -f \"$f\" ]; then"}));
        QCOMPARE(rangeText(tree, script, 0), QStringLiteral("name: $f\n"));
        QCOMPARE(tokens(s, "EOF"), QString()); // a heredoc terminator alone is a plain word
    }

    void nsis()
    {
        const DescribedLanguage *n = m_languages.get("nsis");
        QCOMPARE(tokens(n, "!include \"MUI2.nsh\""), QStringLiteral("!include=dir \"MUI2.nsh\"=str"));
        QCOMPARE(tokens(n, "Section \"Main\" SEC01 ; the main part"), QStringLiteral("Section=kw \"Main\"=str ; the main part=com"));
        QCOMPARE(tokens(n, "SetOutPath \"$INSTDIR\\bin\""), QStringLiteral("SetOutPath=cmd \"=str $INSTDIR=var \\bin\"=str"));
        QCOMPARE(tokens(n, "MessageBox MB_OK|MB_ICONSTOP \"Say $\\\"hi$\\\"\" /SD IDOK"),
                 QStringLiteral("MessageBox=cmd MB_OK=const |=op MB_ICONSTOP=const \"Say =str $\\\"=op hi=str $\\\"=op \"=str /SD=attr IDOK=const"));
        QCOMPARE(tokens(n, "${If} $0 == ${PRODUCT}"), QStringLiteral("${If}=kw $0=var ===op ${PRODUCT}=var"));
        QCOMPARE(tokens(n, "Function un.onInit"), QStringLiteral("Function=kw un.onInit=type")); // the name colored
        QCOMPARE(tokens(n, "loop:"), QStringLiteral("loop:=label"));
        const QByteArray script = kNsisScript;
        const StructureTree tree = analyze(n, script);
        QCOMPARE(blocks(tree, script), (QStringList{"1-6 !macro Greet NAME", "3-5 ${If} ${NAME} == \"x\"", "8-17 Function .onInit",
                                                    "9-11 ${If} $0 == 1", "12-16 !ifdef DEBUG", "19-22 Section \"Main\" SEC01"}));
        const auto read = [&script](qint64 a, qint64 l) { return script.mid(a, l); };
        QCOMPARE(n->path(tree, 3, read), QStringLiteral("Function .onInit › ${If} $0 == 1"));
        // Block comments over lines.
        const QByteArray commented = "/* first\n   second */\nName \"x\"\n";
        QCOMPARE(rangeText(analyze(n, commented), commented, 0), QStringLiteral("/* first\n   second */"));
    }

    void cLikeAndOthers()
    {
        const DescribedLanguage *cpp = m_languages.get("cpp");
        QCOMPARE(tokens(cpp, "#include <vector>"), QStringLiteral("#include <vector>=dir"));
        QCOMPARE(tokens(cpp, "int main() { return 0x1F; } // end"),
                 QStringLiteral("int=type (=br )=br {=br return=kw 0x1F=num }=br // end=com"));
        const QByteArray code = "class A {\npublic:\n  void f()\n  {\n    /* x\n    y */\n  }\n};\n";
        const StructureTree tree = analyze(cpp, code);
        QCOMPARE(blocks(tree, code), (QStringList{"0-7 class A", "3-6 void f()"}));
        const auto read = [&code](qint64 a, qint64 l) { return code.mid(a, l); };
        QCOMPARE(cpp->path(tree, 1, read), QStringLiteral("class A › void f()"));
        QCOMPARE(rangeText(tree, code, 0), QStringLiteral("/* x\n    y */"));

        const DescribedLanguage *py = m_languages.get("python");
        const QByteArray python = "@dataclass\nclass A:\n    def f(self):\n        return '''x\ny'''\n\nprint(1)\n";
        const StructureTree pyTree = analyze(py, python);
        QCOMPARE(blocks(pyTree, python), (QStringList{"1-4 class A:", "2-4 def f(self):"}));
        QCOMPARE(tokens(py, "@dataclass"), QStringLiteral("@dataclass=dir"));

        QCOMPARE(tokens(m_languages.get("php"), "<?php $x = \"a $y\";"),
                 QStringLiteral("<?php=dir $x=var ==op \"a =str $y=var \"=str"));
        QVERIFY(tokens(m_languages.get("go"), "func main() {").startsWith("func=kw (=br )=br {=br"));
        QVERIFY(tokens(m_languages.get("csharp"), "public async Task<int> Sum(int a)").contains("Task=type"));
        QVERIFY(tokens(m_languages.get("css"), ".box { color: #fff; }").contains("#fff=num"));
        QVERIFY(tokens(m_languages.get("css"), ".box { color: #fff; }").contains("color=key"));
        const QByteArray lua = "--[[ a\nb ]]\nfunction f()\n  if x then\n  end\nend\n";
        QCOMPARE(blocks(analyze(m_languages.get("lua"), lua), lua), (QStringList{"2-5 function f()", "3-4 if x then"}));
        QCOMPARE(rangeText(analyze(m_languages.get("lua"), lua), lua, 0), QStringLiteral("--[[ a\nb ]]"));
    }

    void typingAndSuggestions()
    {
        const DescribedLanguage *cs = m_languages.get("csharp");
        TypingContext context;
        context.lineEnding = "\n";
        context.indentUnit = "    ";
        context.before = "    if (x) ";
        context.after = "\n";
        QCOMPARE(cs->typed(char32_t('{'), context)->text, QByteArray("{}"));
        context.before = "    if (x) {";
        context.after = "}\n";
        const std::optional<TypingAction> enter = cs->newline(context);
        QCOMPARE(enter->text, QByteArray("\n        \n    "));
        QCOMPARE(enter->caret, qsizetype(9));
        QCOMPARE(cs->typed(char32_t('}'), context)->overwrite, qsizetype(1));
        QVERIFY(cs->backspace(context).has_value());
        context.before = "var s = ";
        context.after = "\n";
        QCOMPARE(cs->typed(char32_t('"'), context)->text, QByteArray("\"\""));
        context.before = "don";
        QVERIFY(!cs->typed(char32_t('\''), context).has_value()); // inside a word: no pair

        CompletionRequest request;
        request.before = "  Mess";
        request.typed = 0;
        const CompletionResult nsis = m_languages.get("nsis")->complete(request);
        QVERIFY(!nsis.items.empty());
        QCOMPARE(nsis.items.front().label, QStringLiteral("MessageBox"));
        QCOMPARE(nsis.replaceBefore, qsizetype(4));
        request.before = "  ; Mess"; // in a comment: nothing
        QVERIFY(m_languages.get("nsis")->complete(request).items.empty());
        context.before = "def f():";
        QCOMPARE(m_languages.get("python")->newline(context)->text, QByteArray("\n    "));
    }

    void userDescriptionsReplaceBuiltIns()
    {
        QTemporaryDir dir;
        QFile own(dir.filePath("batch.json"));
        QVERIFY(own.open(QIODevice::WriteOnly));
        own.write(kOwnBatch);
        own.close();
        QFile broken(dir.filePath("broken.json"));
        QVERIFY(broken.open(QIODevice::WriteOnly));
        broken.write(kBrokenLanguage);
        broken.close();
        QStringList errors;
        const auto all = LanguagesPlugin::loadDescriptions(dir.path(), &errors);
        QCOMPARE(errors.size(), 1);
        QVERIFY(errors.first().contains("broken.json"));
        int batches = 0;
        for (const auto &l : all)
            if (l->formatId() == "batch") {
                ++batches;
                QCOMPARE(l->formatName(), QStringLiteral("My Batch"));
            }
        QCOMPARE(batches, 1);
    }

    // ----------------------------------------------------------------

    void unknownVariables_data()
    {
        QTest::addColumn<QString>("language");
        QTest::addColumn<QByteArray>("text");
        QTest::addColumn<QStringList>("hints");
        QTest::newRow("batch") << "batch" << kBatchVariables << QStringList{"%unknown%", "!missing!"};
        QTest::newRow("powershell") << "powershell" << kPowerShellVariables << QStringList{"$other", "$Missing"};
        QTest::newRow("shell") << "shell" << kShellVariables << QStringList{"${undefined_var:-x}", "$missing"};
        QTest::newRow("php") << "php" << kPhpClass << QStringList{"$unknown", "$missing"};
        QTest::newRow("nsis") << "nsis" << kNsisVariables << QStringList{"$Unknown"};
    }
    void unknownVariables()
    {
        QFETCH(QString, language);
        QFETCH(QByteArray, text);
        QFETCH(QStringList, hints);
        const StructureTree tree = analyze(m_languages.get(language), text);
        QStringList found;
        for (const SyntaxError &error : tree.errors) {
            QCOMPARE(error.severity, SyntaxError::Severity::Hint);
            found << QString::fromUtf8(text.mid(error.offset, error.length));
            QVERIFY2(error.message.contains(found.back()), qPrintable(error.message));
        }
        QCOMPARE(found.join(QLatin1String(" | ")), hints.join(QLatin1String(" | "))); // readable when it fails
        // Languages without the check have no hints.
        QVERIFY(analyze(m_languages.get("javascript"), "let a = b + c;\n").errors.empty());
    }

    void symbolsOfTheFile()
    {
        const StructureTree cs = analyze(m_languages.get("csharp"), kCSharpClass);
        QStringList symbols;
        for (const Symbol &s : cs.symbols)
            if (s.kind != Symbol::Kind::Word)
                symbols << QStringLiteral("%1 %2%3%4").arg(int(s.kind)).arg(s.name, s.detail, s.scope >= 0 ? "@" : "");
        // Field, two methods in the class, and the class; not the local variable.
        QCOMPARE(symbols, (QStringList{"3 total@", "2 Sum(int a, int b)@", "2 Run()@", "4 Calc"}));
        const StructureTree py = analyze(m_languages.get("python"), kPythonClass);
        symbols.clear();
        for (const Symbol &s : py.symbols)
            if (s.kind != Symbol::Kind::Word)
                symbols << QStringLiteral("%1 %2%3").arg(int(s.kind)).arg(s.name, s.scope >= 0 ? "@" : "");
        QCOMPARE(symbols, (QStringList{"3 species@", "2 __init__@", "3 name@", "2 greet@", "4 Person"}));
    }

    void completionFromTheFile()
    {
        const auto request = [](const QByteArray &text, const QByteArray &marker, const StructureTree &tree) {
            CompletionRequest r;
            r.tree = &tree;
            r.offset = text.indexOf(marker) + marker.size();
            const qsizetype lineStart = text.lastIndexOf('\n', r.offset - 1) + 1;
            r.before = QByteArrayView(text).sliced(lineStart, r.offset - lineStart);
            r.after = QByteArrayView(text).sliced(r.offset);
            r.read = [text](qint64 offset, qint64 length) { return text.mid(offset, length); };
            return r;
        };
        const auto labels = [](const CompletionResult &result) {
            QStringList list;
            for (const CompletionItem &item : result.items)
                list << item.label;
            return list;
        };
        // Functions with their parameters; the caret goes inside the parentheses.
        const QByteArray cs = QByteArray(kCSharpClass).replace("int count", "int count = Su");
        const StructureTree csTree = analyze(m_languages.get("csharp"), cs);
        CompletionResult result = m_languages.get("csharp")->complete(request(cs, "= Su", csTree));
        QCOMPARE(result.items.front().label, QStringLiteral("Sum(int a, int b)"));
        QCOMPARE(result.items.front().text, QByteArray("Sum()"));
        QCOMPARE(result.items.front().caret, qsizetype(4));
        QCOMPARE(result.replaceBefore, qsizetype(2));
        // this. offers the members of the own class.
        const QByteArray csThis = QByteArray(kCSharpClass).replace("int count", "this.");
        const StructureTree csThisTree = analyze(m_languages.get("csharp"), csThis);
        CompletionRequest r = request(csThis, "this.", csThisTree);
        r.typed = '.';
        QCOMPARE(labels(m_languages.get("csharp")->complete(r)), (QStringList{"Run()", "Sum(int a, int b)", "total"}));
        // self. in Python, without self in the parameters.
        const StructureTree pyTree = analyze(m_languages.get("python"), kPythonClass);
        result = m_languages.get("python")->complete(request(kPythonClass, "return self.", pyTree));
        QCOMPARE(labels(result), (QStringList{"__init__(name)", "greet(other)", "name", "species"}));
        QCOMPARE(result.items[1].text, QByteArray("greet()"));
        QCOMPARE(result.items[1].caret, qsizetype(6));
        // $this-> in PHP: properties without $, methods, constructor-set members.
        const QByteArray php = QByteArray(kPhpClass).replace("return $this->greeting", "return $this->gr");
        const StructureTree phpTree = analyze(m_languages.get("php"), php);
        QCOMPARE(labels(m_languages.get("php")->complete(request(php, "$this->gr", phpTree))),
                 (QStringList{"greet($who, int $times = 1)", "greeting"}));
        // Variables after their sign, with the built-in ones.
        const QByteArray bat = QByteArray(kBatchVariables).replace("echo %target%", "echo %ta");
        const StructureTree batTree = analyze(m_languages.get("batch"), bat);
        result = m_languages.get("batch")->complete(request(bat, "echo %ta", batTree));
        QCOMPARE(labels(result), (QStringList{"%target%"}));
        QCOMPARE(result.replaceBefore, qsizetype(3));
        const QByteArray batUser = QByteArray(kBatchVariables).replace("echo %target%", "echo %us");
        result = m_languages.get("batch")->complete(request(batUser, "echo %us", batTree));
        QVERIFY(labels(result).contains("%USERNAME%"));
        const StructureTree phpVars = analyze(m_languages.get("php"), kPhpClass);
        QByteArray phpUse = QByteArray(kPhpClass).replace("echo $key", "echo $ke");
        QCOMPARE(labels(m_languages.get("php")->complete(request(phpUse, "echo $ke", phpVars))), (QStringList{"$key"}));
        // Words of the file for languages without declarations.
        const QByteArray sql = "select customer_name from orders;\nselect cust";
        const StructureTree sqlTree = analyze(m_languages.get("sql"), sql);
        QVERIFY(labels(m_languages.get("sql")->complete(request(sql, "select cust", sqlTree))).contains("customer_name"));
    }

    void signatureGhostText()
    {
        const auto suggest = [this](const QString &id, const QByteArray &text, const QByteArray &marker) {
            const StructureTree tree = analyze(m_languages.get(id), text);
            CompletionRequest r;
            r.tree = &tree;
            r.offset = text.indexOf(marker) + marker.size();
            const qsizetype lineStart = text.lastIndexOf('\n', r.offset - 1) + 1;
            r.before = QByteArrayView(text).sliced(lineStart, r.offset - lineStart);
            r.after = QByteArrayView(text).sliced(r.offset);
            r.read = [text](qint64 offset, qint64 length) { return text.mid(offset, length); };
            r.lineEnding = "\n";
            r.indentUnit = "    ";
            return m_languages.get(id)->suggestInline(r);
        };
        // C#: braces on their own line like the rest of the file, a return value by type.
        const QByteArray cs = QByteArray(kCSharpClass).replace("        public void Run()", "        public int Count\n        public void Run()");
        std::optional<InlineSuggestion> s = suggest("csharp", cs, "public int Count");
        QVERIFY(s.has_value());
        QCOMPARE(s->text, QByteArray("()\n        {\n            return 0;\n        }"));
        QCOMPARE(s->caret, qsizetype(1));
        QCOMPARE(s->display, QStringLiteral("() { return 0; }"));
        s = suggest("csharp", QByteArray(cs).replace("public int Count", "public string Name"), "public string Name");
        QCOMPARE(s->display, QStringLiteral("() { return \"\"; }"));
        s = suggest("csharp", QByteArray(cs).replace("public int Count", "public static void Main"), "public static void Main");
        QCOMPARE(s->text, QByteArray("()\n        {\n        }"));
        // Not inside a method, not for statements or keywords.
        QVERIFY(!suggest("csharp", kCSharpClass, "int count").has_value());
        QVERIFY(!suggest("csharp", QByteArray(cs).replace("public int Count", "public static"), "public static").has_value());
        QVERIFY(!suggest("csharp", QByteArray(cs).replace("public int Count", "return value"), "return value").has_value());
        // Braces on the same line where the file does it so.
        const QByteArray java = "class A {\n    void a() {\n    }\n    public int size\n}\n";
        QCOMPARE(suggest("java", java, "public int size")->text, QByteArray("() {\n        return 0;\n    }"));
        // Python: self in classes; JavaScript; C.
        const QByteArray py = QByteArray(kPythonClass).replace("    def greet(self, other):", "    def walk\n    def greet(self, other):");
        s = suggest("python", py, "def walk");
        QCOMPARE(s->text, QByteArray("(self):\n        pass"));
        QCOMPARE(s->caret, qsizetype(5));
        QCOMPARE(suggest("python", "def main", "def main")->text, QByteArray("():\n    pass"));
        QCOMPARE(suggest("javascript", "function load", "function load")->display, QStringLiteral("() { }"));
        QCOMPARE(suggest("c", "int main", "int main")->text, QByteArray("() {\n    return 0;\n}"));
        QCOMPARE(suggest("c", "char *name", "char *name")->display, QStringLiteral("() { return NULL; }"));
        QCOMPARE(suggest("php", "<?php\nfunction run", "function run")->text, QByteArray("()\n{\n}"));
        // Only at the end of a line.
        QVERIFY(!suggest("python", "def main x", "def main").has_value());
    }

    void hintsInTheEditor()
    {
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.restoreSession = false;
        settings.setValues(values);
        QVERIFY(values.editor.showHints); // on by default
        MainWindow window(&settings);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QFile file(dir.filePath("run.bat"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(kBatchVariables);
        file.close();
        window.openFiles({file.fileName()});
        EditorView *view = window.currentEditor();
        QTRY_VERIFY(view->structure()->tree() && !view->structure()->tree()->errors.empty());
        QAction *toggle = window.findChild<QAction *>("toggleHints");
        QVERIFY(toggle && toggle->isChecked());
        toggle->trigger();
        QVERIFY(!view->settings().showHints);
        QVERIFY(!settings.values().editor.showHints);
        toggle->trigger();
        QVERIFY(view->settings().showHints);

        // Signature ghost text: typing the name shows it, Tab inserts it with the caret in ().
        QFile cs(dir.filePath("Calc.cs"));
        QVERIFY(cs.open(QIODevice::WriteOnly));
        cs.write(kCSharpClass);
        cs.close();
        window.openFiles({cs.fileName()});
        view = window.currentEditor();
        QTRY_VERIFY(view->structure()->tree());
        const qint64 at = QByteArray(kCSharpClass).indexOf("\n\n        public void Run()") + 1; // the empty line
        view->setSelection(at, at);
        QTest::keyClicks(view, "        public bool Check");
        QTRY_COMPARE(view->inlineSuggestion(), QStringLiteral("() { return false; }"));
        QTest::keyClick(view, Qt::Key_Tab);
        const QByteArray now = view->document()->read(0, view->document()->size());
        QVERIFY2(now.contains("public bool Check()\n        {\n            return false;\n        }"), now.constData());
        QCOMPARE(view->caretPosition(), at + qint64(QByteArray("        public bool Check(").size()));
    }

    // ----------------------------------------------------------------

    static void writeFile(const QString &path, const QByteArray &content)
    {
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(content);
    }
    static QStringList hintTexts(const StructureTree &tree, const QByteArray &text)
    {
        QStringList list;
        for (const SyntaxError &e : tree.errors)
            list << QString::fromUtf8(text.mid(e.offset, e.length)) + QLatin1Char('/') + QString::number(int(e.severity));
        return list;
    }

    void programsAndLabels()
    {
#ifdef Q_OS_WIN
        QTemporaryDir dir;
        writeFile(dir.filePath("path/mytool.exe"), "MZ");
        writeFile(dir.filePath("path/cmd.exe"), "MZ");
        writeFile(dir.filePath("path/choice.exe"), "MZ");
        writeFile(dir.filePath("scripts/helper.cmd"), "@echo off\n");
        ProgramIndex::instance().setSearchPath({dir.filePath("path")});
        std::atomic_bool cancelled = false;
        const DescribedLanguage *batch = m_languages.get("batch");
        const StructureTree tree = batch->analyzeFile(kBatchChecks, dir.filePath("scripts/run.bat"), cancelled);
        // Programs not in the PATH (hints), labels that do not exist.
        QCOMPARE(hintTexts(tree, kBatchChecks), (QStringList{"missing-tool-xyz/2", "nowhere/2"}));
        for (const SyntaxError &e : tree.errors)
            QVERIFY2(e.message.contains("not found"), qPrintable(e.message));
        // The helper next to the script is missing in another folder.
        QFile::remove(dir.filePath("scripts/helper.cmd"));
        const StructureTree without = batch->analyzeFile(kBatchChecks, dir.filePath("scripts/run.bat"), cancelled);
        QVERIFY(hintTexts(without, kBatchChecks).contains("\"%~dp0helper.cmd\"/2"));
        // Programs in the completion.
        CompletionRequest request;
        request.before = "myto";
        const CompletionResult programs = batch->complete(request);
        QVERIFY(std::any_of(programs.items.begin(), programs.items.end(), [](const CompletionItem &i) { return i.label == "mytool"; }));
        ProgramIndex::instance().setSearchPath({});
#else
        // Shell scripts are checked against the PATH on Linux.
        std::atomic_bool cancelled = false;
        const QByteArray sh = "#!/bin/sh\nls -l\nnot-a-program-xyz --x\ncase $1 in\n  start) echo x;;\nesac\nf() { true; }\nf\n";
        const StructureTree tree = m_languages.get("shell")->analyzeFile(sh, QString(), cancelled);
        QCOMPARE(hintTexts(tree, sh), (QStringList{"not-a-program-xyz/2"}));
#endif
    }

    void includesMacrosAndConditions()
    {
        QTemporaryDir dir;
        writeFile(dir.filePath("inc/Own.nsh"), "!macro FromOwn p\n!macroend\n");
        std::atomic_bool cancelled = false;
        const StructureTree tree = m_languages.get("nsis")->analyzeFile(kNsisChecks, dir.filePath("setup.nsi"), cancelled);
        // The missing include (warning), a jump to a missing label, a macro with one argument too
        // few (warning), == with a number, = with a text, Goto to a missing label.
        QCOMPARE(hintTexts(tree, kNsisChecks).join(" | "),
                 QStringList({"\"Missing.nsh\"/1", "lower/2", "Local/1", "==/2", "=/2", "nowhere/2"}).join(" | "));
        // With every include there, unknown macros are reported too.
        const QByteArray unknown = QByteArray(kNsisChecks).replace("!include \"Missing.nsh\"\n", "").replace("FromOwn", "Unknown");
        const StructureTree tree2 = m_languages.get("nsis")->analyzeFile(unknown, dir.filePath("setup.nsi"), cancelled);
        QVERIFY(hintTexts(tree2, unknown).contains("Unknown/2"));
    }

    void tooltips()
    {
        const auto hover = [](const DescribedLanguage *language, const QByteArray &text, const QByteArray &at, int into = 0) {
            HoverRequest request;
            request.offset = text.indexOf(at) + into;
            request.lineStart = text.lastIndexOf('\n', request.offset - 1) + 1;
            qsizetype end = text.indexOf('\n', request.offset);
            if (end < 0)
                end = text.size();
            request.line = QByteArrayView(text).sliced(request.lineStart, end - request.lineStart);
            request.documentSize = text.size();
            request.read = [text](qint64 offset, qint64 length) { return text.mid(offset, length); };
            return language->hoverInfo(request);
        };
        const DescribedLanguage *batch = m_languages.get("batch");
        std::optional<HoverInfo> info = hover(batch, kBatchChecks, "choice /C");
        QVERIFY(info && info->text.startsWith("CHOICE ["));
        QVERIFY(info->text.contains("/M  "));
        info = hover(batch, kBatchChecks, "/C YN", 1); // an option: the syntax and that option
        QVERIFY(info && info->text.contains("/C  The keys"));
        QVERIFY(!info->text.contains("/M  "));
        // NSIS: what each argument of IntCmp is, and where the jumps go.
        const DescribedLanguage *nsis = m_languages.get("nsis");
        info = hover(nsis, kNsisChecks, "done +2", 1);
        QVERIFY(info);
        QVERIFY2(info->text.contains("$0  value 1"), qPrintable(info->text));
        QVERIFY2(info->text.contains("done  jump if equal → line 17"), qPrintable(info->text));
        QVERIFY2(info->text.contains("+2  jump if value 1 is less → line 9 (macros in between"), qPrintable(info->text));
        QVERIFY2(info->text.contains("lower  jump if value 1 is greater → Label lower not found"), qPrintable(info->text));
        const QByteArray target = QByteArray(kNsisChecks).mid(info->markStart, info->markEnd - info->markStart);
        QCOMPARE(target, QByteArray("  done:")); // the argument under the mouse
        info = hover(nsis, kNsisChecks, "StrCmp");
        QVERIFY(info->text.contains("(not given)") == false);
        QVERIFY(info->text.contains("0  jump if equal → line 9"));
        info = hover(nsis, kNsisChecks, "== 5");
        QVERIFY(info && info->text.startsWith("==  compares text"));
        // PowerShell: a cmdlet and its parameter.
        const QByteArray ps = "Get-ChildItem -Path C:\\ -Recurse\n";
        info = hover(m_languages.get("powershell"), ps, "Recurse");
        QVERIFY(info && info->text.contains("-Recurse  Also in subfolders"));
        QVERIFY(!hover(batch, "rem nothing\n", "nothing").has_value());
    }

    void inlayHintsAndOptions()
    {
        const auto inlays = [](const DescribedLanguage *language, const QByteArray &text, const QByteArray &at, const StructureTree *tree) {
            InlayRequest request;
            request.tree = tree;
            const qint64 offset = text.indexOf(at) + at.size();
            request.lineStart = text.lastIndexOf('\n', offset - 1) + 1;
            qsizetype end = text.indexOf('\n', offset);
            if (end < 0)
                end = text.size();
            request.line = QByteArrayView(text).sliced(request.lineStart, end - request.lineStart);
            request.caret = offset - request.lineStart;
            QStringList list;
            for (const InlayHint &h : language->inlayHints(request))
                list << h.text + QString::fromUtf8(request.line.sliced(h.offset).first(1).toByteArray());
            return list;
        };
        // NSIS instructions: the role of every argument.
        QCOMPARE(inlays(m_languages.get("nsis"), kNsisChecks, "IntCmp", nullptr),
                 (QStringList{"value 1:$", "value 2:5", "equal:d", "less:+", "greater:l"}));
        // Calls of functions of the file, while the caret is inside the brackets.
        const QByteArray cs = QByteArray(kCSharpClass).replace("int count", "int count = Sum(1, total)");
        const StructureTree tree = analyze(m_languages.get("csharp"), cs);
        QCOMPARE(inlays(m_languages.get("csharp"), cs, "Sum(1", &tree), (QStringList{"a:1", "b:t"}));
        QVERIFY(inlays(m_languages.get("csharp"), cs, "Sum(1, total)", &tree).isEmpty()); // after the bracket
        QVERIFY(inlays(m_languages.get("csharp"), cs, "Sum(int a", &tree).isEmpty());     // the declaration
        const QByteArray py = QByteArray(kPythonClass).replace("return self.", "return self.greet(x)");
        const StructureTree pyTree = analyze(m_languages.get("python"), py);
        QCOMPARE(inlays(m_languages.get("python"), py, "self.greet(", &pyTree), (QStringList{"other:x"}));

        // Options of the command on the line.
        CompletionRequest request;
        request.before = "choice /";
        request.typed = '/';
        QStringList labels;
        for (const CompletionItem &item : m_languages.get("batch")->complete(request).items)
            labels << item.label;
        QVERIFY2(labels.contains("/C") && labels.contains("/M"), qPrintable(labels.join(' ')));
        request.before = "Get-ChildItem -Re";
        request.typed = 'e';
        const CompletionResult ps = m_languages.get("powershell")->complete(request);
        QCOMPARE(ps.items.front().label, QStringLiteral("-Recurse"));
        QCOMPARE(ps.replaceBefore, qsizetype(3));
        // Cmdlets of the reference by name.
        request.before = "Invoke-Rest";
        request.typed = 0;
        const CompletionResult cmdlets = m_languages.get("powershell")->complete(request);
        QVERIFY(std::any_of(cmdlets.items.begin(), cmdlets.items.end(), [](const CompletionItem &i) { return i.label == "Invoke-RestMethod"; }));
    }

    void parameterNamesInTheEditor()
    {
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.restoreSession = false;
        settings.setValues(values);
        QVERIFY(values.editor.showInlayHints); // on by default
        MainWindow window(&settings);
        window.resize(900, 500);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        writeFile(dir.filePath("setup.nsi"), kNsisChecks);
        window.openFiles({dir.filePath("setup.nsi")});
        EditorView *view = window.currentEditor();
        QTRY_VERIFY(view->structure()->tree());
        const qint64 argument = QByteArray(kNsisChecks).indexOf("$0 5 done");
        const auto caretX = [view] { return static_cast<QWidget *>(view)->inputMethodQuery(Qt::ImCursorRectangle).toRect().left(); };
        QAction *toggle = window.findChild<QAction *>("toggleInlayHints");
        QVERIFY(toggle && toggle->isChecked());
        toggle->trigger(); // off
        view->setSelection(argument, argument);
        const int plain = caretX();
        toggle->trigger(); // on: the name in front of "$0" pushes it to the right
        QTRY_VERIFY(caretX() > plain + 10);
    }

    // On every line (the default, like VS Code) or only on the caret's line. Either way a click
    // never moves the text under the mouse: a selection keeps the names, and on the caret's line
    // they wait until a double-click could no longer follow, so it selects the word it aimed at.
    void parameterNamesOnEveryLineOrTheCaretsLine()
    {
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.restoreSession = false;
        QVERIFY(values.editor.inlayHintsAllLines); // every line by default
        settings.setValues(values);
        MainWindow window(&settings);
        window.resize(900, 500);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        writeFile(dir.filePath("setup.nsi"), kNsisChecks);
        window.openFiles({dir.filePath("setup.nsi")});
        EditorView *view = window.currentEditor();
        QTRY_VERIFY(view->structure()->tree());
        const QByteArray text(kNsisChecks);
        const qint64 done = text.indexOf("IntCmp $0 5 done +2 lower") + qint64(strlen("IntCmp $0 5 done +2 "));
        const auto caretRect = [view] { return static_cast<QWidget *>(view)->inputMethodQuery(Qt::ImCursorRectangle).toRect(); };
        const auto xOf = [&](qint64 offset) {
            view->setSelection(offset, offset);
            return caretRect().left();
        };
        const auto setMode = [&](bool show, bool allLines) {
            AppSettingsValues v = settings.values();
            v.editor.showInlayHints = show;
            v.editor.inlayHintsAllLines = allLines;
            settings.setValues(v); // the window applies it (AppSettings::changed)
        };
        setMode(false, true);
        const int plain = xOf(done);
        setMode(true, true);
        QTRY_VERIFY(xOf(done) > plain + 10);
        // Every line: the names stay where the caret is not, and with a selection.
        view->setSelection(0, 0);
        const int shifted = xOf(done);
        view->setSelection(done, done + 5);
        QCOMPARE(caretRect().left() > plain + 10, true);
        view->setSelection(0, 0);
        QTest::qWait(50);
        QCOMPARE(xOf(done), shifted);
        // The caret's line: a selection keeps them too.
        setMode(true, false);
        QTRY_VERIFY(xOf(done) > plain + 10);
        view->setSelection(done, done + 5);
        QTest::qWait(50);
        QVERIFY(caretRect().left() > plain + 10);
        // A double-click from another line selects the word drawn there ("lower", the last one), where the line has no
        // names yet (at "plain"); without waiting, the first click would show them and move the word.
        view->setSelection(done, done);
        const int rowY = caretRect().center().y();
        view->setSelection(0, 0);
        QTest::qWait(50);
        const QPoint target(plain + 3, rowY);
        // As a person clicks: the event loop runs between the two clicks.
        QTest::mousePress(view->viewport(), Qt::LeftButton, {}, target);
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, {}, target);
        QTest::qWait(60);
        {
            QMouseEvent second(QEvent::MouseButtonDblClick, QPointF(target), view->viewport()->mapToGlobal(QPointF(target)),
                               Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(view->viewport(), &second);
        }
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, {}, target);
        QCOMPARE(view->selectionStart(), done);
        QCOMPARE(view->caretPosition(), done + 5);
        // The names come after the double-click time and the word stays selected.
        QTRY_VERIFY_WITH_TIMEOUT(caretRect().left() > plain + 10, 3000);
        QCOMPARE(view->selectionStart(), done);
    }

    // ----------------------------------------------------------------

    // Languages inside languages: the HTML around PHP with its script and style, ASP's VBScript,
    // HTML's scripts. Each part is colored, folded and typed in its own language.
    void embeddedLanguages()
    {
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.restoreSession = false;
        settings.setValues(values);
        MainWindow window(&settings);
        window.resize(900, 500);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        const auto open = [&](const QString &name, const QByteArray &text) -> EditorView * {
            writeFile(dir.filePath(name), text);
            window.openFiles({dir.filePath(name)});
            EditorView *view = window.currentEditor();
            if (!QTest::qWaitFor([view] { return view->structure()->tree() && !view->structure()->isPending()
                                                  && !view->structure()->embedded().empty(); }))
                return nullptr;
            return view;
        };

        const QByteArray php = "<html>\n<body class=\"main\">\n<?php if ($a) { ?>\n<p><?= $name ?></p>\n"
                               "<script>\nlet x = 1; // js\n</script>\n<style>\np { color: red; }\n</style>\n"
                               "<?php } ?>\n</body>\n</html>\n";
        EditorView *view = open(QStringLiteral("page.php"), php);
        QVERIFY(view);
        const auto at = [](const QByteArray &text, const char *what) { return qint64(text.indexOf(what)); };
        QCOMPARE(view->format()->formatId(), QStringLiteral("php"));
        QCOMPARE(view->formatAt(at(php, "class") + 1)->formatId(), QStringLiteral("html"));
        QCOMPARE(view->formatAt(at(php, "$name") + 1)->formatId(), QStringLiteral("php"));
        QCOMPARE(view->formatAt(at(php, "let") + 1)->formatId(), QStringLiteral("javascript"));
        QCOMPARE(view->formatAt(at(php, "color") + 1)->formatId(), QStringLiteral("css"));
        QCOMPARE(view->tokenKindAt(at(php, "body")), TokenKind::Tag);
        QCOMPARE(view->tokenKindAt(at(php, "$name")), TokenKind::Variable);
        QCOMPARE(view->tokenKindAt(at(php, "if")), TokenKind::Keyword);
        QCOMPARE(view->tokenKindAt(at(php, "let")), TokenKind::Keyword);
        QCOMPARE(view->tokenKindAt(at(php, "// js")), TokenKind::Comment);
        QCOMPARE(view->tokenKindAt(at(php, "<p>") + 1), TokenKind::Tag);
        // Folding: the HTML elements and PHP's braces.
        QStringList regions;
        for (const FoldRegion &region : view->structure()->foldRegions())
            regions << QStringLiteral("%1-%2").arg(region.startLine).arg(region.endLine);
        QVERIFY2(regions.contains("1-11"), qPrintable(regions.join(' '))); // <body> ... </body>
        QVERIFY2(regions.contains("2-10"), qPrintable(regions.join(' '))); // { ... }

        // ASP: VBScript between <% %>.
        const QByteArray asp = "<%@ Language=\"VBScript\" %>\n<html>\n<% Dim name\nname = \"x\"\nIf name <> \"\" Then\n"
                               "  Response.Write name\nEnd If %>\n<p><%= name %></p>\n</html>\n";
        view = open(QStringLiteral("old.asp"), asp);
        QVERIFY(view);
        QCOMPARE(view->format()->formatId(), QStringLiteral("asp"));
        QCOMPARE(view->formatAt(at(asp, "Dim") + 1)->formatId(), QStringLiteral("vbscript"));
        QCOMPARE(view->tokenKindAt(at(asp, "Dim")), TokenKind::Keyword);
        QCOMPARE(view->tokenKindAt(at(asp, "Response")), TokenKind::Type);
        QCOMPARE(view->tokenKindAt(at(asp, "html")), TokenKind::Tag);
        QCOMPARE(view->tokenKindAt(at(asp, "<%=")), TokenKind::Directive);
        regions.clear();
        for (const FoldRegion &region : view->structure()->foldRegions())
            regions << QStringLiteral("%1-%2").arg(region.startLine).arg(region.endLine);
        QVERIFY2(regions.contains("4-6"), qPrintable(regions.join(' '))); // If ... End If

        // HTML: a script.
        const QByteArray html = "<html><script>\nconst a = 2;\n</script>\n<script type=\"text/template\">\n<b>x</b>\n</script></html>\n";
        view = open(QStringLiteral("page.html"), html);
        QVERIFY(view);
        QCOMPARE(view->formatAt(at(html, "const") + 1)->formatId(), QStringLiteral("javascript"));
        QCOMPARE(view->tokenKindAt(at(html, "const")), TokenKind::Keyword);
        QCOMPARE(view->formatAt(at(html, "<b>") + 1)->formatId(), QStringLiteral("html")); // a template stays text
        // Attributes: style="..." is CSS, onclick="..." and href="javascript:..." JavaScript.
        const QByteArray attributes = "<p style=\"color: red\" onclick=\"go(1)\" title=\"color: no\">\n"
                                      "<a href=\"javascript:void(0)\">x</a></p>\n<script>\nlet a;\n</script>\n";
        view = open(QStringLiteral("attributes.html"), attributes);
        QVERIFY(view);
        QCOMPARE(view->formatAt(at(attributes, "color") + 1)->formatId(), QStringLiteral("css"));
        QCOMPARE(view->tokenKindAt(at(attributes, "color")), TokenKind::Key);
        QCOMPARE(view->formatAt(at(attributes, "go(") + 1)->formatId(), QStringLiteral("javascript"));
        QCOMPARE(view->formatAt(at(attributes, "void") + 1)->formatId(), QStringLiteral("javascript"));
        QCOMPARE(view->tokenKindAt(at(attributes, "void")), TokenKind::Keyword);
        QCOMPARE(view->formatAt(at(attributes, "color: no") + 1)->formatId(), QStringLiteral("html")); // title is text
        QCOMPARE(view->tokenKindAt(at(attributes, "javascript:")), TokenKind::String);
    }

    void batchProgramsAreNoNumbers()
    {
        QCOMPARE(tokens(m_languages.get("batch"), "7z a x.zip 10"), QStringLiteral("7z=prog 10=num")); // a program call, cyan
    }

    // ----------------------------------------------------------------

    // Batch: the parts of statements, redirections and program calls are colored.
    void batchStatements()
    {
        const DescribedLanguage *b = m_languages.get("batch");
        QCOMPARE(tokens(b, "echo Hallo %USERNAME%, willkommen >> log.txt 2>&1"),
                 QStringLiteral("echo=cmd Hallo =str %USERNAME%=var , willkommen=str >>=op log.txt=str 2>&1=op"));
        QCOMPARE(tokens(b, "@echo off"), QStringLiteral("@=dir echo=cmd off=const"));
        QCOMPARE(tokens(b, "echo.>nul"), QStringLiteral("echo.=cmd >=op nul=str"));
        QCOMPARE(tokens(b, "set /p NAME=Ihr Name? "), QStringLiteral("set=cmd NAME=var ==op Ihr Name? =str"));
        QCOMPARE(tokens(b, "bin\\PrintText.exe \"%~1\" /q"), QStringLiteral("bin\\PrintText.exe=prog \"%~1\"=str"));
        QCOMPARE(tokens(b, "if exist x (copy a b) else (goto fail)"),
                 QStringLiteral("if=kw exist=kw (=br copy=prog )=br else=kw (=br goto=kw fail=label )=br"));
        QCOMPARE(tokens(b, "echo a^>b"), QStringLiteral("echo=cmd a^>b=str")); // escaped: no redirection
        QCOMPARE(tokens(b, "rem echo x > y"), QStringLiteral("rem echo x > y=com"));
    }

    void batchHintsAndTooltips()
    {
        const DescribedLanguage *b = m_languages.get("batch");
        const auto inlays = [b](const QByteArray &line) {
            InlayRequest request;
            request.line = line;
            request.caret = line.size();
            QStringList list;
            for (const InlayHint &h : b->inlayHints(request))
                list << h.text + QString::fromUtf8(line.mid(h.offset, 1));
            return list;
        };
        QCOMPARE(inlays("echo Fertig >> build.log 2>&1"), (QStringList{"text:F", "append to:>", "errors to output:2"}));
        QCOMPARE(inlays("set /p NAME=Name? "), (QStringList{"variable:N", "prompt:N"}));
        QCOMPARE(inlays("for /f \"tokens=1,2\" %%a in (list.txt) do echo %%a"),
                 (QStringList{"options:\"", "variable:%", "set:l", "text:%"}));
        QCOMPARE(inlays("curl -o out.html https://example.org"), (QStringList{"file:o", "URL:h"}));
        QCOMPARE(inlays("dir 2>nul"), (QStringList{"errors to:2"}));
        const auto hover = [b](const QByteArray &line, const QByteArray &at) {
            HoverRequest request;
            request.line = line;
            request.offset = line.indexOf(at);
            const std::optional<HoverInfo> info = b->hoverInfo(request);
            return info ? info->text : QString();
        };
        QVERIFY(hover("echo x >> log.txt", ">>").startsWith(">>  Appends"));
        QVERIFY(hover("if %ERRORLEVEL% neq 0 exit /b 1", "ERRORLEVEL").contains("exit code"));
        QVERIFY(hover("start \"\" app.exe", "\"\"").contains("window title"));
    }

    void batchCompletion()
    {
        const DescribedLanguage *b = m_languages.get("batch");
        const QByteArray text = "@echo off\n:build\nfor %%F in (*.txt) do echo %%~nF\ngoto \n:done\nexit /b\n";
        const auto complete = [&](const QByteArray &line, char32_t typed) {
            QByteArray all = text;
            all.replace("goto \n", line + "\n");
            CompletionRequest r;
            r.offset = all.indexOf(line) + line.size();
            r.before = QByteArrayView(all).sliced(all.indexOf(line), line.size());
            r.after = "\n";
            r.read = [all](qint64 offset, qint64 length) { return all.mid(offset, length); };
            r.typed = typed;
            QStringList list;
            for (const CompletionItem &item : b->complete(r).items)
                list << item.label;
            return list;
        };
        // Labels after goto and call :, with the built-in :eof.
        QCOMPARE(complete("goto ", ' '), (QStringList{"build", "done", "eof"}));
        QCOMPARE(complete("goto :d", 'd'), (QStringList{"done"}));
        QCOMPARE(complete("call :", ':'), (QStringList{"build", "done", "eof"}));
        // Loop variables and the modifiers of variables.
        QCOMPARE(complete("echo %%", '%'), (QStringList{"%%F", "%%~"}));
        QVERIFY(complete("echo %%~", '~').contains("%%~nxF"));
        QVERIFY(complete("cd /d %~d", 'd').contains("%~dp0"));
        // A typed % opens the variables (with what they hold), a closing one does not.
        const QStringList variables = complete("echo %", '%');
        QVERIFY(variables.contains("%ERRORLEVEL%"));
        QVERIFY(complete("echo %CD%", '%').isEmpty());
    }

    void batchRedirectionGhostText()
    {
        const DescribedLanguage *b = m_languages.get("batch");
        const QByteArray earlier = "@echo off\necho start >> \"%TEMP%\\setup.log\" 2>&1\necho fehler 2>> errors.txt\n";
        const auto suggest = [&](const QByteArray &line) -> QByteArray {
            const QByteArray all = earlier + line + "\n";
            CompletionRequest r;
            r.offset = earlier.size() + line.size();
            r.before = QByteArrayView(all).sliced(earlier.size(), line.size());
            r.after = "\n";
            r.read = [all](qint64 offset, qint64 length) { return all.mid(offset, length); };
            const std::optional<InlineSuggestion> s = b->suggestInline(r);
            return s ? s->text : QByteArray("-");
        };
        QCOMPARE(suggest("echo weiter >>"), QByteArray(" \"%TEMP%\\setup.log\""));
        QCOMPARE(suggest("echo weiter > "), QByteArray("\"%TEMP%\\setup.log\""));
        QCOMPARE(suggest("del x.tmp 2>>"), QByteArray(" errors.txt"));
        QCOMPARE(suggest("copy a b >nul 2>&"), QByteArray("1"));
        QCOMPARE(suggest("echo warnung 1>&"), QByteArray("2"));
        QCOMPARE(suggest("echo weiter >> \"%TEMP%\\setup.log\" "), QByteArray("2>&1"));
        QCOMPARE(suggest("echo a > b"), QByteArray("-")); // not inside a word
    }

    // NSIS: macro names, variables, LogicLib; the parameters of the file's macros.
    void nsisMacros()
    {
        const DescribedLanguage *n = m_languages.get("nsis");
        QCOMPARE(tokens(n, "!macro Greet who where"), QStringLiteral("!macro=dir Greet=type  who where=var"));
        QCOMPARE(tokens(n, "!insertmacro Greet \"World\" here"), QStringLiteral("!insertmacro=dir Greet=type \"World\"=str"));
        QCOMPARE(tokens(n, "Var /GLOBAL Count"), QStringLiteral("Var=cmd /GLOBAL=attr Count=var"));
        QCOMPARE(tokens(n, "nsDialogs::Create 1018"), QStringLiteral("nsDialogs::Create=cmd 1018=num"));
        // Plugin calls have their own reference entries.
        {
            const QByteArray line = "  nsExec::ExecToLog /OEM '\"$INSTDIR\\a.exe\" /x'";
            InlayRequest request;
            request.line = line;
            request.caret = line.size();
            QStringList list;
            for (const InlayHint &h : n->inlayHints(request))
                list << h.text + QString::fromUtf8(line.mid(h.offset, 1));
            QCOMPARE(list, (QStringList{"command:'"}));
            HoverRequest hover;
            hover.line = line;
            hover.offset = 6;
            const auto info = n->hoverInfo(hover);
            QVERIFY(info);
            QVERIFY2(info->text.contains("install log"), qPrintable(info->text));
        }
        const QByteArray text = "!macro Greet who where\n!macroend\n!define Hello \"!insertmacro Greet\"\nFunction .onInit\n"
                                "  !insertmacro Greet \"World\" $0\n  ${Hello} a b\nFunctionEnd\n";
        const StructureTree tree = analyze(n, text);
        const auto inlays = [&](const QByteArray &at) {
            InlayRequest request;
            request.tree = &tree;
            const qint64 offset = text.indexOf(at);
            request.lineStart = text.lastIndexOf('\n', offset) + 1;
            request.line = QByteArrayView(text).sliced(request.lineStart, text.indexOf('\n', offset) - request.lineStart);
            request.caret = offset - request.lineStart;
            QStringList list;
            for (const InlayHint &h : n->inlayHints(request))
                list << h.text + QString::fromUtf8(request.line.sliced(h.offset).first(1).toByteArray());
            return list;
        };
        QCOMPARE(inlays("!insertmacro Greet \"World\""), (QStringList{"who:\"", "where:$"}));
        QCOMPARE(inlays("${Hello} a b"), (QStringList{"who:a", "where:b"}));
    }

    // C, C++, C#: the parameter names of the standard library's functions.
    void libraryFunctions()
    {
        const auto inlays = [this](const char *id, const QByteArray &line) {
            // Inside a function body, where calls are.
            const DescribedLanguage *language = m_languages.get(id);
            const QByteArray text = QByteArray(id) == "vbnet" ? "Sub F()\n" + line + "\nEnd Sub\n" : "void f(void)\n{\n" + line + "\n}\n";
            const StructureTree tree = analyze(language, text);
            InlayRequest request;
            request.tree = &tree;
            request.lineStart = text.indexOf(line);
            request.line = line;
            request.caret = line.indexOf('(') + 1;
            QStringList list;
            for (const InlayHint &h : language->inlayHints(request))
                list << h.text + QString::fromUtf8(line.mid(h.offset, 1));
            return list;
        };
        QCOMPARE(inlays("c", "    memcpy(buffer, source, 16);"), (QStringList{"dest:b", "src:s", "count:1"}));
        QCOMPARE(inlays("c", "    printf(\"%d\", value);"), (QStringList{"format:\""}));
        QCOMPARE(inlays("cpp", "    std::sort(v.begin(), v.end(), less);"), (QStringList{"first:v", "last:v", "comp:l"}));
        QCOMPARE(inlays("cpp", "    strncpy(a, b, 3);"), (QStringList{"dest:a", "src:b", "count:3"}));
        QCOMPARE(inlays("csharp", "        File.WriteAllText(target, text);"), (QStringList{"path:t", "contents:t"}));
        QCOMPARE(inlays("csharp", "        System.IO.File.WriteAllText(target, text, Encoding.UTF8);"),
                 (QStringList{"path:t", "contents:t", "encoding:E"}));
        QCOMPARE(inlays("vbnet", "    MsgBox(\"Fertig\", vbOKOnly, \"Setup\")"), (QStringList{"Prompt:\"", "Buttons:v", "Title:\""}));
        // Completion after a class, a tooltip with the overloads.
        const DescribedLanguage *cs = m_languages.get("csharp");
        CompletionRequest r;
        r.before = "        Console.Wri";
        r.after = "\n";
        QStringList names;
        for (const CompletionItem &item : cs->complete(r).items)
            names << item.label;
        QCOMPARE(names, (QStringList{"Write", "WriteLine"}));
        HoverRequest h;
        h.line = "Math.Max(a, b)";
        h.offset = 6;
        QVERIFY(cs->hoverInfo(h)->text.startsWith("Math.Max("));
    }

    // Syntax errors: brackets, strings, ";" in C# and Java; "line:column message" (1-based).
    void syntaxChecks()
    {
        const auto errors = [this](const char *id, const QByteArray &text) {
            const StructureTree tree = analyze(m_languages.get(id), text);
            QStringList list;
            for (const SyntaxError &e : tree.errors) {
                if (e.severity != SyntaxError::Severity::Error)
                    continue;
                const qint64 lineStart = e.offset > 0 ? text.lastIndexOf('\n', e.offset - 1) + 1 : 0;
                list << QStringLiteral("%1:%2 %3").arg(text.left(e.offset).count('\n') + 1).arg(e.offset - lineStart + 1).arg(e.message);
            }
            return list;
        };
        const QByteArray good = "using System;\n"
                                "namespace N\n{\n"
                                "    [Serializable]\n"
                                "    public class A : B\n    {\n"
                                "        public int X { get; set; }\n"
                                "        public int Y => 2;\n"
                                "        private readonly int[] items = { 1, 2 };\n"
                                "        public static T Get<T>(T x)\n            where T : class\n        {\n"
                                "            if (x == null)\n                return null;\n"
                                "            else\n                Console.WriteLine(\"(\" + x);\n"
                                "            var q = from i in items\n                    where i > 1\n                    select i;\n"
                                "            var list = items\n                .Where(i => i > 0)\n                .ToList();\n"
                                "            var p = new Point { X = 1, Y = 2 };\n"
                                "            var s = x switch\n            {\n                1 => \"a\",\n                _ => \"b\"\n            };\n"
                                "            Action a = () =>\n            {\n                Run(1,\n                    2);\n            };\n"
                                "            string v = @\"multi\n line\";\n"
                                "            char c = '{';\n"
                                "            switch (v)\n            {\n                case \"a\":\n                    break;\n            }\n"
                                "            return x; // done }\n"
                                "        }\n    }\n"
                                "    enum Color\n    {\n        Red,\n        Green\n    }\n}\n";
        QCOMPARE(errors("csharp", good), QStringList());
        // Strings inside the code of an interpolated string ($"{(ok ? "a" : "b")}", `${f("x")}`).
        const QByteArray interpolated = "class A\n{\n    void F()\n    {\n        Console.WriteLine($\"{(ok ? \"PASS\" : \"FAIL\")}: {what}\");\n    }\n}\n";
        QVERIFY2(errors("csharp", interpolated).isEmpty(),
                 qPrintable(tokens(m_languages.get("csharp"), "        Console.WriteLine($\"{(ok ? \"PASS\" : \"FAIL\")}: {what}\");")));
        const QString templateLine = tokens(m_languages.get("javascript"), "a = `${f(\"}\")} x`; b = 1;");
        QVERIFY2(templateLine.endsWith(QLatin1String("1=num")), qPrintable(templateLine));
        // Missing ";" (at the gap), ")" and "}", an open string, a bracket that closes nothing.
        QCOMPARE(errors("csharp", "class A\n{\n    void F()\n    {\n        int x = 1\n        Console.WriteLine(x;\n"
                                  "        if (x > 0 {\n            x++;\n        }\n        string s = \"open;\n    }\n}\n}\n"),
                 (QStringList{"5:18 Missing ;", "6:28 Missing )", "7:18 Missing )", "10:20 The string is not closed", "13:1 } closes nothing"}));
        QCOMPARE(errors("csharp", "class A\n{\n    void F()\n    {\n        G();\n"), (QStringList{"5:13 Missing }", "5:13 Missing }"}));
        QCOMPARE(errors("java", "class A {\n    void f() {\n        int x = 1\n        System.out.println(x);\n    }\n}\n"),
                 (QStringList{"3:18 Missing ;"}));
        QCOMPARE(errors("c", "int main(void)\n{\n    printf(\"%d\", (1 + 2);\n    return 0;\n}\n"), (QStringList{"3:25 Missing )"}));
        QCOMPARE(errors("cpp", "/* open\nint x;\n"), (QStringList{"1:1 The comment is not closed"}));
        // More languages: brackets, strings, block words.
        QCOMPARE(errors("python", "def f(a):\n    print(a, (1 + 2)\n    return a\n"), (QStringList{"2:21 Missing )"}));
        QCOMPARE(errors("javascript", "const r = /\\(\\d+\\)/g;\nconst x = (a + b) / 2 / c;\nfoo(r, [1, 2;\n"),
                 (QStringList{"3:13 Missing )", "3:13 Missing ]"}));
        QCOMPARE(errors("typescript", "const s = `a ${f(\")\")} b`;\nlet m: Map<string, number> = new Map();\n"), QStringList());
        QCOMPARE(errors("vbnet", "Module M\n    Sub Main()\n        If x > 1 Then\n            y = 2\n    End Sub\nEnd Module\n"),
                 (QStringList{"5:5 Missing End If"}));
        QCOMPARE(errors("vbnet", "Module M\n    Sub Main()\n        If x > 1 Then y = 2\n        Dim f = Function(n) n * 2\n    End Sub\nEnd Module\n"),
                 QStringList());
        QCOMPARE(errors("lua", "function f(x)\n  if x then\n    return 1\nend\n"), (QStringList{"4:4 Missing end"}));
        QCOMPARE(errors("ruby", "def f\n  x = %w[a b]\n  y = \"#{h[\"k\"]}\"\nend\nend\n"), (QStringList{"5:1 end closes nothing"}));
        QCOMPARE(errors("pascal", "program P;\nbegin\n  if X then\n  begin\n    Y;\nend.\n"), (QStringList{"6:5 Missing end"}));
    }

    // No false alarms in real code: the C# bindings, the C++ sources, the PHP test projects.
    void syntaxChecksOnRealCode()
    {
        QStringList problems;
        const auto scan = [&](const QString &folder, const QStringList &filters, const char *id) {
            QDirIterator it(QStringLiteral(WPLUS_SOURCE_DIR "/") + folder, filters, QDir::Files, QDirIterator::Subdirectories);
            while (it.hasNext()) {
                const QString path = it.next();
                if (path.contains(QLatin1String("/obj/")) || path.contains(QLatin1String("/bin/")))
                    continue;
                QFile file(path);
                QVERIFY(file.open(QIODevice::ReadOnly));
                const QByteArray text = file.readAll();
                for (const SyntaxError &e : analyze(m_languages.get(id), text).errors)
                    if (e.severity == SyntaxError::Severity::Error && problems.size() < 30)
                        problems << QStringLiteral("%1:%2 %3").arg(path).arg(text.left(e.offset).count('\n') + 1).arg(e.message);
            }
        };
        scan(QStringLiteral("bindings/csharp"), {QStringLiteral("*.cs")}, "csharp");
        scan(QStringLiteral("src"), {QStringLiteral("*.cpp"), QStringLiteral("*.h")}, "cpp");
        scan(QStringLiteral("assets-test/api/projects"), {QStringLiteral("*.php")}, "php");
        scan(QStringLiteral("assets-test/samples/code"), {QStringLiteral("*.js")}, "javascript");
        scan(QStringLiteral("assets-test/samples/css"), {QStringLiteral("*.css")}, "css");
        // One tricky but valid file per language (assets-test/languages).
        const std::pair<const char *, const char *> corpus[] = {
            {"*.py", "python"}, {"*.js", "javascript"}, {"*.ts", "typescript"}, {"*.go", "go"}, {"*.swift", "swift"},
            {"*.m", "objc"}, {"*.as", "actionscript"}, {"*.lua", "lua"}, {"*.sql", "sql"}, {"*.css", "css"},
            {"*.psc", "papyrus"}, {"*.vb", "vbnet"}, {"*.vbs", "vbscript"}, {"*.pas", "pascal"}, {"*.rb", "ruby"},
            {"*.c", "pseudoc"}, {"*.yar", "yara"}};
        for (const auto &[filter, id] : corpus)
            scan(QStringLiteral("assets-test/languages"), {QLatin1String(filter)}, id);
        QVERIFY(QDir(QStringLiteral(WPLUS_SOURCE_DIR "/assets-test/languages")).entryList(QDir::Files).size() >= 15);
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join(QLatin1Char('\n'))));
    }

    // JavaScript, TypeScript, Java, Python, PHP: functions, and methods of any object by their name.
    void moreLibraryFunctions()
    {
        const auto inlays = [this](const char *id, const QByteArray &line) {
            const DescribedLanguage *language = m_languages.get(id);
            const QByteArray lang(id);
            QByteArray text;
            if (lang == "python")
                text = "def f():\n" + line + "\n";
            else if (lang == "php")
                text = "<?php\nfunction f() {\n" + line + "\n}\n";
            else if (lang == "java")
                text = "class A {\n    void f() {\n" + line + "\n    }\n}\n";
            else
                text = "function f() {\n" + line + "\n}\n";
            const StructureTree tree = analyze(language, text);
            InlayRequest request;
            request.tree = &tree;
            request.lineStart = text.indexOf(line);
            request.line = line;
            request.caret = line.indexOf('(') + 1;
            QStringList list;
            for (const InlayHint &h : language->inlayHints(request))
                list << h.text + QString::fromUtf8(line.mid(h.offset, 1));
            return list;
        };
        QCOMPARE(inlays("javascript", "    setTimeout(run, 100);"), (QStringList{"callback:r", "delay:1"}));
        QCOMPARE(inlays("javascript", "    items.map(x => x * 2);"), (QStringList{"callback:x"}));
        QCOMPARE(inlays("javascript", "    el.addEventListener(\"click\", go);"), (QStringList{"type:\"", "listener:g"}));
        QCOMPARE(inlays("javascript", "    text.slice(1, 3);"), (QStringList{"start:1", "end:3"})); // Array and String agree
        QCOMPARE(inlays("javascript", "    list.indexOf(a);"), QStringList()); // they do not: no guess
        QCOMPARE(inlays("typescript", "    JSON.stringify(data, null, 2);"), (QStringList{"value:d", "replacer:n", "space:2"}));
        QCOMPARE(inlays("python", "    print(a, b)"), (QStringList{"objects:a"})); // *objects takes them all
        QCOMPARE(inlays("python", "    os.path.join(base, name)"), (QStringList{"path:b", "paths:n"}));
        QCOMPARE(inlays("python", "    line.split(\",\")"), (QStringList{"sep:\""}));
        QCOMPARE(inlays("python", "    subprocess.run(cmd, check=True)"), (QStringList{"args:c"}));
        QCOMPARE(inlays("java", "        name.substring(1, 3);"), (QStringList{"beginIndex:1", "endIndex:3"}));
        QCOMPARE(inlays("java", "        map.put(k, v);"), (QStringList{"key:k", "value:v"}));
        QCOMPARE(inlays("php", "    $s = str_replace(\"a\", \"b\", $t);"), (QStringList{"$search:\"", "$replace:\"", "$subject:$"}));
        QCOMPARE(inlays("php", "    $st = $db->prepare($sql);"), (QStringList{"$query:$"}));
        QCOMPARE(inlays("php", "    $s = sprintf(\"%d %d\", $a, $b);"), (QStringList{"$format:\"", "$values:$"}));
        // A method the file defines itself is not the library's.
        {
            const DescribedLanguage *py = m_languages.get("python");
            const QByteArray text = "class A:\n    def split(self, parts, size):\n        pass\n    def g(self):\n        self.split(a, b)\n";
            const StructureTree tree = analyze(py, text);
            const QByteArray line = "        self.split(a, b)";
            InlayRequest request;
            request.tree = &tree;
            request.lineStart = text.indexOf(line);
            request.line = line;
            request.caret = line.indexOf('(') + 1;
            QStringList list;
            for (const InlayHint &h : py->inlayHints(request))
                list << h.text;
            QCOMPARE(list, (QStringList{"parts:", "size:"}));
        }
        // Tooltips: one method, or the methods of several types with that name.
        const auto hover = [this](const char *id, const QByteArray &line, const QByteArray &word) {
            HoverRequest h;
            h.line = line;
            h.offset = line.indexOf(word) + 1;
            const std::optional<HoverInfo> info = m_languages.get(id)->hoverInfo(h);
            return info ? info->text : QString();
        };
        QVERIFY(hover("python", "x = line.split(',')", "split").startsWith("str.split("));
        const QString indexOf = hover("javascript", "list.indexOf(a)", "indexOf");
        QVERIFY2(indexOf.contains("Array.prototype.indexOf(") && indexOf.contains("String.prototype.indexOf("), qPrintable(indexOf));
        QVERIFY(hover("php", "$st = $db->prepare($sql);", "prepare").startsWith("PDO.prepare("));
        QVERIFY(hover("typescript", "Math.max(a, b)", "max").startsWith("Math.max("));
        // Completion after a module or an object.
        const auto complete = [this](const char *id, const QByteArray &before) {
            CompletionRequest r;
            r.before = before;
            r.after = "\n";
            QStringList names;
            for (const CompletionItem &item : m_languages.get(id)->complete(r).items)
                names << item.label;
            return names;
        };
        QVERIFY(complete("python", "    os.path.jo").contains("join"));
        QVERIFY(complete("javascript", "    Math.ma").contains("max"));
        QVERIFY(complete("java", "        Collections.so").contains("sort"));
    }

    // Programs the scripts call: git with subcommands, curl options with values, PrintText.
    void programReferences()
    {
        const DescribedLanguage *b = m_languages.get("batch");
        const auto inlays = [b](const QByteArray &line) {
            InlayRequest request;
            request.line = line;
            request.caret = line.size();
            QStringList list;
            for (const InlayHint &h : b->inlayHints(request))
                list << h.text + QString::fromUtf8(line.mid(h.offset, 1));
            return list;
        };
        QCOMPARE(inlays("git clone https://example.org/x.git src"), (QStringList{"repository:h", "directory:s"}));
        QCOMPARE(inlays("git commit -m \"Fix\""), (QStringList{"message:\""}));
        QCOMPARE(inlays("bin\\PrintText.exe -ol 3 Fertig mit allem"), (QStringList{"rows up:3", "text:F"}));
        const auto complete = [b](const QByteArray &line, char32_t typed) {
            CompletionRequest r;
            r.before = line;
            r.after = "\n";
            r.typed = typed;
            QStringList list;
            for (const CompletionItem &item : b->complete(r).items)
                list << item.label;
            return list;
        };
        const QStringList git = complete("git ", ' ');
        QVERIFY(git.contains("commit") && git.contains("clone") && git.contains("push"));
        QVERIFY(complete("git com", 'm').contains("commit"));
        QVERIFY(complete("git commit --am", 'm').contains("--amend"));
        QVERIFY(complete("PrintText --b", 'b').contains("--box"));
        HoverRequest h;
        h.line = "git commit -m x";
        h.offset = 5;
        QVERIFY(b->hoverInfo(h)->text.contains("commit"));
    }

    // ----------------------------------------------------------------

    void goToDefinition_data()
    {
        QTest::addColumn<QString>("language");
        QTest::addColumn<QByteArray>("text");
        QTest::addColumn<QByteArray>("click"); // the word clicked (its first occurrence after "at")
        QTest::addColumn<QByteArray>("at");
        QTest::addColumn<QByteArray>("target"); // the line the definition is on (start)
        const QByteArray nsis = "!macro Greet who\n!macroend\nFunction Helper\nFunctionEnd\nFunction .onInit\n  IntCmp $0 5 done\n  !insertmacro Greet x\n  Call Helper\n  Goto done\n  done:\nFunctionEnd\n";
        QTest::newRow("nsis macro") << "nsis" << nsis << QByteArray("Greet") << QByteArray("!insertmacro") << QByteArray("!macro Greet");
        QTest::newRow("nsis goto") << "nsis" << nsis << QByteArray("done") << QByteArray("Goto") << QByteArray("  done:");
        QTest::newRow("nsis jump argument") << "nsis" << nsis << QByteArray("done") << QByteArray("IntCmp") << QByteArray("  done:");
        QTest::newRow("nsis call") << "nsis" << nsis << QByteArray("Helper") << QByteArray("Call") << QByteArray("Function Helper");
        const QByteArray bat = "@echo off\nset target=x\ncall :build-all\ngoto Ende\n:build-all\necho %target%\nexit /b\n:ende\n";
        QTest::newRow("batch call") << "batch" << bat << QByteArray("build-all") << QByteArray("call") << QByteArray(":build-all");
        QTest::newRow("batch goto, case") << "batch" << bat << QByteArray("Ende") << QByteArray("goto") << QByteArray(":ende");
        QTest::newRow("batch variable") << "batch" << bat << QByteArray("target") << QByteArray("echo %") << QByteArray("set target");
        const QByteArray sh = "#!/bin/bash\ngreet() {\n  echo hi\n}\nname=x\ngreet \"$name\"\n";
        QTest::newRow("shell function") << "shell" << sh << QByteArray("greet") << QByteArray("hi\n}") << QByteArray("greet() {");
        QTest::newRow("shell variable") << "shell" << sh << QByteArray("name") << QByteArray("greet \"") << QByteArray("name=x");
        const QByteArray ps = "function Show-Thing($x) { $x }\n$value = 1\nShow-Thing $value\n";
        QTest::newRow("powershell function") << "powershell" << ps << QByteArray("Show-Thing") << QByteArray("$value = 1") << QByteArray("function Show-Thing");
        QTest::newRow("powershell variable") << "powershell" << ps << QByteArray("value") << QByteArray("Show-Thing $") << QByteArray("$value = 1");
        const QByteArray cs = QByteArray(kCSharpClass).replace("int count", "int count = Sum(1, total)");
        QTest::newRow("csharp method") << "csharp" << cs << QByteArray("Sum") << QByteArray("int count") << QByteArray("        public int Sum");
        QTest::newRow("csharp field") << "csharp" << cs << QByteArray("total") << QByteArray("Sum(1") << QByteArray("        private int total");
        const QByteArray py = QByteArray(kPythonClass).replace("return self.", "return self.name");
        QTest::newRow("python member") << "python" << py << QByteArray("name") << QByteArray("return self.") << QByteArray("        self.name = name");
    }
    void goToDefinition()
    {
        QFETCH(QString, language);
        QFETCH(QByteArray, text);
        QFETCH(QByteArray, click);
        QFETCH(QByteArray, at);
        QFETCH(QByteArray, target);
        const DescribedLanguage *l = m_languages.get(language);
        const StructureTree tree = analyze(l, text);
        HoverRequest request;
        request.tree = &tree;
        request.offset = text.indexOf(click, text.indexOf(at)) + 1;
        QVERIFY(request.offset > 0);
        request.lineStart = text.lastIndexOf('\n', request.offset - 1) + 1;
        qsizetype end = text.indexOf('\n', request.offset);
        request.line = QByteArrayView(text).sliced(request.lineStart, end - request.lineStart);
        request.documentSize = text.size();
        request.read = [text](qint64 offset, qint64 length) { return text.mid(offset, length); };
        const std::optional<DefinitionTarget> found = l->definitionAt(request);
        QVERIFY(found.has_value());
        QCOMPARE(text.mid(found->wordStart, found->wordEnd - found->wordStart), click);
        const qint64 lineStart = text.lastIndexOf('\n', found->offset - 1) + 1;
        QVERIFY2(text.mid(lineStart).startsWith(target), text.mid(lineStart, 40).constData());
        // On the definition itself there is nowhere to go.
        request.offset = found->offset;
        request.lineStart = lineStart;
        end = text.indexOf('\n', lineStart);
        request.line = QByteArrayView(text).sliced(lineStart, end - lineStart);
        const std::optional<DefinitionTarget> self = l->definitionAt(request);
        QVERIFY(!self || self->offset != found->offset);
    }

    void goToDefinitionInTheEditor()
    {
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.restoreSession = false;
        settings.setValues(values);
        MainWindow window(&settings);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        const QByteArray bat = "@echo off\ngoto ende\necho skipped\n:ende\necho done\n";
        writeFile(dir.filePath("run.bat"), bat);
        window.openFiles({dir.filePath("run.bat")});
        EditorView *view = window.currentEditor();
        QTRY_VERIFY(view->structure()->tree());
        const qint64 word = bat.indexOf("goto ende") + 5;
        view->setSelection(word + 4, word + 4); // F12 with the caret right after the word
        window.findChild<QAction *>("goToDefinition")->trigger();
        QCOMPARE(view->selectedBytes(), QByteArray("ende"));
        QCOMPARE(view->caretPosition(), qint64(bat.indexOf(":ende") + 5));
        // Ctrl+Click shows the word as a link and jumps.
        QVERIFY(view->definitionAt(word + 1).has_value());
        QVERIFY(!view->definitionAt(bat.indexOf("skipped")).has_value());
    }

    void inTheEditor()
    {
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.restoreSession = false;
        settings.setValues(values);
        MainWindow window(&settings);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QFile file(dir.filePath("setup.nsi"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(kNsisScript);
        file.close();
        window.openFiles({file.fileName()});
        QTRY_VERIFY(window.currentEditor() && window.currentEditor()->format());
        QCOMPARE(window.currentEditor()->format()->formatId(), QStringLiteral("nsis"));
    }
};

QTEST_MAIN(TestLanguages)
#include "tst_languages.moc"
