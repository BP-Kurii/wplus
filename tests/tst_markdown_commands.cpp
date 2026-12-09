// Markdown, step 3: the Format toolbar. Commands apply and remove formatting,
// and the buttons show what the selection has.

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/FormatToolBar.h"
#include "app/MainWindow.h"
#include "app/ThemedIcons.h"
#include "editor/EditorView.h"
#include "plugins/MarkdownPlugin.h"

#include <QMenu>
#include <QMenuBar>
#include <QSettings>
#include <QTabWidget>
#include <QToolButton>
#include <QtTest>

using namespace wplus;

namespace {

// "|" is the caret, "‹...›" a selection.
struct Marked
{
    QByteArray text;
    qsizetype start = 0;
    qsizetype end = 0;
};

const QByteArray kOpen = "\xE2\x80\xB9";  // ‹
const QByteArray kClose = "\xE2\x80\xBA"; // ›

Marked parse(QByteArray text)
{
    if (const qsizetype caret = text.indexOf('|'); caret >= 0) {
        text.remove(caret, 1);
        return {text, caret, caret};
    }
    const qsizetype start = text.indexOf(kOpen);
    text.remove(start, kOpen.size());
    const qsizetype end = text.indexOf(kClose);
    text.remove(end, kClose.size());
    return {text, start, end};
}

QByteArray show(QByteArray text, qsizetype start, qsizetype end)
{
    if (start == end)
        return text.insert(start, '|');
    text.insert(end, kClose);
    return text.insert(start, kOpen);
}

FormatRequest request(const Marked &marked)
{
    FormatRequest result;
    result.text = marked.text;
    result.selectionStart = marked.start;
    result.selectionEnd = marked.end;
    result.lineEnding = marked.text.contains("\r\n") ? QByteArrayView("\r\n") : QByteArrayView("\n");
    return result;
}

QByteArray apply(const char *id, const QByteArray &text)
{
    const Marked marked = parse(text);
    const auto edit = MarkdownFormat().applyCommand(QLatin1String(id), request(marked));
    if (!edit)
        return "(none)";
    return show(edit->replacement, edit->selectionStart, edit->selectionEnd);
}

QString active(const QByteArray &text)
{
    const Marked marked = parse(text);
    return MarkdownFormat().activeCommands(request(marked)).join(QLatin1Char(' '));
}

} // namespace

class TestMarkdownCommands : public QObject
{
    Q_OBJECT

private slots:
    // The commands with drop-downs (plugin API 1.23).
    void codeBlocks()
    {
        QCOMPARE(apply("code:json", "|"), QByteArray("```json\n|\n```"));
        QCOMPARE(apply("codeBlock", "‹a\nb›"), QByteArray("```\n‹a\nb›\n```"));
        QCOMPARE(apply("code:bash", "ls |-l"), QByteArray("```bash\nls |-l\n```"));
        QCOMPARE(apply("code:json", "‹a\r\nb›"), QByteArray("```json\r\n‹a\r\nb›\r\n```"));
    }

    void alertBoxes()
    {
        QCOMPARE(apply("alert:warning", "|"), QByteArray("> [!WARNING]\n> |"));
        QCOMPARE(apply("alert:note", "‹first\n\nsecond›"), QByteArray("> [!NOTE]\n> first\n>\n> second|"));
        QCOMPARE(apply("alert:nonsense", "|"), QByteArray("(none)"));
    }

    void images()
    {
        QCOMPARE(apply("image", "a ‹cat› b"), QByteArray("a ![cat](‹image.png›) b"));
        QCOMPARE(apply("image", "|"), QByteArray("![Description](‹image.png›)"));
        QCOMPARE(apply("image:file\nimg/my pic.png", "|"), QByteArray("![my pic](<img/my pic.png>)|"));
    }

    // The toolbar: drop-downs next to Code Block, Quote and Image; also sub-menus of Format.
    void toolbarDropDowns()
    {
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        MainWindow window(&settings);
        window.openFiles({test::writeFile(dir, "notes.md", "\n")});
        auto *bar = window.findChild<FormatToolBar *>();
        QVERIFY(bar && bar->commandAction(QStringLiteral("codeBlock")) && bar->commandAction(QStringLiteral("image")));
        QMenu *code = bar->dropDown(QStringLiteral("codeBlock"));
        QVERIFY(code);
        QVERIFY(bar->dropDown(QStringLiteral("quote")));
        QVERIFY(!bar->dropDown(QStringLiteral("bold")));
        auto *button = qobject_cast<QToolButton *>(bar->widgetForAction(bar->commandAction(QStringLiteral("codeBlock"))));
        QVERIFY(button && button->menu() == code);
        QCOMPARE(button->popupMode(), QToolButton::MenuButtonPopup);

        EditorView *view = window.currentEditor();
        view->setSelection(0, 0);
        code->findChild<QAction *>(QStringLiteral("format:code:json"))->trigger();
        QCOMPARE(view->document()->read(0, view->document()->size()), QByteArray("```json\n\n```\n"));

        // An image from a file: the path relative to the document (no dialog in tests).
        FormatToolBar::setFileChooser([&dir](QWidget *, const QString &, const QString &folder, const QString &filter) {
            Q_ASSERT(filter.contains(QStringLiteral("*.png")));
            Q_UNUSED(folder);
            return dir.filePath(QStringLiteral("pics/cat.png"));
        });
        view->selectAll();
        bar->dropDown(QStringLiteral("image"))->findChild<QAction *>(QStringLiteral("format:image:file"))->trigger();
        FormatToolBar::setFileChooser({});
        QCOMPARE(view->document()->read(0, view->document()->size()), QByteArray("![cat](pics/cat.png)\n"));
    }

