#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/PreferencesDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QLineEdit>
#include <QSettings>
#include <QSpinBox>
#include <QDoubleSpinBox>
#include <QFontComboBox>
#include <QTreeWidget>
#include <QLabel>
#include <QListWidget>
#include <QtTest>

using namespace wplus;

namespace {

class CountingPage : public PreferencesPage
{
public:
    void load(const AppSettingsValues &) override { ++loads; }
    void store(AppSettingsValues &values) const override { values.editor.tabWidth = 3; }
    int loads = 0;
};

} // namespace

class TestPreferences : public QObject
{
    Q_OBJECT

    QTemporaryDir m_dir;
    int m_files = 0;
    std::unique_ptr<AppSettings> m_settings;

    template <typename T>
    static T *control(QDialog &dialog, const char *name)
    {
        T *widget = dialog.findChild<T *>(QString::fromLatin1(name));
        if (!widget)
            qFatal("control %s not found", name);
        return widget;
    }

private slots:
    void init()
    {
        const QString path = m_dir.filePath(QStringLiteral("settings%1.ini").arg(m_files++));
        m_settings = std::make_unique<AppSettings>(std::make_unique<QSettings>(path, QSettings::IniFormat));
    }

    void categoriesInTheRequestedOrder()
    {
        PreferencesDialog dialog(m_settings.get());
        addDefaultPreferencesPages(dialog);
        QStringList categories;
        for (int i = 0; i < dialog.categoryTree()->topLevelItemCount(); ++i)
            categories << dialog.categoryTree()->topLevelItem(i)->text(0);
        QCOMPARE(categories, (QStringList{"General", "Profiles", "New Documents", "Session", "File Associations", "Toolbar", "Appearance",
                                          "Plugins", "Formatting", "View", "Search", "Projects", "Notes and Markers", "Git", "Spelling", "Print", "API", "Network", "Performance"})); // top level
        // View has the text editor, the hex view and the graphic view below it.
        QTreeWidgetItem *view = dialog.categoryTree()->topLevelItem(9);
        QCOMPARE(view->childCount(), 3);
        QCOMPARE(view->child(0)->text(0), QStringLiteral("Text Editor"));
        QCOMPARE(view->child(1)->text(0), QStringLiteral("Hex View"));
        QCOMPARE(view->child(2)->text(0), QStringLiteral("Graphic View"));
    }

    // a document type's own settings, only what differs, kept after a restart.
    void documentTypes()
    {
        {
            PreferencesDialog dialog(m_settings.get());
            addDefaultPreferencesPages(dialog);
            auto *types = control<QListWidget>(dialog, "documentTypes");
            QCOMPARE(types->item(0)->data(Qt::UserRole).toString(), QStringLiteral("text")); // without a window: plain text only
            types->setCurrentRow(0);
            auto *wrap = control<QComboBox>(dialog, "typeWrapMode");
            wrap->setCurrentIndex(wrap->findData(QStringLiteral("page")));
            control<QSpinBox>(dialog, "typeTabWidth")->setValue(2);
            auto *whitespace = control<QComboBox>(dialog, "type_showWhitespace");
            whitespace->setCurrentIndex(1); // on
            dialog.apply();
        }
        const QVariantMap text = m_settings->values().documentTypes.value("text");
        QCOMPARE(text.value("wrapMode").toString(), QStringLiteral("page"));
        QCOMPARE(text.value("tabWidth").toInt(), 2);
        QCOMPARE(text.value("showWhitespace").toBool(), true);
        QCOMPARE(text.size(), 3); // only what differs
        const EditorSettings e = AppSettings::editorSettingsFor(m_settings->values(), "text");
        QCOMPARE(e.wrapMode, WrapMode::PageWidth);
        QCOMPARE(e.tabWidth, 2);
        QVERIFY(e.showWhitespace);
        QCOMPARE(AppSettings::editorSettingsFor(m_settings->values(), "json").tabWidth, m_settings->values().editor.tabWidth);
        // Read again from the file.
        AppSettings again(std::make_unique<QSettings>(m_settings->storage().fileName(), QSettings::IniFormat));
        QCOMPARE(AppSettings::editorSettingsFor(again.values(), "text").wrapMode, WrapMode::PageWidth);
        QCOMPARE(AppSettings::editorSettingsFor(again.values(), "text").tabWidth, 2);
    }

