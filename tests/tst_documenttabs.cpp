// The document tab bar: full names that scroll instead of being elided, pinned
// tabs on the left, the status line and icon, close buttons, dragging, sorting, the
// Window menu and its dialog, and pinned tabs in the session.

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/DocumentTabs.h"
#include "app/MainWindow.h"
#include "app/WindowsDialog.h"
#include "core/Document.h"
#include "editor/EditorView.h"

#include <QAction>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QTimer>
#include <QPushButton>
#include <QSettings>
#include <QTabBar>
#include <QToolButton>
#include <QTreeWidget>
#include <QDir>
#include <QtTest>

using namespace wplus;

class TestDocumentTabs : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;
    std::unique_ptr<QTimer> m_modalGuard;

    void createWindow(int width = 900)
    {
        m_window.reset();
        m_settings = std::make_unique<AppSettings>(
            std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
        m_window = std::make_unique<MainWindow>(m_settings.get());
        m_window->resize(width, 500);
        m_window->show();
        QVERIFY(QTest::qWaitForWindowExposed(m_window.get()));
    }
    DocumentTabs *tabs() const { return m_window->findChild<DocumentTabs *>(); }
    DocumentTabBar *bar() const { return tabs()->bar(); }
    QString file(const QString &name, const QByteArray &content = "text\n")
    {
        return test::writeFile(*m_dir, name, content);
    }
    // Opens files named <prefix>NN.txt.
    void openMany(int count, const QString &prefix = QStringLiteral("file-"))
    {
        QStringList paths;
        for (int i = 0; i < count; ++i)
            paths << file(QStringLiteral("%1%2.txt").arg(prefix).arg(i, 2, 10, QLatin1Char('0')));
        m_window->openFiles(paths);
    }
    QStringList titles() const
    {
        QStringList names;
        for (int i = 0; i < tabs()->count(); ++i)
            names << tabs()->tabText(i);
        return names;
    }
    void mouse(QEvent::Type type, const QPoint &pos, Qt::MouseButton button, Qt::MouseButtons buttons)
    {
        QMouseEvent event(type, pos, bar()->mapToGlobal(pos), button, buttons, Qt::NoModifier);
        QApplication::sendEvent(bar(), &event);
    }

private slots:
    void init()
    {
        m_dir = std::make_unique<QTemporaryDir>();
        // A modal dialog nobody answers would hang the test: report it and close it.
        m_modalGuard = std::make_unique<QTimer>();
        connect(m_modalGuard.get(), &QTimer::timeout, this, [] {
            if (QWidget *modal = QApplication::activeModalWidget()) {
                QString text = modal->windowTitle();
                if (auto *box = qobject_cast<QMessageBox *>(modal))
                    text += QStringLiteral(": ") + box->text();
                qWarning("Unexpected modal dialog: %s", qPrintable(text));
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

    void barReplacesTheStockTabs()
    {
        createWindow();
        m_window->openFiles({file("a-rather-long-file-name-that-must-be-shown-completely.json")});
        QVERIFY(!tabs()->tabBar()->isVisible());
        QVERIFY(bar()->isVisible());
        QCOMPARE(tabs()->currentWidget()->geometry().top(), 0); // no space for the hidden bar
        QVERIFY(bar()->geometry().bottom() < tabs()->mapTo(m_window.get(), QPoint()).y() + 1
                || bar()->mapTo(m_window.get(), QPoint()).y() < tabs()->mapTo(m_window.get(), QPoint()).y());
        const QString name = tabs()->tabText(0);
        QCOMPARE(name, QStringLiteral("a-rather-long-file-name-that-must-be-shown-completely.json"));
        QVERIFY(bar()->tabRect(0).width() > bar()->fontMetrics().horizontalAdvance(name) + 30);
        QCOMPARE(tabs()->info(0).path, QDir::toNativeSeparators(m_dir->filePath(name)));
        // Fits: no scroll arrows.
        QVERIFY(!bar()->findChild<QToolButton *>("scrollTabsLeft")->isVisible());
        QVERIFY(bar()->findChild<QToolButton *>("tabList")->isVisible());
    }

    void manyTabsScrollInsteadOfShrinking()
    {
        createWindow(700);
        openMany(25, QStringLiteral("a-long-name-for-a-log-file-"));
        QCOMPARE(tabs()->count(), 25);
        QVERIFY(bar()->maximumScrollOffset() > 0);
        auto *left = bar()->findChild<QToolButton *>("scrollTabsLeft");
        auto *right = bar()->findChild<QToolButton *>("scrollTabsRight");
        QVERIFY(left->isVisible() && right->isVisible());
        // The current (last opened) tab is scrolled into view, completely.
        const QRect area = bar()->scrollArea();
        QVERIFY(area.contains(bar()->tabRect(24)));
        QCOMPARE(bar()->scrollOffset(), bar()->maximumScrollOffset());
        // Every tab keeps its full width.
        for (int i = 0; i < tabs()->count(); ++i)
            QVERIFY(bar()->tabRect(i).width() > bar()->fontMetrics().horizontalAdvance(tabs()->tabText(i)));

        const int before = bar()->scrollOffset();
        left->click();
        QVERIFY(bar()->scrollOffset() < before);
        // A step ends at a tab edge: some tab starts exactly at the area's left edge.
        bool aligned = false;
        for (int i = 0; i < tabs()->count(); ++i)
            aligned = aligned || bar()->tabRect(i).left() == area.left();
        QVERIFY(aligned);

        tabs()->setCurrentIndex(0);
        QCOMPARE(bar()->scrollOffset(), 0);
        QVERIFY(area.contains(bar()->tabRect(0)));

        // The mouse wheel scrolls too.
        QWheelEvent wheel(QPointF(50, 10), bar()->mapToGlobal(QPointF(50, 10)), QPoint(), QPoint(0, -120), Qt::NoButton,
                          Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(bar(), &wheel);
        QVERIFY(bar()->scrollOffset() > 0);

        // The list button shows every document.
        auto *list = bar()->findChild<QToolButton *>("tabList");
        QVERIFY(list->menu());
        emit list->menu()->aboutToShow();
        QCOMPARE(list->menu()->actions().size(), 25);
        list->menu()->actions().at(7)->trigger();
        QCOMPARE(tabs()->currentIndex(), 7);
    }

    void pinnedTabsStayOnTheLeft()
    {
        createWindow(700);
        openMany(20, QStringLiteral("a-long-name-for-a-log-file-"));
        QWidget *page = tabs()->widget(5);
        tabs()->setCurrentIndex(5);
        m_window->findChild<QAction *>("pinTab")->trigger();
        QCOMPARE(tabs()->indexOf(page), 0);
        QVERIFY(tabs()->isPinned(0));
        QCOMPARE(tabs()->pinnedCount(), 1);
        // A second one goes after the first.
        QWidget *second = tabs()->widget(10);
        QCOMPARE(tabs()->setPinned(10, true), 1);
        QCOMPARE(tabs()->widget(1), second);

        // Scrolling the others does not move the pinned tabs.
        bar()->setScrollOffset(bar()->maximumScrollOffset());
        QCOMPARE(bar()->tabRect(0).left(), 0);
        QCOMPARE(bar()->tabRect(1).left(), bar()->tabRect(0).right() + 1);
        QVERIFY(bar()->scrollArea().left() == bar()->tabRect(1).right() + 1);
        // An unpinned tab scrolled under the pinned ones is not hit there.
        QCOMPARE(bar()->tabAt(bar()->tabRect(0).center()), 0);

        // New tabs never land between the pinned ones.
        tabs()->insertTab(0, new QWidget, QStringLiteral("inserted"));
        QCOMPARE(tabs()->tabText(2), QStringLiteral("inserted"));
        tabs()->moveTab(2, 0);
        QCOMPARE(tabs()->tabText(2), QStringLiteral("inserted")); // stays in its group
        delete tabs()->widget(2);

        // Close All keeps the pinned ones.
        QVERIFY(QMetaObject::invokeMethod(m_window->findChild<QAction *>("closeAll"), "trigger"));
        QCOMPARE(tabs()->count(), 2);
        QCOMPARE(tabs()->widget(0), page);

        // Clicking the pin unpins.
        const QRect pin = bar()->buttonRect(0);
        QTest::mouseClick(bar(), Qt::LeftButton, {}, pin.center());
        QCOMPARE(tabs()->pinnedCount(), 1);
        QCOMPARE(tabs()->widget(1), page);
        QVERIFY(!tabs()->isPinned(1));
    }

    void iconAndLineShowTheState()
    {
        createWindow();
        m_window->openFiles({file("a.txt"), file("b.txt")});
        tabs()->setCurrentIndex(0);
        EditorView *view = m_window->currentEditor();
        QCOMPARE(bar()->statusColor(0), bar()->palette().color(QPalette::Highlight)); // active
        QVERIFY(!bar()->statusColor(1).isValid());                                    // nothing to say

        QTest::keyClicks(view, "x");
        QVERIFY(tabs()->info(0).modified);
        QCOMPARE(tabs()->tabText(0), QStringLiteral("a.txt")); // no "*": the icon is red
        QCOMPARE(bar()->statusColor(0), QColor(0xD9, 0x30, 0x25));
        QTest::keyClick(view, Qt::Key_S, Qt::ControlModifier);
        QVERIFY(!tabs()->info(0).modified);

        view->document()->setWriteProtected(true);
        QVERIFY(tabs()->info(0).readOnly);
        QCOMPARE(bar()->statusColor(0), QColor(0x8A, 0x8A, 0x8A));
        view->document()->setWriteProtected(false);

        // Changed by another program.
        QTest::qWait(20);
        test::writeFile(*m_dir, "b.txt", "changed elsewhere\n");
        m_window->checkExternalChanges();
        QTRY_VERIFY(tabs()->info(1).changedOutside);
        QCOMPARE(bar()->statusColor(1), QColor(0xE8, 0x8B, 0x00));

        // The tool tip names the path and every state with the color of its line, so the
        // colors are learnt (user's wish 2026-11-12).
        const QString tip = bar()->toolTipFor(1);
        QVERIFY(tip.contains("<b>b.txt</b>"));
        QVERIFY(tip.contains(QDir::toNativeSeparators(m_dir->filePath("b.txt"))));
        QVERIFY(tip.contains("#e88b00"));
        QVERIFY(tip.contains("Changed by another program"));
        QTest::keyClicks(view, "y");
        QVERIFY(bar()->toolTipFor(0).contains("#d93025"));
        QVERIFY(bar()->toolTipFor(0).contains("Unsaved changes"));
        view->document()->setWriteProtected(true);
        QVERIFY(bar()->toolTipFor(0).contains("Read-only"));
        view->document()->setWriteProtected(false);
        tabs()->setPinned(0, true);
        QVERIFY(bar()->toolTipFor(0).contains("Pinned"));
    }

    void closeButtonAndMiddleClick()
    {
        createWindow();
        m_window->openFiles({file("a.txt"), file("b.txt"), file("c.txt")});
        QTest::mouseClick(bar(), Qt::LeftButton, {}, bar()->buttonRect(1).center());
        QCOMPARE(titles(), (QStringList{"a.txt", "c.txt"}));
        QTest::mouseClick(bar(), Qt::MiddleButton, {}, bar()->tabRect(0).center());
        QCOMPARE(titles(), QStringList{"c.txt"});
        // A click on the tab itself selects it.
        m_window->openFiles({file("d.txt")});
        QTest::mouseClick(bar(), Qt::LeftButton, {}, bar()->tabRect(0).center() - QPoint(20, 0));
        QCOMPARE(tabs()->currentIndex(), 0);
    }

    void draggingReorders()
    {
        createWindow();
        m_window->openFiles({file("a.txt"), file("b.txt"), file("c.txt")});
        const QPoint start = bar()->tabRect(0).center() - QPoint(10, 0);
        mouse(QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
        const int target = bar()->tabRect(2).right() - 5;
        for (int x = start.x(); x <= target; x += 8)
            mouse(QEvent::MouseMove, QPoint(x, start.y()), Qt::NoButton, Qt::LeftButton);
        mouse(QEvent::MouseButtonRelease, QPoint(target, start.y()), Qt::LeftButton, Qt::NoButton);
        QCOMPARE(titles(), (QStringList{"b.txt", "c.txt", "a.txt"}));
        QCOMPARE(tabs()->currentIndex(), 2); // the dragged tab is current
        QCOMPARE(m_window->currentEditor()->document()->displayName(), QStringLiteral("a.txt"));
    }

    void sortingAndTheWindowMenu()
    {
        createWindow();
        m_window->openFiles({file("b.txt"), file("a.md"), file("c.json"), file("file10.txt"), file("file9.txt")});
        auto *menu = m_window->findChild<QMenu *>("windowMenu");
        emit menu->aboutToShow();
        m_window->findChild<QAction *>(QStringLiteral("sort:%1").arg(int(DocumentTabs::SortOrder::Name)))->trigger();
        QCOMPARE(titles(), (QStringList{"a.md", "b.txt", "c.json", "file9.txt", "file10.txt"})); // numbers by value
        tabs()->sortTabs(DocumentTabs::SortOrder::Type);
        QCOMPARE(titles(), (QStringList{"c.json", "a.md", "b.txt", "file9.txt", "file10.txt"}));
        tabs()->sortTabs(DocumentTabs::SortOrder::Opened);
        QCOMPARE(titles(), (QStringList{"b.txt", "a.md", "c.json", "file10.txt", "file9.txt"}));
        tabs()->setCurrentIndex(1);
        tabs()->setCurrentIndex(3);
        tabs()->sortTabs(DocumentTabs::SortOrder::LastUsed);
        QCOMPARE(titles().mid(0, 2), (QStringList{"file10.txt", "a.md"}));
        QCOMPARE(tabs()->tabText(tabs()->currentIndex()), QStringLiteral("file10.txt")); // still current

        // The menu lists the documents in tab order; choosing one switches to it.
        emit menu->aboutToShow();
        QAction *third = m_window->findChild<QAction *>("window:2");
        QVERIFY(third->text().endsWith(tabs()->tabText(2)));
        third->trigger();
        QCOMPARE(tabs()->currentIndex(), 2);
        QVERIFY(m_window->findChild<QAction *>("moreWindows"));
        emit menu->aboutToShow();
        QCOMPARE(m_window->findChildren<QMenu *>("sortTabs").size(), 1); // no old submenus pile up

        // Ctrl+Tab / Ctrl+Shift+Tab switch tabs.
        QTest::keyClick(m_window->currentEditor(), Qt::Key_Tab, Qt::ControlModifier);
        QCOMPARE(tabs()->currentIndex(), 3);
        QTest::keyClick(m_window->currentEditor(), Qt::Key_Backtab, Qt::ControlModifier | Qt::ShiftModifier);
        QCOMPARE(tabs()->currentIndex(), 2);
    }

    void windowsDialogFiltersAndCloses()
    {
        createWindow();
        m_window->openFiles({file("alpha.txt"), file("beta.json"), file("gamma.txt")});
        WindowsDialog dialog(tabs());
        QCOMPARE(dialog.list()->topLevelItemCount(), 3);
        QCOMPARE(dialog.list()->topLevelItem(1)->text(0), QStringLiteral("beta.json")); // tab order
        dialog.filterEdit()->setText("TXT");
        int visible = 0;
        for (int i = 0; i < 3; ++i)
            visible += dialog.list()->topLevelItem(i)->isHidden() ? 0 : 1;
        QCOMPARE(visible, 2);
        dialog.list()->selectAll();
        QList<QWidget *> requested;
        connect(&dialog, &WindowsDialog::closeRequested, this, [&](const QList<QWidget *> &pages) { requested = pages; });
        for (QPushButton *button : dialog.findChildren<QPushButton *>()) {
            if (button->text().contains("Close Documents"))
                button->click();
        }
        QCOMPARE(requested.size(), 2); // the hidden one is not closed
        QVERIFY(!requested.contains(tabs()->widget(1)));

        // Activating switches the tab.
        dialog.filterEdit()->setText("beta");
        dialog.list()->clearSelection();
        dialog.list()->topLevelItem(1)->setSelected(true);
        emit dialog.list()->itemActivated(dialog.list()->topLevelItem(1), 0);
        QCOMPARE(tabs()->currentIndex(), 1);
        QCOMPARE(dialog.result(), int(QDialog::Accepted));
    }

    void pinnedTabsSurviveTheSession()
    {
        createWindow();
        m_window->openFiles({file("a.txt"), file("b.txt"), file("c.txt")});
        tabs()->setPinned(2, true);
        tabs()->setCurrentIndex(1);
        m_window->saveSessionNow();
        createWindow();
        m_window->restoreSession();
        QCOMPARE(titles(), (QStringList{"c.txt", "a.txt", "b.txt"}));
        QVERIFY(tabs()->isPinned(0));
        QVERIFY(!tabs()->isPinned(1));
        // Loading the restored pinned tab keeps it pinned and in place.
        tabs()->setCurrentIndex(0);
        QVERIFY(m_window->currentEditor());
        QCOMPARE(m_window->currentEditor()->document()->displayName(), QStringLiteral("c.txt"));
        QVERIFY(tabs()->isPinned(0));
        QCOMPARE(tabs()->info(0).path, QDir::toNativeSeparators(m_dir->filePath("c.txt")));
    }

    // A picture of the bar for looking at it: WPLUS_SCREENSHOT=<file.png>.
    void screenshot()
    {
        const QString target = qEnvironmentVariable("WPLUS_SCREENSHOT");
        if (target.isEmpty())
            QSKIP("set WPLUS_SCREENSHOT=<file.png>");
        createWindow(900);
        m_window->openFiles({file("README.md"), file("settings.json"), file("a-very-long-log-file-name-2026-11-11.log"),
                             file("config.ini"), file("notes.txt"), file("data.xml"), file("more.yaml"), file("last.txt")});
        tabs()->setPinned(0, true);
        tabs()->setCurrentIndex(2);
        QTest::keyClicks(m_window->currentEditor(), "x");
        tabs()->setCurrentIndex(4);
        tabs()->setReadOnly(5, true);
        tabs()->setChangedOutside(6, true);
        QTest::mouseMove(bar(), bar()->tabRect(3).center());
        QTest::qWait(100);
        if (qEnvironmentVariableIsSet("WPLUS_SCREENSHOT_DARK")) { // a dark palette like Windows' dark mode
            QPalette dark;
            dark.setColor(QPalette::Window, QColor(0x20, 0x20, 0x20));
            dark.setColor(QPalette::WindowText, QColor(0xF0, 0xF0, 0xF0));
            dark.setColor(QPalette::Base, QColor(0x2B, 0x2B, 0x2B));
            dark.setColor(QPalette::Text, QColor(0xF0, 0xF0, 0xF0));
            dark.setColor(QPalette::Button, QColor(0x30, 0x30, 0x30));
            dark.setColor(QPalette::ButtonText, QColor(0xF0, 0xF0, 0xF0));
            dark.setColor(QPalette::Dark, QColor(0x10, 0x10, 0x10));
            dark.setColor(QPalette::Highlight, QColor(0x3D, 0x8E, 0xE6));
            m_window->setPalette(dark);
            m_window->openFiles({file("doc.md", "# Title\n")});
            QTest::qWait(100);
        }
        QVERIFY(m_window->grab(QRect(0, 0, m_window->width(), bar()->mapTo(m_window.get(), QPoint()).y() + bar()->height() + 40))
                    .scaled(m_window->width() * 2, (bar()->mapTo(m_window.get(), QPoint()).y() + bar()->height() + 40) * 2,
                            Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                    .save(target));
    }
};

QTEST_MAIN(TestDocumentTabs)
#include "tst_documenttabs.moc"
