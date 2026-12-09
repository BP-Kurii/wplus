// Printing and PDF export: the text as the editor shows it, page by page.
#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/DocumentPrinter.h"
#include "app/MainWindow.h"
#include "core/Document.h"
#include "core/TextMarks.h"
#include "editor/EditorView.h"
#include "plugins/JsonPlugin.h"
#include "plugins/MarkdownPlugin.h"

#include <QImage>
#include <QPainter>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QtTest>

using namespace wplus;

namespace {

DocumentPrinter::Source source(Document &document, const FormatPlugin *format = nullptr)
{
    DocumentPrinter::Source s;
    s.document = &document;
    s.format = format;
    s.editor.autoFormat = true; // the rendered view
    s.fileName = QStringLiteral("test.txt");
    return s;
}

// A page the size of A4 at 96 dpi, as an image (laid out and painted like on a printer).
QImage page()
{
    QImage image(794, 1123, QImage::Format_RGB32);
    image.setDotsPerMeterX(3780);
    image.setDotsPerMeterY(3780);
    image.fill(Qt::white);
    return image;
}

QImage paint(DocumentPrinter &printer, int index)
{
    QImage image = page();
    QPainter painter(&image);
    printer.paintPage(painter, index);
    return image;
}

bool hasColor(const QImage &image, const QColor &wanted, int tolerance = 0)
{
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x) {
            const QColor c = image.pixelColor(x, y);
            if (std::abs(c.red() - wanted.red()) <= tolerance && std::abs(c.green() - wanted.green()) <= tolerance
                && std::abs(c.blue() - wanted.blue()) <= tolerance)
                return true;
        }
    return false;
}

int pdfPages(const QByteArray &pdf)
{
    static const QRegularExpression pageObject(QStringLiteral("/Type\\s*/Page(?!s)"));
    return int(QString::fromLatin1(pdf).count(pageObject));
}

} // namespace

class TestPrint : public QObject
{
    Q_OBJECT

private slots:
    void placeholders()
    {
        const QDateTime now(QDate(2026, 11, 14), QTime(9, 30));
        QCOMPARE(DocumentPrinter::expand(QStringLiteral("&f - &p/&P && &x"), QStringLiteral("a.txt"), QStringLiteral("C:\\a.txt"), 2, 5, now),
                 QStringLiteral("a.txt - 2/5 & &x"));
        QCOMPARE(DocumentPrinter::expand(QStringLiteral("&F"), {}, QStringLiteral("C:\\a.txt"), 1, 1, now), QStringLiteral("C:\\a.txt"));
        QVERIFY(!DocumentPrinter::expand(QStringLiteral("&d &t"), {}, {}, 1, 1, now).contains(QLatin1Char('&')));
    }

    void pagesAndFormFeeds()
    {
        Document document;
        QByteArray text;
        for (int i = 1; i <= 300; ++i)
            text += "line " + QByteArray::number(i) + "\n";
        text += "\fafter the form feed\nlast\n";
        document.insert(0, text);
        PrintSettings settings;
        DocumentPrinter printer(source(document), settings);
        QImage image = page();
        const int pages = printer.layout(image);
        QVERIFY(pages >= 3);
        const std::vector<qint64> lines = printer.pageLinesForTests();
        QCOMPARE(lines.front(), 1);
        QVERIFY(std::is_sorted(lines.begin(), lines.end()));
        QCOMPARE(lines.back(), 301); // the line with the form feed starts the last page

        settings.formFeedBreaks = false;
        DocumentPrinter flat(source(document), settings);
        QVERIFY(flat.pageLinesForTests().empty());
        QCOMPARE(flat.layout(image), pages - 1); // no page of its own for the last lines
    }

    void onlyTheSelectedLines()
    {
        Document document;
        document.insert(0, "one\ntwo three\nfour\nfive\n");
        DocumentPrinter::Source s = source(document);
        s.editor.showWhitespace = true; // the editor marks them ...
        s.editor.showLineEndings = true;
        s.start = 8; // inside "two three"
        s.end = 16;  // inside "four"
        DocumentPrinter printer(s, PrintSettings{});
        QImage image = page();
        QCOMPARE(printer.layout(image), 1);
        QCOMPARE(printer.pageLinesForTests(), std::vector<qint64>{2});
        QVERIFY(!printer.view()->settings().showWhitespace); // ... the paper does not
        QVERIFY(!printer.view()->settings().showLineEndings);
    }

    void paperColors()
    {
        PrintSettings settings;
        settings.colors = false;
        settings.highlights = false;
        const EditorTheme theme = DocumentPrinter::paperTheme(settings);
        QCOMPARE(theme.key, theme.text);
        QCOMPARE(theme.highlight[2], theme.background);
        QCOMPARE(theme.gutterBackground, theme.background);
    }

    void colorsAndHighlightsArePainted()
    {
        Document document;
        document.insert(0, "{\"key\": \"value\"}\n");
        document.marks()->addHighlight(9, 16, 2); // "value" in highlight color 3
        JsonFormat json;
        PrintSettings settings;
        settings.fontPointSize = 20; // large enough to find the colors
        DocumentPrinter printer(source(document, &json), settings);
        QImage image = page();
        QCOMPARE(printer.layout(image), 1);
        const QImage painted = paint(printer, 0);
        const EditorTheme theme = DocumentPrinter::paperTheme(settings);
        QVERIFY(hasColor(painted, theme.highlight[2]));
        QVERIFY(hasColor(painted, theme.tokenColor(TokenKind::Key), 40)); // antialiased text
    }

    // Markdown as the rendered view shows it, with its picture (the demo document).
    void markdownWithItsPicture()
    {
        Document document;
        QString error;
        QVERIFY2(document.load(QStringLiteral(WPLUS_TEST_ASSETS_DIR "/markdown-demo/demo.md"), &error), qPrintable(error));
        MarkdownFormat markdown;
        JsonFormat json;
        DocumentPrinter::Source s = source(document, &markdown);
        s.languageFormats = [&json](const QString &language) -> FormatPlugin * { return language == QLatin1String("json") ? &json : nullptr; };
        DocumentPrinter printer(s, PrintSettings{});
        QImage image = page();
        const int pages = printer.layout(image);
        QVERIFY(pages >= 1);
        bool sun = false;
        for (int p = 0; p < pages && !sun; ++p)
            sun = hasColor(paint(printer, p), QColor(255, 245, 200), 6); // the sun of demo.png
        QVERIFY(sun);
        // Pictures of the pages for looking at them: WPLUS_SCREENSHOT=<file> (-1.png, -2.png ...).
        if (const QString target = qEnvironmentVariable("WPLUS_SCREENSHOT"); !target.isEmpty())
            for (int p = 0; p < pages; ++p)
                QVERIFY(paint(printer, p).save(target + QStringLiteral("-%1.png").arg(p + 1)));
    }

    void exportAsPdf()
    {
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        MainWindow window(&settings);
        QByteArray text;
        for (int i = 1; i <= 200; ++i)
            text += "line " + QByteArray::number(i) + "\n";
        window.openFiles({test::writeFile(dir, "long.txt", text)});
        const QString pdf = dir.filePath("long.pdf");
        QVERIFY(window.exportPdf(pdf));
        const QByteArray content = test::readFile(pdf);
        QVERIFY(content.startsWith("%PDF"));
        QVERIFY2(pdfPages(content) >= 2, qPrintable(QString::number(pdfPages(content))));
    }
};

QTEST_MAIN(TestPrint)
#include "tst_print.moc"