    void inlineFormatting()
    {
        QCOMPARE(apply("bold", "a ‹word› b"), QByteArray("a **‹word›** b"));
        QCOMPARE(apply("bold", "a wo|rd b"), QByteArray("a **wo|rd** b")); // the word at the caret
        QCOMPARE(apply("bold", "a | b"), QByteArray("a **|** b"));         // nothing there: type into it
        QCOMPARE(apply("italic", "a ‹word› b"), QByteArray("a *‹word›* b"));
        QCOMPARE(apply("strikethrough", "‹gone›"), QByteArray("~~‹gone›~~"));
        QCOMPARE(apply("code", "‹x = 1›"), QByteArray("`‹x = 1›`"));
        QCOMPARE(apply("code", "‹a`b›"), QByteArray("``‹a`b›``"));
        QCOMPARE(apply("bold", "‹word ›next"), QByteArray("**‹word›** next")); // blanks stay outside
        QCOMPARE(apply("bold", "‹one\ntwo›"), QByteArray("**‹one**\n**two›**")); // each line
    }

    void removingFormatting()
    {
        QCOMPARE(apply("bold", "a **wo|rd** b"), QByteArray("a wo|rd b"));
        QCOMPARE(apply("bold", "a ‹**word**› b"), QByteArray("a ‹word› b"));
        QCOMPARE(apply("bold", "a **‹word›** b"), QByteArray("a ‹word› b"));
        QCOMPARE(apply("bold", "***b|oth***"), QByteArray("*b|oth*"));
        QCOMPARE(apply("italic", "***b|oth***"), QByteArray("**b|oth**"));
        QCOMPARE(apply("italic", "**a *‹b›* c**"), QByteArray("**a ‹b› c**"));
        QCOMPARE(apply("italic", "**a ‹b› c**"), QByteArray("**a *‹b›* c**")); // inside bold
        QCOMPARE(apply("code", "`co|de`"), QByteArray("co|de"));
    }

    void links()
    {
        QCOMPARE(apply("link", "see ‹docs›"), QByteArray("see [docs](‹https://›)"));
        QCOMPARE(apply("link", "‹https://w.plus›"), QByteArray("[|](https://w.plus)"));
        QCOMPARE(apply("link", "a | b"), QByteArray("a [|]() b"));
        QCOMPARE(apply("link", "[do|cs](x.md) y"), QByteArray("do|cs y"));
    }

    void headings()
    {
        QCOMPARE(apply("heading2", "Tit|le"), QByteArray("## Tit|le"));
        QCOMPARE(apply("heading2", "## Tit|le"), QByteArray("Tit|le"));
        QCOMPARE(apply("heading1", "## Tit|le"), QByteArray("# Tit|le"));
        QCOMPARE(apply("heading3", "|"), QByteArray("### |"));
        QCOMPARE(apply("heading1", "- it|em"), QByteArray("# - it|em"));
    }

    void lists()
    {
        QCOMPARE(apply("bulletList", "‹one\n\ntwo›"), QByteArray("- ‹one\n\n- two›"));
        QCOMPARE(apply("bulletList", "‹- one\n- two›"), QByteArray("‹one\ntwo›"));
        QCOMPARE(apply("numberedList", "‹- one\n- two\n- three›"), QByteArray("1. ‹one\n2. two\n3. three›"));
        QCOMPARE(apply("taskList", "  - it|em"), QByteArray("  - [ ] it|em"));
        QCOMPARE(apply("taskList", "- [x] it|em"), QByteArray("it|em"));
        QCOMPARE(apply("bulletList", "|"), QByteArray("- |"));
        QCOMPARE(apply("bulletList", "> quo|te"), QByteArray("> - quo|te"));
        QCOMPARE(apply("bulletList", "‹one\r\ntwo›"), QByteArray("- ‹one\r\n- two›"));
    }

