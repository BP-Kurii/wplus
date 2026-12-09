#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/MainWindow.h"
#include "editor/EditorView.h"

#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QStatusBar>
#include <QTabWidget>
#include <QToolButton>
#include <QtTest>

using namespace wplus;

// Files changed, appended to or deleted by other programs while open in w+.
class TestExternal : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;

    void createWindow(bool autoReload = false)
    {
        m_settings = std::make_unique<AppSettings>(
            std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = m_settings->values();
        values.restoreSession = false;
        values.autoReload = autoReload;
        m_settings->setValues(values);
        m_window = std::make_unique<MainWindow>(m_settings.get());
    }
    QTabWidget *tabs() const { return m_window->findChild<QTabWidget *>(); }
    EditorView *current() const { return m_window->currentEditor(); }
    QWidget *bar() const { return m_window->findChild<QWidget *>("externalChangeBar"); }
    bool barShown() const { return !bar()->isHidden(); }
    QString barText() const { return m_window->findChild<QLabel *>("externalChangeLabel")->text(); }
    QPushButton *button(const char *name) const { return m_window->findChild<QPushButton *>(name); }
    static QByteArray contents(const EditorView *view) { return view->document()->read(0, view->document()->size()); }
    QString file(const QString &name, const QByteArray &content) { return test::writeFile(*m_dir, name, content); }
    void changeFile(const QString &name, const QByteArray &content)
    {
        QTest::qWait(20); // a new modification time
        file(name, content);
    }
    static void append(const QString &path, const QByteArray &bytes)
    {
        QFile writer(path);
        QVERIFY(writer.open(QIODevice::Append));
        writer.write(bytes);
    }

private slots:
    void init() { m_dir = std::make_unique<QTemporaryDir>(); }
    void cleanup()
    {
        m_window.reset();
        m_settings.reset();
        m_dir.reset();
    }

    void unchangedFileShowsNoBar()
    {
        const QString path = file("a.txt", "a\n");
        createWindow();
        m_window->openFiles({path});
        m_window->checkExternalChanges();
        QVERIFY(!barShown());

        current()->document()->insert(0, "x");
        current()->document()->save();
        m_window->checkExternalChanges(); // our own save is no external change
        QVERIFY(!barShown());
    }

    void changedFileCanBeReloaded()
    {
        const QString path = file("a.txt", "first version\nline 2\n");
        createWindow();
        m_window->openFiles({path});
        current()->setSelection(14, 16);
        changeFile("a.txt", "second version\nline 2\n");

        m_window->checkExternalChanges();
        QVERIFY(barShown());
        QVERIFY(barText().contains("a.txt"));
        QVERIFY(!button("closeTabButton")->isVisibleTo(bar()));
        button("reloadButton")->click();
        QVERIFY(!barShown());
        QCOMPARE(contents(current()), QByteArray("second version\nline 2\n"));
        QVERIFY(!current()->document()->isModified());
        QCOMPARE(current()->selectionStart(), 14); // the position is kept
    }

    void keepingAVersionIsNotAskedAgain()
    {
        const QString path = file("a.txt", "mine\n");
        createWindow();
        m_window->openFiles({path});
        current()->document()->insert(0, "edited ");
        changeFile("a.txt", "theirs, longer\n");

        m_window->checkExternalChanges();
        QVERIFY(barShown());
        QVERIFY(barText().contains("unsaved"));
        button("keepButton")->click();
        QVERIFY(!barShown());
        QCOMPARE(contents(current()), QByteArray("edited mine\n"));
        QVERIFY(current()->document()->isModified());

        m_window->checkExternalChanges(); // the same change: no new question
        QVERIFY(!barShown());
        changeFile("a.txt", "theirs again, even longer\n");
        m_window->checkExternalChanges(); // a new change is reported
        QVERIFY(barShown());
    }

    void appendedLinesAreLoadedAndTheEndIsFollowed()
    {
        const QString path = file("app.log", "line 1\n");
        createWindow();
        m_window->openFiles({path});
        current()->setSelection(7, 7); // at the end
        append(path, "line 2\n");

        m_window->checkExternalChanges();
        QVERIFY(barText().contains("appended"));
        button("reloadButton")->click();
        QCOMPARE(contents(current()), QByteArray("line 1\nline 2\n"));
        QCOMPARE(current()->caretPosition(), 14);
    }

    // View > Follow File: appended data comes without a question, the view stays at the
    // end, a rotated log is loaded again, and the document is read-only meanwhile.
    void followModeLoadsAppendedDataByItself()
    {
        const QString path = file("app.log", "line 1\n");
        createWindow();
        m_window->openFiles({path});
        auto *follow = m_window->findChild<QAction *>("followFile");
        QVERIFY(follow->isEnabled() && !follow->isChecked());
        follow->trigger();
        QVERIFY(m_window->isFollowing(current()));
        QVERIFY(current()->document()->isReadOnly());
        QVERIFY(!m_window->findChild<QToolButton *>("followButton")->isHidden());
        QVERIFY(m_window->findChild<QToolButton *>("readOnlyButton")->isHidden());
        QCOMPARE(current()->caretPosition(), 7);

        append(path, "line 2\n"); // no notification needed: the timer looks at the file
        QTRY_COMPARE(contents(current()), QByteArray("line 1\nline 2\n"));
        QCOMPARE(current()->caretPosition(), 14); // still at the end
        QVERIFY(!barShown());
        current()->setSelection(0, 0); // reading further up: the view stays there
        append(path, "line 3\n");
        QTRY_COMPARE(current()->document()->size(), 21);
        QCOMPARE(current()->caretPosition(), 0);

        changeFile("app.log", "rotated\n"); // log rotation: smaller, loaded again
        QTRY_COMPARE(contents(current()), QByteArray("rotated\n"));
        QVERIFY(!barShown());

        m_window->findChild<QToolButton *>("followButton")->click(); // stop
        QVERIFY(!m_window->isFollowing(current()));
        QVERIFY(!current()->document()->isReadOnly()); // as before
        append(path, "more\n");
        m_window->checkExternalChanges();
        QVERIFY(barShown()); // asked again as usual
    }

    void followingNeedsASavedUnchangedFile()
    {
        createWindow();
        m_window->newDocument();
        auto *follow = m_window->findChild<QAction *>("followFile");
        QVERIFY(!follow->isEnabled());
        const QString path = file("a.log", "a\n");
        m_window->openFiles({path});
        current()->document()->insert(0, "x");
        QTRY_VERIFY(!follow->isEnabled());
    }

    void autoReloadNeedsNoQuestion()
    {
        const QString path = file("a.txt", "old\n");
        createWindow(true);
        m_window->openFiles({path});
        changeFile("a.txt", "new content\n");
        m_window->checkExternalChanges();
        QVERIFY(!barShown());
        QCOMPARE(contents(current()), QByteArray("new content\n"));
        QVERIFY(m_window->statusBar()->currentMessage().contains("a.txt"));

        current()->document()->insert(0, "unsaved ");
        changeFile("a.txt", "newer content\n");
        m_window->checkExternalChanges(); // unsaved changes are never dropped automatically
        QVERIFY(barShown());
    }

    void deletedFileCanBeKeptOrClosed()
    {
        const QString kept = file("kept.txt", "keep me\n");
        const QString closed = file("closed.txt", "close me\n");
        createWindow();
        m_window->openFiles({kept, closed});
        QVERIFY(QFile::remove(kept));
        QVERIFY(QFile::remove(closed));
        m_window->checkExternalChanges();

        QVERIFY(barShown()); // closed.txt is current
        QVERIFY(barText().contains("deleted"));
        QVERIFY(button("closeTabButton")->isVisibleTo(bar()));
        QVERIFY(!button("reloadButton")->isVisibleTo(bar()));
        button("closeTabButton")->click();
        QCOMPARE(m_window->documentCount(), 1);

        QVERIFY(barShown()); // now kept.txt
        button("keepButton")->click();
        QVERIFY(current()->document()->isModified());
        QVERIFY(current()->document()->save());
        QCOMPARE(test::readFile(kept), QByteArray("keep me\n"));
    }

    void severalChangedFilesCanBeReloadedAtOnce()
    {
        const QString one = file("one.txt", "1\n");
        const QString two = file("two.txt", "2\n");
        const QString three = file("three.txt", "3\n");
        createWindow();
        m_window->openFiles({one, two, three});
        current()->document()->insert(0, "x"); // three.txt has unsaved changes
        changeFile("one.txt", "one\n");
        file("two.txt", "two\n");
        file("three.txt", "three\n");
        m_window->checkExternalChanges();

        QVERIFY(button("reloadAllButton")->isVisibleTo(bar()));
        QVERIFY(button("reloadAllButton")->text().contains("2"));
        button("reloadAllButton")->click();
        QCOMPARE(contents(current()), QByteArray("x3\n")); // not reloaded
        QVERIFY(barShown());
        tabs()->setCurrentIndex(0);
        QCOMPARE(contents(current()), QByteArray("one\n"));
        QVERIFY(!barShown());
        tabs()->setCurrentIndex(1);
        QCOMPARE(contents(current()), QByteArray("two\n"));
    }

    void fileSystemNotificationTriggersTheCheck()
    {
        const QString path = file("watched.txt", "before\n");
        createWindow();
        m_window->openFiles({path});
        changeFile("watched.txt", "after, by another program\n");
        QTRY_VERIFY_WITH_TIMEOUT(barShown(), 5000); // no explicit check: the watcher does it
    }

    void barCanBeHiddenUntilTheNextChange()
    {
        const QString path = file("hide.txt", "one\n");
        createWindow();
        m_window->openFiles({path});
        changeFile("hide.txt", "two\n");
        m_window->checkExternalChanges();
        QVERIFY(barShown());
        auto *hide = m_window->findChild<QToolButton *>("hideNoticeButton");
        QVERIFY(hide);
        hide->click();
        QVERIFY(!barShown());
        m_window->checkExternalChanges(); // the same change: stays hidden
        QVERIFY(!barShown());
        QVERIFY(tabs()->tabText(0) == QStringLiteral("hide.txt"));
        changeFile("hide.txt", "three\n"); // a newer change shows it again
        m_window->checkExternalChanges();
        QVERIFY(barShown());
    }

    // Bug 2026-11-12: in dark mode the bar showed dark text on a dark background, so the
    // user did not notice it at all. It must be readable in both themes, with a warning icon.
    void barIsReadableInLightAndDarkThemes()
    {
        const QString path = file("seen.txt", "before\n");
        createWindow();
        m_window->resize(900, 400);
        m_window->show();
        QVERIFY(QTest::qWaitForWindowExposed(m_window.get()));
        m_window->openFiles({path});
        changeFile("seen.txt", "after\n");
        m_window->checkExternalChanges();
        QVERIFY(barShown());
        auto *icon = bar()->findChild<QLabel *>("noticeIcon");
        QVERIFY(icon && !icon->pixmap().isNull());

        QPalette dark;
        dark.setColor(QPalette::Window, QColor(0x20, 0x20, 0x20));
        dark.setColor(QPalette::WindowText, QColor(0xF0, 0xF0, 0xF0));
        dark.setColor(QPalette::Base, QColor(0x2B, 0x2B, 0x2B));
        dark.setColor(QPalette::Text, QColor(0xF0, 0xF0, 0xF0));
        for (const bool useDark : {false, true}) {
            m_window->setPalette(useDark ? dark : QPalette());
            QTest::qWait(50);
            auto *label = m_window->findChild<QLabel *>("externalChangeLabel");
            const QImage image = bar()->grab().toImage();
            const QColor background = image.pixelColor(image.width() / 2, 3); // above the text
            const QColor text = label->palette().color(QPalette::WindowText);
            const double contrast = std::abs(background.lightnessF() - text.lightnessF());
            QVERIFY2(contrast > 0.5, qPrintable(QStringLiteral("dark=%1 background=%2 text=%3")
                                                    .arg(useDark)
                                                    .arg(background.name(), text.name())));
            QCOMPARE(background.lightnessF() < 0.5, useDark); // the bar follows the theme
            if (const QString target = qEnvironmentVariable("WPLUS_SCREENSHOT"); !target.isEmpty())
                m_window->grab(QRect(0, 0, m_window->width(), 140)).save(target.arg(useDark ? "dark" : "light"));
        }
    }
};

QTEST_MAIN(TestExternal)
#include "tst_external.moc"
