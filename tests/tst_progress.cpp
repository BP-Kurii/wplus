// The progress bar in the status bar: the widget, the tasks, and
// where w+ uses it (indexing, saving, Find in Files, plugins).

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/FindDialog.h"
#include "app/MainWindow.h"
#include "app/ProgressCenter.h"
#include "app/ProgressIndicator.h"
#include "app/SearchController.h"
#include "core/SearchJob.h"
#include "editor/EditorView.h"

#include <QComboBox>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QStatusBar>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <QtTest>

using namespace wplus;

class TestProgress : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;

    QList<ProgressIndicator *> bars() const { return m_window->statusBar()->findChildren<ProgressIndicator *>(); }

private slots:
    void init()
    {
        m_dir = std::make_unique<QTemporaryDir>();
        m_settings = std::make_unique<AppSettings>(
            std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = m_settings->values();
        values.restoreSession = false;
        values.readOnlyLargeFiles = false;
        m_settings->setValues(values);
        m_window = std::make_unique<MainWindow>(m_settings.get());
    }
    void cleanup()
    {
        m_window.reset();
        m_settings.reset();
        m_dir.reset();
    }

    void labels()
    {
        ProgressIndicator bar;
        bar.setText("Indexing a.log");
        bar.setRange(200);
        bar.setValue(50);
        QCOMPARE(bar.label(), QStringLiteral("Indexing a.log  25 %"));
        bar.setFormat(ProgressIndicator::Format::Count);
        QCOMPARE(bar.label(), QStringLiteral("Indexing a.log  %1 / %2").arg(QLocale().toString(50), QLocale().toString(200)));
        bar.setFormat(ProgressIndicator::Format::None);
        QCOMPARE(bar.label(), QStringLiteral("Indexing a.log"));
        bar.setRange(0); // busy: no known end
        QVERIFY(bar.isBusy());
        bar.setFormat(ProgressIndicator::Format::Count);
        bar.setValue(7);
        QCOMPARE(bar.label(), QStringLiteral("Indexing a.log  7"));
        bar.setFailed("disk full");
        QVERIFY(bar.isFailed());
        QCOMPARE(bar.toolTip(), QStringLiteral("disk full"));
        bar.resize(bar.sizeHint());
        QVERIFY(!bar.grab().isNull());
    }

    void tasksAppearAndDisappear()
    {
        ProgressCenter center(m_window->statusBar());
        QVERIFY(bars().isEmpty()); // nothing while nothing runs
        QPointer<ProgressTask> task = center.begin("Working");
        QCOMPARE(bars().size(), 1);
        task->setRange(10);
        task->setValue(3);
        QCOMPARE(task->indicator()->label(), QStringLiteral("Working  30 %"));
        task->finish();
        QCOMPARE(task->indicator()->value(), 10); // shows 100 % for a moment
        QTRY_VERIFY(!task);
        QVERIFY(bars().isEmpty());

        QPointer<ProgressTask> failing = center.begin("Saving");
        failing->fail("Cannot write");
        QVERIFY(failing->indicator()->isFailed());
        failing->setValue(5); // ignored after the end
        QTest::qWait(ProgressTask::kFinishedHoldMs + 100);
        QVERIFY(failing); // a red bar stays longer
    }

    void indexingALargeFileShowsProgress()
    {
        QByteArray data;
        while (data.size() <= 3 * Document::kSynchronousIndexLimit)
            data += "a line of a large file, long enough to need background indexing\n";
        m_window->openFiles({test::writeFile(*m_dir, "large.log", data)});
        auto *view = m_window->currentEditor();
        if (!view->document()->isIndexing())
            QSKIP("indexing finished too fast to test this");
        QCOMPARE(bars().size(), 1);
        QVERIFY(bars().first()->label().startsWith("Indexing large.log"));
        QTRY_VERIFY_WITH_TIMEOUT(bars().isEmpty(), 30000); // gone after indexing
    }

    void savingALargeFileShowsProgress()
    {
        const qint64 size = 20 * 1024 * 1024;
        const QString path = test::writeFile(*m_dir, "big.txt", QByteArray(size, 'x'));
        m_window->openFiles({path});
        auto *view = m_window->currentEditor();
        QTRY_VERIFY_WITH_TIMEOUT(!view->document()->isIndexing(), 30000);
        QTRY_VERIFY(bars().isEmpty());
        view->document()->insert(0, "y");

        QAction *save = nullptr;
        for (QAction *action : m_window->findChildren<QAction *>()) {
            if (action->shortcut() == QKeySequence(QKeySequence::Save))
                save = action;
        }
        QVERIFY(save);
        QStringList seen;
        QTimer probe;
        connect(&probe, &QTimer::timeout, this, [&] {
            for (ProgressIndicator *bar : bars())
                seen << bar->label();
        });
        probe.start(1);
        save->trigger();
        QTRY_VERIFY(!seen.isEmpty());
        QVERIFY(seen.first().startsWith("Saving big.txt"));
        QTRY_VERIFY(bars().isEmpty());
        QCOMPARE(QFileInfo(path).size(), size + 1);
    }

    void findInFilesShowsABusyBar()
    {
        for (int i = 0; i < 30; ++i)
            test::writeFile(*m_dir, QStringLiteral("f%1.txt").arg(i), "needle\n");
        m_window->search()->showFindInFiles();
        FindDialog *dialog = m_window->search()->dialog();
        dialog->setSearchText("needle");
        dialog->findChild<QComboBox *>("directory")->setCurrentText(m_dir->path());
        dialog->findChild<QComboBox *>("filters")->setCurrentText("*.txt");
        QSignalSpy finished(m_window->findChild<SearchJob *>(), &SearchJob::finished);
        dialog->findChild<QPushButton *>("findInFiles")->click();
        QCOMPARE(bars().size(), 1);
        QVERIFY(bars().first()->isBusy());
        QVERIFY(finished.wait(5000));
        QTRY_VERIFY(bars().isEmpty());
    }

    // Writes a picture to $WPLUS_SCREENSHOT (for looking at it by hand).
    void screenshot()
    {
        const QString target = qEnvironmentVariable("WPLUS_SCREENSHOT");
        if (target.isEmpty())
            QSKIP("WPLUS_SCREENSHOT is not set");
        QWidget panel;
        auto *layout = new QVBoxLayout(&panel);
        const auto add = [&](const QString &text, qint64 total, qint64 value, ProgressIndicator::Format format,
                             bool failed) {
            auto *bar = new ProgressIndicator(&panel);
            bar->setText(text);
            bar->setRange(total);
            bar->setValue(value);
            bar->setFormat(format);
            if (failed)
                bar->setFailed("error");
            bar->setFixedWidth(300);
            layout->addWidget(bar);
        };
        add("Indexing huge.log", 100, 42, ProgressIndicator::Format::Percent, false);
        add("Saving big.json", 5120, 3900, ProgressIndicator::Format::Count, false);
        add("Searching in files", 0, 137, ProgressIndicator::Format::Count, false);
        add("Saving big.json", 100, 60, ProgressIndicator::Format::None, true);
        panel.resize(330, 140);
        QTest::qWait(300); // let the busy band move a bit
        QVERIFY(panel.grab().save(target));
    }
};

QTEST_MAIN(TestProgress)
#include "tst_progress.moc"
