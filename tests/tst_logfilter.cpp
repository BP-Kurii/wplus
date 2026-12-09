#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/LogFilterPanel.h"
#include "app/LogStatsPanel.h"
#include "app/MainWindow.h"
#include "core/Document.h"
#include "editor/EditorView.h"
#include "plugins/LogPlugin.h"

#include <QAction>
#include <QCheckBox>
#include <QFile>
#include <QLineEdit>
#include <QListView>
#include <QSettings>
#include <QToolButton>
#include <QtTest>

using namespace wplus;

class TestLogFilter : public QObject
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
    EditorView *current() const { return m_window->currentEditor(); }
    LogFilterPanel *panel() const { return m_window->logFilter(); }
    static QByteArray sample()
    {
        return "2026-11-17 10:00:00 INFO start\n"
               "2026-11-17 10:00:01 ERROR request failed\n"
               "Traceback (most recent call last):\n"
               "  File \"/app/x.py\", line 3, in <module>\n"
               "ValueError: invalid literal\n"
               "2026-11-17 10:00:02 WARNING slow\n"
               "2026-11-17 10:00:03 DEBUG detail\n"
               "2026-11-17 10:00:04 ERROR again\n";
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

    void formatIsDetected()
    {
        LogFormat format;
        QCOMPARE(format.detect("/var/log/app.log", {}), 90);
        QCOMPARE(format.detect("/var/log/error.log.1", {}), 90);
        QCOMPARE(format.detect("/var/log/httpd/error_log", {}), 90);
        QCOMPARE(format.detect("/tmp/run.txt", sample()), 40);
        QCOMPARE(format.detect("/tmp/notes.txt", "Shopping list\nmilk\nbread\nbutter\n"), 0);
        QCOMPARE(format.detect("/tmp/data.json", sample()), 0);
        // Highlighting: the level word in its color, error lines with a faint background.
        std::unique_ptr<SyntaxHighlighter> highlighter(format.createHighlighter());
        std::vector<Token> tokens;
        highlighter->highlightLine("2026-11-17 10:00:01 ERROR request failed", tokens);
        QCOMPARE(tokens.size(), size_t(2));
        QCOMPARE(tokens[0].kind, TokenKind::Timestamp);
        QCOMPARE(tokens[1].kind, TokenKind::LogError);
        QCOMPARE(tokens[1].start, 20);
        QVERIFY(tokens[1].style & StyleLineTint);
    }

    void filterShowsTheChosenLevels()
    {
        const QString path = test::writeFile(*m_dir, "app.log", sample());
        createWindow();
        m_window->openFiles({path});
        QCOMPARE(current()->format()->formatId(), QStringLiteral("log"));
        QVERIFY(!panel());
        m_window->findChild<QAction *>("logFilter")->trigger();
        QVERIFY(panel());
        // Errors and warnings by default; the traceback goes with its error.
        QTRY_COMPARE(panel()->hits().size(), size_t(6));
        QCOMPARE(panel()->count(LogLevel::Error), 2);
        QCOMPARE(panel()->count(LogLevel::Info), 1);
        QVERIFY(panel()->findChild<QCheckBox *>("logFilterError")->text().contains("2"));
        panel()->findChild<QCheckBox *>("logFilterWarning")->setChecked(false);
        QTRY_COMPARE(panel()->hits().size(), size_t(5));
        panel()->findChild<QCheckBox *>("logFilterDebug")->setChecked(true);
        QTRY_COMPARE(panel()->hits().size(), size_t(6));
        panel()->findChild<QLineEdit *>("logFilterText")->setText("again");
        QTRY_COMPARE(panel()->hits().size(), size_t(1));
        // A row moves the editor to its line.
        auto *list = panel()->findChild<QListView *>("logFilterList");
        list->setCurrentIndex(list->model()->index(0, 0));
        QCOMPARE(current()->caretPosition(), sample().indexOf("2026-11-17 10:00:04"));
        // Edits: scanned again.
        panel()->findChild<QLineEdit *>("logFilterText")->clear();
        QTRY_COMPARE(panel()->hits().size(), size_t(6));
        current()->document()->insert(0, "2026-11-17 09:59:59 ERROR first\n");
        QTRY_COMPARE(panel()->hits().size(), size_t(7));
        // Closing: the action and the close button.
        m_window->findChild<QAction *>("logFilter")->trigger();
        QVERIFY(!panel());
        QVERIFY(!m_window->findChild<QAction *>("logFilter")->isChecked());
    }

    // With follow mode the filter continues with the appended lines.
    void followModeContinuesTheFilter()
    {
        const QString path = test::writeFile(*m_dir, "app.log", sample());
        createWindow();
        m_window->openFiles({path});
        m_window->setFollowing(current(), true);
        m_window->setLogFilterShown(true);
        QTRY_COMPARE(panel()->hits().size(), size_t(6));
        append(path, "2026-11-17 10:00:05 ERROR new\n2026-11-17 10:00:06 INFO ok\n");
        QTRY_COMPARE(panel()->hits().size(), size_t(7));
        QCOMPARE(panel()->hits().back().line, 8);
        append(path, "2026-11-17 10:00:07 ERROR half"); // the writer is in the middle of a line
        QTRY_COMPARE(panel()->findChild<QListView *>("logFilterList")->model()->rowCount(), 8);
        append(path, " written\n");
        QTRY_COMPARE(panel()->hits().size(), size_t(8));
        QCOMPARE(panel()->findChild<QListView *>("logFilterList")->model()->rowCount(), 8);
        QCOMPARE(panel()->count(LogLevel::Error), 4);
        changeAndRotate(path);
    }
    void changeAndRotate(const QString &path)
    {
        QTest::qWait(20);
        test::writeFile(*m_dir, "app.log", "2026-11-17 11:00:00 WARNING rotated\n");
        QTRY_COMPARE(panel()->hits().size(), size_t(1));
        Q_UNUSED(path);
    }

    // Preferences > Formatting > Log Files: the user's rule for a file pattern.
    void ownEntryRules()
    {
        const QString path = test::writeFile(*m_dir, "app.log",
                                             "## ERROR one\nmore of one\n## INFO two\nERROR not a start here\n");
        createWindow();
        m_window->openFiles({path});
        m_window->setLogFilterShown(true);
        QCOMPARE(panel()->entryStart(), LogEntryStart::Heuristic);
        QTRY_COMPARE(panel()->hits().size(), size_t(2)); // "## ERROR one" and "ERROR not a start here"
        AppSettingsValues values = m_settings->values();
        values.logEntryRules = {"*.log\t## "};
        m_settings->setValues(values);
        QTRY_COMPARE(panel()->entryStart(), LogEntryStart::Pattern);
        QTRY_COMPARE(panel()->hits().size(), size_t(2)); // "## ERROR one" with "more of one"
        QVERIFY(panel()->hits()[1].continuation);
        values.logEntryRules = {"*.txt\t## "}; // another pattern: automatic again
        m_settings->setValues(values);
        QTRY_COMPARE(panel()->entryStart(), LogEntryStart::Heuristic);
    }

    // View > Log Statistics: groups by count; their occurrences in the filter tab.
    void statistics()
    {
        QByteArray log;
        for (int i = 0; i < 4; ++i)
            log += "2026-11-17 10:00:0" + QByteArray::number(i) + " ERROR Timeout after " + QByteArray::number(i * 100) + " ms\n";
        log += "2026-11-17 10:00:05 WARNING Disk at 91 %\n2026-11-17 10:00:06 INFO started\n";
        const QString path = test::writeFile(*m_dir, "app.log", log);
        createWindow();
        m_window->openFiles({path});
        m_window->findChild<QAction *>("logStatistics")->trigger();
        LogStatsPanel *stats = m_window->logStatistics();
        QVERIFY(stats);
        QVERIFY(!panel()); // only the statistics tab
        QTRY_COMPARE(stats->rowCount(), 2); // errors and warnings only
        QCOMPARE(stats->patternAt(0), QStringLiteral("ERROR Timeout after <N> ms"));
        QCOMPARE(stats->countAt(0), 4);
        stats->setSevereOnly(false);
        QTRY_COMPARE(stats->rowCount(), 3);
        // All occurrences of a group: the filter tab shows them.
        stats->showOccurrencesOf(0);
        QVERIFY(panel());
        QVERIFY(panel()->showsOccurrences());
        QCOMPARE(panel()->hits().size(), size_t(4));
        QCOMPARE(current()->caretPosition(), 0); // the first one is current
        panel()->findChild<QToolButton *>("logFilterBack")->click();
        QVERIFY(!panel()->showsOccurrences());
        QTRY_COMPARE(panel()->hits().size(), size_t(5));
        // Follow mode: the counts go on.
        m_window->setFollowing(current(), true);
        append(path, "2026-11-17 10:00:07 ERROR Timeout after 5000 ms\n");
        QTRY_COMPARE(stats->countAt(0), 5);
        // Closing both tabs removes the part.
        m_window->findChild<QAction *>("logStatistics")->trigger();
        m_window->findChild<QAction *>("logFilter")->trigger();
        QVERIFY(!m_window->logStatistics() && !panel());
        QTRY_VERIFY(!m_window->findChild<LogPanels *>());
    }

    void filterIsKeptInTheSession()
    {
        const QString path = test::writeFile(*m_dir, "app.log", sample());
        createWindow();
        m_window->openFiles({path});
        m_window->setLogFilterShown(true);
        panel()->findChild<QCheckBox *>("logFilterInfo")->setChecked(true);
        panel()->findChild<QLineEdit *>("logFilterText")->setText("start");
        QVERIFY(m_window->close());

        createWindow();
        m_window->restoreSession();
        QTRY_VERIFY(panel());
        QVERIFY(panel()->findChild<QCheckBox *>("logFilterInfo")->isChecked());
        QCOMPARE(panel()->text(), QStringLiteral("start"));
        QTRY_COMPARE(panel()->hits().size(), size_t(1));
    }
};

QTEST_MAIN(TestLogFilter)
#include "tst_logfilter.moc"
