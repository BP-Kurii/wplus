// Write protection: large files open read-only, the user can allow
// editing, and protect any document from the Edit menu.

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/MainWindow.h"
#include "editor/EditorView.h"

#include <QAction>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QTabWidget>
#include <QToolButton>
#include <QtTest>

using namespace wplus;

class TestReadOnly : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;

    void createWindow(bool readOnlyLarge = true, bool restoreSession = false)
    {
        m_window.reset();
        m_settings = std::make_unique<AppSettings>(
            std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = m_settings->values();
        values.restoreSession = restoreSession;
        values.readOnlyLargeFiles = readOnlyLarge;
        values.readOnlyLimitMb = 1;
        m_settings->setValues(values);
        m_window = std::make_unique<MainWindow>(m_settings.get());
    }
    EditorView *current() const
    {
        return m_window->currentEditor();
    }
    QWidget *bar() const { return m_window->findChild<QWidget *>("readOnlyBar"); }
    QToolButton *statusButton() const { return m_window->findChild<QToolButton *>("readOnlyButton"); }
    QAction *menuAction() const { return m_window->findChild<QAction *>("readOnlyAction"); }
    QString large() { return test::writeFile(*m_dir, "large.log", QByteArray(2 * 1024 * 1024, 'x') + "\nend\n"); }
    QString small() { return test::writeFile(*m_dir, "small.txt", "small\n"); }
    void type(const QString &text)
    {
        current()->setFocus();
        QTest::keyClicks(current(), text);
    }

private slots:
    void init() { m_dir = std::make_unique<QTemporaryDir>(); }
    void cleanup()
    {
        m_window.reset();
        m_settings.reset();
        m_dir.reset();
    }

    void largeFilesOpenReadOnly()
    {
        createWindow();
        m_window->openFiles({large()});
        Document *document = current()->document();
        QVERIFY(document->isWriteProtected());
        QVERIFY(!bar()->isHidden());
        const QString text = m_window->findChild<QLabel *>("readOnlyLabel")->text();
        QVERIFY(text.contains("large.log"));
        QVERIFY(text.contains("free"));
        QVERIFY(!statusButton()->isHidden());
        QVERIFY(menuAction()->isChecked());

        type("abc");
        QVERIFY(!document->isModified());

        m_window->findChild<QPushButton *>("allowEditingButton")->click();
        QVERIFY(!document->isWriteProtected());
        QVERIFY(bar()->isHidden());
        QVERIFY(statusButton()->isHidden());
        QVERIFY(!menuAction()->isChecked());
        type("abc");
        QVERIFY(document->isModified());
    }

    void smallFilesAndDisabledSettingStayEditable()
    {
        createWindow();
        m_window->openFiles({small()});
        QVERIFY(!current()->document()->isWriteProtected());
        QVERIFY(bar()->isHidden());

        createWindow(false);
        m_window->openFiles({large()});
        QVERIFY(!current()->document()->isWriteProtected());
    }

    void anyDocumentCanBeProtectedFromTheMenu()
    {
        createWindow();
        m_window->openFiles({small()});
        menuAction()->trigger();
        Document *document = current()->document();
        QVERIFY(document->isWriteProtected());
        QVERIFY(bar()->isHidden()); // the bar only explains protection of large files
        QVERIFY(!statusButton()->isHidden());
        type("x");
        QVERIFY(!document->isModified());

        statusButton()->click();
        QVERIFY(!document->isWriteProtected());
        type("x");
        QVERIFY(document->isModified());
    }

    void protectionIsPerTab()
    {
        createWindow();
        m_window->openFiles({large(), small()});
        QVERIFY(bar()->isHidden()); // small.txt is current
        QVERIFY(statusButton()->isHidden());
        m_window->findChild<QTabWidget *>()->setCurrentIndex(0);
        QVERIFY(!bar()->isHidden());
        QVERIFY(menuAction()->isChecked());
    }

    void sessionKeepsTheProtection()
    {
        createWindow(true, true);
        m_window->openFiles({large(), small()});
        menuAction()->trigger(); // protect small.txt by hand
        QVERIFY(m_window->close());

        createWindow(true, true);
        m_window->restoreSession();
        QVERIFY(current()->document()->isWriteProtected()); // small.txt
        m_window->findChild<QTabWidget *>()->setCurrentIndex(0);
        QVERIFY(current()->document()->isWriteProtected()); // large.log
        QVERIFY(!bar()->isHidden());
    }
};

QTEST_MAIN(TestReadOnly)
#include "tst_readonly.moc"
