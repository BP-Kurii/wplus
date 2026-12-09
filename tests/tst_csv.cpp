#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/CsvTableView.h"
#include "app/MainWindow.h"
#include "core/Document.h"
#include "core/NaturalCompare.h"
#include "editor/CsvSort.h"
#include "editor/EditorView.h"
#include "plugins/CsvPlugin.h"

#include <wplus/Csv.h>

#include <QAction>
#include <QCollator>
#include <QFile>
#include <QSettings>
#include <QSignalSpy>
#include <QTableView>
#include <QtTest>

using namespace wplus;

namespace {

QByteArray sample(const char *name)
{
    QFile file(QStringLiteral(WPLUS_SOURCE_DIR "/assets-test/samples/csv/") + QLatin1String(name));
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QStringList values(const QByteArray &line, char separator)
{
    QStringList out;
    for (const csv::Field &f : csv::splitLine(line, separator))
        out << QString::fromUtf8(csv::value(QByteArrayView(line).sliced(f.start, f.length)));
    return out;
}

} // namespace

class TestCsv : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;

private slots:
    void init() { m_dir = std::make_unique<QTemporaryDir>(); }
    void cleanup()
    {
        m_window.reset();
        m_settings.reset();
        m_dir.reset();
    }

    void fields()
    {
        QCOMPARE(values("a,\"b, c\",\"say \"\"hi\"\"\",,d", ','), (QStringList{"a", "b, c", "say \"hi\"", "", "d"}));
        QCOMPARE(values("x;y;\"1;2\"", ';'), (QStringList{"x", "y", "1;2"}));
        bool open = false;
        csv::splitLine("4,Dieter,\"Two lines:", ',', &open);
        QVERIFY(open);
        csv::splitLine("4,Dieter,\"one\"", ',', &open);
        QVERIFY(!open);
        QCOMPARE(csv::quote("plain", ','), QByteArray("plain"));
        QCOMPARE(csv::quote("a,b", ','), QByteArray("\"a,b\""));
        QCOMPARE(csv::quote("say \"hi\"", ','), QByteArray("\"say \"\"hi\"\"\""));
        QCOMPARE(csv::quote("two\nlines", ';'), QByteArray("\"two\nlines\""));
        const QByteArray text = "a,\"b\nc\"\nd,e\n";
        QCOMPARE(csv::recordEnd(text, 0), qsizetype(7)); // the quoted line break belongs to the record
        QCOMPARE(csv::recordEnd(text, 8), qsizetype(11));
    }

    void separatorsAndKinds()
    {
        QCOMPARE(csv::detectSeparator(sample("customers.csv")), ',');
        QCOMPARE(csv::detectSeparator(sample("export-de.csv")), ';'); // decimal commas do not count
        QCOMPARE(csv::detectSeparator(sample("measurements.tsv")), '\t');
        QCOMPARE(csv::detectSeparator("a|b|c\n1|2|3\n4|5|6\n"), '|');
        QCOMPARE(csv::detectSeparator("x", u"tsv"), '\t');
        using K = csv::CellKind;
        for (const char *number : {"12", "-3.5", "1,234.50", "1.234,50", "12 %", "€ 5", "5 €", "1e9", "0,05", "3.400"})
            QVERIFY2(csv::kindOf(number) == K::Number, number);
        for (const char *date : {"2026-11-18", "18.11.2026", "11/18/2026", "2026-11-18T10:00:00"})
            QVERIFY2(csv::kindOf(date) == K::Date, date);
        for (const char *text : {"Köln", "A-12", "M4", "1.0.2a", "e", "Item 7"})
            QVERIFY2(csv::kindOf(text) == K::Text, text);
        QCOMPARE(csv::kindOf("  "), K::Empty);
        QCOMPARE(csv::numberOf("1.234,50"), 1234.5);
        QCOMPARE(csv::numberOf("1,234.50"), 1234.5);
        QCOMPARE(csv::numberOf("0,05"), 0.05);
        QCOMPARE(csv::numberOf("1,234"), 1234.0); // three digits after a single comma: thousands
        QCOMPARE(csv::numberOf("€ 5"), 5.0);
    }

