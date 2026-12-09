// The window's half of the command line: every command of the table answered, documents
// read and edited (one undo step each), passwords and BadWord-hidden words masked, placeholders
// put back, remote control switchable off, questions before saving over another file, and the
// way through the one-w+ channel.
#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/MainWindow.h"
#include "app/RemoteControl.h"
#include "cli/CliSpec.h"
#include "cli/SingleInstance.h"
#include "core/Document.h"
#include "editor/DisplayFilterSet.h"
#include "editor/EditorView.h"

#include <QJsonArray>
#include <QSettings>
#include <QTest>
#include <QUuid>

#include <atomic>
#include <thread>

using namespace wplus;

namespace {

// Hides the word "darn" like the BadWord plugin would.
class DarnFilter : public DisplayFilter
{
public:
    std::vector<FilterRange> filter(QStringView line) const override
    {
        std::vector<FilterRange> ranges;
        for (qsizetype at = line.indexOf(u"darn"); at >= 0; at = line.indexOf(u"darn", at + 4))
            ranges.push_back({at, 4, FilterStyle::Censor});
        return ranges;
    }
};

} // namespace

class RemoteControlTest : public QObject
{
    Q_OBJECT

private:
    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;

    RemoteControl &remote() { return *m_window->remoteControl(); }
    QJsonObject ok(const QString &command, const QJsonObject &args = {})
    {
        const QJsonObject answer = remote().call(command, args, m_dir->path());
        if (!answer.value("ok").toBool())
            qWarning("%s: %s", qPrintable(command), qPrintable(answer.value("error").toString()));
        return answer.value("result").toObject();
    }

private slots:
    void init()
    {
        m_dir = std::make_unique<QTemporaryDir>();
        m_settings = std::make_unique<AppSettings>(std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
        m_window = std::make_unique<MainWindow>(m_settings.get());
        m_window->resize(1000, 700);
        m_window->show();
    }
    void cleanup()
    {
        m_window.reset();
        m_settings.reset();
    }

    void everyCommandOfTheTableIsAnswered()
    {
        QStringList remoteIds;
        for (const cli::Command &command : cli::commands())
            if (!command.local)
                remoteIds << command.id;
        QStringList handled = RemoteControl::commandIds();
        remoteIds.sort();
        handled.sort();
        QCOMPARE(handled, remoteIds);
    }

    void readsAndEditsDocuments()
    {
        test::writeFile(*m_dir, "notes.txt", "first line\nsecond line\nthird line\n");
        QJsonObject opened = ok("doc.open", {{"path", "notes.txt"}, {"line", 2}, {"column", 8}});
        QCOMPARE(opened.value("name").toString(), QStringLiteral("notes.txt"));
        QCOMPARE(ok("edit.caret").value("line").toInteger(), 2);
        QCOMPARE(ok("edit.caret").value("column").toInteger(), 8);

        QCOMPARE(ok("doc.read", {{"lines", "2"}}).value("text").toString(), QStringLiteral("second line\n"));
        QCOMPARE(ok("doc.read", {{"from", "1:7"}, {"to", "1:11"}}).value("text").toString(), QStringLiteral("line"));
        QCOMPARE(ok("doc.read").value("text").toString(), QStringLiteral("first line\nsecond line\nthird line\n"));

        // Select, read the selection, replace it: one undo step each.
        QCOMPARE(ok("edit.select", {{"lines", "3"}}).value("text").toString(), QStringLiteral("third line\n"));
        ok("edit.replace", {{"text", "THIRD\n"}});
        QCOMPARE(ok("doc.read", {{"lines", "3"}}).value("text").toString(), QStringLiteral("THIRD\n"));
        ok("edit.replace", {{"text", ""}, {"lines", "1"}}); // deleting a line
        QCOMPARE(ok("doc.read").value("text").toString(), QStringLiteral("second line\nTHIRD\n"));
        ok("edit.undo");
        QCOMPARE(ok("doc.read").value("text").toString(), QStringLiteral("first line\nsecond line\nTHIRD\n"));
        ok("edit.caret", {{"line", 1}, {"column", 1}});
        ok("edit.insert", {{"text", ">> "}});
        QCOMPARE(ok("doc.read", {{"lines", "1"}}).value("text").toString(), QStringLiteral(">> first line\n"));

        // Context: what the user sees.
        const QJsonObject context = ok("context");
        QCOMPARE(context.value("name").toString(), QStringLiteral("notes.txt"));
        QVERIFY(context.value("modified").toBool());
        QVERIFY(context.value("visible").toObject().value("lines").toString().contains("second line"));

        // Saving and the list of tabs.
        ok("doc.save");
        QCOMPARE(test::readFile(m_dir->filePath("notes.txt")), QByteArray(">> first line\nsecond line\nTHIRD\n"));
        const QJsonArray tabs = ok("doc.list").value("tabs").toArray();
        QVERIFY(std::any_of(tabs.begin(), tabs.end(), [](const QJsonValue &tab) { return tab.toObject().value("name") == "notes.txt"; }));

        // Errors are answers, not crashes.
        QJsonObject answer = remote().call("doc.read", {{"lines", "99"}});
        QVERIFY(!answer.value("ok").toBool());
        answer = remote().call("doc.read", {{"doc", "missing.txt"}});
        QVERIFY(answer.value("error").toString().contains("No open document"));
        answer = remote().call("doc.open", {{"path", m_dir->filePath("nothing.txt")}});
        QVERIFY(answer.value("error").toString().contains("No such file"));
    }

    void viewsLanguagesAndMenuCommands()
    {
        test::writeFile(*m_dir, "data.txt", "{\"a\": 1}\n");
        ok("doc.open", {{"path", "data.txt"}});
        QCOMPARE(ok("view.language").value("language").toString(), QStringLiteral("text"));
        QCOMPARE(ok("view.language", {{"language", "json"}}).value("language").toString(), QStringLiteral("json"));
        QVERIFY(!remote().call("view.language", {{"language", "klingon"}}).value("ok").toBool());
        QCOMPARE(ok("view.mode", {{"mode", "hex"}}).value("mode").toString(), QStringLiteral("hex"));
        QCOMPARE(ok("view.mode", {{"mode", "text"}}).value("mode").toString(), QStringLiteral("text"));
        QCOMPARE(ok("view.zoom", {{"percent", 150}}).value("percent").toInt(), 150);
        const QJsonArray languages = ok("view.languages").value("languages").toArray();
        QVERIFY(languages.size() > 10);
        const QJsonArray menu = ok("run", {{"list", true}}).value("commands").toArray();
        QVERIFY(std::any_of(menu.begin(), menu.end(), [](const QJsonValue &c) { return c.toObject().value("id") == "wrapWindowWidth"; }));
        QCOMPARE(ok("run", {{"command", "wrapWindowWidth"}}).value("ran").toString(), QStringLiteral("wrapWindowWidth"));
        QVERIFY(!remote().call("run", {{"command", "noSuchCommand"}}).value("ok").toBool());
    }

    void passwordsAndHiddenWordsAreMasked()
    {
        DarnFilter darn;
        m_window->displayFilters()->add(&darn);
        test::writeFile(*m_dir, "app.yaml", "user: admin\npassword: hunter2secret\nnote: darn it\n");
        ok("doc.open", {{"path", "app.yaml"}});
        const QString text = ok("doc.read").value("text").toString();
        QVERIFY2(!text.contains("hunter2secret"), qPrintable(text));
        QVERIFY(text.contains(QStringLiteral("password: «WPLUS_SECRET_1»")));
        QVERIFY(text.contains("note: **** it"));
        QVERIFY(!ok("context").value("visible").toObject().value("lines").toString().contains("hunter2secret"));
        // A placeholder sent back is the real value again.
        ok("edit.replace", {{"lines", "2"}, {"text", QStringLiteral("password: «WPLUS_SECRET_1» # kept\n")}});
        QCOMPARE(m_window->currentEditor()->document()->read(12, 40), QByteArray("password: hunter2secret # kept\nnote: dar"));
        // Another table's placeholders (the assistant's «SECRET_n») pass both ways unchanged.
        ok("edit.replace", {{"lines", "1"}, {"text", QStringLiteral("token: «SECRET_1»\n")}});
        QVERIFY(m_window->currentEditor()->document()->read(0, 40).startsWith("token: \xc2\xab" "SECRET_1\xc2\xbb\n"));
        const QString again = ok("doc.read").value("text").toString();
        QVERIFY2(again.contains(QStringLiteral("token: «SECRET_1»")) && again.contains(QStringLiteral("password: «WPLUS_SECRET_1»")),
                 qPrintable(again));

        // Masking off: the real text.
        AppSettingsValues values = m_settings->values();
        values.remoteMask = false;
        m_settings->setValues(values);
        QVERIFY(ok("doc.read").value("text").toString().contains("hunter2secret"));
        m_window->displayFilters()->remove(&darn);
    }

    void switchedOffRefusesEverything()
    {
        AppSettingsValues values = m_settings->values();
        values.remoteControl = false;
        m_settings->setValues(values);
        const QJsonObject answer = remote().call("context");
        QVERIFY(!answer.value("ok").toBool());
        QVERIFY(answer.value("refused").toBool());
    }

    void savingOverAnotherFileAsksFirst()
    {
        test::writeFile(*m_dir, "a.txt", "mine\n");
        const QString other = test::writeFile(*m_dir, "b.txt", "keep me\n");
        ok("doc.open", {{"path", "a.txt"}});
        QString asked;
        remote().setConfirm([&](const QString &question) {
            asked = question;
            return false;
        });
        QJsonObject answer = remote().call("doc.save", {{"as", "b.txt"}}, m_dir->path());
        QVERIFY(!answer.value("ok").toBool());
        QVERIFY(answer.value("refused").toBool());
        QVERIFY(asked.contains("b.txt"));
        QCOMPARE(test::readFile(other), QByteArray("keep me\n"));
        remote().setConfirm([](const QString &) { return true; });
        QVERIFY(remote().call("doc.save", {{"as", "b.txt"}}, m_dir->path()).value("ok").toBool());
        QCOMPARE(test::readFile(other), QByteArray("mine\n"));
    }

    // The way a real command line takes: the one-w+ channel, answered by the window.
    void throughTheChannel()
    {
        const QString name = QStringLiteral("wplus-test-") + QUuid::createUuid().toString(QUuid::Id128).left(12);
        SingleInstance instance(name);
        QVERIFY(instance.listen());
        instance.setCommandHandler([this](const QJsonObject &request, const SingleInstance::Reply &reply, const SingleInstance::Alive &) {
            remote().handle(request, reply);
        });
        std::atomic<int> state{0};
        QJsonObject answer;
        std::thread client([&] {
            const auto result = SingleInstance::sendCommand({{"command", "view.languages"}, {"args", QJsonObject{}}}, name, 10000);
            if (result)
                answer = *result;
            state = result ? 1 : 2;
        });
        QTRY_VERIFY(state.load() != 0);
        client.join();
        QCOMPARE(state.load(), 1);
        QVERIFY(answer.value("ok").toBool());
        QVERIFY(!answer.value("result").toObject().value("languages").toArray().isEmpty());
        // Nobody listening: not reached.
        bool reached = true;
        QVERIFY(!SingleInstance::sendCommand({{"command", "context"}}, name + "x", 1000, &reached));
        QVERIFY(!reached);
    }
};

QTEST_MAIN(RemoteControlTest)
#include "tst_remotecontrol.moc"
