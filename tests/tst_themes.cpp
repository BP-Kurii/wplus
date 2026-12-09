// Themes: colors by key and as JSON, the built-in and the user's themes, the window
// applying them, and Preferences > Appearance > Themes.

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/DocumentPage.h"
#include "app/MainWindow.h"
#include "app/PreferencesDialog.h"
#include "app/Themes.h"
#include "editor/EditorView.h"
#include "editor/HexView.h"

#include <QFile>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QtTest>

using namespace wplus;

class TestThemes : public QObject
{
    Q_OBJECT

private slots:
    void colorsByKey()
    {
        EditorTheme theme;
        QStringList keys;
        theme.forEachColor([&](const QString &key, const QColor &) { keys << key; });
        QVERIFY(keys.size() > 90);
        QCOMPARE(keys.size(), QSet<QString>(keys.begin(), keys.end()).size()); // unique
        QVERIFY(keys.contains("background") && keys.contains("highlight5") && keys.contains("binaryField8"));
        QVERIFY(theme.setColor(QStringLiteral("string"), QColor(1, 2, 3)));
        QCOMPARE(theme.string, QColor(1, 2, 3));
        QVERIFY(!theme.setColor(QStringLiteral("nonsense"), Qt::red));

        // JSON holds only what differs from the base; reading it back gives the same colors.
        const QJsonObject json = theme.toJson(EditorTheme::light());
        QCOMPARE(json.size(), 1);
        QCOMPARE(json.value("string").toString(), QStringLiteral("#010203"));
        const EditorTheme back = EditorTheme::fromJson(json, EditorTheme::light());
        QCOMPARE(back.string, QColor(1, 2, 3));
        QCOMPARE(back.background, EditorTheme::light().background);
        // The dark theme differs in every color that matters for reading.
        const EditorTheme dark = EditorTheme::dark();
        QVERIFY(dark.background.lightness() < 60 && dark.text.lightness() > 180);
        QVERIFY(EditorTheme::light().background.lightness() > 200);
    }

    void userThemes()
    {
        QTemporaryDir dir;
        QCOMPARE(Themes::available(dir.path()).size(), 3); // system, light, dark
        EditorTheme colors = EditorTheme::dark();
        colors.background = QColor::fromRgb(0x101820);
        const QString id = Themes::save(dir.path(), {}, QStringLiteral("Night Blue!"), QStringLiteral("dark"), colors);
        QCOMPARE(id, QStringLiteral("user:Night Blue"));
        QVERIFY(QFile::exists(dir.filePath("themes/Night Blue.json")));
        const Themes::Theme loaded = Themes::load(dir.path(), id, false);
        QCOMPARE(loaded.name, QStringLiteral("Night Blue!"));
        QVERIFY(loaded.dark);
        QCOMPARE(loaded.colors.background, QColor::fromRgb(0x101820));
        QCOMPARE(loaded.colors.string, EditorTheme::dark().string); // from the base
        QCOMPARE(Themes::available(dir.path()).size(), 4);
        // "system" follows the system; unknown ids are light.
        QVERIFY(Themes::load(dir.path(), QStringLiteral("system"), true).dark);
        QVERIFY(!Themes::load(dir.path(), QStringLiteral("system"), false).dark);
        QVERIFY(!Themes::load(dir.path(), QStringLiteral("user:missing"), true).dark);
        QVERIFY(!Themes::remove(dir.path(), QStringLiteral("user:../x"))); // never outside the folder
        // Export and import make a new theme.
        QVERIFY(Themes::exportTo(dir.path(), id, dir.filePath("shared.json")));
        const QString copy = Themes::import(dir.path(), dir.filePath("shared.json"));
        QCOMPARE(copy, QStringLiteral("user:Night Blue 2"));
        QVERIFY(Themes::remove(dir.path(), id));
        QCOMPARE(Themes::available(dir.path()).size(), 4);
    }