    // The plugin on the samples: separator, header, columns, alignment.
    void samples()
    {
        CsvFormat format;
        std::atomic_bool cancelled = false;
        QCOMPARE(format.detect("/x/customers.csv", {}), 90);
        QCOMPARE(format.detect("/x/data.tsv", {}), 90);
        QCOMPARE(format.detect("/x/notes.txt", sample("customers.csv")), 0);

        StructureTree tree = format.analyzeFile(sample("customers.csv"), "/x/customers.csv", cancelled);
        QCOMPARE(tree.blocks.size(), size_t(1));
        BlockDecoration block = tree.blocks.front();
        QCOMPARE(block.kind, BlockDecoration::Kind::Columns);
        QCOMPARE(block.language, QStringLiteral(","));
        QVERIFY(block.headerBackground.isValid()); // a header
        QCOMPARE(block.columns.size(), size_t(7));
        QCOMPARE(block.columns[1], 14); // "Becker, Bernd" / "Greta Hoffmann"
        QCOMPARE(block.alignments, (std::vector<quint8>{2, 0, 0, 0, 2, 2, 0})); // numbers right

        tree = format.analyzeFile(sample("export-de.csv"), "/x/export-de.csv", cancelled);
        block = tree.blocks.front();
        QCOMPARE(block.language, QStringLiteral(";"));
        QVERIFY(block.headerBackground.isValid());
        QCOMPARE(block.alignments, (std::vector<quint8>{0, 2, 2, 0, 0}));

        tree = format.analyzeFile(sample("measurements.tsv"), "/x/measurements.tsv", cancelled);
        block = tree.blocks.front();
        QCOMPARE(block.language, QStringLiteral("\t"));
        QVERIFY(!block.headerBackground.isValid()); // no header: the first row is data

        // Each column in its own color, separators as punctuation.
        std::unique_ptr<SyntaxHighlighter> highlighter(format.createHighlighter());
        std::vector<Token> tokens;
        highlighter->highlightLine("a;1,5;\"x;y\"", tokens);
        QCOMPARE(tokens.size(), size_t(5)); // a ; 1,5 ; "x;y"
        QCOMPARE(tokens[1].kind, TokenKind::Punctuation);
        QVERIFY(tokens[0].kind != tokens[2].kind);
    }

    void naturalOrder()
    {
        // Numbers by value without QCollator's numeric mode (it needs ICU, which Qt on Linux
        // often lacks): the C collator stands in for such a system.
        QCollator c{QLocale::c()};
        c.setCaseSensitivity(Qt::CaseInsensitive);
        QVERIFY(naturalCompare(u"file9", u"file10", c) < 0);
        QVERIFY(naturalCompare(u"Item 10", u"item 2", c) > 0);
        QVERIFY(naturalCompare(u"item 2", u"Item 10", c) < 0);
        QVERIFY(naturalCompare(u"2 apples", u"apples", c) < 0); // numbers before letters
        QVERIFY(naturalCompare(u"a", u"a1", c) < 0);
        QCOMPARE(naturalCompare(u"abc", u"abc", c), 0);
        QVERIFY(naturalCompare(u"v1.10", u"v1.9", c) > 0);
        QVERIFY(naturalCompare(u"x007", u"x8", c) < 0); // leading zeros do not count
        // Letters still by the language: "Äpfel" before "Birnen" in German.
        QCollator german{QLocale(QLocale::German)};
        german.setCaseSensitivity(Qt::CaseInsensitive);
        QVERIFY(naturalCompare(u"Äpfel 2", u"Birnen 1", german) < 0);
    }