    // Formatting > Editor Behavior, each switch also per document type.
    void editorBehavior()
    {
        {
            PreferencesDialog dialog(m_settings.get());
            addDefaultPreferencesPages(dialog);
            auto *quotes = control<QCheckBox>(dialog, "closeQuotes");
            QVERIFY(quotes->isChecked()); // on by default
            quotes->setChecked(false);
            control<QCheckBox>(dialog, "smartHome")->setChecked(false);
            control<QListWidget>(dialog, "documentTypes")->setCurrentRow(0);
            control<QComboBox>(dialog, "type_addCommas")->setCurrentIndex(2); // off for plain text
            dialog.apply();
        }
        QVERIFY(!m_settings->values().editor.closeQuotes);
        QVERIFY(!m_settings->values().editor.smartHome);
        QVERIFY(m_settings->values().editor.closeBrackets);
        QVERIFY(!AppSettings::editorSettingsFor(m_settings->values(), "text").addCommas);
        QVERIFY(AppSettings::editorSettingsFor(m_settings->values(), "json").addCommas);
        QCOMPARE(AppSettings::documentTypeKeyOf(&EditorSettings::addCommas), QStringLiteral("addCommas"));
        AppSettings again(std::make_unique<QSettings>(m_settings->storage().fileName(), QSettings::IniFormat));
        QVERIFY(!again.values().editor.closeQuotes);
        QVERIFY(!AppSettings::editorSettingsFor(again.values(), "text").addCommas);
    }

    // the large-file mode and the read-only limit on the Performance page.
    void performance()
    {
        {
            PreferencesDialog dialog(m_settings.get());
            addDefaultPreferencesPages(dialog);
            QCOMPARE(control<QSpinBox>(dialog, "largeFileLimitMb")->value(), 8); // the default
            control<QSpinBox>(dialog, "largeFileLimitMb")->setValue(32);
            control<QCheckBox>(dialog, "largeFileNoSpelling")->setChecked(false);
            control<QSpinBox>(dialog, "readOnlyLimitMb")->setValue(100); // moved here from General
            dialog.apply();
        }
        const LargeFileMode &large = m_settings->values().editor.largeFile;
        QCOMPARE(large.limitBytes, qint64(32) * 1024 * 1024);
        QVERIFY(!large.noSpelling);
        QVERIFY(large.noStructure);
        QCOMPARE(m_settings->values().readOnlyLimitMb, 100);
        AppSettings again(std::make_unique<QSettings>(m_settings->storage().fileName(), QSettings::IniFormat));
        QCOMPARE(again.values().editor.largeFile, large);
    }

    // Explanations use the theme's placeholder color: readable in dark themes too (they
    // were nearly black there, bug 2026-11-12).
    void notesAreReadableInDarkThemes()
    {
        PreferencesDialog dialog(m_settings.get());
        addDefaultPreferencesPages(dialog);
        int notes = 0;
        for (const QLabel *label : dialog.findChildren<QLabel *>()) {
            QVERIFY2(!label->styleSheet().contains("palette(mid)"), qPrintable(label->text()));
            notes += label->foregroundRole() == QPalette::PlaceholderText;
        }
        QVERIFY(notes > 3);
    }

    void controlsShowTheCurrentSettings()
    {
        AppSettingsValues values = m_settings->values();
        values.editor.showMinimap = false;
        values.editor.tabWidth = 7;
        m_settings->setValues(values);

        PreferencesDialog dialog(m_settings.get());
        addDefaultPreferencesPages(dialog);
        QVERIFY(!control<QCheckBox>(dialog, "showMinimap")->isChecked());
        QCOMPARE(control<QSpinBox>(dialog, "tabWidth")->value(), 7);
    }

