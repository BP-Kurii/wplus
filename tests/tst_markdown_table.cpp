// Markdown tables from the Format toolbar: a new table, lines turned into a table by
// delimiters found automatically or by the user's pattern, the form dialog (plugin API 1.49).

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/FormatCommandDialog.h"
#include "app/FormatToolBar.h"
#include "app/MainWindow.h"
#include "core/Document.h"
#include "editor/EditorView.h"
#include "plugins/MarkdownPlugin.h"
#include "plugins/MarkdownTable.h"

#include <QMenu>
#include <QPlainTextEdit>
#include <QSettings>
#include <QtTest>

using namespace wplus;
using namespace wplus::markdown;

namespace {

QByteArray convert(const QByteArray &text, const TableOptions &options = {})
{
    return linesToTable(text, options, "\n").value_or("(none)");
}

TableOptions pattern(const QString &text, bool regex = false)
{
    TableOptions options;
    options.pattern = text;
    options.regex = regex;
    return options;
}

} // namespace

class TestMarkdownTable : public QObject
{
    Q_OBJECT

private slots:
    // The example: "key: a, b, c": the key split off at ":", the rest at ",", the key in bold.
    void keyColonAndCommas()
    {
        QCOMPARE(convert("  a.x: 3 Zeilen, ABWEICHUNG, 0 s\n  a.yy: 4 Zeilen, gleich, 12 s\n"),
                 QByteArray("|          |          |            |      |\n"
                            "| -------- | -------- | ---------- | ---- |\n"
                            "| **a.x**  | 3 Zeilen | ABWEICHUNG | 0 s  |\n"
                            "| **a.yy** | 4 Zeilen | gleich     | 12 s |"));
        // A ':' later in a line (a time, a second "key:") stays in its cell.
        const QByteArray table = convert("a: 1, at 12:30\nb: 2, note: x\nc: 3, y\n");
        QVERIFY(table.contains("| **a** |   1 | at 12:30 |"));
        QVERIFY(table.contains("| **b** |   2 | note: x  |"));
    }

    void csvWithHeader()
    {
        QCOMPARE(convert("Name,Age\nBob,42\nAlice,7"),
                 QByteArray("| Name  | Age |\n"
                            "| ----- | --: |\n"
                            "| Bob   |  42 |\n"
                            "| Alice |   7 |"));
        // Quotes keep commas inside a value.
        QVERIFY(convert("\"Doe, John\",5\n\"Roe, Jane\",6").contains("| Doe, John |"));
    }

    void otherDelimiters()
    {
        // ";" wins over the decimal commas.
        QVERIFY(convert("a;1,5\nb;2,5").contains("| a   | 1,5 |"));
        // A tab wins over everything.
        QVERIFY(convert("x\ty, z\nu\tv, w").contains("| x   | y, z |"));
        // "key: value" alone.
        QVERIFY(convert("key: value\nother: thing").contains("| **key**   | value |"));
        // Several ':' (like /etc/passwd): all are delimiters, nothing in bold.
        QVERIFY(convert("root: x: 0\nbin: x: 1").contains("| root | x   |   0 |"));
        // Columns aligned with spaces.
        QVERIFY(convert("alpha    beta   gamma\none      two    three").contains("| one   | two  | three |"));
        // "|" inside a value is escaped.
        QVERIFY(convert("a;b|c\nd;e").contains("b\\|c"));
        // Nothing to split: one column.
        QVERIFY(convert("just text\nmore text").contains("| just text |"));
        QCOMPARE(convert("\n  \n"), QByteArray("(none)"));
    }

    // An existing table is aligned again; its header and alignment stay.
    void existingTable()
    {
        QCOMPARE(convert("|a|b|\n|-|:-:|\n|long|c|"),
                 QByteArray("| a    | b   |\n"
                            "| ---- | :-: |\n"
                            "| long | c   |"));
    }

