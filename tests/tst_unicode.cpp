// Unicode beyond ASCII: multi-byte UTF-8 in JSON (keys, values, errors after
// them), and emoji / combining characters in the editor, which must behave as
// one character each (grapheme clusters): one caret step, one Backspace.

#include "TestUtil.h"
#include "core/SearchPattern.h"
#include "core/TextSearch.h"
#include "editor/DocumentStructure.h"
#include "editor/EditorView.h"
#include "plugins/JsonPlugin.h"

#include <QtTest>

using namespace wplus;

namespace {

StructureTree parse(const QByteArray &text)
{
    const std::atomic_bool cancelled = false;
    return JsonFormat().analyze(text, cancelled);
}

// Characters that are made of several code points.
const QString kFamily = QStringLiteral("👨‍👩‍👧");   // man ZWJ woman ZWJ girl: 5 code points, 18 bytes
const QString kThumb = QStringLiteral("👍🏽");       // with a skin tone modifier
const QString kFlag = QStringLiteral("🇩🇪");        // two regional indicators
const QString kKeycap = QStringLiteral("1️⃣");       // digit, variation selector, combining keycap
const QString kAccent = QStringLiteral("é");  // e + combining acute accent

} // namespace

class TestUnicode : public QObject
{
    Q_OBJECT

    // An editor with `text` and the caret at the start.
    struct Editor
    {
        Document document;
        EditorView view{&document};
        explicit Editor(const QString &text)
        {
            document.insert(0, text.toUtf8());
            view.resize(500, 200);
            view.setSelection(0, 0);
        }
    };

private slots:
    // ---------------------------------------------------------------- bytes

    void utf8MultiByteSequencesNeverContainAscii()
    {
        // Lead and continuation bytes are all >= 0x80, so '"', '{', '[', ',', ':' and '\\'
        // can never be part of another character: a byte-level parser is safe for UTF-8.
        for (char32_t c = 0x80; c <= 0x10FFFF; ++c) {
            if (c >= 0xD800 && c <= 0xDFFF)
                continue; // surrogates are not characters
            const QByteArray bytes = QString::fromUcs4(&c, 1).toUtf8();
            for (const char byte : bytes)
                QVERIFY2(quint8(byte) >= 0x80, qPrintable(QString::number(quint32(c), 16)));
        }
    }

    // ---------------------------------------------------------------- JSON

    void jsonWithEmojiAndJapanese()
    {
        const QByteArray text = QStringLiteral("{\"名前\": \"東京 🗼\", \"😀 smile\": [\"%1\", \"%2\", \"%3\"], "
                                               "\"ключ\": \"\\ud83d\\ude00 escaped\", \"é\": \"%4\"}")
                                    .arg(kFamily, kFlag, kKeycap, kAccent)
                                    .toUtf8();
        const StructureTree tree = parse(text);
        QVERIFY(tree.errors.empty());
        const auto read = [&](qint64 offset, qint64 length) { return text.mid(offset, length); };
        const JsonFormat json;
        QCOMPARE(json.path(tree, 1, read), QStringLiteral("$['名前']"));
        QCOMPARE(json.path(tree, 2, read), QStringLiteral("$['😀 smile']"));
        QCOMPARE(json.path(tree, 4, read), QStringLiteral("$['😀 smile'][1]"));
        QCOMPARE(text.mid(tree.nodes[4].start, tree.nodes[4].end - tree.nodes[4].start), ("\"" + kFlag + "\"").toUtf8());
    }

    void highlightingCoversWholeMultiByteStrings()
    {
        const QByteArray line = QStringLiteral("\"🗼\": \"%1\", \"日本\": 1").arg(kFamily).toUtf8();
        std::vector<Token> tokens;
        std::unique_ptr<SyntaxHighlighter>(JsonFormat().createHighlighter())->highlightLine(line, tokens);
        QCOMPARE(tokens.size(), size_t(7));
        QCOMPARE(tokens[0].kind, TokenKind::Key);
        QCOMPARE(line.mid(tokens[0].start, tokens[0].length), QStringLiteral("\"🗼\"").toUtf8());
        QCOMPARE(tokens[2].kind, TokenKind::String);
        QCOMPARE(line.mid(tokens[2].start, tokens[2].length), ("\"" + kFamily + "\"").toUtf8());
        QCOMPARE(tokens[4].kind, TokenKind::Key);
        QCOMPARE(line.mid(tokens[4].start, tokens[4].length), QStringLiteral("\"日本\"").toUtf8());
    }

    void errorsAfterMultiByteTextAreAtTheRightByte()
    {
        const QByteArray text = QStringLiteral("{\"名前\": \"値 😀\" \"x\": 1}").toUtf8();
        const StructureTree tree = parse(text);
        QCOMPARE(tree.errors.size(), size_t(1));
        QCOMPARE(tree.errors[0].message, QStringLiteral("Missing comma"));
        QCOMPARE(tree.errors[0].offset, text.indexOf("\" \"x\"") + 1); // right after the closing quote
    }

    void foldRegionsWithMultiByteText()
    {
        const QByteArray text = QStringLiteral("{\n  \"🗼\": [\n    \"%1\",\n    \"日本語\"\n  ]\n}\n").arg(kFamily).toUtf8();
        const StructureTree tree = parse(text);
        QCOMPARE(DocumentStructure::computeFoldRegions(tree, text),
                 (std::vector<FoldRegion>{{0, 5}, {1, 4}}));
    }

