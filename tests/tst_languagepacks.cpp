// Language packs and the language engine for plugins (API 1.39): a plugin's
// descriptions and a language it makes with the engine get every feature of the built-in
// languages.

#include "TestUtil.h"
#include "app/PluginManager.h"
#include "editor/DisplayFilterSet.h"
#include "editor/FormatRegistry.h"

#include <QMenu>
#include <QSettings>
#include <QSignalSpy>
#include <QtTest>

using namespace wplus;

namespace {

const QString kPack = QStringLiteral("org.wplus.test.languagepack");

StructureTree analyze(FormatPlugin *format, const QByteArray &text)
{
    const std::atomic_bool cancelled{false};
    return format->analyzeFile(text, QString(), cancelled);
}

// "line:column message" of every finding.
QStringList findings(const StructureTree &tree, const QByteArray &text)
{
    QStringList out;
    for (const SyntaxError &e : tree.errors) {
        const qsizetype lineStart = e.offset > 0 ? text.lastIndexOf('\n', e.offset - 1) + 1 : 0;
        out << QStringLiteral("%1:%2 %3").arg(text.left(e.offset).count('\n') + 1).arg(e.offset - lineStart + 1).arg(e.message);
    }
    return out;
}

CompletionRequest request(const QByteArray &text, const QByteArray &marker, const StructureTree &tree)
{
    CompletionRequest r;
    r.tree = &tree;
    r.offset = text.indexOf(marker) + marker.size();
    const qsizetype lineStart = text.lastIndexOf('\n', r.offset - 1) + 1;
    r.before = QByteArrayView(text).sliced(lineStart, r.offset - lineStart);
    r.after = QByteArrayView(text).sliced(r.offset);
    r.read = [text](qint64 offset, qint64 length) { return text.mid(offset, length); };
    r.lineEnding = "\n";
    r.indentUnit = "    ";
    return r;
}

} // namespace

class TestLanguagePacks : public QObject
{
    Q_OBJECT

    QTemporaryDir m_dir;

    struct Host
    {
        explicit Host(const QString &ini)
            : storage(ini, QSettings::IniFormat)
            , manager(storage, &filters, &formats, &menu, nullptr, [] { return nullptr; }, nullptr)
        {
        }
        QSettings storage;
        DisplayFilterSet filters;
        FormatRegistry formats;
        QMenu menu;
        PluginManager manager;
    };
    QStringList directories() const { return {PluginManager::bundledDirectory(), QStringLiteral(WPLUS_LANGUAGE_PACK_DIR)}; }

private slots:
    void packLanguageHasAllFeatures()
    {
        Host host(m_dir.filePath(QStringLiteral("all.ini")));
        host.manager.loadAll({}, directories());
        FormatPlugin *toy = host.formats.formatFor(QStringLiteral("hello.toy"), "");
        QVERIFY(toy);
        QCOMPARE(toy->formatId(), QStringLiteral("toy"));
        QCOMPARE(toy->formatName(), QStringLiteral("Toy"));

        // Highlighting.
        std::vector<Token> tokens;
        std::unique_ptr<SyntaxHighlighter>(toy->createHighlighter())->highlightLine("begin greet(\"Ann\", 2) # hi", tokens);
        const auto kindAt = [&tokens](qsizetype start) {
            for (const Token &t : tokens)
                if (t.start == start)
                    return t.kind;
            return TokenKind::Plain;
        };
        QCOMPARE(kindAt(0), TokenKind::Keyword);
        QCOMPARE(kindAt(12), TokenKind::String);
        QCOMPARE(kindAt(22), TokenKind::Comment);

        // Syntax checks: a bracket and a block left open, a string not closed.
        const QByteArray broken = "begin\n  greet(\"Ann\", 2\n  let s = \"open\nlet x = 1\n";
        const QStringList found = findings(analyze(toy, broken), broken);
        QVERIFY2(found.filter(QStringLiteral("3:11 The string is not closed")).size() == 1, qPrintable(found.join('\n')));
        QVERIFY2(found.filter(QStringLiteral("Missing )")).size() == 1, qPrintable(found.join('\n')));
        QVERIFY2(found.filter(QStringLiteral("Missing end")).size() == 1, qPrintable(found.join('\n')));
        const QByteArray valid = "def area(w, h)\nbegin\n  greet(\"Ann\", 2)\nend\n";
        const StructureTree tree = analyze(toy, valid);
        QVERIFY2(findings(tree, valid).isEmpty(), qPrintable(findings(tree, valid).join('\n')));
        // Folding and the outline.
        QVERIFY(!tree.nodes.empty());
        QVERIFY(std::any_of(tree.symbols.begin(), tree.symbols.end(), [](const Symbol &s) { return s.name == QLatin1String("area"); }));

        // Completion: keywords, and the file's own functions.
        const QByteArray typing = valid + "be";
        const StructureTree typingTree = analyze(toy, typing);
        QStringList labels;
        for (const CompletionItem &item : toy->complete(request(typing, "\nbe", typingTree)).items)
            labels << item.label;
        QVERIFY2(labels.contains(QStringLiteral("begin")), qPrintable(labels.join(',')));

        // Ghost text from a signature.
        const QByteArray def = "def area";
        const StructureTree defTree = analyze(toy, def);
        const std::optional<InlineSuggestion> ghost = toy->suggestInline(request(def, "def area", defTree));
        QVERIFY(ghost.has_value());
        QVERIFY2(ghost->text.startsWith("()\nbegin"), ghost->text.constData());

        // The pack's function reference: tooltip and argument names.
        const QByteArray call = "greet(\"Ann\", 2)";
        HoverRequest hover;
        hover.line = call;
        hover.offset = 1;
        hover.documentSize = call.size();
        hover.read = [call](qint64 offset, qint64 length) { return call.mid(offset, length); };
        const std::optional<HoverInfo> info = toy->hoverInfo(hover);
        QVERIFY(info.has_value());
        QVERIFY2(info->text.contains(QStringLiteral("Greets someone")), qPrintable(info->text));
        const StructureTree callTree = analyze(toy, call);
        InlayRequest inlay;
        inlay.tree = &callTree;
        inlay.line = call;
        inlay.caret = call.indexOf(", 2") + 2;
        QStringList names;
        for (const InlayHint &hint : toy->inlayHints(inlay))
            names << hint.text;
        QCOMPARE(names, (QStringList{QStringLiteral("name:"), QStringLiteral("times:")}));
    }

