#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/MainWindow.h"
#include "app/ThemedIcons.h"
#include "editor/EditorView.h"

#include <QAction>
#include <QDropEvent>
#include <QMimeData>
#include <QTabWidget>
#include <QMenuBar>
#include <QSettings>
#include <QtTest>

using namespace wplus;

class TestMainWindow : public QObject
{
    Q_OBJECT

    QTemporaryDir m_dir;
    int m_files = 0;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;

    QAction *action(const char *name) const
    {
        auto *found = m_window->findChild<QAction *>(QString::fromLatin1(name));
        if (!found)
            qFatal("action %s not found", name);
        return found;
    }
    EditorView *view() const { return m_window->findChild<EditorView *>(); }

private slots:
    void init()
    {
        const QString path = m_dir.filePath(QStringLiteral("settings%1.ini").arg(m_files++));
        m_settings = std::make_unique<AppSettings>(std::make_unique<QSettings>(path, QSettings::IniFormat));
        m_window = std::make_unique<MainWindow>(m_settings.get());
        m_window->newDocument();
    }
    void cleanup() { m_window.reset(); }

    void droppedFilesOpenInTabs()
    {
        const QString a = test::writeFile(m_dir, "dropped-a.txt", "a\n");
        const QString b = test::writeFile(m_dir, "dropped-b.json", "{}\n");
        QMimeData data;
        data.setUrls({QUrl::fromLocalFile(a), QUrl::fromLocalFile(b), QUrl::fromLocalFile(m_dir.path()),
                      QUrl(QStringLiteral("https://example.org/x.txt"))});
        const int before = m_window->documentCount();

        QDragEnterEvent enter(QPoint(50, 50), Qt::CopyAction, &data, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(m_window.get(), &enter);
        QVERIFY(enter.isAccepted());
        QDropEvent drop(QPointF(50, 50), Qt::CopyAction, &data, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(m_window.get(), &drop);
        QVERIFY(drop.isAccepted());
        QCOMPARE(m_window->documentCount(), before + 2); // the folder and the web link are skipped
        auto *tabs = m_window->findChild<QTabWidget *>();
        QVERIFY(tabs->tabText(tabs->currentIndex()).startsWith("dropped-b.json"));

        // Dropping the same files again only selects their tabs.
        QDropEvent again(QPointF(50, 50), Qt::CopyAction, &data, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(m_window.get(), &again);
        QCOMPARE(m_window->documentCount(), before + 2);

        // Over an editor the files reach the window: the editor takes dragged text only, and
        // Qt passes what it ignores on to the window.
        QVERIFY(m_window->acceptDrops());
        QDragEnterEvent overEditor(QPoint(50, 50), Qt::CopyAction, &data, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(view()->viewport(), &overEditor);
        QVERIFY(overEditor.isAccepted()); // by the window
        QCOMPARE(m_window->documentCount(), before + 2);

        QMimeData text;
        text.setText("just text");
        QDragEnterEvent textEnter(QPoint(50, 50), Qt::CopyAction, &text, Qt::LeftButton, Qt::NoModifier);
        textEnter.ignore();
        QApplication::sendEvent(m_window.get(), &textEnter);
        QVERIFY(!textEnter.isAccepted()); // no files: not taken
    }

    void quickToggleChangesTheSettingAndTheEditor()
    {
        QVERIFY(m_settings->values().editor.showMinimap);
        action("toggleMinimap")->trigger();
        QVERIFY(!m_settings->values().editor.showMinimap);
        QVERIFY(!view()->settings().showMinimap);
    }

    void settingsChangesUpdateTheQuickToggles()
    {
        AppSettingsValues values = m_settings->values();
        values.editor.showLineNumbers = false;
        m_settings->setValues(values);
        QVERIFY(!action("toggleLineNumbers")->isChecked());
        QVERIFY(!view()->settings().showLineNumbers);
    }

    void zoomAppliesToTheEditors()
    {
        AppSettingsValues values = m_settings->values();
        values.zoomPercent = 150;
        m_settings->setValues(values);
        QCOMPARE(view()->zoomPercent(), 150);
    }

    void iconThemeComesFromTheSettings()
    {
        QCOMPARE(QIcon::themeName(), QStringLiteral("fugue"));
        QVERIFY(QIcon::hasThemeIcon(QStringLiteral("document-new")));
        AppSettingsValues values = m_settings->values();
        values.iconTheme = QStringLiteral("tango");
        m_settings->setValues(values);
        QCOMPARE(QIcon::themeName(), QStringLiteral("tango"));
        QVERIFY(QIcon::hasThemeIcon(QStringLiteral("zoom-in")));
    }

    void iconThemeIsNotInTheMenus()
    {
        // It belongs to the preferences (Appearance), not to the View menu.
        for (QAction *menu : m_window->menuBar()->actions()) {
            for (QAction *entry : menu->menu()->actions())
                QVERIFY2(!entry->text().contains(QStringLiteral("Icon")), qPrintable(entry->text()));
        }
    }

    // File > Recent Files: opened and saved files, most recent first, limited by the preferences.
    void recentFiles()
    {
        AppSettingsValues values = m_settings->values();
        values.recentFilesCount = 2;
        m_settings->setValues(values);
        const QString a = test::writeFile(m_dir, "a.txt", "a");
        const QString b = test::writeFile(m_dir, "b.txt", "b");
        const QString c = test::writeFile(m_dir, "c.txt", "c");
        m_window->openFiles({a, b, c});
        QStringList recent = m_window->recentFiles();
        QCOMPARE(recent.size(), 2);
        QVERIFY(QFileInfo(recent[0]) == QFileInfo(c) && QFileInfo(recent[1]) == QFileInfo(b));
        m_window->openFiles({a}); // already open: moves to the top
        QVERIFY(QFileInfo(m_window->recentFiles().first()) == QFileInfo(a));
        auto *menu = m_window->findChild<QMenu *>("recentFilesMenu");
        emit menu->aboutToShow();
        int entries = 0;
        for (QAction *action : menu->actions())
            entries += action->objectName() == QLatin1String("recentFile");
        QCOMPARE(entries, 2);
        m_window->findChild<QAction *>("clearRecentFiles")->trigger();
        QVERIFY(m_window->recentFiles().isEmpty());
        values.recentFilesCount = 0; // no list: no menu
        m_settings->setValues(values);
        QVERIFY(!menu->menuAction()->isVisible());
        m_window->openFiles({b});
        QVERIFY(m_window->recentFiles().isEmpty());
    }

    void theProgramIconHasAllSizes()
    {
        // resources/app (tools/icons/make_app_icon.py); main() gives it to every window and dialog.
        const QIcon icon = applicationIcon();
        QVERIFY(!icon.isNull());
        const QList<QSize> sizes = icon.availableSizes();
        QVERIFY(sizes.contains(QSize(16, 16)));
        QVERIFY(sizes.contains(QSize(32, 32)));
        QVERIFY(sizes.contains(QSize(256, 256)));
        const QImage large = icon.pixmap(QSize(256, 256)).toImage();
        QCOMPARE(large.size(), QSize(256, 256));
        QVERIFY(large.hasAlphaChannel());
    }
};

QTEST_MAIN(TestMainWindow)
#include "tst_mainwindow.moc"
