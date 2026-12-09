// The settings pages of the built-in format plugins: JSON, XML/HTML, YAML, INI, the
// programming languages and the binary formats.

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/MainWindow.h"
#include "app/PluginManager.h"
#include "editor/FormatRegistry.h"
#include "plugins/IniPlugin.h"
#include "plugins/JsonPlugin.h"
#include "plugins/XmlPlugin.h"
#include "plugins/YamlPlugin.h"
#include "plugins/binary/BinaryFormats.h"
#include "plugins/languages/LanguagesPlugin.h"

#include <QCheckBox>
#include <QComboBox>
#include <QListWidget>
#include <QSettings>
#include <QSpinBox>
#include <QtTest>

using namespace wplus;

namespace {

QStringList messages(const FormatPlugin &format, const QByteArray &text, bool warningsOnly = false)
{
    const std::atomic_bool cancelled = false;
    QStringList out;
    for (const SyntaxError &error : format.analyze(text, cancelled).errors)
        if (!warningsOnly || error.severity == SyntaxError::Severity::Warning)
            out << error.message;
    return out;
}

template <typename T>
T *child(PluginSettingsPage *page, const char *name)
{
    T *widget = page->widget()->findChild<T *>(QString::fromLatin1(name));
    if (!widget)
        qFatal("%s not found", name);
    return widget;
}

} // namespace

class TestPluginSettings : public QObject
{
    Q_OBJECT

    QTemporaryDir m_dir;

    template <typename T>
    T *plugin(MainWindow &window, const QString &id)
    {
        for (Plugin *plugin : window.plugins()->activePlugins())
            if (plugin->id() == id)
                return dynamic_cast<T *>(plugin);
        return nullptr;
    }

private slots:
    void json()
    {
        JsonPlugin plugin;
        JsonFormat &format = plugin.format();
        QCOMPARE(messages(format, "{\"a\": 1, // note\n\"b\": [1, 2,]}").size(), 2); // strict by default
        QCOMPARE(messages(format, "{\"a\": 1, \"a\": 2}", true), QStringList{"The key \"a\" is used twice in this object"});
        QCOMPARE(messages(format, "{\"a\": {\"x\": 1}, \"b\": {\"x\": 1}}").size(), 0); // other objects

        std::unique_ptr<PluginSettingsPage> page(plugin.createSettingsPage(nullptr));
        child<QCheckBox>(page.get(), "jsonAllowComments")->setChecked(true);
        child<QCheckBox>(page.get(), "jsonAllowTrailingCommas")->setChecked(true);
        child<QCheckBox>(page.get(), "jsonWarnDuplicateKeys")->setChecked(false);
        page->apply();
        QCOMPARE(messages(format, "{\"a\": 1, // note\n\"b\": [1, 2,], /* c */ \"a\": 3}"), QStringList());
        QVERIFY(messages(format, "{\"a\": 1 \"b\": 2}").size() == 1); // other errors stay
    }

    void xmlAndHtml()
    {
        XmlPlugin plugin;
        const QByteArray html = "<ul id=\"menu\"><li>one<li>two</ul><p id=\"menu\">x";
        QCOMPARE(messages(plugin.html(), html), QStringList{"The id \"menu\" is used twice in the document"});
        QCOMPARE(messages(plugin.xml(), "<a><b id=\"x\"/><c id=\"x\"/></a>", true).size(), 1);

        std::unique_ptr<PluginSettingsPage> page(plugin.createSettingsPage(nullptr));
        child<QCheckBox>(page.get(), "xmlStrictHtml")->setChecked(true);
        child<QCheckBox>(page.get(), "xmlWarnDuplicateIds")->setChecked(false);
        page->apply();
        const QStringList strict = messages(plugin.html(), html);
        QVERIFY2(strict.contains("</li> is missing"), qPrintable(strict.join('|')));
        QVERIFY(!strict.join('|').contains("used twice"));
        QCOMPARE(messages(plugin.html(), "<br><img src=\"a\"><p>x</p>"), QStringList()); // void elements stay fine
    }