    void sorting()
    {
        const QByteArray customers = sample("customers.csv");
        // By revenue (column 5), largest first: numbers by value; the record with a line break stays whole.
        const auto byRevenue = CsvSort::sort(customers, ',', 5, true, true);
        QVERIFY(byRevenue);
        QStringList ids;
        for (const QByteArray &line : byRevenue->split('\n'))
            if (!line.isEmpty() && line[0] >= '0' && line[0] <= '9' && line.contains(','))
                ids << QString::fromLatin1(line.left(line.indexOf(',')));
        QCOMPARE(ids, (QStringList{"6", "3", "8", "1", "5", "9", "2", "7", "4", "10"}));
        QVERIFY(byRevenue->startsWith("id,name,"));
        QVERIFY(byRevenue->contains("\"Two lines:\nsecond line of the note\""));
        QCOMPARE(byRevenue->size(), customers.size());
        // Text naturally, case-insensitive; empty cells last in both directions.
        const QByteArray items = "n,v\nItem 10,b\nitem 2,\nItem 1,a\n";
        QCOMPARE(*CsvSort::sort(items, ',', 0, false, true), QByteArray("n,v\nItem 1,a\nitem 2,\nItem 10,b\n"));
        QCOMPARE(*CsvSort::sort(items, ',', 1, false, true), QByteArray("n,v\nItem 1,a\nItem 10,b\nitem 2,\n"));
        QCOMPARE(*CsvSort::sort(items, ',', 1, true, true), QByteArray("n,v\nItem 10,b\nItem 1,a\nitem 2,\n"));
        // Dates (dd.mm.yyyy), CRLF kept; without a final line break none after the last record.
        const QByteArray german = sample("export-de.csv");
        const auto byDate = CsvSort::sort(german, ';', 3, false, true);
        QVERIFY(byDate->contains("\r\nKabel") || byDate->contains("\r\n\"Kabel"));
        QVERIFY(byDate->indexOf("15.11.2026") < byDate->indexOf("16.11.2026"));
        QVERIFY(byDate->indexOf("16.11.2026") < byDate->indexOf("17.11.2026"));
        QVERIFY(!byDate->contains("\n\n"));
        QCOMPARE(*CsvSort::sort("b\na", ',', 0, false, false), QByteArray("a\nb"));
        QVERIFY(!CsvSort::sort("h\nonly", ',', 0, false, true)); // nothing to sort
    }

    void convert()
    {
        CsvDataConverter converter;
        DataValue value;
        QStringList notes;
        QString error;
        QVERIFY(converter.read(sample("customers.csv"), value, notes, error));
        QCOMPARE(value.items.size(), size_t(10));
        const DataValue &dieter = value.items[3];
        QCOMPARE(dieter.member("name")->text, QStringLiteral("Dieter Weiß"));
        QCOMPARE(dieter.member("orders")->kind, DataValue::Kind::Number);
        QCOMPARE(dieter.member("revenue")->text, QStringLiteral("15.00")); // as written
        QCOMPARE(dieter.member("note")->text, QStringLiteral("Two lines:\nsecond line of the note"));
        QCOMPARE(value.items[2].member("note")->text, QStringLiteral("VIP, \"gold\" customer"));
        // Back: a header with every key, quoting where needed, nested values as JSON.
        DataValue rows = DataValue::array();
        DataValue a = DataValue::object();
        a.members = {{"name", DataValue::string("a, b")}, {"n", DataValue::number("1")}};
        DataValue b = DataValue::object();
        DataValue tags = DataValue::array();
        tags.items = {DataValue::string("x")};
        b.members = {{"n", DataValue::number("2")}, {"tags", tags}};
        rows.items = {a, b};
        QByteArray text;
        DataWriteOptions options;
        QVERIFY(converter.write(rows, options, text, notes, error));
        QCOMPARE(text, QByteArray("name,n,tags\n\"a, b\",1,\n,2,\"[\"\"x\"\"]\"\n"));
        QCOMPARE(notes.size(), 1);
    }