    void engineLanguageWithChecksOfItsOwn()
    {
        Host host(m_dir.filePath(QStringLiteral("engine.ini")));
        host.manager.loadAll({}, directories());
        FormatPlugin *plus = host.formats.formatFor(QStringLiteral("a.toyp"), "");
        QVERIFY(plus);
        QCOMPARE(plus->formatId(), QStringLiteral("toyplus"));
        // The engine's checks and the plugin's own, in one sorted list.
        const QByteArray text = "say \"hi\" # TODO later\nsay (1\n";
        const QStringList found = findings(analyze(plus, text), text);
        QCOMPARE(found, (QStringList{QStringLiteral("1:12 Something is left to do"), QStringLiteral("2:7 Missing )")}));
        // Everything else comes from the engine, e.g. Edit > Comment and highlighting.
        QVERIFY(plus->extension(kCommentSyntaxExtension));
        std::vector<Token> tokens;
        std::unique_ptr<SyntaxHighlighter>(plus->createHighlighter())->highlightLine("say \"hi\"", tokens);
        QVERIFY(!tokens.empty());
        QCOMPARE(tokens.front().kind, TokenKind::Keyword);
    }

    void switchingOffRemovesTheLanguages()
    {
        Host host(m_dir.filePath(QStringLiteral("off.ini")));
        host.manager.loadAll({}, directories());
        QVERIFY(host.formats.format(QStringLiteral("toy")));
        QVERIFY(host.formats.format(QStringLiteral("toyplus")));
        host.manager.applyEnabled({kPack});
        QVERIFY(!host.formats.format(QStringLiteral("toy")));
        QVERIFY(!host.formats.format(QStringLiteral("toyplus")));
        QVERIFY(host.formats.format(QStringLiteral("python"))); // the built-in ones stay
        host.manager.applyEnabled({});
        QVERIFY(host.formats.format(QStringLiteral("toy")));
        QVERIFY(host.formats.format(QStringLiteral("toyplus")));
        // Without "Programming Languages" there are no description languages at all.
        host.manager.applyEnabled({QStringLiteral("org.wplus.languages")});
        QVERIFY(!host.formats.format(QStringLiteral("toy")));
        QVERIFY(!host.formats.format(QStringLiteral("python")));
    }

    void engineIsStartedWhenAPluginAsksBeforeItIsLoaded()
    {
        // main() loads the plugins in the background, the external pack after the bundled ones
        //; a pack started while the engine is still loading would start it (see
        // PluginManager::languageEngine).
        Host host(m_dir.filePath(QStringLiteral("background.ini")));
        QSignalSpy finished(&host.manager, &PluginManager::loadingFinished);
        host.manager.loadAll({}, directories(), PluginManager::Loading::InBackground);
        if (host.manager.isLoading())
            QVERIFY(finished.wait(60000));
        QVERIFY(host.formats.format(QStringLiteral("toy")));
        QVERIFY(host.formats.format(QStringLiteral("toyplus")));
        int languages = 0;
        for (Plugin *plugin : host.manager.activePlugins())
            languages += plugin->id() == QLatin1String("org.wplus.languages");
        QCOMPARE(languages, 1);
    }
};

QTEST_MAIN(TestLanguagePacks)
#include "tst_languagepacks.moc"
