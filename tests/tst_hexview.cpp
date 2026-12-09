// The hex view: rows as wide as the window, the page or a fixed count, caret and
// selection by keyboard and mouse, copying; in the window: text, hex or both per tab with
// one caret, binary files open as hex, the data inspector, the status bar, the session.

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/DataInspector.h"
#include "app/DocumentPage.h"
#include "app/GoToDialog.h"
#include "app/StringsPanel.h"
#include "app/PatchPanel.h"
#include "app/MainWindow.h"
#include "core/TextMarks.h"
#include <QMenu>
#include "core/Document.h"
#include "editor/BinaryAnalysis.h"
#include "editor/EntropyBar.h"
#include "editor/EditorView.h"
#include "editor/HexView.h"

#include <QAction>
#include <QBuffer>
#include <QClipboard>
#include <QImage>
#include <QComboBox>
#include <QTreeWidget>
#include <QtEndian>
#include <QDockWidget>
#include <QElapsedTimer>
#include <QWheelEvent>
#include <QLabel>
#include <QLineEdit>
#include <QRadioButton>
#include <QSortFilterProxyModel>
#include <QSpinBox>
#include <QTreeView>
#include <QTimer>
#include <QSettings>
#include <QTabWidget>
#include <QtTest>

using namespace wplus;

namespace {

QByteArray counting(int size)
{
    QByteArray bytes;
    for (int i = 0; i < size; ++i)
        bytes += char(i);
    return bytes;
}

struct Hex
{
    Document document;
    std::unique_ptr<HexView> view;

    explicit Hex(const QByteArray &bytes, HexSettings hex = {}, int width = 900)
    {
        document.insert(0, bytes);
        view = std::make_unique<HexView>(&document);
        EditorSettings settings;
        settings.hex = hex;
        view->setSettings(settings);
        view->resize(width, 400);
        view->show();
        view->setFocus();
    }
    void key(Qt::Key key, Qt::KeyboardModifiers modifiers = {}) { QTest::keyClick(view.get(), key, modifiers); }
    void click(qint64 offset, bool text, Qt::KeyboardModifiers modifiers = {})
    {
        QTest::mouseClick(view->viewport(), Qt::LeftButton, modifiers, view->byteRect(offset, text).center());
    }
};

HexSettings fixedRows(int bytes, int group = 1)
{
    HexSettings hex;
    hex.rowMode = HexRowMode::Fixed;
    hex.fixedBytesPerRow = bytes;
    hex.groupSize = group;
    return hex;
}

} // namespace

class TestHexView : public QObject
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
        m_window->resize(1200, 700);
    }
    QAction *action(const QString &name) const { return m_window->findChild<QAction *>(name); }