    // The window gives every view the theme's colors, also the hex view.
    void theWindowAppliesTheTheme()
    {
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.theme = QStringLiteral("dark");
        settings.setValues(values);
        MainWindow window(&settings);
        window.openFiles({test::writeFile(dir, "a.txt", "text\n")});
        QCOMPARE(window.currentEditor()->theme().background, EditorTheme::dark().background);
        window.currentPage()->setMode(DocumentPage::Mode::Hex);
        QVERIFY(window.currentPage()->hex());
        QCOMPARE(window.currentPage()->hex()->theme().background, EditorTheme::dark().background);

        values.theme = QStringLiteral("light");
        settings.setValues(values);
        QCOMPARE(window.currentEditor()->theme().background, EditorTheme::light().background);
        QCOMPARE(window.currentPage()->hex()->theme().background, EditorTheme::light().background);
        // A view opened later gets it too.
        window.openFiles({test::writeFile(dir, "b.txt", "more\n")});
        QCOMPARE(window.currentEditor()->theme().background, EditorTheme::light().background);
    }

    // The window itself (menus, docks, dialogs) follows Dark and Light even where the platform
    // ignores a requested color scheme (Linux: COSMIC, the generic theme, offscreen).
    void theWindowPaletteFollowsTheTheme()
    {
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
        QSKIP("Windows and macOS switch the palette themselves; offscreen they do not, and w+ leaves it to them");
#endif
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.theme = QStringLiteral("dark");
        settings.setValues(values);
        const auto windowIsDark = [] { return QApplication::palette().color(QPalette::Window).lightnessF() < 0.5; };
        {
            MainWindow window(&settings);
            QVERIFY(windowIsDark());
            QVERIFY(QApplication::palette().color(QPalette::WindowText).lightnessF() > 0.5);
            values.theme = QStringLiteral("light");
            settings.setValues(values);
            QVERIFY(!windowIsDark());
            values.theme = QStringLiteral("dark");
            settings.setValues(values);
            QVERIFY(windowIsDark());
            values.theme = QStringLiteral("system"); // the platform's own palette again
            settings.setValues(values);
        }
        QVERIFY(!windowIsDark()); // offscreen is light
    }

    // Preferences > Appearance > Themes: a copy of Dark, one color changed, ticked, applied.
    void preferencesPage()
    {
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        MainWindow window(&settings);
        window.openFiles({test::writeFile(dir, "a.txt", "text\n")});
        PreferencesDialog dialog(&settings);
        addDefaultPreferencesPages(dialog, nullptr, window.menuBar());
        auto *list = dialog.findChild<QListWidget *>(QStringLiteral("themeList"));
        auto *colors = dialog.findChild<QTreeWidget *>(QStringLiteral("themeColors"));
        auto *name = dialog.findChild<QLineEdit *>(QStringLiteral("themeName"));
        QVERIFY(list && colors && name);
        QCOMPARE(list->count(), 3);
        QCOMPARE(list->item(0)->checkState(), Qt::Checked); // "system" by default
        QVERIFY(!(colors->topLevelItem(0)->child(0)->flags() & Qt::ItemIsEditable)); // built-in

        list->setCurrentRow(2); // Dark
        dialog.findChild<QPushButton *>(QStringLiteral("themeNew"))->click();
        QCOMPARE(list->count(), 4);
        QCOMPARE(list->currentRow(), 3);
        name->setText(QStringLiteral("Mine"));
        emit name->textEdited(QStringLiteral("Mine"));
        QTreeWidgetItem *background = nullptr;
        for (int g = 0; g < colors->topLevelItemCount(); ++g) {
            for (int c = 0; c < colors->topLevelItem(g)->childCount(); ++c) {
                if (colors->topLevelItem(g)->child(c)->data(0, Qt::UserRole).toString() == QLatin1String("background"))
                    background = colors->topLevelItem(g)->child(c);
            }
        }
        QVERIFY(background && (background->flags() & Qt::ItemIsEditable));
        background->setText(1, QStringLiteral("#123456"));
        list->item(3)->setCheckState(Qt::Checked);
        QCOMPARE(list->item(0)->checkState(), Qt::Unchecked); // only one in use
        dialog.apply();

        QCOMPARE(settings.values().theme, QStringLiteral("user:Mine"));
        const Themes::Theme saved = Themes::load(dir.path(), QStringLiteral("user:Mine"), false);
        QVERIFY(saved.dark);
        QCOMPARE(saved.colors.background, QColor::fromRgb(0x123456));
        QCOMPARE(window.currentEditor()->theme().background, QColor::fromRgb(0x123456));
    }
};

QTEST_MAIN(TestThemes)
#include "tst_themes.moc"
