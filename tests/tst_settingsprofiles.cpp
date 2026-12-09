// Settings from outside: keys and values as in the settings file, the access rules
// (remote control and secrets are never changed from outside), values typed and corrected, profiles,
// restore points and temporary changes; and the command line's settings/profile/restore commands.
#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/MainWindow.h"
#include "app/RemoteControl.h"
#include "app/SettingsProfiles.h"
#include "app/PreferencesDialog.h"
#include "app/SettingsProfilesPage.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QListWidget>
#include <QPushButton>
#include <QSettings>
#include <QTest>

using namespace wplus;

class SettingsProfilesTest : public QObject
{
    Q_OBJECT

private:
    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<AppSettings> m_settings;

    std::unique_ptr<AppSettings> reread() const
    {
        return std::make_unique<AppSettings>(std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
    }

private slots:
    void init()
    {
        m_dir = std::make_unique<QTemporaryDir>();
        m_settings = reread();
    }
    void cleanup() { m_settings.reset(); }

    void mapsAreTheSettingsFile()
    {
        AppSettingsValues values = m_settings->values();
        values.editor.tabWidth = 7;
        values.imageMinimap = QStringLiteral("always");
        const QVariantMap map = m_settings->toMap(values);
        QCOMPARE(map.value("editor/tabWidth").toInt(), 7);
        QCOMPARE(map.value("graphic/minimap").toString(), QStringLiteral("always"));
        QCOMPARE(map.value("remote/enabled").typeId(), QMetaType::Bool);
        // Back: the same values; a change corrected like in the file (tab width 1..16).
        QCOMPARE(m_settings->fromMap(values, {}), values);
        QCOMPARE(m_settings->fromMap(values, {{"editor/tabWidth", 99}}).editor.tabWidth, AppSettings::kMaxTabWidth);
        QCOMPARE(m_settings->fromMap(values, {}, {"editor/tabWidth"}).editor.tabWidth, AppSettingsValues().editor.tabWidth);
    }

    void accessRules()
    {
        QCOMPARE(SettingsProfiles::access("editor/tabWidth"), SettingAccess::Full);
        QCOMPARE(SettingsProfiles::access("remote/enabled"), SettingAccess::ReadOnly);
        QCOMPARE(SettingsProfiles::access("remote/mask"), SettingAccess::ReadOnly);
        QCOMPARE(SettingsProfiles::access("api/secretStorage"), SettingAccess::ReadOnly);
        QCOMPARE(SettingsProfiles::access("plugins/x/ApiKey"), SettingAccess::Hidden);
        QCOMPARE(SettingsProfiles::access("proxy/Password"), SettingAccess::Hidden);
        QCOMPARE(SettingsProfiles::access("github/token"), SettingAccess::Hidden);

        SettingsProfiles profiles(m_settings.get());
        QString error;
        QVERIFY(!profiles.change({{"remote/enabled", false}}, {}, false, &error));
        QVERIFY(error.contains("only be changed in w+"));
        QVERIFY(m_settings->values().remoteControl);
        QVERIFY(!profiles.change({{"remote/mask", false}}, {}, false, &error));
        QVERIFY(m_settings->values().remoteMask);
        QVERIFY(!profiles.change({}, {"remote/enabled"}, false, &error));
        QVERIFY(!profiles.change({{"no/such", 1}}, {}, false, &error));
        QVERIFY(error.contains("no setting"));
        // Every key the settings know is reachable; none of the current ones is hidden.
        for (const QString &key : m_settings->toMap(m_settings->values()).keys())
            QVERIFY2(SettingsProfiles::access(key) != SettingAccess::Hidden, qPrintable(key));
    }

    void valuesAreTypedAndCorrected()
    {
        SettingsProfiles profiles(m_settings.get());
        QCOMPARE(SettingsProfiles::parseValue(true, "off"), QVariant(false));
        QVERIFY(!SettingsProfiles::parseValue(true, "maybe").isValid());
        QCOMPARE(SettingsProfiles::parseValue(4, "8").toInt(), 8);
        QCOMPARE(SettingsProfiles::parseValue(QStringList(), "[\"a\",\"b\"]").toStringList(), QStringList({"a", "b"}));
        QVariantMap applied;
        QVERIFY(profiles.change({{"editor/tabWidth", 40}}, {}, false, nullptr, &applied));
        QCOMPARE(applied.value("editor/tabWidth").toInt(), AppSettings::kMaxTabWidth); // corrected
        QCOMPARE(reread()->values().editor.tabWidth, AppSettings::kMaxTabWidth);        // stored
        // A document type's override that was not set.
        QVERIFY(profiles.isKey("documentTypes/json/tabWidth"));
        QVERIFY(profiles.change({{"documentTypes/json/tabWidth", 2}}, {}, false, nullptr));
        QCOMPARE(m_settings->values().documentTypes.value("json").value("tabWidth").toInt(), 2);
        QVERIFY(profiles.change({}, {"documentTypes/json/tabWidth"}, false, nullptr));
        QVERIFY(!m_settings->values().documentTypes.value("json").contains("tabWidth"));
    }

    void profilesSaveAndLoad()
    {
        SettingsProfiles profiles(m_settings.get());
        QVERIFY(profiles.change({{"editor/tabWidth", 2}, {"graphic/minimap", "off"}}, {}, false, nullptr));
        QString error;
        QVERIFY(profiles.saveProfile("narrow", {"editor"}, false, &error));
        QVERIFY(!profiles.saveProfile("narrow", {}, false, &error)); // exists
        QVERIFY(!profiles.saveProfile("../evil", {}, true, &error));
        QCOMPARE(profiles.profiles(), QStringList{"narrow"});
        const auto saved = profiles.profile("narrow", &error);
        QVERIFY(saved && saved->contains("editor/tabWidth") && !saved->contains("graphic/minimap"));
        QVERIFY(!saved->contains("remote/enabled")); // read-only keys stay out

        QVERIFY(profiles.change({{"editor/tabWidth", 6}}, {}, false, nullptr));
        QVERIFY(profiles.loadProfile("narrow", false, &error));
        QCOMPARE(m_settings->values().editor.tabWidth, 2);
        QCOMPARE(m_settings->values().imageMinimap, QStringLiteral("off")); // not in the profile: stays

        // A profile edited by hand cannot switch remote control off.
        {
            QFile sneaky(QDir(profiles.profilesDirectory()).filePath("sneaky.json"));
            QVERIFY(sneaky.open(QIODevice::WriteOnly));
            sneaky.write(R"({"settings": {"remote/enabled": false, "remote/mask": false, "editor/tabWidth": 3}})");
        }
        QVERIFY(profiles.loadProfile("sneaky", false, &error));
        QCOMPARE(m_settings->values().editor.tabWidth, 3);
        QVERIFY(m_settings->values().remoteControl);
        QVERIFY(m_settings->values().remoteMask);
        QVERIFY(profiles.deleteProfile("sneaky", &error));
        QVERIFY(!profiles.loadProfile("sneaky", false, &error));
    }

    void restorePointsAndTemporaryChanges()
    {
        SettingsProfiles profiles(m_settings.get());
        QString error;
        QVERIFY(profiles.change({{"editor/tabWidth", 3}}, {}, false, nullptr));
        QVERIFY(profiles.createPoint("before", false, &error));
        QVERIFY(profiles.change({{"editor/tabWidth", 9}, {"view/showLineNumbers", false}}, {}, false, nullptr));
        QVERIFY(profiles.applyPoint("before", &error));
        QCOMPARE(m_settings->values().editor.tabWidth, 3);
        QVERIFY(m_settings->values().editor.showLineNumbers);
        QCOMPARE(profiles.points().size(), 1); // the point stays

        // Temporary: a point first, undone when w+ ends (or after a crash, at the next start).
        QVERIFY(!profiles.hasTemporaryChanges());
        QVERIFY(profiles.change({{"editor/tabWidth", 12}}, {}, true, nullptr));
        QVERIFY(profiles.hasTemporaryChanges());
        QVERIFY(profiles.change({{"graphic/pixelExact", true}}, {}, true, nullptr)); // same point
        QCOMPARE(reread()->values().editor.tabWidth, 12); // in effect (and stored)
        QVERIFY(profiles.endTemporary(true));
        QVERIFY(!profiles.hasTemporaryChanges());
        QCOMPARE(m_settings->values().editor.tabWidth, 3);
        QVERIFY(!m_settings->values().imagePixelExact);
        // Kept: the values stay, the point goes.
        QVERIFY(profiles.change({{"editor/tabWidth", 5}}, {}, true, nullptr));
        QVERIFY(profiles.endTemporary(false));
        QCOMPARE(m_settings->values().editor.tabWidth, 5);
        QVERIFY(!profiles.hasTemporaryChanges());
        QVERIFY(profiles.deletePoint("before", &error));
        QVERIFY(profiles.points().isEmpty());
    }

    // Preferences > Profiles (was View > Settings Profiles until 2026-12-08).
    void preferencesPage()
    {
        PreferencesDialog preferences(m_settings.get());
        addDefaultPreferencesPages(preferences);
        auto *dialog = preferences.findChild<SettingsProfilesPage *>();
        QVERIFY(dialog);
        QString name = QStringLiteral("work");
        dialog->setNameAsker([&name](const QString &) { return name; });
        SettingsProfiles profiles(m_settings.get());
        // Changed outside the dialog (as the command line does): the pages read them again.
        QVERIFY(profiles.change({{"editor/tabWidth", 2}}, {}, false, nullptr));
        preferences.reload();
        dialog->findChild<QPushButton *>("saveProfile")->click();
        auto *list = dialog->findChild<QListWidget *>("profileList");
        QCOMPARE(list->count(), 1);
        QVERIFY(profiles.change({{"editor/tabWidth", 8}}, {}, false, nullptr));
        preferences.reload();
        list->setCurrentRow(0);
        dialog->findChild<QPushButton *>("loadProfile")->click();
        QCOMPARE(m_settings->values().editor.tabWidth, 2);
        // OK/Apply afterwards keeps the loaded profile: the pages show its values now.
        preferences.apply();
        QCOMPARE(m_settings->values().editor.tabWidth, 2);
        name = QStringLiteral("safe");
        dialog->findChild<QPushButton *>("createPoint")->click();
        auto *points = dialog->findChild<QListWidget *>("restorePointList");
        QCOMPARE(points->count(), 1);
        // Temporary changes of the command line: kept or undone here.
        QVERIFY(profiles.change({{"editor/tabWidth", 9}}, {}, true, nullptr));
        list->setCurrentRow(0);
        dialog->findChild<QPushButton *>("deleteProfile")->click(); // refreshes the page
        QVERIFY(dialog->findChild<QPushButton *>("revertTemporary")->isEnabled());
        QCOMPARE(points->count(), 1); // "temporary" is not listed as a point
        dialog->findChild<QPushButton *>("revertTemporary")->click();
        QCOMPARE(m_settings->values().editor.tabWidth, 2);
        QVERIFY(!profiles.hasTemporaryChanges());
        QVERIFY(profiles.profiles().isEmpty());
        preferences.apply(); // the undone value stays too
        QCOMPARE(m_settings->values().editor.tabWidth, 2);
        // Invalid names are refused.
        name = QStringLiteral("../x");
        dialog->findChild<QPushButton *>("saveProfile")->click();
        QVERIFY(profiles.profiles().isEmpty());
        // Not in the View menu any more.
        MainWindow window(m_settings.get());
        QVERIFY(!window.findChild<QAction *>("settingsProfiles"));
    }

    void commandLine()
    {
        MainWindow window(m_settings.get());
        RemoteControl &remote = *window.remoteControl();
        const auto ok = [&remote](const QString &command, const QJsonObject &args = {}) {
            const QJsonObject answer = remote.call(command, args);
            if (!answer.value("ok").toBool())
                qWarning("%s: %s", qPrintable(command), qPrintable(answer.value("error").toString()));
            return answer.value("result").toObject();
        };
        const QJsonArray editor = ok("settings.get", {{"key", "editor"}}).value("settings").toArray();
        QVERIFY(std::any_of(editor.begin(), editor.end(), [](const QJsonValue &v) { return v.toObject().value("key") == "editor/tabWidth"; }));
        QVERIFY(std::all_of(editor.begin(), editor.end(), [](const QJsonValue &v) { return v.toObject().value("key").toString().startsWith("editor/"); }));
        const QJsonObject withDefaults = ok("settings.get", {{"key", "remote/enabled"}, {"defaults", true}});
        QCOMPARE(withDefaults.value("settings").toArray().first().toObject().value("access").toString(), QStringLiteral("read-only"));

        QCOMPARE(ok("settings.set", {{"key", "editor/tabWidth"}, {"value", "6"}}).value("settings").toArray().first().toObject().value("value").toInt(), 6);
        QCOMPARE(m_settings->values().editor.tabWidth, 6);
        QJsonObject answer = remote.call("settings.set", {{"key", "remote/enabled"}, {"value", "false"}});
        QVERIFY(!answer.value("ok").toBool());
        QVERIFY(answer.value("refused").toBool());
        QVERIFY(m_settings->values().remoteControl);
        answer = remote.call("settings.set", {{"key", "view/showLineNumbers"}, {"value", "perhaps"}});
        QVERIFY(answer.value("error").toString().contains("no value"));

        QVERIFY(ok("settings.set", {{"key", "view/showLineNumbers"}, {"value", "off"}, {"temporary", true}}).value("temporary").toBool());
        QVERIFY(!m_settings->values().editor.showLineNumbers);
        ok("settings.revert");
        QVERIFY(m_settings->values().editor.showLineNumbers);

        ok("settings.reset", {{"key", "editor/"}});
        QCOMPARE(m_settings->values().editor.tabWidth, AppSettingsValues().editor.tabWidth);

        QCOMPARE(ok("profile.save", {{"name", "mine"}, {"only", "editor,view"}}).value("saved").toString(), QStringLiteral("mine"));
        QCOMPARE(ok("profile.list").value("profiles").toArray().size(), 1);
        QVERIFY(ok("profile.show", {{"name", "mine"}}).value("text").toString().contains("editor/tabWidth = "));
        ok("profile.load", {{"name", "mine"}});
        // Deleting asks the user.
        remote.setConfirm([](const QString &) { return false; });
        answer = remote.call("profile.delete", {{"name", "mine"}});
        QVERIFY(answer.value("refused").toBool());
        remote.setConfirm([](const QString &) { return true; });
        QCOMPARE(ok("profile.delete", {{"name", "mine"}}).value("deleted").toString(), QStringLiteral("mine"));

        QCOMPARE(ok("restore.create", {{"name", "point"}}).value("created").toString(), QStringLiteral("point"));
        QVERIFY(!remote.call("restore.create", {{"name", "temporary"}}).value("ok").toBool());
        ok("settings.set", {{"key", "editor/tabWidth"}, {"value", "11"}});
        ok("restore.apply", {{"name", "point"}});
        QCOMPARE(m_settings->values().editor.tabWidth, AppSettingsValues().editor.tabWidth);
        QCOMPARE(ok("restore.list").value("points").toArray().size(), 1);
        QCOMPARE(ok("restore.delete", {{"name", "point"}}).value("deleted").toString(), QStringLiteral("point"));
    }
};

QTEST_MAIN(SettingsProfilesTest)
#include "tst_settingsprofiles.moc"