    void applyWritesAllPages()
    {
        PreferencesDialog dialog(m_settings.get());
        addDefaultPreferencesPages(dialog);
        control<QCheckBox>(dialog, "showMinimap")->setChecked(false);
        control<QCheckBox>(dialog, "showControlCharacters")->setChecked(false);
        auto *wrap = control<QComboBox>(dialog, "wrapMode");
        wrap->setCurrentIndex(wrap->findData(int(WrapMode::PageWidth)));
        control<QSpinBox>(dialog, "tabWidth")->setValue(8);
        auto *theme = control<QComboBox>(dialog, "iconTheme");
        theme->setCurrentIndex(theme->findData(QStringLiteral("tango")));
        auto *tab = control<QComboBox>(dialog, "tabInserts");
        tab->setCurrentIndex(tab->findData(int(TabInserts::Spaces)));
        for (const char *name : {"autoCompletion", "ghostText", "highlightBlock", "linkUrls", "caretBlinking"})
            control<QCheckBox>(dialog, name)->setChecked(false);
        control<QCheckBox>(dialog, "clickableLinks")->setChecked(false);
        QVERIFY(!control<QCheckBox>(dialog, "linkUrls")->isEnabled()); // depends on clickable links
        control<QSpinBox>(dialog, "caretWidth")->setValue(1);
        // General > Session, Search, Hex View
        control<QSpinBox>(dialog, "backupDelaySeconds")->setValue(30);
        control<QSpinBox>(dialog, "recentFilesCount")->setValue(0);
        control<QCheckBox>(dialog, "rememberSearchOptions")->setChecked(false);
        QVERIFY(control<QCheckBox>(dialog, "searchMatchCase")->isEnabled()); // only without "remember"
        control<QCheckBox>(dialog, "searchMatchCase")->setChecked(true);
        auto *seed = control<QComboBox>(dialog, "searchSeed");
        seed->setCurrentIndex(seed->findData(int(AppSettingsValues::SearchSeed::Nothing)));
        control<QLineEdit>(dialog, "searchSkipFolders")->setText(QStringLiteral(" .git; out "));
        control<QCheckBox>(dialog, "hexStartInOverwrite")->setChecked(false);
        auto *order = control<QComboBox>(dialog, "inspectorByteOrder");
        order->setCurrentIndex(order->findData(2));
        QVERIFY(!control<QFontComboBox>(dialog, "hexFontFamily")->isEnabled()); // the editor's font until switched on
        control<QCheckBox>(dialog, "hexOwnFont")->setChecked(true);
        control<QDoubleSpinBox>(dialog, "hexFontPointSize")->setValue(8);
        control<QSpinBox>(dialog, "zoomPercent")->setValue(120);

        dialog.apply();
        const AppSettingsValues &values = m_settings->values();
        QVERIFY(!values.editor.showMinimap);
        QVERIFY(!values.editor.showControlCharacters);
        QCOMPARE(values.editor.wrapMode, WrapMode::PageWidth);
        QCOMPARE(values.editor.tabWidth, 8);
        QCOMPARE(values.iconTheme, QStringLiteral("tango"));
        QCOMPARE(values.editor.tabInserts, TabInserts::Spaces);
        QVERIFY(!values.editor.autoCompletion && !values.editor.ghostText && !values.editor.highlightBlock);
        QVERIFY(!values.editor.clickableLinks && !values.editor.linkUrls && !values.editor.caretBlinking);
        QCOMPARE(values.editor.caretWidth, 1);
        QCOMPARE(values.backupDelaySeconds, 30);
        QCOMPARE(values.recentFilesCount, 0);
        QVERIFY(!values.rememberSearchOptions && values.searchMatchCase);
        QCOMPARE(values.searchSeed, AppSettingsValues::SearchSeed::Nothing);
        QCOMPARE(values.searchSkipFolders, QStringLiteral(".git; out"));
        QVERIFY(!values.editor.hex.startInOverwrite);
        QCOMPARE(values.inspectorByteOrder, 2);
        QVERIFY(values.editor.hex.ownFont);
        QCOMPARE(values.editor.hex.fontPointSize, 8.0);
        QVERIFY(!values.editor.hex.fontFamily.isEmpty());
        QCOMPARE(values.zoomPercent, 120);
    }

    void cancelLeavesTheSettingsAlone()
    {
        const AppSettingsValues before = m_settings->values();
        PreferencesDialog dialog(m_settings.get());
        addDefaultPreferencesPages(dialog);
        control<QCheckBox>(dialog, "showMinimap")->setChecked(false);
        dialog.reject();
        QCOMPARE(m_settings->values(), before);
    }

    void pagesCanBeAddedUnderAnyCategory()
    {
        PreferencesDialog dialog(m_settings.get());
        addDefaultPreferencesPages(dialog);
        auto *page = new CountingPage;
        dialog.addPage({"View", "Extra"}, page);
        QCOMPARE(page->loads, 1);

        QTreeWidgetItem *view = dialog.categoryTree()->findItems("View", Qt::MatchExactly).value(0);
        QVERIFY(view);
        QCOMPARE(view->childCount(), 4); // "Text Editor", "Hex View", "Graphic View" and the new one
        QCOMPARE(view->child(1)->text(0), QStringLiteral("Hex View"));
        QCOMPARE(view->child(3)->text(0), QStringLiteral("Extra"));

        dialog.apply();
        QCOMPARE(m_settings->values().editor.tabWidth, 3);
    }
};

QTEST_MAIN(TestPreferences)
#include "tst_preferences.moc"
