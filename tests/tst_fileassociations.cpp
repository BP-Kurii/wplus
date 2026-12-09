// File associations: registered and removed again, never as the default program.
// Windows: below a test key of its own (never the real HKCU\Software\Classes); Linux: in
// temporary folders.
#include "TestUtil.h"
#include "app/FileAssociations.h"
#include "app/FileAssociationsUi.h"

#include <QCheckBox>
#include <QDir>
#include <QFileInfo>
#include <QPushButton>
#include <QSettings>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>

using namespace wplus;

class TestFileAssociations : public QObject
{
    Q_OBJECT

#ifdef Q_OS_WIN
    QString m_key; // HKEY_CURRENT_USER\Software\wplus-tests\<uuid>
    QString root() const { return m_key + QStringLiteral("\\Classes"); }
#else
    std::unique_ptr<QTemporaryDir> m_data;
    std::unique_ptr<QTemporaryDir> m_config;
#endif
    static constexpr auto kProgram = "C:/Program Files/w+/wplus.exe";

    FileAssociations target() const
    {
#ifdef Q_OS_WIN
        return FileAssociations(root(), QString::fromLatin1(kProgram));
#else
        return FileAssociations(m_data->path(), QStringLiteral("/opt/w plus/wplus"), m_config->path());
#endif
    }
    static AssociationOptions options(AssociationOptions::ContextMenu menu)
    {
        AssociationOptions o;
        o.extensions = {"txt", "json"};
        o.contextMenu = menu;
        o.openWith = true;
        o.menuText = QStringLiteral("Mit w+ bearbeiten");
        return o;
    }

private slots:
    void init()
    {
#ifdef Q_OS_WIN
        m_key = QStringLiteral("HKEY_CURRENT_USER\\Software\\wplus-tests\\") + QUuid::createUuid().toString(QUuid::WithoutBraces);
#else
        m_data = std::make_unique<QTemporaryDir>();
        m_config = std::make_unique<QTemporaryDir>();
#endif
    }
    void cleanup()
    {
#ifdef Q_OS_WIN
        QSettings tests(QStringLiteral("HKEY_CURRENT_USER\\Software\\wplus-tests"), QSettings::NativeFormat);
        tests.remove(m_key.section(QLatin1Char('\\'), -1));
        tests.sync();
        if (tests.childGroups().isEmpty())
            QSettings(QStringLiteral("HKEY_CURRENT_USER\\Software"), QSettings::NativeFormat).remove(QStringLiteral("wplus-tests"));
#endif
    }

    void extensionsAreParsed()
    {
        QCOMPARE(FileAssociations::parseExtensions(QStringLiteral("TXT; .json , *.md md bad/one")),
                 (QStringList{"txt", "json", "md"}));
        QVERIFY(FileAssociations::defaultExtensions().contains(QStringLiteral("json")));
        QCOMPARE(FileAssociations::mimeType(QStringLiteral("JSON")), QStringLiteral("application/json"));
    }

#ifdef Q_OS_WIN
    void registryEntriesNeverMakeTheDefaultProgram()
    {
        FileAssociations associations = target();
        QVERIFY(!associations.state().registered);
        QString error;
        QVERIFY2(associations.apply(options(AssociationOptions::ContextMenu::Types), &error), qPrintable(error));
        QSettings classes(root(), QSettings::NativeFormat);
        // "Open with" and the context menu for the two types ...
        QVERIFY(classes.contains(QStringLiteral(".txt/OpenWithProgids/wplus.document")));
        const QString command = classes.value(QStringLiteral("SystemFileAssociations/.json/shell/wplus.edit/command/Default")).toString();
        QCOMPARE(command, QStringLiteral("\"C:\\Program Files\\w+\\wplus.exe\" \"%1\""));
        QCOMPARE(classes.value(QStringLiteral("SystemFileAssociations/.json/shell/wplus.edit/Default")).toString(),
                 QStringLiteral("Mit w+ bearbeiten"));
        QVERIFY(classes.contains(QStringLiteral("Applications/wplus.exe/shell/open/command/Default")));
        // ... but never the default program of an extension.
        QVERIFY(!classes.contains(QStringLiteral(".txt/Default")));
        QVERIFY(!classes.contains(QStringLiteral(".json/Default")));
        QVERIFY(!classes.contains(QStringLiteral("*/shell/wplus.edit/Default")));

        AssociationState state = associations.state();
        QVERIFY(state.registered);
        QCOMPARE(state.program, QStringLiteral("C:\\Program Files\\w+\\wplus.exe"));
        QCOMPARE(state.options.extensions, (QStringList{"txt", "json"}));
        QCOMPARE(state.options.contextMenu, AssociationOptions::ContextMenu::Types);

        // All files: the menu moves from the types to "*".
        QVERIFY(associations.apply(options(AssociationOptions::ContextMenu::AllFiles), &error));
        classes.sync();
        QVERIFY(classes.contains(QStringLiteral("*/shell/wplus.edit/command/Default")));
        QVERIFY(!classes.contains(QStringLiteral("SystemFileAssociations/.json/shell/wplus.edit/command/Default")));
        QCOMPARE(associations.state().options.contextMenu, AssociationOptions::ContextMenu::AllFiles);

        // One click removes everything.
        QVERIFY(associations.remove(&error));
        classes.sync();
        QVERIFY(!associations.state().registered);
        QVERIFY(!classes.contains(QStringLiteral("*/shell/wplus.edit/command/Default")));
        QVERIFY(!classes.contains(QStringLiteral(".txt/OpenWithProgids/wplus.document")));
        QVERIFY(!classes.contains(QStringLiteral("Applications/wplus.exe/shell/open/command/Default")));
    }