    void quotes()
    {
        QCOMPARE(apply("quote", "‹a\n\nb›"), QByteArray("> ‹a\n>\n> b›"));
        QCOMPARE(apply("quote", "‹> a\n>\n> b›"), QByteArray("‹a\n\nb›"));
    }

    void activeCommands()
    {
        QCOMPARE(active("**b|old**"), QStringLiteral("bold"));
        QCOMPARE(active("***b|oth***"), QStringLiteral("bold italic"));
        QCOMPARE(active("**a** ‹b›"), QString());
        QCOMPARE(active("‹**a** **b**›"), QString()); // not all of the selection
        QCOMPARE(active("‹**a**\n**b**›"), QStringLiteral("bold")); // every line
        QCOMPARE(active("## [li|nk](x)"), QStringLiteral("link heading2"));
        QCOMPARE(active("‹- a\n\n- b›"), QStringLiteral("bulletList"));
        QCOMPARE(active("‹- [ ] a\n- [x] b›"), QStringLiteral("taskList"));
        QCOMPARE(active("1. `co|de`"), QStringLiteral("code numberedList"));
        QCOMPARE(active("> |"), QStringLiteral("quote"));
    }

    void editorAppliesOneUndoStep()
    {
        Document document;
        document.insert(0, "first\nsome word here\nlast");
        MarkdownFormat markdown;
        EditorView view(&document);
        view.setFormat(&markdown);
        view.setSelection(11, 15); // "word"
        QCOMPARE(view.activeFormatCommands(), QStringList());
        QVERIFY(view.applyFormatCommand(QStringLiteral("bold")));
        QCOMPARE(document.read(0, document.size()), QByteArray("first\nsome **word** here\nlast"));
        QCOMPARE(view.selectedBytes(), QByteArray("word"));
        QCOMPARE(view.activeFormatCommands(), QStringList{QStringLiteral("bold")});
        view.setSelection(0, 12); // whole lines from the start: "first\nsome *"
        QVERIFY(view.applyFormatCommand(QStringLiteral("bulletList")));
        QCOMPARE(document.read(0, document.size()), QByteArray("- first\n- some **word** here\nlast"));
        view.undo();
        QCOMPARE(document.read(0, document.size()), QByteArray("first\nsome **word** here\nlast"));
        view.undo();
        QCOMPARE(document.read(0, document.size()), QByteArray("first\nsome word here\nlast"));
        document.setWriteProtected(true);
        QVERIFY(!view.applyFormatCommand(QStringLiteral("bold")));
    }

    void toolbarFollowsTheSelection()
    {
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.restoreSession = false;
        settings.setValues(values);
        MainWindow window(&settings);
        auto *bar = window.findChild<FormatToolBar *>();
        QVERIFY(bar);
        QVERIFY(bar->isHidden()); // no document with commands yet
        window.openFiles({test::writeFile(dir, "notes.md", "plain **bold** text\n")});
        auto *view = window.currentEditor();
        QVERIFY(!bar->isHidden());
        QVERIFY(window.findChild<QMenu *>("formatMenu")->menuAction()->isVisible());
        QAction *bold = bar->commandAction(QStringLiteral("bold"));
        QVERIFY(bold);
        QVERIFY(bold->isCheckable());
        QCOMPARE(bold->shortcut(), QKeySequence(Qt::CTRL | Qt::Key_B));
        QVERIFY(!bar->commandAction(QStringLiteral("heading1"))->icon().isNull()); // drawn from its symbol

        view->setSelection(8, 12); // "bold"
        QTRY_VERIFY(bold->isChecked());
        view->setSelection(0, 5); // "plain"
        QTRY_VERIFY(!bold->isChecked());
        bold->trigger();
        QCOMPARE(view->document()->read(0, view->document()->size()), QByteArray("**plain** **bold** text\n"));
        QVERIFY(bold->isChecked());

        window.openFiles({test::writeFile(dir, "plain.txt", "text\n")}); // plain text has no commands
        QVERIFY(bar->isHidden());
        QVERIFY(!window.findChild<QMenu *>("formatMenu")->menuAction()->isVisible());
        // JSON has none of its own, but the window's Sort Keys.
        window.openFiles({test::writeFile(dir, "data.json", "{}\n")});
        QVERIFY(!bar->isHidden());
        QVERIFY(bar->actions().contains(window.findChild<QAction *>("sortKeysAscending")));
        QVERIFY(!bar->actions().contains(bold));
        window.findChild<QTabWidget *>()->setCurrentIndex(0);
        QVERIFY(!bar->isHidden());
        QVERIFY(!bar->actions().contains(window.findChild<QAction *>("sortKeysAscending"))); // not for Markdown
    }