    // In the window: sort by the column of the caret (one undo step), the header switch.
    void inTheWindow()
    {
        m_settings = std::make_unique<AppSettings>(std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = m_settings->values();
        values.editor.autoFormat = true;
        m_settings->setValues(values);
        m_window = std::make_unique<MainWindow>(m_settings.get());
        const QByteArray text = sample("customers.csv");
        m_window->openFiles({test::writeFile(*m_dir, "customers.csv", text)});
        EditorView *view = m_window->currentEditor();
        QTRY_VERIFY(view->csvBlock());
        QVERIFY(view->csvHeaderShown());
        QVERIFY(m_window->findChild<QAction *>("csvHeader")->isChecked());
        // The cursor in "orders" of the second row.
        const qint64 orders = view->document()->lineStart(2) + QByteArray("2,\"Becker, Bernd\",Bonn,2023-11-02,").size();
        view->setSelection(orders, orders);
        QCOMPARE(view->csvColumnAt(orders), 4);
        QVERIFY(m_window->sortCsv(false));
        const QByteArray sorted = view->document()->read(0, view->document()->size());
        QVERIFY(sorted.startsWith("id,name,city,joined,orders,revenue,note\n10,Jonas Koch"));
        view->document()->undo();
        QCOMPARE(view->document()->read(0, view->document()->size()), text);
        // Header off: the first row is sorted too.
        m_window->findChild<QAction *>("csvHeader")->trigger();
        QVERIFY(!view->csvHeaderShown());
        QCOMPARE(view->csvHeader(), std::optional<bool>(false));
        // The choice is kept in the session (it was lost once: saved only with a chosen indentation).
        QVERIFY(m_window->close());
        m_window.reset();
        m_window = std::make_unique<MainWindow>(m_settings.get());
        m_window->restoreSession();
        QTRY_VERIFY(m_window->currentEditor());
        QCOMPARE(m_window->currentEditor()->csvHeader(), std::optional<bool>(false));
    }

    // View > Table View: sorting and filtering change only the view; edits go into the file.
    void tableView()
    {
        m_settings = std::make_unique<AppSettings>(std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
        m_window = std::make_unique<MainWindow>(m_settings.get());
        const QByteArray text = sample("customers.csv");
        m_window->openFiles({test::writeFile(*m_dir, "customers.csv", text)});
        EditorView *view = m_window->currentEditor();
        QTRY_VERIFY(view->csvBlock());
        m_window->findChild<QAction *>("csvTable")->trigger();
        CsvTableView *table = m_window->csvTable();
        QVERIFY(table);
        QTRY_VERIFY(!table->isLoading());
        QCOMPARE(table->recordCount(), 10);
        QCOMPARE(table->table()->model()->headerData(5, Qt::Horizontal).toString(), QStringLiteral("revenue"));
        QCOMPARE(table->table()->model()->headerData(3, Qt::Vertical).toInt(), 5); // Dieter: lines 5 and 6 of the file
        QCOMPARE(table->table()->model()->headerData(4, Qt::Vertical).toInt(), 7); // Emma after him
        QCOMPARE(table->cell(0, 1), QStringLiteral("Anna Müller"));
        QCOMPARE(table->cell(3, 6), QStringLiteral("Two lines:\nsecond line of the note"));
        QCOMPARE(table->cell(2, 6), QStringLiteral("VIP, \"gold\" customer"));
        // Sorting: the view only, numbers by value; the file stays.
        table->table()->sortByColumn(5, Qt::DescendingOrder);
        QCOMPARE(table->cell(0, 0), QStringLiteral("6"));
        QCOMPARE(table->cell(9, 0), QStringLiteral("10"));
        QCOMPARE(view->document()->read(0, view->document()->size()), text);
        // The filter.
        table->setFilterText("köln");
        QCOMPARE(table->rowCount(), 3);
        table->setFilterText({});
        QCOMPARE(table->rowCount(), 10);
        // Editing a cell writes the field back, quoted as needed; one undo step.
        table->table()->sortByColumn(-1, Qt::AscendingOrder);
        QAbstractItemModel *model = table->table()->model();
        QVERIFY(model->setData(model->index(1, 2), QStringLiteral("Bonn, Beuel"), Qt::EditRole));
        QVERIFY(view->document()->read(0, view->document()->size()).contains("2,\"Becker, Bernd\",\"Bonn, Beuel\",2023-11-02"));
        QTRY_COMPARE(table->cell(1, 2), QStringLiteral("Bonn, Beuel"));
        view->document()->undo();
        QCOMPARE(view->document()->read(0, view->document()->size()), text);
        // A-Z/Z-A sort the file by the table's current column.
        table->table()->setCurrentIndex(table->table()->model()->index(0, 1));
        QVERIFY(m_window->sortCsv(true)); // by name, Z-A
        QTRY_COMPARE(table->cell(0, 1), QStringLiteral("Jonas Koch"));
        view->document()->undo();
        QTRY_COMPARE(table->cell(0, 1), QStringLiteral("Anna Müller"));
        // "Show in Text" goes back to the editor at the record.
        QSignalSpy shown(table, &CsvTableView::showInText);
        const qint64 start = table->recordStart(4);
        emit table->showInText(start);
        QVERIFY(!m_window->csvTable());
        QCOMPARE(view->caretPosition(), start);
        // Kept in the session.
        m_window->setCsvTableShown(true);
        QVERIFY(m_window->close());
        m_window.reset(); // first: the built-in plugins are shared by the windows of a test
        m_window = std::make_unique<MainWindow>(m_settings.get());
        m_window->restoreSession();
        QTRY_VERIFY(m_window->csvTable());
    }
};

QTEST_MAIN(TestCsv)
#include "tst_csv.moc"