    void searchFindsEmoji()
    {
        Document document;
        document.insert(0, QStringLiteral("a %1 b %2 c").arg(kFamily, kThumb).toUtf8());
        SearchQuery query;
        query.pattern = kThumb;
        const auto pattern = SearchPattern::compile(query);
        QVERIFY(pattern);
        const auto match = TextSearch::findNext(document.snapshot(), *pattern, 0, true, false);
        QVERIFY(match);
        QCOMPARE(match->offset, QStringLiteral("a %1 b ").arg(kFamily).toUtf8().size());
        QCOMPARE(match->length, kThumb.toUtf8().size());
    }

    // ---------------------------------------------------------------- editor

    void caretStepsOverWholeCharacters_data()
    {
        QTest::addColumn<QString>("character");
        QTest::newRow("family (ZWJ)") << kFamily;
        QTest::newRow("skin tone") << kThumb;
        QTest::newRow("flag") << kFlag;
        QTest::newRow("keycap") << kKeycap;
        QTest::newRow("combining accent") << kAccent;
        QTest::newRow("single emoji") << QStringLiteral("😀");
        QTest::newRow("japanese") << QStringLiteral("日");
    }

    void caretStepsOverWholeCharacters()
    {
        QFETCH(QString, character);
        Editor editor(QStringLiteral("a") + character + QStringLiteral("b"));
        EditorView &view = editor.view;
        const qint64 size = character.toUtf8().size();
        QTest::keyClick(&view, Qt::Key_Right);
        QCOMPARE(view.caretPosition(), 1);
        QTest::keyClick(&view, Qt::Key_Right); // over the whole character
        QCOMPARE(view.caretPosition(), 1 + size);
        QCOMPARE(view.caretColumn(), 3); // "a", the character, then the caret
        QTest::keyClick(&view, Qt::Key_Left);
        QCOMPARE(view.caretPosition(), 1);

        QTest::keyClick(&view, Qt::Key_Right);
        QTest::keyClick(&view, Qt::Key_Backspace); // removes the whole character
        QCOMPARE(editor.document.read(0, editor.document.size()), QByteArray("ab"));
        QVERIFY(editor.document.undo() >= 0);
        view.setSelection(1, 1);
        QTest::keyClick(&view, Qt::Key_Delete);
        QCOMPARE(editor.document.read(0, editor.document.size()), QByteArray("ab"));
    }

    void clickNeverLandsInsideACharacter()
    {
        Editor editor(QStringLiteral("%1%2%3%4").arg(kFamily, kFlag, kThumb, kAccent));
        EditorView &view = editor.view;
        view.show();
        QVERIFY(QTest::qWaitForWindowExposed(&view));
        const QByteArray bytes = editor.document.read(0, editor.document.size());
        QList<qint64> boundaries{0};
        for (const QString &part : {kFamily, kFlag, kThumb, kAccent})
            boundaries << boundaries.last() + part.toUtf8().size();
        view.setSelection(0, 0);
        for (int i = 1; i < boundaries.size(); ++i) { // Right goes from character to character
            QTest::keyClick(&view, Qt::Key_Right);
            QCOMPARE(view.caretPosition(), boundaries[i]);
        }
        const int y = view.fontMetrics().height() / 2;
        for (int x = view.gutterWidth(); x < view.viewport()->width(); x += 2) {
            QTest::mouseClick(view.viewport(), Qt::LeftButton, {}, QPoint(x, y));
            QVERIFY2(boundaries.contains(view.caretPosition()),
                     qPrintable(QStringLiteral("x=%1 offset=%2").arg(x).arg(view.caretPosition())));
        }
    }

    void wrappingDoesNotSplitACharacter()
    {
        QString line;
        for (int i = 0; i < 60; ++i)
            line += kFamily + kAccent + kFlag;
        Editor editor(line);
        EditorSettings settings = editor.view.settings();
        settings.wrapMode = WrapMode::WindowWidth;
        editor.view.setSettings(settings);
        QVERIFY(editor.view.rowCountOfLine(0) > 1);
        // Down/Up through the rows: the caret always lands between characters.
        QList<qint64> boundaries{0};
        for (int i = 0; i < 60; ++i)
            for (const QString &part : {kFamily, kAccent, kFlag})
                boundaries << boundaries.last() + part.toUtf8().size();
        for (int i = 0; i < editor.view.rowCountOfLine(0); ++i) {
            QTest::keyClick(&editor.view, Qt::Key_Down);
            QVERIFY(boundaries.contains(editor.view.caretPosition()));
        }
    }

    // Writes a picture to $WPLUS_SCREENSHOT (for looking at it by hand).
    void screenshot()
    {
        const QString target = qEnvironmentVariable("WPLUS_SCREENSHOT");
        if (target.isEmpty())
            QSKIP("WPLUS_SCREENSHOT is not set");
        QTemporaryDir dir;
        Document document;
        QVERIFY(document.load(QStringLiteral(WPLUS_TEST_ASSETS_DIR) + QStringLiteral("/samples/json/emoji.json")));
        EditorView view(&document);
        view.resize(560, 300);
        JsonFormat json;
        view.setFormat(&json);
        QTRY_VERIFY(view.structure()->tree());
        const qint64 start = document.lineStart(3) + 15;
        view.setSelection(start, document.lineStart(4) - 3); // the flags
        QVERIFY(view.grab().save(target));
    }

    void savingKeepsEmojiBytes()
    {
        QTemporaryDir dir;
        const QByteArray bytes = QStringLiteral("{\"%1\": \"%2 %3 %4\"}\n").arg(kFamily, kFlag, kKeycap, kAccent).toUtf8();
        Document document;
        QVERIFY(document.load(test::writeFile(dir, "emoji.json", bytes)));
        QVERIFY(document.saveAs(dir.filePath("copy.json")));
        QCOMPARE(test::readFile(dir.filePath("copy.json")), bytes);
    }
};

QTEST_MAIN(TestUnicode)
#include "tst_unicode.moc"