    void choices()
    {
        TableOptions options;
        options.header = Choice::Yes;
        options.boldFirst = Choice::No;
        QVERIFY(convert("k: 1, 2\nl: 3, 4", options).startsWith("| k   |   1 |   2 |\n| --- | --: | --: |"));
        options.header = Choice::No;
        QVERIFY(convert("Name,Age\nBob,42", options).contains("| Name | Age |\n| Bob  | 42  |"));
    }

    void patterns()
    {
        QCOMPARE(convert("  a.x: 3 Zeilen, ABWEICHUNG, 0 s\nheading line\n", pattern("{**Table}: {Rows} Zeilen, {Result}, {Time}")),
                 QByteArray("| Table        | Rows | Result     | Time |\n"
                            "| ------------ | ---: | ---------- | ---- |\n"
                            "| **a.x**      |    3 | ABWEICHUNG | 0 s  |\n"
                            "| heading line |      |            |      |"));
        // {-} leaves text out, * matches anything, spaces separate two columns.
        QVERIFY(convert("id 7 (skip) Bob", pattern("{} {Num} {-} {Name}")).contains("| id  |   7 | Bob  |"));
        QVERIFY(convert("x=1 // c", pattern("{K}={V} *")).contains("| x   |   1 |"));
        // A regular expression: its groups are the columns, named ones give the header.
        QVERIFY(convert("a=1\nb=2", pattern(QStringLiteral("(?<key>\\w+)=(?<value>\\d+)"), true)).startsWith("| key | value |"));
        QString error;
        QVERIFY(!linesToTable("a", pattern(QStringLiteral("(unclosed"), true), "\n", &error));
        QVERIFY(!error.isEmpty());
        QVERIFY(!linesToTable("a", pattern(QStringLiteral("no columns")), "\n", &error));
        QVERIFY(!linesToTable("a", pattern(QStringLiteral("{open")), "\n", &error));
    }

    // Single-byte text (ANSI) comes back unchanged; CRLF stays.
    void bytesAndLineEndings()
    {
        const QByteArray table = linesToTable("M\xFC" "ller;1\r\nB;2\r\n", {}, "\r\n").value();
        QVERIFY(table.contains("| M\xFC" "ller |"));
        QVERIFY(table.contains("|\r\n| ---"));
    }

    void newTables()
    {
        qsizetype start = 0;
        qsizetype end = 0;
        NewTable spec;
        spec.rows = 2;
        spec.columns = 2;
        const QByteArray table = newTable(spec, "\n", &start, &end);
        QCOMPARE(table, QByteArray("| Column 1 | Column 2 |\n"
                                   "| -------- | -------- |\n"
                                   "|          |          |\n"
                                   "|          |          |"));
        QCOMPARE(table.mid(start, end - start), QByteArray("Column 1"));
        spec.headerRow = false;
        spec.headerColumn = true;
        const QByteArray rows = newTable(spec, "\n", &start, &end);
        QVERIFY(rows.contains("| **Row 1** |"));
        QCOMPARE(rows.mid(start, end - start), QByteArray("Row 1"));
    }

    // The commands of the format: the button, Insert Table with form values, Convert.
    void formatCommands()
    {
        MarkdownFormat format;
        FormatRequest request;
        const QByteArray text = "intro";
        request.text = text;
        request.selectionStart = request.selectionEnd = 5;
        request.lineEnding = "\n";
        auto edit = format.applyCommand(QStringLiteral("table:new\nrows=1\ncolumns=2\nheaderRow=1\nheaderColumn=0"), request);
        QVERIFY(edit);
        QCOMPARE(edit->replacement, QByteArray("intro\n\n| Column 1 | Column 2 |\n| -------- | -------- |\n|          |          |"));
        QCOMPARE(edit->replacement.mid(edit->selectionStart, edit->selectionEnd - edit->selectionStart), QByteArray("Column 1"));

        const QByteArray lines = "a: 1, 2\nb: 3, 4";
        request.text = lines;
        request.selectionStart = 0;
        request.selectionEnd = lines.size();
        edit = format.applyCommand(QStringLiteral("table"), request); // the button with a selection
        QVERIFY(edit && edit->replacement.contains("| **a** |   1 |   2 |"));
        edit = format.applyCommand(QStringLiteral("table:pattern\npattern={K}: {V}\nregex=0\nheader=auto\nbold=no"), request);
        QVERIFY(edit && edit->replacement.startsWith("| K   | V    |"));

        const auto *forms = static_cast<const std::vector<FormatCommandForm> *>(format.extension(kFormatCommandFormsExtension));
        QVERIFY(forms && forms->size() == 2);
        QCOMPARE(forms->at(0).variant, QStringLiteral("table:new"));
        QVERIFY(forms->at(1).preview);
    }