private slots:
    void init() { m_dir = std::make_unique<QTemporaryDir>(); }
    void cleanup()
    {
        m_window.reset();
        m_settings.reset();
        m_dir.reset();
    }

    void bytesPerRow()
    {
        Hex fixed(counting(100), fixedRows(16));
        QCOMPARE(fixed.view->bytesPerRow(), 16);
        QCOMPARE(fixed.view->rowCount(), 7); // 100 bytes in 7 rows (the last one holds the end)

        // As wide as the window: whole blocks of 8, and the text column fits.
        Hex window(counting(1000));
        const int perRow = window.view->bytesPerRow();
        QVERIFY2(perRow >= 16 && perRow % 8 == 0, qPrintable(QString::number(perRow)));
        QVERIFY(window.view->byteRect(perRow - 1, true).right() <= window.view->viewport()->width());
        window.view->resize(1600, 400);
        QVERIFY(window.view->bytesPerRow() > perRow); // follows the window

        // As wide as the page: 80 columns hold 16 bytes with offsets and text.
        HexSettings page;
        page.rowMode = HexRowMode::PageWidth;
        Hex paged(counting(100), page);
        QCOMPARE(paged.view->bytesPerRow(), 16);

        // Groups of 4 bytes: a gap after every fourth byte.
        Hex grouped(counting(64), fixedRows(16, 4));
        const QRect third = grouped.view->byteRect(2, false);
        const QRect fourth = grouped.view->byteRect(3, false);
        const QRect fifth = grouped.view->byteRect(4, false);
        QCOMPARE(fourth.left(), third.right() + 1); // "0001020304" without spaces inside a group
        QVERIFY(fifth.left() > fourth.right() + 4);
    }

    void keyboard()
    {
        Hex hex(counting(100), fixedRows(16));
        hex.key(Qt::Key_Right);
        QCOMPARE(hex.view->caretPosition(), 1);
        hex.key(Qt::Key_Down);
        QCOMPARE(hex.view->caretPosition(), 17);
        hex.key(Qt::Key_End);
        QCOMPARE(hex.view->caretPosition(), 31);
        hex.key(Qt::Key_Home);
        QCOMPARE(hex.view->caretPosition(), 16);
        hex.key(Qt::Key_Right, Qt::ShiftModifier);
        hex.key(Qt::Key_Right, Qt::ShiftModifier);
        QCOMPARE(hex.view->selectedBytes(), QByteArray::fromHex("1011"));
        hex.key(Qt::Key_End, Qt::ControlModifier);
        QCOMPARE(hex.view->caretPosition(), 100);
        hex.key(Qt::Key_Home, Qt::ControlModifier);
        QCOMPARE(hex.view->caretPosition(), 0);
        QVERIFY(!hex.view->textColumnActive());
        hex.key(Qt::Key_Tab); // to the text column and back
        QVERIFY(hex.view->textColumnActive());
        hex.key(Qt::Key_Tab);
        QVERIFY(!hex.view->textColumnActive());
    }

    void mouse()
    {
        Hex hex(counting(100), fixedRows(16));
        hex.click(20, false);
        QCOMPARE(hex.view->caretPosition(), 20);
        QVERIFY(!hex.view->textColumnActive());
        hex.click(37, true);
        QCOMPARE(hex.view->caretPosition(), 37);
        QVERIFY(hex.view->textColumnActive());
        hex.click(40, false, Qt::ShiftModifier);
        QCOMPARE(hex.view->selectionStart(), 37);
        QCOMPARE(hex.view->selectionEnd(), 40);
        // A click on an offset selects its row.
        const QRect row = hex.view->byteRect(48, false);
        QTest::mouseClick(hex.view->viewport(), Qt::LeftButton, {}, QPoint(10, row.center().y()));
        QCOMPARE(hex.view->selectionStart(), 48);
        QCOMPARE(hex.view->selectionEnd(), 64);
        // A double click selects the run of zeros.
        Hex zeros(QByteArray("AB") + QByteArray(5, '\0') + "CD", fixedRows(16));
        QTest::mouseDClick(zeros.view->viewport(), Qt::LeftButton, {}, zeros.view->byteRect(4, false).center());
        QCOMPARE(zeros.view->selectionStart(), 2);
        QCOMPARE(zeros.view->selectionEnd(), 7);
    }

    void copying()
    {
        Hex hex(QByteArray("ABC\0", 4), fixedRows(16));
        hex.view->setSelection(0, 4);
        hex.view->copy(HexView::CopyFormat::Hex);
        QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("41 42 43 00"));
        hex.view->copy(HexView::CopyFormat::CArray);
        QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("{\n    0x41, 0x42, 0x43, 0x00\n}"));
        hex.view->setSelection(0, 3);
        hex.view->copy(HexView::CopyFormat::Text);
        QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("ABC"));
        hex.view->setSelection(26, 26);
        hex.view->copy(HexView::CopyFormat::Offset);
        QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("0x4")); // clamped to the end
    }

    // The text column in another character set: EBCDIC.
    void textColumnCharacterSets()
    {
        HexSettings settings = fixedRows(16);
        settings.textCharset = QStringLiteral("ibm037");
        Hex hex(QByteArray::fromHex("c88593939640"), settings); // "Hello " in EBCDIC 037
        hex.view->setSelection(0, 5);
        hex.view->copy(HexView::CopyFormat::Text);
        QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("Hello"));
        // Typing in the text column writes EBCDIC bytes.
        hex.click(5, true);
        QVERIFY(hex.view->textColumnActive());
        QTest::keyClicks(hex.view.get(), "W");
        QCOMPARE(hex.document.read(5, 1), QByteArray("\xE6"));
        // A double click selects the run of characters as the column shows them.
        QTest::mouseDClick(hex.view->viewport(), Qt::LeftButton, {}, hex.view->byteRect(1, true).center());
        QCOMPARE(hex.view->selectionStart(), 0);
        QCOMPARE(hex.view->selectionEnd(), 6);
        QCOMPARE(HexView::textCharsetName({}), QStringLiteral("ASCII"));
        QCOMPARE(HexView::textCharsetName(QStringLiteral("ibm273")), QStringLiteral("EBCDIC 273"));
        // Through the window: the hex context menu's choice is a setting.
        createWindow();
        m_window->openFiles({test::writeFile(*m_dir, "data.bin", QByteArray::fromHex("c8859393960000"))});
        DocumentPage *page = m_window->currentPage();
        QVERIFY(page->hex());
        QMenu menu;
        page->hex()->fillContextMenu(&menu, 0);
        QMenu *charsets = menu.findChild<QMenu *>("hexTextCharsetMenu");
        QVERIFY(charsets);
        for (QAction *choice : charsets->actions())
            if (choice->text() == QLatin1String("EBCDIC 037"))
                choice->trigger();
        QCOMPARE(m_settings->values().editor.hex.textCharset, QStringLiteral("ibm037"));
        page->hex()->setSelection(0, 5);
        page->hex()->copy(HexView::CopyFormat::Text);
        QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("Hello"));
    }

    void typingHexDigits()
    {
        Hex hex("ABCD", fixedRows(16));
        QVERIFY(hex.view->overwriteMode());
        hex.view->setSelection(1, 1);
        QTest::keyClicks(hex.view.get(), "4");
        QVERIFY(hex.view->atLowNibble());
        QCOMPARE(hex.document.read(0, 4), QByteArray("ABCD")); // 4 over the high digit of 42
        QTest::keyClicks(hex.view.get(), "1");
        QCOMPARE(hex.document.read(0, 4), QByteArray("AACD"));
        QCOMPARE(hex.view->caretPosition(), 2);
        QVERIFY(hex.view->isChanged(1) && !hex.view->isChanged(0));
        QTest::keyClicks(hex.view.get(), "zz"); // not hex: nothing happens
        QCOMPARE(hex.document.read(0, 4), QByteArray("AACD"));

        hex.key(Qt::Key_Insert); // insert mode
        QVERIFY(!hex.view->overwriteMode());
        hex.view->setSelection(0, 0);
        QTest::keyClicks(hex.view.get(), "ff");
        QCOMPARE(hex.document.read(0, 5), QByteArray("\xFF" "AACD"));
        QCOMPARE(hex.view->caretPosition(), 1);

        hex.key(Qt::Key_End, Qt::ControlModifier); // at the end typing appends
        hex.key(Qt::Key_Insert);
        QTest::keyClicks(hex.view.get(), "2e");
        QCOMPARE(hex.document.read(0, hex.document.size()), QByteArray("\xFF" "AACD."));
    }

    void typingTextAndDeleting()
    {
        Hex hex("ABCDEF", fixedRows(16));
        hex.view->setSelection(1, 1);
        hex.key(Qt::Key_Tab); // the text column
        QTest::keyClicks(hex.view.get(), "xy");
        QCOMPARE(hex.document.read(0, 6), QByteArray("AxyDEF"));
        hex.key(Qt::Key_Backspace); // overwrite mode: only moves left
        QCOMPARE(hex.view->caretPosition(), 2);
        QCOMPARE(hex.document.size(), 6);
        hex.key(Qt::Key_Delete);
        QCOMPARE(hex.document.read(0, 5), QByteArray("AxDEF"));
        hex.key(Qt::Key_Insert);
        hex.key(Qt::Key_Backspace); // insert mode: removes the byte before
        QCOMPARE(hex.document.read(0, 4), QByteArray("ADEF"));
        hex.view->setSelection(1, 3);
        hex.key(Qt::Key_Delete);
        QCOMPARE(hex.document.read(0, 2), QByteArray("AF"));
    }

    void pasteAndCut()
    {
        Hex hex("ABCDEF", fixedRows(16));
        QGuiApplication::clipboard()->setText(QStringLiteral("00 11"));
        hex.view->setSelection(1, 1);
        hex.view->paste(); // hex text in the hex column, overwriting
        QCOMPARE(hex.document.read(0, 6), QByteArray("A\0\x11" "DEF", 6));
        QCOMPARE(hex.view->caretPosition(), 3);
        hex.view->setTextColumnActive(true);
        hex.view->paste(); // the same text in the text column is text
        QCOMPARE(hex.document.read(0, hex.document.size()), QByteArray("A\0\x11" "00 11", 8));
        hex.view->setSelection(3, 6);
        hex.view->cut();
        QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("00 "));
        QCOMPARE(hex.document.read(0, hex.document.size()), QByteArray("A\0\x11" "11", 5));
    }

    void changedBytesAndReadOnly()
    {
        const QString path = test::writeFile(*m_dir, "data.bin", "0123456789");
        Document document;
        QVERIFY(document.load(path));
        HexView view(&document);
        view.setSettings({});
        view.resize(800, 300);
        view.setSelection(4, 4);
        view.writeBytes("xy");
        QVERIFY(view.isChanged(4) && view.isChanged(5) && !view.isChanged(6));
        document.insert(0, "ab"); // later edits move the marks
        QVERIFY(view.isChanged(6) && !view.isChanged(4));
        QVERIFY(document.save());
        QVERIFY(!view.isChanged(6)); // saved
        document.setWriteProtected(true);
        QVERIFY(!view.writeBytes("zz"));
        QCOMPARE(test::readFile(path), QByteArray("ab0123xy6789")); // "xy" overwrote "45"
    }

    void followsTheDocument()
    {
        Hex hex(counting(16), fixedRows(16));
        QCOMPARE(hex.view->rowCount(), 2);
        hex.document.insert(16, counting(40));
        QCOMPARE(hex.view->rowCount(), 4);
        hex.view->setSelection(50, 50);
        hex.document.remove(0, 40);
        QCOMPARE(hex.view->caretPosition(), 16); // kept inside the document
    }

    void largeDocumentsScroll()
    {
        Hex hex(QByteArray(4 * 1024 * 1024, 'x'), fixedRows(16));
        hex.key(Qt::Key_End, Qt::ControlModifier);
        QCOMPARE(hex.view->caretPosition(), 4 * 1024 * 1024);
        QVERIFY(hex.view->topRow() > 200000);
        QVERIFY(hex.view->byteRect(hex.view->caretPosition(), false).bottom() <= hex.view->viewport()->height());
    }

    void binaryFilesOpenAsHex()
    {
        createWindow();
        m_window->openFiles({test::writeFile(*m_dir, "data.bin", QByteArray("MZ\0\0\x01\x02", 6))});
        DocumentPage *page = m_window->currentPage();
        QCOMPARE(page->mode(), DocumentPage::Mode::Hex);
        QVERIFY(page->hex() && page->editor()->isHidden());
        QVERIFY(!m_window->findChild<QDockWidget *>("dataInspector")->isHidden());
        QVERIFY(action("viewMode:hex")->isChecked());
        QVERIFY(action("goTo")->isEnabled());
        QCOMPARE(m_window->findChild<QLabel *>("positionLabel")->text(), QStringLiteral("Offset 0x0 (0)"));

        m_window->openFiles({test::writeFile(*m_dir, "text.txt", "plain text\n")});
        QCOMPARE(m_window->currentPage()->mode(), DocumentPage::Mode::Text);
        QVERIFY(m_window->findChild<QDockWidget *>("dataInspector")->isHidden());
        QVERIFY(action("viewMode:text")->isChecked());
    }

    // the hex view's context menu has highlighting, bookmarks, the data inspector and
    // the plugins' entries; highlights and bookmarks are drawn in the hex view.
    void contextMenuHasMarksInspectorAndPlugins()
    {
        createWindow();
        const QByteArray bytes = QByteArray("\0\x01" "color: #FF8800;\n\x02\x03", 20);
        m_window->openFiles({test::writeFile(*m_dir, "marks.bin", bytes)});
        DocumentPage *page = m_window->currentPage();
        QCOMPARE(page->mode(), DocumentPage::Mode::Hex);
        HexView *hex = page->hex();
        hex->setSelection(2, 7); // "color"
        QMenu menu;
        hex->fillContextMenu(&menu, 2);
        const auto find = [&menu](const QString &name) -> QAction * {
            for (QAction *a : menu.actions())
                if (a->objectName() == name || (a->menu() && a->menu()->objectName() == name))
                    return a;
            return nullptr;
        };
        QVERIFY(find("toggleBookmark"));
        QVERIFY(find("nextBookmark"));
        QVERIFY(find("toggleInspector"));
        QVERIFY(find("toggleInspector")->isChecked());
        bool highlightMenu = false;
        for (QAction *a : menu.actions())
            highlightMenu = highlightMenu || (a->menu() && !a->menu()->actions().isEmpty()
                                              && a->menu()->actions().front()->objectName().startsWith("highlight"));
        QVERIFY(highlightMenu);
        QVERIFY(!menu.actions().front()->isSeparator() && !menu.actions().back()->isSeparator());

        // Highlighting the selected bytes, and its color in the hex column.
        action("highlight:0")->trigger();
        const auto &highlights = page->editor()->document()->marks()->highlights();
        QCOMPARE(highlights.size(), size_t(1));
        QCOMPARE(highlights.front().start, qint64(2));
        QCOMPARE(highlights.front().end, qint64(7));
        hex->setSelection(0, 0);
        m_window->resize(900, 400);
        m_window->show();
        QVERIFY(QTest::qWaitForWindowExposed(m_window.get()));
        const QImage image = hex->viewport()->grab().toImage();
        const QRect cell = hex->byteRect(3, false);
        QCOMPARE(image.pixelColor(cell.center().x(), cell.top() + 1), hex->theme().highlight[0]);

        // A bookmark on the line of the caret.
        action("toggleBookmark")->trigger();
        QCOMPARE(page->editor()->document()->marks()->bookmarks().size(), size_t(1));

        // A plugin's entry for the byte under the mouse: Text Tools edits the color.
        QMenu atColor;
        hex->fillContextMenu(&atColor, 10); // inside "#FF8800"
        bool editColor = false;
        for (QAction *a : atColor.actions())
            editColor = editColor || a->data().toString() == "editColor";
        QVERIFY(editColor);
    }

    void switchingAndSplitShareTheCaret()
    {
        createWindow();
        m_window->openFiles({test::writeFile(*m_dir, "text.txt", "0123456789abcdef\nsecond line\n")});
        DocumentPage *page = m_window->currentPage();
        page->editor()->setSelection(3, 6);
        action("viewMode:split")->trigger();
        QCOMPARE(page->mode(), DocumentPage::Mode::Split);
        QVERIFY(!page->editor()->isHidden() && !page->hex()->isHidden());
        QCOMPARE(page->hex()->selectionStart(), 3); // the selection came along
        QCOMPARE(page->hex()->selectionEnd(), 6);
        page->hex()->setSelection(17, 23); // "second"
        QCOMPARE(page->editor()->selectedBytes(), QByteArray("second"));
        page->editor()->setSelection(2, 2);
        QCOMPARE(page->hex()->caretPosition(), 2);
        // The hex shortcut switches to hex and back.
        action("viewMode:hex")->trigger();
        QCOMPARE(page->mode(), DocumentPage::Mode::Hex);
        action("viewMode:hex")->trigger();
        QCOMPARE(page->mode(), DocumentPage::Mode::Text);
    }

    void splitViewSharesTheSelection()
    {
        createWindow();
        m_window->show();
        m_window->openFiles({test::writeFile(*m_dir, "text.txt", "0123456789abcdef\nsecond line here\n")});
        DocumentPage *page = m_window->currentPage();
        action("viewMode:split")->trigger();
        QVERIFY(QTest::qWaitForWindowExposed(m_window.get()));
        EditorView *text = page->editor();
        HexView *hex = page->hex();

        // Keyboard selection in the text view.
        text->setFocus();
        text->setSelection(2, 2);
        QTest::keyClick(text, Qt::Key_Right, Qt::ShiftModifier);
        QTest::keyClick(text, Qt::Key_Right, Qt::ShiftModifier);
        QCOMPARE(hex->selectionStart(), 2);
        QCOMPARE(hex->selectionEnd(), 4);
        if (const QString target = qEnvironmentVariable("WPLUS_SCREENSHOT"); !target.isEmpty()) {
            QTest::qWait(100);
            m_window->grab().save(target);
        }

        // Mouse drag in the text view.
        const QRect caret = static_cast<QWidget *>(text)->inputMethodQuery(Qt::ImCursorRectangle).toRect();
        const QPoint from(text->gutterWidth() + 6, caret.center().y());
        const QPoint to(from.x() + 120, from.y());
        QTest::mousePress(text->viewport(), Qt::LeftButton, {}, from);
        QMouseEvent move(QEvent::MouseMove, QPointF(to), text->viewport()->mapToGlobal(QPointF(to)), Qt::NoButton, Qt::LeftButton,
                         Qt::NoModifier);
        QCoreApplication::sendEvent(text->viewport(), &move);
        QTest::mouseRelease(text->viewport(), Qt::LeftButton, {}, to);
        QVERIFY(text->hasSelection());
        QCOMPARE(hex->selectionStart(), text->selectionStart());
        QCOMPARE(hex->selectionEnd(), text->selectionEnd());

        // Select all and a double click.
        text->selectAll();
        QCOMPARE(hex->selectionEnd() - hex->selectionStart(), text->document()->size());
        QTest::mouseDClick(text->viewport(), Qt::LeftButton, {}, QPoint(text->gutterWidth() + 30, caret.center().y()));
        QCOMPARE(hex->selectionStart(), text->selectionStart());
        QCOMPARE(hex->selectionEnd(), text->selectionEnd());

        // And the other way: a drag in the hex view.
        hex->setFocus();
        QTest::mousePress(hex->viewport(), Qt::LeftButton, {}, hex->byteRect(17, false).center());
        QMouseEvent drag(QEvent::MouseMove, QPointF(hex->byteRect(22, false).center()),
                         hex->viewport()->mapToGlobal(QPointF(hex->byteRect(22, false).center())), Qt::NoButton, Qt::LeftButton,
                         Qt::NoModifier);
        QCoreApplication::sendEvent(hex->viewport(), &drag);
        QTest::mouseRelease(hex->viewport(), Qt::LeftButton, {}, hex->byteRect(22, false).center());
        QCOMPARE(text->selectedBytes(), QByteArray("second"));

        // A binary file: the selected NUL/xFF boxes of the text view show the selection.
        if (const QString target = qEnvironmentVariable("WPLUS_SCREENSHOT"); !target.isEmpty()) {
            m_window->openFiles({test::writeFile(*m_dir, "data.bin", QByteArray::fromHex("4D5A900003000000040000FFFF0000B800000000000000400000"))});
            DocumentPage *binary = m_window->currentPage();
            binary->setMode(DocumentPage::Mode::Split);
            binary->hex()->setSelection(2, 12);
            QTest::qWait(100);
            m_window->grab().save(target + QStringLiteral(".binary.png"));
        }
    }

    void inspectorShowsTheBytesAtTheCaret()
    {
        createWindow();
        m_window->openFiles({test::writeFile(*m_dir, "values.bin", QByteArray::fromHex("00FEFF0000803F4EAA7E57"))});
        DocumentPage *page = m_window->currentPage();
        auto *inspector = m_window->findChild<DataInspector *>();
        page->hex()->setSelection(1, 1);
        QCOMPARE(inspector->value(InspectorType::Int16), QStringLiteral("-2"));
        QCOMPARE(inspector->value(InspectorType::UInt8), QStringLiteral("254"));
        page->hex()->setSelection(3, 3);
        QCOMPARE(inspector->value(InspectorType::Float32), QStringLiteral("1"));
        page->hex()->setSelection(7, 7);
        QCOMPARE(inspector->value(InspectorType::DosDateTime), QStringLiteral("2023-11-30 21:18:28"));
        page->hex()->setSelection(2, 6);
        QCOMPARE(m_window->findChild<QLabel *>("selectionLabel")->text(), QStringLiteral("Sel 4 bytes"));
        action("toggleInspector")->trigger(); // can be switched off
        QVERIFY(m_window->findChild<QDockWidget *>("dataInspector")->isHidden());
    }

    // Four selected bytes are the Int32 at the selection's start (the caret stands behind
    // them); the types of that size are emphasized (reported 2026-11-14).
    void inspectorReadsTheSelectionsStart()
    {
        createWindow();
        m_window->openFiles({test::writeFile(*m_dir, "int.bin", QByteArray::fromHex("AA04000000BB"))});
        DocumentPage *page = m_window->currentPage();
        auto *inspector = m_window->findChild<DataInspector *>();
        for (const auto &[anchor, caret] : {std::pair<qint64, qint64>{1, 5}, {5, 1}}) {
            page->hex()->setSelection(anchor, caret);
            QCOMPARE(inspector->value(InspectorType::Int32), QStringLiteral("4"));
            QCOMPARE(inspector->value(InspectorType::Int8), QStringLiteral("4"));
            QVERIFY(inspector->isEmphasized(InspectorType::Int32));
            QVERIFY(inspector->isEmphasized(InspectorType::Float32));
            QVERIFY(!inspector->isEmphasized(InspectorType::Int16));
        }
        page->hex()->setSelection(1, 1);
        QVERIFY(!inspector->isEmphasized(InspectorType::Int32));
    }

    // A number typed in the inspector replaces the bytes, as one undo step.
    void inspectorValuesCanBeEdited()
    {
        createWindow();
        m_window->openFiles({test::writeFile(*m_dir, "edit.bin", QByteArray::fromHex("AA04000000BB"))});
        DocumentPage *page = m_window->currentPage();
        Document *document = page->editor()->document();
        auto *inspector = m_window->findChild<DataInspector *>();
        page->hex()->setSelection(1, 1);
        QVERIFY(!inspector->editValue(InspectorType::UInt8, QStringLiteral("256"))); // too large
        QVERIFY(!inspector->editValue(InspectorType::Int32, QStringLiteral("abc")));
        QVERIFY(inspector->editValue(InspectorType::Int32, QStringLiteral("258")));
        QCOMPARE(document->read(0, 6), QByteArray::fromHex("AA02010000BB"));
        QCOMPARE(inspector->value(InspectorType::Int32), QStringLiteral("258"));
        QCOMPARE(page->hex()->caretPosition(), qint64(1)); // stays on the value
        QVERIFY(inspector->editValue(InspectorType::Float32, QStringLiteral("1,5")));
        QCOMPARE(document->read(1, 4), QByteArray::fromHex("0000C03F"));
        document->undo();
        document->undo();
        QCOMPARE(document->read(0, 6), QByteArray::fromHex("AA04000000BB"));
    }

    // The binary format's field at the offset (here a GVAS property's value), editable when
    // it is a number.
    void inspectorShowsAndEditsTheFormatsField()
    {
        createWindow();
        const QByteArray save = test::readFile(QStringLiteral(WPLUS_TEST_ASSETS_DIR "/binary-formats/slot1.sav"));
        QVERIFY(!save.isEmpty());
        m_window->openFiles({test::writeFile(*m_dir, "slot1.sav", save)});
        DocumentPage *page = m_window->currentPage();
        QTRY_VERIFY(page->binary() && page->binary()->structure() && !page->binary()->isPending());
        // The first Int32 field inside an IntProperty.
        const auto &regions = page->binary()->structure()->regions;
        const BinaryRegion *value = nullptr;
        for (const BinaryRegion &region : regions)
            if (region.field && region.type == QLatin1String("Int32 LE") && region.name == QLatin1String("Value")
                && region.parent >= 0 && regions[size_t(region.parent)].name.contains(QLatin1String("IntProperty"))) {
                value = &region;
                break;
            }
        QVERIFY(value);
        const qint64 start = value->start;
        page->hex()->setSelection(start + 2, start + 2); // anywhere inside the field
        auto *inspector = m_window->findChild<DataInspector *>();
        // The format's rows in the table (the property around the caret) ...
        QCOMPARE(inspector->detail(QStringLiteral("Type")), QStringLiteral("IntProperty"));
        const QString name = inspector->detail(QStringLiteral("PropertyName"));
        QVERIFY(!name.isEmpty());
        QCOMPARE(inspector->detail(QStringLiteral("PropertyValue")), QString::number(qint32(qFromLittleEndian<quint32>(save.constData() + start))));
        // ... the whole structure as a tree below it, the field selected, its sections open ...
        auto *tree = inspector->findChild<QTreeView *>("inspectorPath");
        QVERIFY(tree->isVisibleTo(inspector));
        const QModelIndex leaf = tree->currentIndex();
        const QString leafText = leaf.data().toString();
        QVERIFY2(leafText.startsWith(QLatin1String("Value = ")) && leafText.endsWith(QLatin1String("(Int32 LE)")), qPrintable(leafText));
        QVERIFY(leaf.parent().data().toString().startsWith(name + QLatin1String(": IntProperty")));
        QVERIFY(tree->isExpanded(leaf.parent()));
        QModelIndex top = leaf;
        while (top.parent().isValid())
            top = top.parent();
        QCOMPARE(top.data().toString(), QStringLiteral("Properties"));
        // ... and the format's byte order (GVAS: little endian) as the automatic one.
        QVERIFY(inspector->findChild<QComboBox *>("byteOrder")->currentText().contains(QLatin1String("file format")));
        QCOMPARE(inspector->byteOrder(), ByteOrder::Little);
        auto *edit = inspector->findChild<QLineEdit *>("inspectorFieldValue");
        QVERIFY(!edit->isReadOnly());
        QVERIFY(inspector->editField(QStringLiteral("123456")));
        QCOMPARE(page->editor()->document()->read(start, 4), QByteArray::fromHex("40E20100"));
        QTRY_VERIFY(edit->text().startsWith(QLatin1String("123456"))); // the analysis follows the change
    }

    // The tree shows the whole file, not only the path at the caret: a click on a part selects
    // it in the hex view, and the caret moved in the hex view selects its part in the tree.
    void inspectorTreeShowsTheWholeStructureAndJumps()
    {
        createWindow();
        const QByteArray save = test::readFile(QStringLiteral(WPLUS_TEST_ASSETS_DIR "/binary-formats/slot1.sav"));
        m_window->openFiles({test::writeFile(*m_dir, "slot1.sav", save)});
        DocumentPage *page = m_window->currentPage();
        QTRY_VERIFY(page->binary() && page->binary()->structure() && !page->binary()->isPending());
        page->hex()->setSelection(0, 0);
        auto *inspector = m_window->findChild<DataInspector *>();
        auto *tree = inspector->findChild<QTreeView *>("inspectorPath");
        const auto &regions = page->binary()->structure()->regions;
        int topLevel = 0;
        for (const BinaryRegion &region : regions)
            topLevel += region.parent < 0 ? 1 : 0;
        QVERIFY(topLevel > 1);
        QCOMPARE(tree->model()->rowCount(), topLevel);
        // A click on the last top-level part (far from the caret).
        const QModelIndex last = tree->model()->index(topLevel - 1, 0);
        int lastRegion = -1;
        for (int i = int(regions.size()) - 1; i >= 0 && lastRegion < 0; --i)
            if (regions[size_t(i)].parent < 0)
                lastRegion = i;
        QCOMPARE(last.data().toString(), regions[size_t(lastRegion)].name);
        tree->scrollTo(last);
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, {}, tree->visualRect(last).center());
        QCOMPARE(page->hex()->caretPosition(), regions[size_t(lastRegion)].start);
        QCOMPARE(page->hex()->selectionEnd(), regions[size_t(lastRegion)].end);
        QCOMPARE(tree->currentIndex(), last); // stays on the part, not its first field
        // The caret on a field: the tree selects it.
        const BinaryRegion *field = nullptr;
        for (const BinaryRegion &region : regions)
            if (region.field && region.parent >= 0 && region.end - region.start >= 4)
                field = &region;
        QVERIFY(field);
        page->hex()->setSelection(field->start + 1, field->start + 1);
        QCOMPARE(tree->currentIndex().data().toString(), field->name + (field->value.isEmpty() ? QString() : QStringLiteral(" = ") + field->value)
                                                             + (field->type.isEmpty() ? QString() : QStringLiteral(" (") + field->type + QLatin1Char(')')));
    }

    // The same for the C++ formats and a JSON one: a program, a JPEG and a PNG show every part
    // of the file in the tree, wherever the caret is.
    void inspectorTreeShowsTheWholeStructure_data()
    {
        QTest::addColumn<QString>("name");
        QTest::addColumn<QByteArray>("bytes");
        QTest::newRow("exe") << "program.exe" << test::readFile(QCoreApplication::applicationFilePath());
        QImage image(64, 48, QImage::Format_RGB32);
        image.fill(Qt::darkCyan);
        QByteArray jpeg;
        QBuffer buffer(&jpeg);
        QVERIFY(image.save(&buffer, "JPEG"));
        QTest::newRow("jpeg") << "picture.jpeg" << jpeg;
        QTest::newRow("png") << "gradient.png" << test::readFile(QStringLiteral(WPLUS_TEST_ASSETS_DIR "/samples/binary/gradient.png"));
    }

    void inspectorTreeShowsTheWholeStructure()
    {
        QFETCH(QString, name);
        QFETCH(QByteArray, bytes);
        QVERIFY(!bytes.isEmpty());
        createWindow();
        m_window->openFiles({test::writeFile(*m_dir, name, bytes)});
        DocumentPage *page = m_window->currentPage();
        if (!page->hexShown())
            page->setMode(DocumentPage::Mode::Hex);
        QTRY_VERIFY(page->binary() && page->binary()->structure() && !page->binary()->isPending());
        const auto &regions = page->binary()->structure()->regions;
        QVERIFY(regions.size() > 3);
        auto *inspector = m_window->findChild<DataInspector *>();
        auto *tree = inspector->findChild<QTreeView *>("inspectorPath");
        // The caret on the last field: the tree still holds every part of the file.
        int lastField = -1;
        for (int i = 0; i < int(regions.size()); ++i)
            if (regions[size_t(i)].field)
                lastField = i;
        QVERIFY(lastField >= 0);
        page->hex()->setSelection(regions[size_t(lastField)].start, regions[size_t(lastField)].start);
        QVERIFY(tree->isVisibleTo(inspector));
        QAbstractItemModel *model = tree->model();
        int count = 0;
        std::function<void(const QModelIndex &)> walk = [&](const QModelIndex &parent) {
            for (int row = 0; row < model->rowCount(parent); ++row) {
                ++count;
                walk(model->index(row, 0, parent));
            }
        };
        walk({});
        QCOMPARE(count, int(regions.size()));
        QVERIFY(tree->currentIndex().isValid());
        // A click on the first part moves the caret there.
        const QModelIndex first = model->index(0, 0);
        tree->scrollTo(first);
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, {}, tree->visualRect(first).center());
        QCOMPARE(page->hex()->caretPosition(), regions[0].start);
    }

    // A save game's string gets another length: the format writes it and the property sizes
    // around it, as one undo step.
    void inspectorEditsTextWithTheSizesAroundIt()
    {
        createWindow();
        const QByteArray save = test::readFile(QStringLiteral(WPLUS_TEST_ASSETS_DIR "/binary-formats/slot1.sav"));
        m_window->openFiles({test::writeFile(*m_dir, "slot1.sav", save)});
        DocumentPage *page = m_window->currentPage();
        QTRY_VERIFY(page->binary() && page->binary()->structure() && !page->binary()->isPending());
        // The FString with the most sections around it (inside a property's value).
        const auto &regions = page->binary()->structure()->regions;
        int best = -1, bestDepth = 0;
        for (int i = 0; i < int(regions.size()); ++i) {
            if (!regions[size_t(i)].field || !regions[size_t(i)].type.startsWith(QLatin1String("FString")))
                continue;
            int depth = 0;
            for (int p = regions[size_t(i)].parent; p >= 0; p = regions[size_t(p)].parent)
                depth += regions[size_t(p)].name.startsWith(QLatin1String("Value")) ? 1 : 0;
            if (depth > bestDepth) {
                best = i;
                bestDepth = depth;
            }
        }
        QVERIFY2(best >= 0, "no FString inside a property value");
        // (the regions are replaced when the analysis runs again: keep what is needed)
        const qint64 start = regions[size_t(best)].start;
        const qint64 end = regions[size_t(best)].end;
        const QString old = regions[size_t(best)].value;
        const auto properties = [&] {
            int count = 0;
            for (const BinaryRegion &region : page->binary()->structure()->regions)
                count += !region.field && region.name.contains(QLatin1String(": ")) ? 1 : 0;
            return count;
        };
        const auto rests = [&] {
            int count = 0;
            for (const BinaryRegion &region : page->binary()->structure()->regions)
                count += region.field && region.name == QLatin1String("Data") ? 1 : 0;
            return count;
        };
        const int before = properties();
        const int restsBefore = rests();
        page->hex()->setSelection(start + 5, start + 5);
        auto *inspector = m_window->findChild<DataInspector *>();
        auto *edit = inspector->findChild<QLineEdit *>("inspectorFieldValue");
        QVERIFY(!edit->isReadOnly());
        Document *document = page->editor()->document();
        // Longer, with a character beyond ASCII: UTF-16 with a negative count.
        const QString text = QStringLiteral("Grüße aus w+ ") + old;
        QSignalSpy done(page->binary(), &BinaryAnalysis::textEdited);
        QVERIFY(inspector->editField(text));
        QTRY_COMPARE(done.count(), 1);
        QCOMPARE(qint32(qFromLittleEndian<quint32>(document->read(start, 4).constData())), -qint32(text.size() + 1));
        QCOMPARE(document->size(), qint64(save.size()) + 4 + 2 * (text.size() + 1) - 4 - (old.isEmpty() ? 0 : old.size() + 1));
        // The analysis reads the same properties, nothing raw, and the new text.
        QTRY_VERIFY(!page->binary()->isPending() && page->binary()->fieldAt(start) >= 0
                    && page->binary()->structure()->regions[size_t(page->binary()->fieldAt(start))].value == text);
        QCOMPARE(properties(), before);
        QCOMPARE(rests(), restsBefore);
        // One undo step brings back the file.
        document->undo();
        QCOMPARE(document->read(0, document->size()), save);
        // Text that is too long for nothing, and a file that is read-only: a note, no change.
        document->setWriteProtected(true);
        QSignalSpy failed(page->binary(), &BinaryAnalysis::textEditFailed);
        page->binary()->editText(start, end, QStringLiteral("x"));
        QCOMPARE(failed.count(), 1);
        QCOMPARE(document->read(0, document->size()), save);
    }

    // Preferences > Hex View: typing inserts at the start, the inspector starts big endian.
    void hexPreferencesAreApplied()
    {
        createWindow();
        AppSettingsValues values = m_settings->values();
        values.editor.hex.startInOverwrite = false;
        values.inspectorByteOrder = 2;
        m_settings->setValues(values);
        m_window->openFiles({test::writeFile(*m_dir, "prefs.bin", QByteArray::fromHex("0001000203"))});
        DocumentPage *page = m_window->currentPage();
        QVERIFY(!page->hex()->overwriteMode());
        auto *inspector = m_window->findChild<DataInspector *>();
        QCOMPARE(inspector->byteOrder(), ByteOrder::Big);
        page->hex()->setSelection(0, 0);
        QCOMPARE(inspector->value(InspectorType::UInt16), QStringLiteral("1"));
        // A font of its own: the hex view's differs from the text editor's.
        values = m_settings->values();
        values.editor.hex.ownFont = true;
        values.editor.hex.fontPointSize = values.editor.fontPointSize + 4;
        m_settings->setValues(values);
        page->setMode(DocumentPage::Mode::Split);
        QVERIFY(page->hex()->font().pointSizeF() > page->editor()->font().pointSizeF());
        // Switching the inspector off is remembered.
        action("toggleInspector")->trigger();
        QVERIFY(!m_settings->values().showInspector);
    }

    // "Automatic" takes the byte order from the file format: PNG is big endian.
    void inspectorTakesTheFormatsByteOrder()
    {
        createWindow();
        QImage image(300, 2, QImage::Format_RGB32);
        image.fill(Qt::red);
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        QVERIFY(image.save(&buffer, "PNG"));
        m_window->openFiles({test::writeFile(*m_dir, "picture.png", png)});
        DocumentPage *page = m_window->currentPage();
        if (!page->hexShown())
            page->setMode(DocumentPage::Mode::Hex);
        QTRY_VERIFY(page->binary() && page->binary()->structure() && !page->binary()->isPending());
        auto *inspector = m_window->findChild<DataInspector *>();
        page->hex()->setSelection(16, 20); // IHDR width
        QCOMPARE(inspector->byteOrder(), ByteOrder::Big);
        QCOMPARE(inspector->value(InspectorType::UInt32), QStringLiteral("300"));
        QVERIFY(inspector->findChild<QComboBox *>("byteOrder")->currentText().contains(QLatin1String("big endian")));
        inspector->findChild<QComboBox *>("byteOrder")->setCurrentIndex(1); // chosen: little endian
        QCOMPARE(inspector->value(InspectorType::UInt32), QString::number(qFromLittleEndian<quint32>(png.constData() + 16)));
        inspector->findChild<QComboBox *>("byteOrder")->setCurrentIndex(0);
    }

    void goToLineCharacterOrOffset()
    {
        createWindow();
        m_window->openFiles({test::writeFile(*m_dir, "text.txt", "line1\nline2\n\xC3\xA4\n")});
        EditorView *view = m_window->currentEditor();
        const auto goTo = [&](const char *target, const QString &value, QString *totals = nullptr) {
            QTimer::singleShot(0, this, [&, target, value] {
                auto *dialog = m_window->findChild<GoToDialog *>();
                QVERIFY(dialog);
                dialog->findChild<QRadioButton *>(target)->setChecked(true);
                dialog->setText(value);
                if (totals)
                    *totals = dialog->findChild<QLabel *>("goToTotals")->text();
                dialog->accept();
            });
            action("goTo")->trigger();
        };
        QString totals;
        goTo("goToLine", QStringLiteral("2"), &totals);
        QCOMPARE(totals, QStringLiteral("4 lines, 14 characters, 15 bytes"));
        QCOMPARE(view->caretPosition(), 6);
        goTo("goToCharacter", QStringLiteral("13")); // after "ä" (2 bytes)
        QCOMPARE(view->caretPosition(), 14);
        goTo("goToOffset", QStringLiteral("0x3"));
        QCOMPARE(view->caretPosition(), 3);
        goTo("goToLine", QStringLiteral("9")); // there is no line 9: nothing happens
        QCOMPARE(view->caretPosition(), 3);
        QVERIFY(!m_window->findChild<QRadioButton *>("goToAddress") || m_window->findChild<QRadioButton *>("goToAddress")->isHidden());

        // A program file: virtual addresses and RVAs through its sections.
        QFile dll(QStringLiteral(WPLUS_TEST_ASSETS_DIR "/binary-formats/Library.dll"));
        QVERIFY(dll.open(QIODevice::ReadOnly));
        m_window->openFiles({test::writeFile(*m_dir, "Library.dll", dll.readAll())});
        view = m_window->currentEditor();
        QString caret, range;
        QTimer::singleShot(0, this, [&] {
            auto *dialog = m_window->findChild<GoToDialog *>();
            QVERIFY(dialog);
            QVERIFY(!dialog->findChild<QRadioButton *>("goToAddress")->isHidden());
            dialog->findChild<QRadioButton *>("goToAddress")->setChecked(true);
            dialog->setText(QStringLiteral("402010"));
            caret = dialog->findChild<QLabel *>("goToCaret")->text();
            range = dialog->findChild<QLabel *>("goToRange")->text();
            dialog->accept();
        });
        action("goTo")->trigger();
        QCOMPARE(view->caretPosition(), 0x210);
        QCOMPARE(range, QStringLiteral("Address 0x402010 in .text: file offset 0x210"));
        QVERIFY2(caret.startsWith(QLatin1String("PE32, image base 0x400000. Caret: address 0x400000, RVA 0x0 (headers)")), qPrintable(caret));
        goTo("goToRva", QStringLiteral("0x2004"));
        QCOMPARE(view->caretPosition(), 0x204);
        goTo("goToAddress", QStringLiteral("0x900000")); // outside every section: nothing happens
        QCOMPARE(view->caretPosition(), 0x204);
    }

    // View → Strings: the panel scans the current document, filters, and a
    // double-click selects the string; program files get the address column.
    void stringsPanel()
    {
        createWindow();
        QByteArray bytes(16, '\0');
        bytes += "Some string here";
        bytes += QByteArray(7, '\x01');
        for (char c : QByteArray("Unicode text"))
            bytes += QByteArray(1, c) + QByteArray(1, '\0');
        bytes += QByteArray(5, '\xFF');
        m_window->openFiles({test::writeFile(*m_dir, "data.bin", bytes)});
        action("stringsPanel")->trigger();
        auto *panel = m_window->findChild<StringsPanel *>();
        QVERIFY(panel);
        QTRY_VERIFY(!panel->isScanning());
        QCOMPARE(panel->proxy()->rowCount(), 2);
        QCOMPARE(panel->summary()->text(), StringsPanel::tr("%n string(s)", nullptr, 2));
        panel->findChild<QLineEdit *>("stringsFilter")->setText(QStringLiteral("UNICODE"));
        QCOMPARE(panel->proxy()->rowCount(), 1);
        QCOMPARE(panel->summary()->text(), QStringLiteral("1 of 2 strings"));
        const QModelIndex row = panel->proxy()->index(0, StringsModel::Text);
        QCOMPARE(row.data().toString(), QStringLiteral("Unicode text"));
        QCOMPARE(panel->proxy()->index(0, StringsModel::Type).data().toString(), QStringLiteral("UTF-16"));
        emit panel->list()->doubleClicked(row);
        EditorView *view = m_window->currentEditor();
        QCOMPARE(view->selectionStart(), 39);
        QCOMPARE(view->selectionEnd(), 39 + 24);
        panel->findChild<QLineEdit *>("stringsFilter")->clear();
        panel->findChild<QSpinBox *>("stringsMinLength")->setValue(17); // "Some string here" has 16
        QTRY_VERIFY(!panel->isScanning());
        QCOMPARE(panel->proxy()->rowCount(), 0);

        // A program file: its strings get addresses (the section names in the PE headers).
        QFile dll(QStringLiteral(WPLUS_TEST_ASSETS_DIR "/binary-formats/Library.dll"));
        QVERIFY(dll.open(QIODevice::ReadOnly));
        panel->findChild<QSpinBox *>("stringsMinLength")->setValue(4);
        m_window->openFiles({test::writeFile(*m_dir, "Library.dll", dll.readAll())});
        QTRY_VERIFY(panel->view() == m_window->currentEditor() && !panel->isScanning());
        QVERIFY(panel->proxy()->rowCount() > 0);
        bool sectionName = false;
        for (int i = 0; i < panel->proxy()->rowCount(); ++i)
            if (panel->proxy()->index(i, StringsModel::Text).data().toString() == QLatin1String(".text"))
                sectionName = panel->proxy()->index(i, StringsModel::Address).data().toString().endsWith(QLatin1String(" headers"));
        QVERIFY(sectionName);
        action("stringsPanel")->trigger();
        QVERIFY(!panel->view()); // hidden: no work
    }

    // names with addresses in decompiled code are links into the open program.
    void addressLinksInDecompiledCode()
    {
        createWindow();
        QFile program(QStringLiteral(WPLUS_TEST_ASSETS_DIR "/hashes/imports32.exe")); // image base 0x400000, .idata at 0x1000 (file 0x200)
        QVERIFY(program.open(QIODevice::ReadOnly));
        m_window->openFiles({test::writeFile(*m_dir, "game.exe", program.readAll())});
        const int programTab = m_window->findChild<QTabWidget *>()->currentIndex();
        const QByteArray code = "undefined4 FUN_00401000(void)\n{\n  DAT_00401010 = s_Hello_00401020;\n  return 0;\n}\n";
        m_window->openFiles({test::writeFile(*m_dir, "game.exe.c", code)});
        EditorView *view = m_window->currentEditor();
        QTRY_COMPARE(view->format()->formatId(), QStringLiteral("pseudoc"));
        const QByteArray line = "  DAT_00401010 = s_Hello_00401020;";
        const auto link = view->format()->linkAt(line, 4);
        QVERIFY(link);
        QCOMPARE(link->start, 2);
        QCOMPARE(link->length, 12);
        QCOMPARE(link->target, QStringLiteral("wplus-address:00401010"));
        QCOMPARE(view->format()->linkAt(line, 20)->target, QStringLiteral("wplus-address:00401020"));
        QVERIFY(!view->format()->linkAt(line, 15)); // "="
        QVERIFY(!view->format()->linkAt("  nullsub_1();", 4)); // no address in it

        emit view->linkActivated(QUrl(link->target));
        QCOMPARE(m_window->findChild<QTabWidget *>()->currentIndex(), programTab);
        DocumentPage *page = m_window->currentPage();
        QVERIFY(page->hexShown());
        QCOMPARE(page->editor()->selectionStart(), 0x210);
        QCOMPARE(page->editor()->selectionEnd(), 0x211);
        // An address in no open program: nothing happens.
        QVERIFY(!m_window->goToProgramAddress(0x999999, {}));
        QCOMPARE(m_window->findChild<QTabWidget *>()->currentIndex(), programTab);
    }

    // View → Load Labels puts the names of an export at their bytes.
    void labelsFromExports()
    {
        createWindow();
        QFile program(QStringLiteral(WPLUS_TEST_ASSETS_DIR "/hashes/imports32.exe"));
        QVERIFY(program.open(QIODevice::ReadOnly));
        m_window->openFiles({test::writeFile(*m_dir, "game.exe", program.readAll())});
        const QString lst = test::writeFile(*m_dir, "game.lst",
                                            ".idata:00401000 ImportTable     dd 0\n"
                                            ".idata:00401010 g_config        dd 0\n"
                                            ".text:00999999 far_away        proc near\n");
        QString message;
        QVERIFY2(m_window->loadLabels(lst, &message), qPrintable(message));
        QVERIFY(message.contains("2"));
        QVERIFY(message.contains("1")); // one outside the file
        DocumentPage *page = m_window->currentPage();
        QVERIFY(page->hexShown());
        HexView *hex = page->hex();
        QCOMPARE(hex->labels().size(), size_t(2));
        QCOMPARE(hex->labels()[0].offset, 0x200);
        QCOMPARE(hex->labelAt(0x200), QStringLiteral("ImportTable"));
        QCOMPARE(hex->labelAt(0x20A), QStringLiteral("ImportTable+0xA"));
        QCOMPARE(hex->labelAt(0x214), QStringLiteral("g_config+0x4"));
        QVERIFY(hex->labelAt(0x1FF).isEmpty());
        hex->viewport()->repaint(); // the marks are drawn without trouble
        action("clearLabels")->trigger();
        QVERIFY(hex->labels().empty());
        // Nothing usable: a reason.
        QVERIFY(!m_window->loadLabels(test::writeFile(*m_dir, "notes.txt", "hello world\n"), &message));
        QVERIFY(!message.isEmpty());
    }

    // View → Patches: changed bytes against the file, export, revert, import.
    void patchesPanel()
    {
        createWindow();
        QByteArray bytes(4096, '\0');
        for (int i = 0; i < bytes.size(); ++i)
            bytes[i] = char(i * 7);
        m_window->openFiles({test::writeFile(*m_dir, "game.bin", bytes)});
        EditorView *view = m_window->currentEditor();
        Document *document = view->document();
        action("patchesPanel")->trigger();
        auto *panel = m_window->findChild<PatchPanel *>();
        QVERIFY(panel);
        QTRY_VERIFY(panel->view() == view && !panel->isComparing());
        QVERIFY(panel->patches().patches.empty());
        QCOMPARE(panel->summary()->text(), PatchPanel::tr("No changed bytes."));

        // Overwrite two places (as the hex view does): two patches, half a second later.
        document->replace(0x100, 2, "\x90\x90");
        document->replace(0x200, 1, "\xEB");
        QTRY_COMPARE(panel->patches().patches.size(), size_t(2));
        QTRY_VERIFY(!panel->isComparing());
        QCOMPARE(panel->list()->topLevelItemCount(), 2);
        QCOMPARE(panel->list()->topLevelItem(0)->text(0), QStringLiteral("0x100"));
        QCOMPARE(panel->list()->topLevelItem(0)->text(4), QStringLiteral("90 90"));
        QCOMPARE(panel->list()->topLevelItem(1)->text(3), QString::fromLatin1(bytes.mid(0x200, 1).toHex().toUpper()));
        // A double-click selects the bytes.
        emit panel->list()->itemDoubleClicked(panel->list()->topLevelItem(1), 0);
        QCOMPARE(view->selectionStart(), 0x200);
        QCOMPARE(view->selectionEnd(), 0x201);

        // Export both formats, revert everything, import again.
        QString error;
        const QString dif = m_dir->filePath("game.dif");
        const QString ips = m_dir->filePath("game.ips");
        QVERIFY2(panel->exportDif(dif, &error), qPrintable(error));
        QVERIFY2(panel->exportIps(ips, &error), qPrintable(error));
        QFile difFile(dif);
        QVERIFY(difFile.open(QIODevice::ReadOnly));
        const QByteArray difText = difFile.readAll();
        QVERIFY(difText.contains("game.bin\r\n"));
        QVERIFY(difText.contains("00000100: 00 90\r\n"));
        QVERIFY(difText.contains("00000101: 07 90\r\n"));
        panel->revert({0, 1});
        QCOMPARE(document->read(0, document->size()), bytes);
        QTRY_VERIFY(!panel->isComparing());
        QVERIFY(panel->patches().patches.empty());
        qint64 mismatches = -1;
        QVERIFY2(panel->importPatches(dif, &error, &mismatches), qPrintable(error));
        QCOMPARE(mismatches, 0);
        QCOMPARE(document->read(0x100, 2), QByteArray("\x90\x90"));
        document->undo(); // one step
        QCOMPARE(document->read(0, document->size()), bytes);
        QVERIFY2(panel->importPatches(ips, &error, &mismatches), qPrintable(error));
        QCOMPARE(document->read(0x200, 1), QByteArray("\xEB"));
        // A byte that no longer has the old value of the .dif: counted, patched anyway.
        document->undo();
        document->replace(0x100, 1, "\x11");
        QVERIFY(panel->importPatches(dif, &error, &mismatches));
        QCOMPARE(mismatches, 1);

        // An unsaved document has no file to compare with.
        m_window->newDocument();
        QTRY_VERIFY(panel->view() == m_window->currentEditor());
        QVERIFY(!panel->summary()->text().isEmpty());
        QVERIFY(!panel->importPatches(dif, &error));
        action("patchesPanel")->trigger();
        QVERIFY(!panel->view());
    }

    // The entropy bar: beside the hex view, computed in the background, a click
    // scrolls there, switched off in the preferences.
    // The offset column selects whole rows (2026-12-05): click, drag down and up, Shift+click.
    void offsetColumnSelectsRows()
    {
        createWindow();
        m_window->show(); // a real size: rows of many bytes, rows below each other
        m_window->openFiles({test::writeFile(*m_dir, "rows.bin", QByteArray(4096, '\x01'))});
        DocumentPage *page = m_window->currentPage();
        if (!page->hexShown())
            page->setMode(DocumentPage::Mode::Hex);
        HexView *hex = page->hex();
        const int n = hex->bytesPerRow();
        QWidget *viewport = hex->viewport();
        const auto at = [&](int row) { return QPoint(hex->byteRect(0, false).left() / 2, hex->byteRect(qint64(row) * n, false).center().y()); };
        QTest::mouseClick(viewport, Qt::LeftButton, {}, at(1));
        QCOMPARE(hex->selectionStart(), n);
        QCOMPARE(hex->selectionEnd(), 2 * n);
        QTest::mousePress(viewport, Qt::LeftButton, {}, at(1));
        QTest::mouseMove(viewport, at(3));
        QTest::mouseRelease(viewport, Qt::LeftButton, {}, at(3));
        QCOMPARE(hex->anchorPosition(), n);
        QCOMPARE(hex->caretPosition(), 4 * n);
        QTest::mousePress(viewport, Qt::LeftButton, {}, at(2));
        QTest::mouseMove(viewport, at(0));
        QTest::mouseRelease(viewport, Qt::LeftButton, {}, at(0));
        QCOMPARE(hex->anchorPosition(), 3 * n);
        QCOMPARE(hex->caretPosition(), 0);
        hex->setSelection(5, 5);
        QTest::mouseClick(viewport, Qt::LeftButton, Qt::ShiftModifier, at(2));
        QCOMPARE(hex->anchorPosition(), 5);
        QCOMPARE(hex->caretPosition(), 3 * n);
    }

    void entropyBar()
    {
        createWindow();
        m_window->show();
        QByteArray bytes(64 * 1024, '\0');
        quint32 seed = 7;
        for (qsizetype i = 32 * 1024; i < bytes.size(); ++i) {
            seed = seed * 1103515245u + 12345u;
            bytes[i] = char(seed >> 24);
        }
        m_window->openFiles({test::writeFile(*m_dir, "packed.bin", bytes)});
        DocumentPage *page = m_window->currentPage();
        if (!page->hexShown())
            page->setMode(DocumentPage::Mode::Hex);
        HexView *hex = page->hex();
        EntropyBar *bar = hex->entropyBar();
        QVERIFY(bar);
        QTRY_VERIFY(!bar->isComputing() && !bar->profile().values.empty());
        QCOMPARE(bar->entropyAt(0), 0.0f);
        QVERIFY(bar->entropyAt(60 * 1024) > 7.5f);
        QVERIFY(bar->geometry().left() >= hex->viewport()->geometry().right());
        QCOMPARE(hex->topRow(), 0);
        QTest::mouseClick(bar, Qt::LeftButton, {}, QPoint(bar->width() / 2, bar->height() * 3 / 4));
        QVERIFY(hex->topRow() > 0); // scrolled into the second half
        QCOMPARE(hex->caretPosition(), 0); // the caret stays
        // An edit is measured again a moment later.
        hex->setSelection(60 * 1024, 61 * 1024);
        QVERIFY(hex->writeBytes(QByteArray(1024, 'z')));
        QTRY_COMPARE(bar->entropyAt(60 * 1024), 0.0f);

        AppSettingsValues values = m_settings->values();
        values.editor.hex.showEntropy = false;
        m_settings->setValues(values);
        QVERIFY(!hex->entropyBar());
    }

    void sessionKeepsTheView()
    {
        const QString path = test::writeFile(*m_dir, "notes.txt", "some text\n");
        createWindow();
        m_window->openFiles({path});
        action("viewMode:split")->trigger();
        QVERIFY(m_window->close());
        createWindow();
        m_window->restoreSession();
        QCOMPARE(m_window->currentPage()->mode(), DocumentPage::Mode::Split);
    }

    void settingsRoundTrip()
    {
        const QString path = m_dir->filePath("settings.ini");
        AppSettingsValues values;
        {
            AppSettings settings(std::make_unique<QSettings>(path, QSettings::IniFormat));
            values = settings.values();
            values.editor.hex.rowMode = HexRowMode::Fixed;
            values.editor.hex.fixedBytesPerRow = 24;
            values.editor.hex.groupSize = 4;
            values.editor.hex.uppercase = false;
            values.editor.hex.decimalOffsets = true;
            values.editor.hex.showText = false;
            values.openBinaryInHex = false;
            values.editor.binarySections = false;
            settings.setValues(values);
        }
        AppSettings reloaded(std::make_unique<QSettings>(path, QSettings::IniFormat));
        QCOMPARE(reloaded.values().editor.hex, values.editor.hex);
        QCOMPARE(reloaded.values().openBinaryInHex, false);
        QCOMPARE(reloaded.values().editor.binarySections, false);
    }

    // Times painting, scrolling and clicking with a real file ($WPLUS_BENCH_FILE).
    void benchmarkRealFile()
    {
        const QString file = qEnvironmentVariable("WPLUS_BENCH_FILE");
        if (file.isEmpty())
            QSKIP("WPLUS_BENCH_FILE is not set");
        createWindow();
        m_window->resize(1600, 900);
        m_window->show();
        QElapsedTimer timer;
        timer.start();
        m_window->openFiles({file});
        qDebug() << "BENCH open" << timer.elapsed() << "ms";
        DocumentPage *page = m_window->currentPage();
        QTest::qWait(1500); // the analysis
        const auto paint = [&](QWidget *w, const char *what, int times) {
            timer.restart();
            for (int i = 0; i < times; ++i)
                w->repaint();
            qDebug() << "BENCH" << what << double(timer.elapsed()) / times << "ms per paint";
        };
        page->setMode(DocumentPage::Mode::Hex);
        QTest::qWait(200);
        paint(page->hex()->viewport(), "hex paint", 10);
        {
            AppSettingsValues values = m_settings->values();
            values.editor.binarySections = false;
            m_settings->setValues(values);
            paint(page->hex()->viewport(), "hex paint without sections", 10);
            page->setMode(DocumentPage::Mode::Text);
            QTest::qWait(100);
            paint(page->editor()->viewport(), "text paint without sections", 5);
            values.editor.binarySections = true;
            m_settings->setValues(values);
            page->setMode(DocumentPage::Mode::Hex);
            QTest::qWait(100);
            values.editor.hex.rowMode = HexRowMode::Fixed;
            values.editor.hex.fixedBytesPerRow = 16;
            m_settings->setValues(values);
            paint(page->hex()->viewport(), "hex paint 16 per row", 10);
            values.editor.hex.rowMode = HexRowMode::WindowWidth;
            m_settings->setValues(values);
            qDebug() << "BENCH bytes per row" << page->hex()->bytesPerRow() << "rows" << page->hex()->visibleRows();
        }
        timer.restart();
        for (int i = 0; i < 10; ++i) {
            QWheelEvent wheel(QPointF(400, 300), page->hex()->mapToGlobal(QPoint(400, 300)), {}, QPoint(0, -120), Qt::NoButton,
                              Qt::NoModifier, Qt::NoScrollPhase, false);
            QCoreApplication::sendEvent(page->hex()->viewport(), &wheel);
            page->hex()->viewport()->repaint();
        }
        qDebug() << "BENCH hex wheel+paint" << double(timer.elapsed()) / 10 << "ms";
        timer.restart();
        for (int i = 0; i < 10; ++i) {
            QTest::mouseClick(page->hex()->viewport(), Qt::LeftButton, {}, page->hex()->byteRect(page->hex()->topRow() * page->hex()->bytesPerRow() + i * 7, false).center());
            page->hex()->viewport()->repaint();
        }
        qDebug() << "BENCH hex click+paint" << double(timer.elapsed()) / 10 << "ms";
        timer.restart();
        for (int i = 0; i < 10; ++i)
            m_window->findChild<QDockWidget *>("dataInspector")->repaint();
        qDebug() << "BENCH inspector paint" << double(timer.elapsed()) / 10 << "ms";

        page->setMode(DocumentPage::Mode::Text);
        QTest::qWait(200);
        paint(page->editor()->viewport(), "text paint", 5);
        timer.restart();
        for (int i = 0; i < 5; ++i) {
            QWheelEvent wheel(QPointF(400, 300), page->editor()->mapToGlobal(QPoint(400, 300)), {}, QPoint(0, -120), Qt::NoButton,
                              Qt::NoModifier, Qt::NoScrollPhase, false);
            QCoreApplication::sendEvent(page->editor()->viewport(), &wheel);
            page->editor()->viewport()->repaint();
        }
        qDebug() << "BENCH text wheel+paint" << double(timer.elapsed()) / 5 << "ms";
        timer.restart();
        for (int i = 0; i < 5; ++i) {
            QTest::mouseClick(page->editor()->viewport(), Qt::LeftButton, {}, QPoint(300 + i * 20, 200));
            page->editor()->viewport()->repaint();
        }
        qDebug() << "BENCH text click+paint" << double(timer.elapsed()) / 5 << "ms";
        timer.restart();
        for (int i = 0; i < 5; ++i)
            page->editor()->setSelection(1000 * i, 1000 * i);
        qDebug() << "BENCH text setSelection" << double(timer.elapsed()) / 5 << "ms";
    }

    // Writes a picture to $WPLUS_SCREENSHOT (for looking at it by hand).
    void screenshot()
    {
        const QString target = qEnvironmentVariable("WPLUS_SCREENSHOT");
        if (target.isEmpty())
            QSKIP("WPLUS_SCREENSHOT is not set");
        createWindow();
        QByteArray bytes = QByteArray::fromHex("FFD8FFE000104A46494600010100000100010000FFE1");
        bytes += "Exif\0\0MM\0*\0\0\0\x08 2023:11:30 21:18:29";
        bytes += QByteArray(1, '\0') + counting(200);
        m_window->openFiles({test::writeFile(*m_dir, "photo.jpg", bytes)});
        m_window->currentPage()->hex()->setSelection(36, 36);
        m_window->show();
        QTest::qWait(300);
        QVERIFY(m_window->grab().save(target));
    }
};

QTEST_MAIN(TestHexView)
#include "tst_hexview.moc"
