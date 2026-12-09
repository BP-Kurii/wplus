// Compare mode: compare tabs, the Parallel menu, filler rows, synchronized
// scrolling, the mirrored caret, navigating and copying differences, options, and the
// lifetime of compare tabs.

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/ByteCompare.h"
#include "app/ComparePage.h"
#include "app/MainWindow.h"
#include "core/Document.h"
#include "editor/DiffDecorations.h"
#include "editor/EditorView.h"
#include "editor/HexView.h"

#include <QAction>
#include <QClipboard>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QPushButton>
#include <QSettings>
#include <QTabWidget>
#include <QTimer>
#include <QtTest>

using namespace wplus;

class TestCompare : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;
    std::unique_ptr<QTimer> m_modalGuard;

    void createWindow()
    {
        m_window.reset();
        m_settings = std::make_unique<AppSettings>(
            std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = m_settings->values();
        values.restoreSession = false;
        m_settings->setValues(values);
        m_window = std::make_unique<MainWindow>(m_settings.get());
        m_window->resize(1200, 700);
        m_window->show();
        QVERIFY(QTest::qWaitForWindowExposed(m_window.get()));
    }
    QTabWidget *tabs() const { return m_window->findChild<QTabWidget *>(); }
    QAction *action(const QString &name) const
    {
        auto *found = m_window->findChild<QAction *>(name);
        if (!found)
            qFatal("action %s not found", qPrintable(name));
        return found;
    }
    // Opens the files and compares the first with the second through File → Compare With.
    ComparePage *compare(const QByteArray &left, const QByteArray &right)
    {
        m_window->openFiles({test::writeFile(*m_dir, "left.txt", left), test::writeFile(*m_dir, "right.txt", right)});
        tabs()->setCurrentIndex(0);
        auto *menu = m_window->findChild<QMenu *>("compareWithMenu");
        emit menu->aboutToShow();
        menu->findChild<QAction *>("compareWithTab:1")->trigger();
        auto *page = qobject_cast<ComparePage *>(tabs()->currentWidget());
        if (page && !QTest::qWaitFor([page] { return page->result() && !page->isComparing(); }, 10000))
            return nullptr;
        return page;
    }
    static QByteArray text(const Document *document) { return document->read(0, document->size()); }
    static QByteArray numbered(int from, int to, const QByteArray &prefix = "line ")
    {
        QByteArray bytes;
        for (int i = from; i < to; ++i)
            bytes += prefix + QByteArray::number(i) + "\n";
        return bytes;
    }

private slots:
    void init()
    {
        m_dir = std::make_unique<QTemporaryDir>();
        // A modal dialog nobody answers would hang the test: report it and close it.
        m_modalGuard = std::make_unique<QTimer>();
        connect(m_modalGuard.get(), &QTimer::timeout, this, [] {
            if (QWidget *modal = QApplication::activeModalWidget()) {
                qWarning("Unexpected modal dialog: %s", qPrintable(modal->windowTitle()));
                modal->close();
            }
        });
        m_modalGuard->start(500);
    }
    void cleanup()
    {
        m_window.reset();
        m_settings.reset();
        m_dir.reset();
    }

    void openingACompareTab()
    {
        createWindow();
        QVERIFY(!m_window->findChild<QMenu *>("parallelMenu")->menuAction()->isVisible());
        ComparePage *page = compare("a\nb\nc\n", "a\nB\nc\nd\n");
        QVERIFY(page);
        QCOMPARE(tabs()->tabText(tabs()->currentIndex()), QStringLiteral("left.txt ↔ right.txt"));
        QVERIFY(m_window->findChild<QMenu *>("parallelMenu")->menuAction()->isVisible());
        QCOMPARE(page->result()->differenceCount(), 2);
        QVERIFY(page->findChild<QLabel *>("compareSummary")->text().contains("2"));
        QVERIFY(!page->isByteMode()); // text files are compared as text
        // Both sides show the documents of the tabs, with the differences.
        QCOMPARE(page->left()->document()->displayName(), QStringLiteral("left.txt"));
        QCOMPARE(page->right()->document()->displayName(), QStringLiteral("right.txt"));
        QVERIFY(page->left()->diff() && page->right()->diff());
        QCOMPARE(page->left()->diff()->stateOf(1), DiffDecorations::LineState::Changed);
        QCOMPARE(page->right()->diff()->stateOf(3), DiffDecorations::LineState::Only);
        // The left side has a filler row where the right has "d".
        QCOMPARE(page->left()->diff()->gapBefore(3), 1);
        QCOMPARE(page->left()->rowHeightOfLine(3), 2 * page->left()->lineHeight());
        // The current editor is the side with the focus.
        QCOMPARE(m_window->currentEditor(), page->activeView());
        // Back in a normal tab the menu goes away.
        tabs()->setCurrentIndex(0);
        QVERIFY(!m_window->findChild<QMenu *>("parallelMenu")->menuAction()->isVisible());
    }

    void navigatingAndCopying()
    {
        createWindow();
        ComparePage *page = compare("one\ntwo\nthree\nfour\nfive\n", "one\n2\nthree\nfour\nfive\nsix\n");
        QVERIFY(page);
        page->left()->setFocus();
        page->left()->setSelection(0, 0);
        action("nextDifference")->trigger();
        QCOMPARE(page->left()->caretLine(), 1);
        QCOMPARE(page->right()->caretLine(), 1);
        const int first = page->currentDifference();
        QVERIFY(first >= 0);
        QCOMPARE(page->left()->diff()->currentBlock(), first);
        action("nextDifference")->trigger();
        QCOMPARE(page->right()->caretLine(), 5); // "six"
        QVERIFY(!page->gotoDifference(1)); // none below
        action("previousDifference")->trigger();
        QCOMPARE(page->currentDifference(), first);

        // Copy "two" to the right (over "2").
        action("copyToRight")->trigger();
        QCOMPARE(text(page->document(false)), QByteArray("one\ntwo\nthree\nfour\nfive\nsix\n"));
        QTRY_COMPARE(page->result()->differenceCount(), 1);
        // Copy "six" to the left: the left gets the line.
        QVERIFY(page->gotoLastDifference());
        page->right()->setFocus();
        action("copyToLeft")->trigger();
        QTRY_VERIFY(page->result()->identical());
        QCOMPARE(text(page->document(true)), QByteArray("one\ntwo\nthree\nfour\nfive\nsix\n"));
        page->document(true)->undo(); // one undo step
        QTRY_COMPARE(page->result()->differenceCount(), 1);
        QVERIFY(page->copyToOtherSide(true, true)); // copy all to the right
        QTRY_VERIFY(page->result()->identical());
    }

    void editsCompareAgain()
    {
        createWindow();
        ComparePage *page = compare("same\nline\n", "same\nline\n");
        QVERIFY(page->result()->identical());
        page->left()->setFocus();
        page->left()->setSelection(0, 0);
        QTest::keyClicks(page->left(), "X");
        QTRY_VERIFY_WITH_TIMEOUT(page->result()->differenceCount() == 1 && !page->isComparing(), 5000);
        QVERIFY(page->findChild<QLabel *>("compareSummary")->text().contains("1"));
    }

    void options()
    {
        createWindow();
        ComparePage *page = compare("int  x = 1;\nY\n", "int x = 1;\ny\n");
        QCOMPARE(page->result()->differenceCount(), 1); // both lines differ: one changed block
        action("whitespace:1")->trigger(); // ignore changes
        action("ignoreCase")->trigger();
        QTRY_VERIFY(page->result()->identical());
        QCOMPARE(page->options().whitespace, DiffOptions::Whitespace::IgnoreChanges);
        QVERIFY(page->options().ignoreCase);
        QVERIFY(action("ignoreCase")->isChecked());
    }

    void scrollingStaysLevel()
    {
        createWindow();
        // 50 lines inserted on the right after line 100.
        const QByteArray left = numbered(0, 400);
        const QByteArray right = numbered(0, 100) + numbered(0, 50, "new ") + numbered(100, 400);
        ComparePage *page = compare(left, right);
        QCOMPARE(page->result()->differenceCount(), 1);
        QCOMPARE(page->left()->diff()->gapBefore(100), 50);

        page->left()->scrollToLine(300);
        QCOMPARE(page->right()->firstVisibleLine(), 350);
        // Scrolling the right side through the inserted lines moves the left side through its filler.
        page->right()->scrollToLine(120);
        QCOMPARE(page->left()->firstVisibleLine(), 100);
        QCOMPARE(page->left()->topPixelOffset(), 20 * page->left()->lineHeight());
        page->right()->scrollToLine(160);
        QCOMPARE(page->left()->firstVisibleLine(), 110);
        QCOMPARE(page->left()->topPixelOffset(), 0);
    }

    void caretIsMirroredInEqualLines()
    {
        createWindow();
        ComparePage *page = compare("alpha\nbeta\ngamma\n", "inserted\nalpha\nbeta\ngamma\n");
        page->left()->setFocus();
        page->left()->setSelection(9, 9); // "be|ta"
        QCOMPARE(page->right()->caretLine(), 2);
        QCOMPARE(page->right()->caretPosition(), page->document(false)->lineStart(2) + 3);
        QVERIFY(page->left()->hasFocus()); // the other side does not take the focus
    }

    void savedVersionAndClipboard()
    {
        createWindow();
        m_window->openFiles({test::writeFile(*m_dir, "notes.txt", "first\nsecond\n")});
        EditorView *view = m_window->currentEditor();
        view->setSelection(0, 0);
        QTest::keyClicks(view, "new ");
        auto *menu = m_window->findChild<QMenu *>("compareWithMenu");
        emit menu->aboutToShow();
        menu->findChild<QAction *>("compareWithSaved")->trigger();
        auto *page = qobject_cast<ComparePage *>(tabs()->currentWidget());
        QVERIFY(page);
        QTRY_VERIFY(page->result());
        QCOMPARE(page->result()->differenceCount(), 1);
        QVERIFY(page->document(false)->isReadOnly()); // the saved version
        QVERIFY(page->owns(page->document(false)));
        page->left()->setFocus();
        page->left()->setSelection(0, 0);
        QVERIFY(!page->copyToOtherSide(true)); // read-only
        page->right()->setFocus();
        QVERIFY(page->copyToOtherSide(false)); // undo my change from the saved version
        QCOMPARE(text(view->document()), QByteArray("first\nsecond\n"));

        QGuiApplication::clipboard()->setText("first\nsecond\nthird\n");
        tabs()->setCurrentIndex(0);
        emit menu->aboutToShow();
        menu->findChild<QAction *>("compareWithClipboard")->trigger();
        page = qobject_cast<ComparePage *>(tabs()->currentWidget());
        QTRY_VERIFY(page && page->result());
        QCOMPARE(page->result()->differenceCount(), 1);
        QCOMPARE(tabs()->tabText(tabs()->currentIndex()), QStringLiteral("notes.txt ↔ Clipboard"));
        QVERIFY(view->document()->save());
        QVERIFY(QMetaObject::invokeMethod(action("closeAll"), "trigger")); // nothing to ask: the clipboard is not saved
        QCOMPARE(tabs()->count(), 0);
    }

    void externalChangeOffersComparing()
    {
        createWindow();
        const QString path = test::writeFile(*m_dir, "log.txt", "a\nb\n");
        m_window->openFiles({path});
        EditorView *view = m_window->currentEditor();
        view->setSelection(0, 0);
        QTest::keyClicks(view, "mine ");
        QTest::qWait(20);
        test::writeFile(*m_dir, "log.txt", "a\nb\nc\n");
        m_window->checkExternalChanges();
        auto *button = m_window->findChild<QPushButton *>("compareButton");
        QTRY_VERIFY(button->isVisible());
        button->click();
        auto *page = qobject_cast<ComparePage *>(tabs()->currentWidget());
        QVERIFY(page);
        QTRY_VERIFY(page->result());
        QVERIFY(page->followsChanges());
        QCOMPARE(page->result()->differenceCount(), 2); // my changed line, and "c" on disk
        QCOMPARE(tabs()->tabText(tabs()->currentIndex()), QStringLiteral("log.txt ↔ log.txt (on disk)"));

        // The disk side follows further changes; my document stays as it is.
        QTest::qWait(20);
        test::writeFile(*m_dir, "log.txt", "a\nb\nc\nd\n");
        QTRY_COMPARE_WITH_TIMEOUT(text(page->document(false)), QByteArray("a\nb\nc\nd\n"), 10000);
        QCOMPARE(text(view->document()), QByteArray("mine a\nb\n"));
        QTRY_VERIFY(page->result()->differenceCount() == 2 && !page->isComparing());
        page->setFollowChanges(false);
        QVERIFY(!page->followsChanges());
    }

    void decidingInTheComparison_data()
    {
        QTest::addColumn<QString>("buttonName");
        QTest::newRow("take all") << "takeAllButton";
        QTest::newRow("discard") << "discardButton";
        QTest::newRow("close") << "closeComparisonButton";
    }

    void decidingInTheComparison()
    {
        QFETCH(QString, buttonName);
        createWindow();
        m_window->openFiles({test::writeFile(*m_dir, "conf.ini", "a=1\n")});
        EditorView *view = m_window->currentEditor();
        view->setSelection(0, 0);
        QTest::keyClicks(view, "#");
        QTest::qWait(20);
        test::writeFile(*m_dir, "conf.ini", "a=2\nb=3\n");
        m_window->checkExternalChanges();
        auto *bar = m_window->findChild<QWidget *>("externalChangeBar");
        QVERIFY(!bar->isHidden());
        m_window->findChild<QPushButton *>("compareButton")->click();
        auto *page = qobject_cast<ComparePage *>(tabs()->currentWidget());
        QVERIFY(page);
        QTRY_VERIFY(page->result());
        QPointer<ComparePage> guard(page);
        if (const QString target = qEnvironmentVariable("WPLUS_SCREENSHOT"); !target.isEmpty() && buttonName == "closeComparisonButton")
            m_window->grab(QRect(0, 0, m_window->width(), 200)).save(target);
        page->findChild<QPushButton *>(buttonName)->click();
        QTRY_VERIFY(!guard); // the comparison closes
        tabs()->setCurrentIndex(0);
        if (buttonName == "takeAllButton") {
            QCOMPARE(text(view->document()), QByteArray("a=2\nb=3\n"));
            QVERIFY(bar->isHidden()); // decided
            view->undo(); // one step
            QCOMPARE(text(view->document()), QByteArray("#a=1\n"));
        } else if (buttonName == "discardButton") {
            QCOMPARE(text(view->document()), QByteArray("#a=1\n"));
            QVERIFY(bar->isHidden());
        } else {
            QCOMPARE(text(view->document()), QByteArray("#a=1\n"));
            QVERIFY(!bar->isHidden()); // nothing decided: the notice stays
        }
    }

    void closingADocumentClosesItsCompares()
    {
        createWindow();
        ComparePage *page = compare("a\n", "b\n");
        QVERIFY(page);
        QPointer<ComparePage> guard(page);
        QCOMPARE(tabs()->count(), 3);
        tabs()->tabCloseRequested(0); // left.txt
        QVERIFY(!guard);
        QCOMPARE(tabs()->count(), 1);
        // A window closed with a compare tab open (destruction order).
        compare("x\n", "y\n");
        m_window.reset();
    }

    // Binary files: byte by byte in hex views, inserted bytes found, the Parallel menu
    // works on bytes, back to text and to the same offsets.
    void binaryFilesAreComparedByteByByte()
    {
        createWindow();
        QByteArray left;
        for (int i = 0; i < 6000; ++i)
            left += char((i * 7) % 251); // NUL bytes: a binary file
        QByteArray right = left;
        right.insert(100, "\xAA\xBB\xCC", 3);
        right[2003] = char(0xFF);
        m_window->openFiles({test::writeFile(*m_dir, "left.bin", left), test::writeFile(*m_dir, "right.bin", right)});
        tabs()->setCurrentIndex(0);
        auto *menu = m_window->findChild<QMenu *>("compareWithMenu");
        emit menu->aboutToShow();
        menu->findChild<QAction *>("compareWithTab:1")->trigger();
        auto *page = qobject_cast<ComparePage *>(tabs()->currentWidget());
        QVERIFY(page);
        QVERIFY(page->isByteMode());
        ByteCompare *bytes = page->byteCompare();
        QTRY_VERIFY(bytes->result() && !bytes->isComparing());
        QCOMPARE(bytes->result()->differenceCount(), 2);
        QVERIFY(bytes->result()->aligned);
        QVERIFY(page->findChild<QLabel *>("compareSummary")->text().contains(QLatin1String("2")));
        QVERIFY(action("compareBytes")->isChecked());
        QVERIFY(!action("ignoreCase")->isEnabled());
        HexView *l = bytes->view(0);
        HexView *r = bytes->view(1);
        // Where the right side has three more bytes the left one shows a bar (an empty mark).
        QCOMPARE(l->diffMarks().size(), size_t(2));
        QCOMPARE(l->diffMarks()[0].start, 100);
        QCOMPARE(l->diffMarks()[0].end, 100);
        QCOMPARE(r->diffMarks()[0].start, 100);
        QCOMPARE(r->diffMarks()[0].end, 103);
        QCOMPARE(r->diffMarks()[1].start, 2003);

        // Next difference: both carets at its start, the bytes selected.
        r->setFocus();
        r->setSelection(0, 0);
        action("nextDifference")->trigger();
        QCOMPARE(l->caretPosition(), 100);
        QCOMPARE(r->caretPosition(), 100);
        QCOMPARE(r->selectionEnd(), 103);
        action("nextDifference")->trigger();
        QCOMPARE(l->caretPosition(), 2000);
        QCOMPARE(r->caretPosition(), 2003);
        QVERIFY(r->diffMarks()[1].current);
        if (const QString shot = qEnvironmentVariable("WPLUS_SCREENSHOT_BYTES"); !shot.isEmpty()) { // a picture to look at
            page->gotoFirstDifference();
            QTest::qWait(100);
            QVERIFY(m_window->grab().save(shot));
            page->gotoDifference(1);
        }
        // Copy to the left: the changed byte goes over, one difference stays.
        action("copyToLeft")->trigger();
        QCOMPARE(quint8(l->document()->read(2000, 1)[0]), quint8(0xFF));
        QTRY_VERIFY(!bytes->isComparing() && bytes->result()->differenceCount() == 1);

        // Scrolling one side scrolls the other by the comparison (3 bytes later on the right).
        l->setTopOffset(4000);
        QCOMPARE(r->topOffset(), (4003 / r->bytesPerRow()) * r->bytesPerRow());

        // At the same offsets everything after the insertion differs.
        action("alignBytes")->trigger();
        QVERIFY(!page->alignsBytes());
        QTRY_VERIFY(!bytes->isComparing() && bytes->result() && !bytes->result()->aligned);
        QVERIFY(bytes->result()->differentBytes() > 1000);
        QVERIFY(page->findChild<QLabel *>("compareSummary")->text().contains(QLatin1String("same offsets")));

        // Back to text: the editors again, a text result.
        action("compareBytes")->trigger();
        QVERIFY(!page->isByteMode());
        QVERIFY(!page->byteCompare());
        QVERIFY(action("ignoreCase")->isEnabled());
        QTRY_VERIFY(page->result() && !page->isComparing());
    }

    // A picture of a comparison: WPLUS_SCREENSHOT=<file.png>.
    void screenshot()
    {
        const QString target = qEnvironmentVariable("WPLUS_SCREENSHOT");
        if (target.isEmpty())
            QSKIP("set WPLUS_SCREENSHOT=<file.png>");
        createWindow();
        const QByteArray left = "[server]\nhost = example.org\nport = 8080\ntimeout = 30\n\n[log]\nlevel = info\nfile = app.log\n"
                                "rotate = daily\n\n[cache]\nsize = 512\n";
        const QByteArray right = "[server]\nhost = example.com\nport = 8080\n\n[log]\nlevel = debug\nfile = app.log\n"
                                 "rotate = daily\nkeep = 14\nformat = json\n\n[cache]\nsize = 512\n";
        ComparePage *page = compare(left, right);
        QVERIFY(page);
        page->left()->setFocus();
        page->gotoFirstDifference();
        page->gotoDifference(1);
        QTest::qWait(150);
        QVERIFY(m_window->grab().save(target));
    }
};

QTEST_MAIN(TestCompare)
#include "tst_compare.moc"