    void elevatedHelperGetsTheOptions()
    {
        const QStringList arguments = FileAssociations::elevatedArguments(options(AssociationOptions::ContextMenu::Types), false);
        QVERIFY(arguments.contains(QStringLiteral("--all-users")));
        QVERIFY(arguments.contains(QStringLiteral("--extensions=txt,json")));
        QVERIFY(arguments.contains(QStringLiteral("--context-menu=types")));
        QVERIFY(arguments.contains(QStringLiteral("--menu-text=Mit w+ bearbeiten")));
        QCOMPARE(FileAssociations::elevatedArguments({}, true).at(1), QStringLiteral("remove"));
    }
#else
    void desktopFilesAndContextMenus()
    {
        // Entries of other programs must survive.
        QDir(m_config->path()).mkpath(QStringLiteral("Thunar"));
        QDir(m_config->path()).mkpath(QStringLiteral("cosmic/com.system76.CosmicFiles/v1"));
        test::writeFile(*m_config, "Thunar/uca.xml",
                        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<actions>\n<action><name>Mine</name>"
                        "<unique-id>mine-1</unique-id><command>x %f</command></action>\n</actions>\n");
        test::writeFile(*m_config, "cosmic/com.system76.CosmicFiles/v1/context_actions",
                        "[\n    (\n        name: \"Run\",\n        confirm: false,\n        selection: Files,\n"
                        "        steps: [\n            \"/bin/bash %f\",\n        ],\n    ),\n]\n");
        FileAssociations associations = target();
        QString error;
        QVERIFY2(associations.apply(options(AssociationOptions::ContextMenu::AllFiles), &error), qPrintable(error));
        const QByteArray desktop = test::readFile(m_data->filePath("applications/wplus.desktop"));
        QVERIFY(desktop.contains("Exec=\"/opt/w plus/wplus\" %F"));
        QVERIFY(desktop.contains("MimeType=text/plain;application/json;"));
        QVERIFY(QFileInfo(m_data->filePath("nautilus/scripts/Mit w+ bearbeiten")).isExecutable());
        QVERIFY(QFileInfo::exists(m_data->filePath("nemo/actions/wplus-edit.nemo_action")));
        QVERIFY(QFileInfo(m_data->filePath("kio/servicemenus/wplus-edit.desktop")).isExecutable());
        const QByteArray uca = test::readFile(m_config->filePath("Thunar/uca.xml"));
        QVERIFY(uca.contains("mine-1") && uca.contains("<unique-id>wplus-edit</unique-id>"));
        const QByteArray cosmic = test::readFile(m_config->filePath("cosmic/com.system76.CosmicFiles/v1/context_actions"));
        QVERIFY(cosmic.contains("name: \"Run\"") && cosmic.contains("name: \"Mit w+ bearbeiten\""));
        QVERIFY(cosmic.contains("\\\"/opt/w plus/wplus\\\" %F"));
        const AssociationState state = associations.state();
        QVERIFY(state.registered);
        QCOMPARE(state.program, QStringLiteral("/opt/w plus/wplus"));
        QCOMPARE(state.options.contextMenu, AssociationOptions::ContextMenu::AllFiles);

        // Applying again does not duplicate; removing leaves the other entries.
        QVERIFY(associations.apply(options(AssociationOptions::ContextMenu::AllFiles), &error));
        QCOMPARE(test::readFile(m_config->filePath("cosmic/com.system76.CosmicFiles/v1/context_actions")).count("Mit w+ bearbeiten"), 1);
        QVERIFY(associations.remove(&error));
        QVERIFY(!associations.state().registered);
        QVERIFY(!QFileInfo::exists(m_data->filePath("applications/wplus.desktop")));
        QVERIFY(!QFileInfo::exists(m_data->filePath("nautilus/scripts/Mit w+ bearbeiten")));
        const QByteArray ucaAfter = test::readFile(m_config->filePath("Thunar/uca.xml"));
        QVERIFY(ucaAfter.contains("mine-1") && !ucaAfter.contains("wplus-edit"));
        const QByteArray cosmicAfter = test::readFile(m_config->filePath("cosmic/com.system76.CosmicFiles/v1/context_actions"));
        QVERIFY(cosmicAfter.contains("name: \"Run\"") && !cosmicAfter.contains("Mit w+ bearbeiten"));
    }
#endif

    // The question at the first start: both entries suggested; the answer is kept.
    void firstStartOffer()
    {
        FileAssociationsOffer offer;
        QVERIFY(offer.contextMenu() && offer.openWith());
        offer.findChild<QCheckBox *>("offerOpenWith")->setChecked(false);
        offer.findChild<QPushButton *>("offerNever")->click();
        QCOMPARE(offer.answer(), FileAssociationsOffer::Answer::Never);
        QVERIFY(!offer.openWith());
    }
};

QTEST_MAIN(TestFileAssociations)
#include "tst_fileassociations.moc"