    void yaml()
    {
        YamlPlugin plugin;
        QCOMPARE(plugin.format().defaultIndentUnit(), QByteArray("  "));
        QCOMPARE(messages(plugin.format(), "a: 1\na: 2\n").size(), 1);
        std::unique_ptr<PluginSettingsPage> page(plugin.createSettingsPage(nullptr));
        child<QSpinBox>(page.get(), "yamlIndentWidth")->setValue(4);
        child<QCheckBox>(page.get(), "yamlWarnDuplicateKeys")->setChecked(false);
        page->apply();
        QCOMPARE(plugin.format().defaultIndentUnit(), QByteArray("    "));
        QCOMPARE(messages(plugin.format(), "a: 1\na: 2\n"), QStringList());
        TypingContext context;
        context.before = "key:";
        context.lineEnding = "\n";
        const auto enter = plugin.format().newline(context);
        QVERIFY(enter);
        QCOMPARE(enter->text, QByteArray("\n    "));
    }

    void ini()
    {
        IniPlugin plugin;
        const QByteArray text = "[a]\nk = 1 # note\n# comment\n[a]\nk = 2\nk = 3\n";
        QStringList found = messages(plugin.format(), text);
        QCOMPARE(found.size(), 2); // the section twice, k twice in the second
        QVERIFY(found.contains("The section [a] appears twice"));

        std::unique_ptr<PluginSettingsPage> page(plugin.createSettingsPage(nullptr));
        auto *comments = child<QComboBox>(page.get(), "iniComments");
        comments->setCurrentIndex(comments->findData(int(IniFormat::Comments::Semicolon)));
        child<QCheckBox>(page.get(), "iniReportDuplicates")->setChecked(false);
        page->apply();
        found = messages(plugin.format(), text);
        QCOMPARE(found, QStringList{"Expected key = value"}); // "# comment" is no comment now
        plugin.setOptions({IniFormat::Comments::Both, true}); // the options are global: back
    }

    // Languages and binary formats switched off are not recognized; kept after a restart.
    void languagesAndBinaryFormats()
    {
        AppSettings settings(std::make_unique<QSettings>(m_dir.filePath("settings.ini"), QSettings::IniFormat));
        {
            MainWindow window(&settings);
            auto *languages = plugin<languages::LanguagesPlugin>(window, "org.wplus.languages");
            auto *binary = plugin<binary::BinaryFormatsPlugin>(window, "org.wplus.binaryformats");
            QVERIFY(languages && binary);
            const FormatPlugin *go = window.formats()->formatFor("main.go", "package main\n");
            QVERIFY(go && go->formatId() == "go");
            QVERIFY(window.formats()->binaryFormatFor("a.png", "\x89PNG\r\n\x1a\n"));

            std::unique_ptr<PluginSettingsPage> page(languages->createSettingsPage(nullptr));
            auto *list = child<QListWidget>(page.get(), "pluginEntries");
            QVERIFY(list->count() > 10);
            for (int i = 0; i < list->count(); ++i)
                if (list->item(i)->data(Qt::UserRole).toString() == "go")
                    list->item(i)->setCheckState(Qt::Unchecked);
            page->apply();
            const FormatPlugin *after = window.formats()->formatFor("main.go", "package main\n");
            QVERIFY(!after || after->formatId() != "go");
            QCOMPARE(languages->disabled(), QStringList{"go"});

            binary->setDisabled({"png"});
            const BinaryFormat *png = window.formats()->binaryFormatFor("a.png", "\x89PNG\r\n\x1a\n");
            QVERIFY(!png || png->formatId() != "png");
            QVERIFY(window.formats()->binaryFormatFor("a.jpg", "\xff\xd8\xff\xe0"));
        }
        MainWindow again(&settings);
        const FormatPlugin *go = again.formats()->formatFor("main.go", "package main\n");
        QVERIFY(!go || go->formatId() != "go");
        const BinaryFormat *png = again.formats()->binaryFormatFor("a.png", "\x89PNG\r\n\x1a\n");
        QVERIFY(!png || png->formatId() != "png");
        auto *languages = plugin<languages::LanguagesPlugin>(again, "org.wplus.languages");
        languages->setDisabled({});
        QCOMPARE(again.formats()->formatFor("main.go", "package main\n")->formatId(), QStringLiteral("go"));
    }
};

QTEST_MAIN(TestPluginSettings)
#include "tst_pluginsettings.moc"