    // The toolbar: the Table button with its drop-down; a form asked for (no dialog in tests).
    void toolbar()
    {
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        MainWindow window(&settings);
        window.openFiles({test::writeFile(dir, "notes.md", "k: 1, 2\nl: 3, 4\n")});
        auto *bar = window.findChild<FormatToolBar *>();
        QVERIFY(bar && bar->commandAction(QStringLiteral("table")));
        QMenu *menu = bar->dropDown(QStringLiteral("table"));
        QVERIFY(menu);
        EditorView *view = window.currentEditor();

        view->selectAll();
        menu->findChild<QAction *>(QStringLiteral("format:table:convert"))->trigger();
        QVERIFY(view->document()->read(0, view->document()->size()).startsWith("|       |     |     |\n| ----- |"));
        view->document()->undo();

        QString asked;
        std::optional<QString> preview;
        FormatToolBar::setFormAsker([&](QWidget *, const FormatCommandForm &form,
                                        const std::function<std::optional<QString>(const QString &)> &show) {
            asked = form.variant;
            const QString id = form.variant + QStringLiteral("\npattern={**Key}: {A}, {B}\nregex=0\nheader=auto\nbold=auto");
            preview = show(id);
            return id;
        });
        view->selectAll();
        menu->findChild<QAction *>(QStringLiteral("format:table:pattern"))->trigger();
        FormatToolBar::setFormAsker({});
        QCOMPARE(asked, QStringLiteral("table:pattern"));
        QVERIFY(preview && preview->startsWith(QStringLiteral("| Key   |   A |   B |")));
        QVERIFY(view->document()->read(0, view->document()->size()).startsWith("| Key   |   A |   B |"));

        // Cancelled: nothing changes.
        const QByteArray before = view->document()->read(0, view->document()->size());
        FormatToolBar::setFormAsker([](QWidget *, const FormatCommandForm &, const auto &) { return QString(); });
        menu->findChild<QAction *>(QStringLiteral("format:table:new"))->trigger();
        FormatToolBar::setFormAsker({});
        QCOMPARE(view->document()->read(0, view->document()->size()), before);
    }

    void dialog()
    {
        MarkdownFormat format;
        const auto *forms = static_cast<const std::vector<FormatCommandForm> *>(format.extension(kFormatCommandFormsExtension));
        QString seen;
        FormatCommandDialog dialog(forms->at(1), [&seen](const QString &id) -> std::optional<QString> {
            seen = id;
            return id.contains(QStringLiteral("{X}")) ? std::optional<QString>(QStringLiteral("| X |")) : std::nullopt;
        });
        dialog.setValue(QStringLiteral("pattern"), QStringLiteral("{X}"));
        dialog.setValue(QStringLiteral("header"), QStringLiteral("no"));
        dialog.setValue(QStringLiteral("regex"), QStringLiteral("1"));
        QCOMPARE(dialog.previewText(), QStringLiteral("| X |"));
        QCOMPARE(dialog.commandId(), QStringLiteral("table:pattern\npattern={X}\nregex=1\nheader=no\nbold=auto"));
        QCOMPARE(seen, dialog.commandId());
        dialog.setValue(QStringLiteral("pattern"), QStringLiteral("none"));
        QVERIFY(dialog.previewText().startsWith(QStringLiteral("(No result")));
    }
};

QTEST_MAIN(TestMarkdownTable)
#include "tst_markdown_table.moc"
