#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/MainWindow.h"
#include "app/PluginManager.h"
#include "core/Document.h"
#include "editor/ColorPicker.h"
#include "editor/EditorView.h"
#include "plugins/ConverterPlugin.h"
#include "plugins/TextTools.h"

#include <wplus/ColorLiteral.h>

#include <QAction>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QRadioButton>
#include <QSettings>
#include <QSignalSpy>
#include <QSpinBox>
#include <QTimer>
#include <QtTest>

using namespace wplus;

class TestColors : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;

    void createWindow()
    {
        m_window.reset();
        m_settings = std::make_unique<AppSettings>(
            std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
        m_window = std::make_unique<MainWindow>(m_settings.get());
    }
    EditorView *open(const QByteArray &text)
    {
        if (!m_window)
            createWindow();
        m_window->newDocument();
        EditorView *view = m_window->currentEditor();
        view->document()->insert(0, text);
        return view;
    }
    ConverterPlugin *textTools() const
    {
        for (Plugin *plugin : m_window->findChild<PluginManager *>()->activePlugins())
            if (auto *tools = dynamic_cast<ConverterPlugin *>(plugin))
                return tools;
        return nullptr;
    }
    static QByteArray contents(const EditorView *view) { return view->document()->read(0, view->document()->size()); }

private slots:
    void init() { m_dir = std::make_unique<QTemporaryDir>(); }
    void cleanup()
    {
        m_window.reset();
        m_settings.reset();
        m_dir.reset();
    }

    void literals()
    {
        const auto found = [](const QByteArray &line, bool shortDigits = false) {
            QStringList out;
            for (const ColorLiteral &l : findColorLiterals(line, shortDigits))
                out << QString::fromLatin1(line.mid(l.start, l.length)) + "=" + l.color.name(QColor::HexArgb);
            return out.join(' ');
        };
        QCOMPARE(found("color: #FF8800; background: #0f08;"), QStringLiteral("#FF8800=#ffff8800 #0f08=#8800ff00"));
        QCOMPARE(found("a: #11223380"), QStringLiteral("#11223380=#80112233"));
        QCOMPARE(found("rgb(255, 0, 0) rgba(0,0,255,0.5) rgb(0 128 0 / 50%)"),
                 QStringLiteral("rgb(255, 0, 0)=#ffff0000 rgba(0,0,255,0.5)=#800000ff rgb(0 128 0 / 50%)=#80008000"));
        QCOMPARE(found("hsl(120, 100%, 50%) hsla(240deg 100% 50% / 0.25)"),
                 QStringLiteral("hsl(120, 100%, 50%)=#ff00ff00 hsla(240deg 100% 50% / 0.25)=#400000ff"));
        // Not: issue numbers, HTML entities, ids, words.
        QCOMPARE(found("Fixed #123 and #4567, &#123; foo#fff, ##fff #12345 #ggg"), QString());
        QCOMPARE(found("#123", true), QStringLiteral("#123=#ff112233")); // CSS
        QCOMPARE(found("#abc"), QStringLiteral("#abc=#ffaabbcc"));
        // Written back in their notation.
        const auto rewrite = [](const QByteArray &line, const QColor &color) {
            return formatColorLiteral(findColorLiterals(line, true).front(), color);
        };
        QCOMPARE(rewrite("#fff", QColor(0x33, 0x66, 0x99)), QByteArray("#369"));
        QCOMPARE(rewrite("#fff", QColor(0x12, 0x66, 0x99)), QByteArray("#126699"));
        QCOMPARE(rewrite("#FF8800", QColor(0x12, 0x34, 0x56)), QByteArray("#123456").toUpper());
        QCOMPARE(rewrite("#ff8800", QColor(0x12, 0x34, 0x56, 0x80)), QByteArray("#12345680"));
        QCOMPARE(rewrite("rgb(1, 2, 3)", QColor(10, 20, 30)), QByteArray("rgb(10, 20, 30)"));
        QCOMPARE(rewrite("rgb(1 2 3)", QColor(10, 20, 30, 128)), QByteArray("rgb(10 20 30 / 0.5)"));
        QCOMPARE(rewrite("hsl(0, 0%, 0%)", QColor(0, 255, 0)), QByteArray("hsl(120, 100%, 50%)"));
        QCOMPARE(formatColor(QColor(255, 136, 0), "HEX"), QByteArray("#FF8800"));
        QCOMPARE(formatColor(QColor(255, 136, 0), "rgb"), QByteArray("rgb(255, 136, 0)"));
    }

    // The picker: values in every model, the channel, exact RGB, hex input.
    void picker()
    {
        ColorPicker picker;
        QSignalSpy changed(&picker, &ColorPicker::colorChanged);
        picker.setColor(QColor(18, 52, 86));
        QCOMPARE(picker.color(), QColor(18, 52, 86)); // exactly, not rounded through HSB
        QCOMPARE(picker.findChild<QSpinBox *>("value_red")->value(), 18);
        QCOMPARE(picker.findChild<QSpinBox *>("value_hue")->value(), 210);
        QCOMPARE(picker.findChild<QLineEdit *>("value_hex")->text(), QStringLiteral("123456"));
        picker.findChild<QSpinBox *>("value_green")->setValue(200);
        QCOMPARE(picker.color(), QColor(18, 200, 86));
        picker.findChild<QSpinBox *>("value_brightness")->setValue(100);
        QCOMPARE(picker.color().value(), 255);
        QLineEdit *hex = picker.findChild<QLineEdit *>("value_hex");
        hex->setText("FF880080");
        emit hex->textEdited(hex->text());
        QCOMPARE(picker.color(), QColor(0xFF, 0x88, 0x00, 0x80));
        QVERIFY(changed.count() >= 4);
        picker.findChild<QRadioButton *>("channel_red")->setChecked(true);
        QCOMPARE(picker.channel(), ColorPicker::Channel::Red);
        QCOMPARE(ColorPicker::channelFromKey(ColorPicker::channelKey(ColorPicker::Channel::Blue)), ColorPicker::Channel::Blue);
        picker.setAlphaShown(false);
        QCOMPARE(picker.color().alpha(), 255);
        // A grey keeps its hue (the field does not jump).
        picker.setColor(QColor::fromHsv(300, 255, 255));
        picker.setColor(QColor(128, 128, 128));
        QCOMPARE(picker.findChild<QSpinBox *>("value_hue")->value(), 300);

        // The button (also what plugins get from PluginHost::createColorButton): property and signal.
        ColorButton button(QColor(Qt::red), true);
        QCOMPARE(button.property("color").value<QColor>(), QColor(Qt::red));
        QSignalSpy buttonChanged(&button, SIGNAL(colorChanged(QColor)));
        button.setProperty("color", QColor(Qt::blue));
        QCOMPARE(buttonChanged.count(), 1);
        QCOMPARE(button.text(), QStringLiteral("#0000FF"));
    }

    // The layout problems the user saw on Linux (2026-11-18): the alpha field kept its width
    // differently, no sliders, recent colors invisible, the swatches over their labels.
    void pickerLayout()
    {
        ColorDialog::Defaults defaults;
        defaults.recent = {QColor(Qt::red), QColor(Qt::green)};
        ColorDialog::setDefaults(defaults);
        for (const QSize grow : {QSize(0, 0), QSize(400, 0), QSize(-80, 0)}) {
            ColorDialog dialog(QColor(10, 20, 30), true);
            dialog.show();
            dialog.resize(dialog.size() + grow);
            QTest::qWait(30);
            ColorPicker *picker = dialog.picker();
            const int width = picker->findChild<QSpinBox *>("value_red")->width();
            for (const char *name : {"value_hue", "value_saturation", "value_brightness", "value_green", "value_blue", "value_alpha"})
                QCOMPARE(picker->findChild<QSpinBox *>(name)->width(), width);
            for (const char *name : {"slider_hue", "slider_red", "slider_alpha"}) {
                QWidget *slider = picker->findChild<QWidget *>(name);
                QVERIFY2(slider && slider->isVisible() && slider->width() >= 100, name);
            }
            QWidget *recent = picker->findChild<QWidget *>("recentColors");
            QVERIFY(recent->isVisible() && recent->width() >= 2 * 26 && recent->height() >= 22);
            const QRect newSwatch = picker->findChild<QWidget *>("newColor")->geometry();
            const QRect oldSwatch = picker->findChild<QWidget *>("originalColor")->geometry();
            QVERIFY(!newSwatch.intersects(oldSwatch));
            for (QLabel *label : picker->findChildren<QLabel *>())
                QVERIFY2(!label->isVisible() || (!label->geometry().intersects(newSwatch) && !label->geometry().intersects(oldSwatch)),
                         qPrintable(label->text()));
        }
        // Always the same width, with or without the document's colors (the user saw it grow).
        int width = -1;
        for (int n : {0, 3, 24}) {
            ColorPicker::CountedColors colors;
            for (int i = 0; i < n; ++i)
                colors.emplace_back(QColor::fromHsv(i * 15, 200, 200), n - i);
            QTimer::singleShot(0, this, [&width] {
                auto *open = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                QVERIFY(open);
                QCOMPARE(open->minimumWidth(), open->maximumWidth()); // fixed
                if (width < 0)
                    width = open->width();
                QCOMPARE(open->width(), width);
                open->reject();
            });
            ColorDialog::getColor(QColor(Qt::red), nullptr, {}, true, colors);
        }
        QVERIFY(width > 0);
        // A click on a slider sets its channel; the field and the numbers follow.
        ColorDialog dialog(QColor(0, 0, 0), true);
        dialog.show();
        QTest::qWait(30);
        QWidget *red = dialog.picker()->findChild<QWidget *>("slider_red");
        QTest::mouseClick(red, Qt::LeftButton, {}, QPoint(red->width() - 7, red->height() / 2));
        QCOMPARE(dialog.picker()->color().red(), 255);
        QCOMPARE(dialog.picker()->findChild<QSpinBox *>("value_red")->value(), 255);
        QWidget *alpha = dialog.picker()->findChild<QWidget *>("slider_alpha");
        QTest::mouseClick(alpha, Qt::LeftButton, {}, QPoint(6, alpha->height() / 2));
        QCOMPARE(dialog.picker()->color().alpha(), 0);
        // The original color: a click goes back to it.
        QTest::mouseClick(dialog.picker()->findChild<QWidget *>("originalColor"), Qt::LeftButton);
        QCOMPARE(dialog.picker()->color(), QColor(0, 0, 0));
    }

    // The palette of the document: equal colors count together whatever their notation.
    void documentPalette()
    {
        createWindow();
        m_window->openFiles({test::writeFile(*m_dir, "site.css",
                                             "a { color: #f00; }\nb { color: rgb(255, 0, 0); border: 1px solid #00F; }\n"
                                             "c { background: hsl(0, 100%, 50%); outline-color: #0000ff; }\nd { color: #123; }\n")});
        EditorView *view = m_window->currentEditor();
        const auto colors = view->documentColors();
        QCOMPARE(colors.size(), size_t(3));
        QCOMPARE(colors[0], std::make_pair(QColor(255, 0, 0), 3)); // #f00, rgb(), hsl()
        QCOMPARE(colors[1], std::make_pair(QColor(0, 0, 255), 2));
        QCOMPARE(colors[2], std::make_pair(QColor(0x11, 0x22, 0x33), 1)); // digit-only short form: CSS
        // The dialog shows them; a click takes one.
        ColorDialog dialog(QColor(Qt::white), true);
        QVERIFY(!dialog.picker()->findChild<QWidget *>("documentColors")->isVisibleTo(&dialog));
        dialog.picker()->setDocumentColors(colors);
        dialog.show();
        QTest::qWait(30);
        QWidget *row = dialog.picker()->findChild<QWidget *>("documentColors");
        QVERIFY(row->isVisible() && row->width() >= 3 * 26);
        QTest::mouseClick(row, Qt::LeftButton, {}, QPoint(26 + 11, 12)); // the second swatch
        QCOMPARE(dialog.picker()->color(), QColor(0, 0, 255));
    }

    // The dialog remembers the channel and the colors chosen, through the window's settings.
    void dialogDefaults()
    {
        createWindow();
        AppSettingsValues values = m_settings->values();
        values.colorChannel = "g";
        m_settings->setValues(values);
        ColorDialog dialog(QColor(Qt::red), true);
        QCOMPARE(dialog.picker()->channel(), ColorPicker::Channel::Green);
        dialog.picker()->setColor(QColor(1, 2, 3));
        dialog.picker()->setChannel(ColorPicker::Channel::Blue);
        dialog.accept();
        QCOMPARE(m_settings->values().colorChannel, QStringLiteral("b"));
        QCOMPARE(m_settings->values().colorRecent.value(0), QColor(1, 2, 3).name(QColor::HexArgb));
    }

    // A swatch in front of color values takes room; off in the settings, none.
    void preview()
    {
        EditorView *view = open("a #ff0000 b");
        view->resize(600, 200);
        view->show();
        view->setSelection(10, 10);
        const int withSwatch = static_cast<QWidget *>(view)->inputMethodQuery(Qt::ImCursorRectangle).toRect().x();
        AppSettingsValues values = m_settings->values();
        values.editor.colorPreview = false;
        m_settings->setValues(values);
        view->setSelection(10, 10);
        const int without = static_cast<QWidget *>(view)->inputMethodQuery(Qt::ImCursorRectangle).toRect().x();
        QVERIFY2(withSwatch > without + 4, qPrintable(QString("%1 %2").arg(withSwatch).arg(without)));
    }

    // Tools > Pick Color: in the notation found, or a new one.
    void pickColor()
    {
        EditorView *view = open(".a { color: rgb(1, 2, 3); border: 1px solid #FFF; }\n");
        QVERIFY(textTools());
        view->setSelection(18, 18); // in rgb(...)
        QVERIFY(textTools()->pickColor(QColor(10, 20, 30)));
        QCOMPARE(contents(view), QByteArray(".a { color: rgb(10, 20, 30); border: 1px solid #FFF; }\n"));
        view->setSelection(view->document()->size() - 5, view->document()->size() - 5); // right after #FFF
        QVERIFY(textTools()->pickColor(QColor(0x33, 0x66, 0x99)));
        QVERIFY(contents(view).contains("solid #369;"));
        view->setSelection(0, 0);
        QVERIFY(textTools()->pickColor(QColor(255, 136, 0)));
        QVERIFY(contents(view).startsWith("#ff8800.a"));
        // The context menu offers "Edit Color..." only on a color.
        std::vector<ContextMenuEntry> entries;
        textTools()->entries({20, 20, 20, {}}, entries);
        QCOMPARE(entries.size(), size_t(1));
        entries.clear();
        textTools()->entries({11, 11, 11, {}}, entries);
        QVERIFY(entries.empty());
    }

    // in CSS files the colors of a line stand next to its number; a click edits them.
    void gutterColors()
    {
        createWindow();
        const QString path = test::writeFile(*m_dir, "style.css", "a { color: #ff0000; }\nb { color: red; }\n");
        m_window->openFiles({path});
        EditorView *view = m_window->currentEditor();
        QCOMPARE(view->format()->formatId(), QStringLiteral("css"));
        view->resize(600, 200);
        view->show();
        QTest::qWait(20);
        // The swatch sits right of the numbers; a click opens the picker for it.
        QTimer::singleShot(0, this, [] {
            auto *dialog = qobject_cast<ColorDialog *>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            dialog->picker()->setColor(QColor(0, 0x80, 0xff));
            dialog->accept();
        });
        const QFontMetricsF metrics(view->font());
        const int numbers = int(std::ceil(metrics.horizontalAdvance('9') * 3)) + 12;
        const int x = 14 + numbers + 7;
        view->setSelection(0, 0);
        const int y = static_cast<QWidget *>(view)->inputMethodQuery(Qt::ImCursorRectangle).toRect().center().y();
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, QPoint(x, y));
        QCOMPARE(contents(view), QByteArray("a { color: #0080ff; }\nb { color: red; }\n"));
        // HTML and JavaScript too (the user's wish), each in its notation.
        for (const auto &[name, text, expected] :
             {std::tuple<const char *, QByteArray, QByteArray>{"page.html", "<p style=\"color: rgb(255, 0, 0)\">x</p>\n",
                                                                "<p style=\"color: rgb(0, 128, 255)\">x</p>\n"},
              {"app.js", "el.style.color = '#F00';\n", "el.style.color = '#0080FF';\n"}}) {
            m_window->openFiles({test::writeFile(*m_dir, name, text)});
            EditorView *other = m_window->currentEditor();
            other->resize(600, 200);
            other->show();
            QTest::qWait(20);
            QTimer::singleShot(0, this, [] {
                auto *dialog = qobject_cast<ColorDialog *>(QApplication::activeModalWidget());
                QVERIFY(dialog);
                dialog->picker()->setColor(QColor(0, 0x80, 0xff));
                dialog->accept();
            });
            other->setSelection(0, 0);
            const int otherY = static_cast<QWidget *>(other)->inputMethodQuery(Qt::ImCursorRectangle).toRect().center().y();
            QTest::mouseClick(other->viewport(), Qt::LeftButton, {}, QPoint(x, otherY));
            QCOMPARE(contents(other), expected);
        }
        // Not in other files: a click there sets a bookmark as before.
        m_window->openFiles({test::writeFile(*m_dir, "notes.txt", "color #ff0000\n")});
        EditorView *plain = m_window->currentEditor();
        plain->resize(600, 200);
        plain->show();
        QTest::qWait(20);
        QTest::mouseClick(plain->viewport(), Qt::LeftButton, {}, QPoint(x, y));
        QCOMPARE(contents(plain), QByteArray("color #ff0000\n"));
    }

    // Format Automatically shows minified CSS in rows, indented by depth.
    void cssDisplayFormat()
    {
        createWindow();
        const QString path = test::writeFile(*m_dir, "min.css", "a{color:red;background:url(data:x;y)}@media print{b{c:d}}e{}\n");
        m_window->openFiles({path});
        EditorView *view = m_window->currentEditor();
        FormatPlugin *css = view->format();
        QVERIFY(css);
        const QByteArray line = "a{color:red;background:url(data:x;y)}@media print{b{c:d}}e{}";
        std::unique_ptr<SyntaxHighlighter> highlighter(css->createHighlighter());
        std::vector<Token> tokens;
        highlighter->highlightLine(line, tokens);
        std::vector<LineBreak> breaks;
        css->formatLine(line, tokens, breaks);
        QStringList rows;
        qsizetype from = 0;
        int depth = 0;
        for (const LineBreak &b : breaks) {
            rows << QString(depth * 2, ' ') + QString::fromLatin1(line.mid(from, b.offset - from));
            from = b.offset;
            depth = b.depth;
        }
        rows << QString(depth * 2, ' ') + QString::fromLatin1(line.mid(from));
        QCOMPARE(rows, (QStringList{"a{", "  color:red;", "  background:url(data:x;y)", "}", "@media print{", "  b{", "    c:d",
                                    "  }", "}", "e{}"}));
    }

    // The CSS samples (assets-test/samples/css): every notation found; the minified one shown in
    // rows without breaking strings or url(data:...;...).
    void cssSamples()
    {
        const auto read = [](const char *name) {
            QFile file(QStringLiteral(WPLUS_SOURCE_DIR "/assets-test/samples/css/") + QLatin1String(name));
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        };
        const QByteArray styles = read("styles.css");
        const QByteArray minified = read("styles.min.css");
        QVERIFY(!styles.isEmpty() && !minified.isEmpty());
        const auto count = [](const QByteArray &text) {
            size_t n = 0;
            for (const QByteArray &line : text.split('\n'))
                n += findColorLiterals(line, true).size();
            return n;
        };
        QCOMPARE(count(styles), size_t(35));
        QCOMPARE(count(minified), size_t(33)); // without the two in the first comment

        createWindow();
        m_window->openFiles({QStringLiteral(WPLUS_SOURCE_DIR "/assets-test/samples/css/styles.min.css")});
        FormatPlugin *css = m_window->currentEditor()->format();
        QCOMPARE(css->formatId(), QStringLiteral("css"));
        const QByteArray line = minified.trimmed();
        std::unique_ptr<SyntaxHighlighter> highlighter(css->createHighlighter());
        std::vector<Token> tokens;
        highlighter->highlightLine(line, tokens);
        std::vector<LineBreak> breaks;
        css->formatLine(line, tokens, breaks);
        QStringList rows;
        qsizetype from = 0;
        int depth = 0;
        int deepest = 0;
        for (const LineBreak &b : breaks) {
            rows << QString(depth * 2, ' ') + QString::fromLatin1(line.mid(from, b.offset - from));
            from = b.offset;
            depth = b.depth;
            deepest = std::max(deepest, depth);
        }
        rows << QString::fromLatin1(line.mid(from));
        QVERIFY(rows.size() > 60);
        QCOMPARE(deepest, 2); // @media { .button { ... } }
        bool url = false;
        bool string = false;
        for (const QString &row : rows) {
            url = url || row.trimmed().startsWith("background-image: url(data:image/svg+xml;charset=utf-8,") && row.endsWith("E);");
            string = string || row.trimmed() == "content: \"Note:{braces;and #ff00ff}in a string\";";
            QVERIFY2(!row.trimmed().startsWith("charset=") && !row.trimmed().startsWith("and #ff00ff"), qPrintable(row));
        }
        QVERIFY(url);
        QVERIFY(string);
    }

    void textStatistics()
    {
        using namespace TextTools;
        const QString text = "Hallo Welt. Das ist ein Test!\n\nZweiter Absatz, mit Grüßen... und Ende\nnoch ein Satz?";
        const TextStatistics s = countText(text, text.toUtf8().size());
        QCOMPARE(s.words, 15);
        QCOMPARE(s.sentences, 4);
        QCOMPARE(s.lines, 4);
        QCOMPARE(s.paragraphs, 2);
        QCOMPARE(s.characters, text.size() - 3); // without the three line breaks
        QCOMPARE(s.nonBlank, s.characters - 12);
        QCOMPARE(s.readingMinutes(), 1);
        QCOMPARE(countText(QString(), 0).lines, 0);
        QCOMPARE(countText(QString("one\n"), 4).lines, 2);
        QCOMPARE(countText(QString("don't stop-gap 😀"), 0).words, 2);
        QCOMPARE(countText(QString("😀"), 4).characters, 1);
    }
};

QTEST_MAIN(TestColors)
#include "tst_colors.moc"
