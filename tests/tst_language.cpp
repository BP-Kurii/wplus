// The Language menu: which format a document is treated as, chosen by hand,
// grouped by first letter, shown in the status bar and kept in the session.

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/MainWindow.h"
#include "editor/EditorView.h"

#include <QAction>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QSettings>
#include <QTabWidget>
#include <QtTest>
#include <wplus/PluginApi.h>

using namespace wplus;

class TestLanguage : public QObject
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
        m_window->resize(900, 500);
        m_window->show();
        QVERIFY(QTest::qWaitForWindowExposed(m_window.get()));
    }
    QMenu *menu() const { return m_window->findChild<QMenu *>("languageMenu"); }
    QAction *formatAction(const QString &id) const
    {
        emit menu()->aboutToShow(); // the menu is filled when it opens
        return m_window->findChild<QAction *>(QStringLiteral("format:") + id);
    }
    QString formatId() const
    {
        const FormatPlugin *format = m_window->currentEditor()->format();
        return format ? format->formatId() : QStringLiteral("text");
    }
    QString label() const { return m_window->findChild<QLabel *>("formatLabel")->text(); }

private slots:
    void init() { m_dir = std::make_unique<QTemporaryDir>(); }
    void cleanup()
    {
        m_window.reset();
        m_settings.reset();
        m_dir.reset();
    }

    void menuListsTheFormatsByLetter()
    {
        createWindow();
        // Between Encoding and Plugins, like Notepad++.
        QStringList titles;
        for (QAction *action : m_window->menuBar()->actions())
            titles << action->text();
        QVERIFY(titles.indexOf("&Language") == titles.indexOf("&Encoding") + 1);

        m_window->openFiles({test::writeFile(*m_dir, "server.conf", "{\"port\": 8080}\n")});
        QCOMPARE(formatId(), QStringLiteral("json")); // detected from the content
        QVERIFY(formatAction("auto")->isChecked());
        QVERIFY(formatAction("json")->isChecked());
        QVERIFY(!formatAction("text")->isChecked());

        // Letter submenus in order, each with the formats starting with that letter.
        QStringList letters;
        for (QAction *action : menu()->actions()) {
            if (QMenu *sub = action->menu(); sub && sub->objectName().startsWith("letter:")) { // not Convert To
                const QChar letter = sub->objectName().back();
                letters << QString(letter);
                for (QAction *entry : sub->actions())
                    QVERIFY2(entry->text().startsWith(letter, Qt::CaseInsensitive), qPrintable(entry->text()));
            }
        }
        // In order, with the programming languages: Batch, C, ... NSIS, PowerShell ...
        QStringList sorted = letters;
        sorted.sort();
        QCOMPARE(letters, sorted);
        for (const char *letter : {"B", "C", "H", "I", "J", "M", "N", "P", "S", "X", "Y"})
            QVERIFY2(letters.contains(QLatin1String(letter)), letter);
        QAction *nsis = formatAction("nsis"); // (re)builds the menu: first
        QVERIFY(m_window->findChild<QMenu *>("letter:N")->actions().contains(nsis));
        QVERIFY(m_window->findChild<QMenu *>("letter:J")->title().contains(QChar(0x2713))); // the active one's letter
        QAction *markdown = formatAction("markdown");
        QVERIFY(m_window->findChild<QMenu *>("letter:M")->actions().contains(markdown));
        // Opening the menu again does not pile up old submenus.
        formatAction("auto");
        formatAction("auto");
        QCOMPARE(m_window->findChildren<QMenu *>("letter:M").size(), 1);
    }

    void choosingAFormat()
    {
        createWindow();
        m_window->openFiles({test::writeFile(*m_dir, "server.conf", "{\"port\": 8080}\n")});
        formatAction("ini")->trigger();
        QCOMPARE(formatId(), QStringLiteral("ini"));
        QCOMPARE(label(), QStringLiteral("INI"));
        QVERIFY(!formatAction("auto")->isChecked());
        QVERIFY(formatAction("ini")->isChecked());
        QVERIFY(!formatAction("json")->isChecked());

        formatAction("text")->trigger();
        QCOMPARE(formatId(), QStringLiteral("text"));
        QCOMPARE(label(), QStringLiteral("Plain text"));
        QVERIFY(formatAction("text")->isChecked());

        formatAction("auto")->trigger(); // detection again
        QCOMPARE(formatId(), QStringLiteral("json"));
        QVERIFY(formatAction("auto")->isChecked());

        // Per document: another tab keeps its own format.
        formatAction("yaml")->trigger();
        m_window->openFiles({test::writeFile(*m_dir, "notes.md", "# Title\n")});
        QCOMPARE(formatId(), QStringLiteral("markdown"));
        m_window->findChild<QTabWidget *>()->setCurrentIndex(0);
        QCOMPARE(formatId(), QStringLiteral("yaml"));
        // "Save As" with another extension keeps a chosen format.
        QString error;
        QVERIFY(m_window->currentEditor()->document()->saveAs(m_dir->filePath("server.json"), &error));
        QCOMPARE(formatId(), QStringLiteral("yaml"));
    }

    void statusBarOpensTheMenu()
    {
        createWindow();
        m_window->openFiles({test::writeFile(*m_dir, "a.json", "{}\n")});
        auto *formatLabel = m_window->findChild<QLabel *>("formatLabel");
        QTest::mouseClick(formatLabel, Qt::LeftButton);
        QTRY_VERIFY(menu()->isVisible());
        menu()->hide();
    }

    void sessionKeepsTheChoice()
    {
        createWindow();
        m_window->openFiles({test::writeFile(*m_dir, "server.conf", "{\"port\": 8080}\n"),
                             test::writeFile(*m_dir, "plain.json", "{}\n")});
        formatAction("text")->trigger(); // plain.json as plain text
        m_window->findChild<QTabWidget *>()->setCurrentIndex(0);
        formatAction("ini")->trigger();
        m_window->saveSessionNow();
        createWindow();
        m_window->restoreSession();
        QCOMPARE(formatId(), QStringLiteral("ini"));
        QVERIFY(!formatAction("auto")->isChecked());
        m_window->findChild<QTabWidget *>()->setCurrentIndex(1);
        QCOMPARE(formatId(), QStringLiteral("text"));
    }
};

QTEST_MAIN(TestLanguage)
#include "tst_language.moc"