    // Writes a picture of the window to $WPLUS_SCREENSHOT (for looking at it by hand).
    void screenshot()
    {
        const QString target = qEnvironmentVariable("WPLUS_SCREENSHOT");
        if (target.isEmpty())
            QSKIP("WPLUS_SCREENSHOT is not set");
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.restoreSession = false;
        settings.setValues(values);
        MainWindow window(&settings);
        window.resize(900, 360);
        window.openFiles({test::writeFile(dir, "notes.md", "# Notes\n\nSome **bold** and *italic* text.\n\n- [ ] a task\n")});
        auto *view = window.currentEditor();
        view->setSelection(18, 22);
        QTRY_VERIFY(window.findChild<FormatToolBar *>()->commandAction(QStringLiteral("bold"))->isChecked());
        window.show();
        QTest::qWait(200);
        QVERIFY(window.grab().save(target));
    }

    void symbolIcons()
    {
        for (const char *symbol : {"H1", "list", "numbered", "task", "quote", "code", "link", "codeblock", "image", "spelling", "B"}) {
            const QIcon icon = FormatToolBar::symbolIcon(QLatin1String(symbol), Qt::black);
            QVERIFY(!icon.pixmap(16).toImage().isNull());
            // Something was drawn.
            const QImage image = icon.pixmap(32).toImage().convertToFormat(QImage::Format_ARGB32);
            bool painted = false;
            for (int y = 0; y < image.height() && !painted; ++y)
                for (int x = 0; x < image.width() && !painted; ++x)
                    painted = qAlpha(image.pixel(x, y)) > 0;
            QVERIFY2(painted, symbol);
        }
    }

    // Bug 2026-11-11: bold/italic icons of the icon packs are black and vanished on a dark theme.
    void iconsStayReadableOnDarkThemes()
    {
        const auto average = [](const QIcon &icon) {
            const QImage image = icon.pixmap(16).toImage().convertToFormat(QImage::Format_ARGB32);
            double sum = 0;
            int count = 0;
            for (int y = 0; y < image.height(); ++y)
                for (int x = 0; x < image.width(); ++x)
                    if (qAlpha(image.pixel(x, y)) >= 128) {
                        sum += qGray(image.pixel(x, y)) / 255.0;
                        ++count;
                    }
            return count ? sum / count : -1.0;
        };
        QPalette dark;
        dark.setColor(QPalette::Window, QColor(0x20, 0x20, 0x20));
        dark.setColor(QPalette::WindowText, QColor(0xF0, 0xF0, 0xF0));
        QPalette light;
        light.setColor(QPalette::Window, QColor(0xF0, 0xF0, 0xF0));
        light.setColor(QPalette::WindowText, Qt::black);
        QIcon::setThemeSearchPaths({QStringLiteral(":/icons")});
        const QString before = QIcon::themeName();
        // Fugue draws them as black letters; Tango as colored ones, which stay as they are.
        QIcon::setThemeName(QStringLiteral("tango"));
        QVERIFY(!needsTint(QIcon::fromTheme(QStringLiteral("format-text-bold")), dark));
        for (const char *theme : {"fugue"}) {
            QIcon::setThemeName(QLatin1String(theme));
            for (const char *name : {"format-text-bold", "format-text-italic", "format-text-underline", "format-text-strikethrough"}) {
                const QIcon icon = QIcon::fromTheme(QLatin1String(name));
                QVERIFY2(!icon.isNull(), name);
                QVERIFY2(needsTint(icon, dark), name);
                QVERIFY2(!needsTint(icon, light), name); // dark letters are fine on light
                QVERIFY2(average(readableIcon(icon, dark)) > 0.85, name);
                QCOMPARE(readableIcon(icon, dark).pixmap(16).toImage().size(), icon.pixmap(16).toImage().size());
            }
            // Colored icons keep their colors.
            QVERIFY2(!needsTint(QIcon::fromTheme(QStringLiteral("document-save")), dark), theme);
        }
        QIcon::setThemeName(before);

        // The format toolbar follows a palette change (Windows switching to dark mode).
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        MainWindow window(&settings);
        window.openFiles({test::writeFile(dir, "notes.md", "text\n")});
        auto *bar = window.findChild<FormatToolBar *>();
        QVERIFY(average(bar->commandAction(QStringLiteral("bold"))->icon()) < 0.5);
        window.setPalette(dark);
        QVERIFY(average(bar->commandAction(QStringLiteral("bold"))->icon()) > 0.85);
        QVERIFY(average(window.findChild<QAction *>("format:italic")->icon()) > 0.85);
        window.setPalette(light);
        QVERIFY(average(bar->commandAction(QStringLiteral("bold"))->icon()) < 0.5);
    }
};

QTEST_MAIN(TestMarkdownCommands)
#include "tst_markdown_commands.moc"
