// The command line, phase 4: propose, point, screenshot, wait, watch and quit in the
// window, and on the command line's side --headless, batch lines and the MCP tool table.
#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/ComparePage.h"
#include "app/MainWindow.h"
#include "app/RemoteControl.h"
#include "cli/CliSpec.h"
#include "core/Document.h"
#include "editor/EditorView.h"
#include "wplus/SecretMask.h"

#include <QAbstractButton>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSettings>
#include <QTest>
#include <QTimer>

using namespace wplus;

class CliSessionTest : public QObject
{
    Q_OBJECT

private:
    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;

    RemoteControl &remote() { return *m_window->remoteControl(); }
    QJsonObject answer(const QString &command, const QJsonObject &args = {})
    {
        return remote().call(command, args, m_dir->path());
    }
    QJsonObject ok(const QString &command, const QJsonObject &args = {})
    {
        const QJsonObject result = answer(command, args);
        if (!result.value("ok").toBool())
            qWarning("%s: %s", qPrintable(command), qPrintable(result.value("error").toString()));
        return result.value("result").toObject();
    }
    void open(const QString &path)
    {
        m_window->openFiles({path});
        QVERIFY(m_window->currentEditor());
        QTRY_VERIFY(!m_window->currentEditor()->document()->isIndexing());
    }
    // Clicks a button of the comparison as soon as it is there.
    void clickLater(const char *name)
    {
        QTimer::singleShot(200, this, [this, name] {
            if (auto *button = m_window->findChild<QAbstractButton *>(QLatin1String(name)))
                button->click();
        });
    }

private slots:
    void init()
    {
        m_dir = std::make_unique<QTemporaryDir>();
        m_settings = std::make_unique<AppSettings>(std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
        m_window = std::make_unique<MainWindow>(m_settings.get());
        m_window->resize(900, 600);
        m_window->show();
    }
    void cleanup()
    {
        m_window.reset();
        m_settings.reset();
    }

    void proposeShowsAComparison()
    {
        open(test::writeFile(*m_dir, "a.txt", "one\ntwo\nthree\n"));
        Document *document = m_window->currentEditor()->document();
        const QJsonObject result = ok("propose", {{"text", "TWO\n"}, {"lines", "2"}});
        QCOMPARE(result.value("from").toObject().value("line").toInt(), 2);
        auto *page = m_window->findChild<ComparePage *>();
        QVERIFY(page);
        QCOMPARE(page->document(false)->read(0, 100), QByteArray("one\nTWO\nthree\n"));
        QCOMPARE(document->read(0, 100), QByteArray("one\ntwo\nthree\n")); // nothing changed yet

        // --wait: the answer says what the user did.
        clickLater("takeAllButton");
        const QJsonObject taken = ok("propose", {{"text", "2\n"}, {"lines", "2"}, {"wait", true}, {"doc", "a.txt"}});
        QCOMPARE(taken.value("decision").toString(), QStringLiteral("taken"));
        QCOMPARE(document->read(0, 100), QByteArray("one\n2\nthree\n"));
        clickLater("discardButton");
        QCOMPARE(ok("propose", {{"text", "x"}, {"all", true}, {"wait", true}, {"doc", "a.txt"}}).value("decision").toString(),
                 QStringLiteral("discarded"));
        QCOMPARE(document->read(0, 100), QByteArray("one\n2\nthree\n"));
    }

    void pointFramesARange()
    {
        open(test::writeFile(*m_dir, "b.txt", "alpha\nbeta\ngamma\n"));
        EditorView *view = m_window->currentEditor();
        ok("point", {{"lines", "2"}, {"note", "Look here"}});
        QVERIFY(view->pointer());
        QCOMPARE(view->pointer()->start, qint64(6));
        QCOMPARE(view->pointer()->note, QStringLiteral("Look here"));
        view->viewport()->grab(); // paints it
        QVERIFY2(!view->pointerNoteRect().isEmpty(), qPrintable(QStringLiteral("visible %1 size %2x%3 top %4")
                                                                   .arg(view->isVisible()).arg(view->viewport()->width())
                                                                   .arg(view->viewport()->height()).arg(view->topOffset()))); // the bubble was drawn
        QCOMPARE(view->selectionStart(), view->selectionEnd()); // the selection is untouched

        // It moves with edits before it and goes with one inside it.
        view->document()->insert(0, "x");
        QCOMPARE(view->pointer()->start, qint64(7));
        view->document()->insert(8, "y");
        QVERIFY(!view->pointer());

        // Escape and --clear remove it.
        ok("point", {{"lines", "1"}});
        QVERIFY(view->pointer());
        view->setFocus();
        QTest::keyClick(view->viewport(), Qt::Key_Escape);
        QVERIFY(!view->pointer());
        ok("point", {{"lines", "1"}});
        ok("point", {{"clear", true}});
        QVERIFY(!view->pointer());
    }

    void screenshotRefusesSecrets()
    {
        open(test::writeFile(*m_dir, "c.txt", "nothing secret here\n"));
        const QString file = m_dir->filePath("shot.png");
        const QJsonObject result = ok("screenshot", {{"file", file}});
        QVERIFY(result.value("width").toInt() > 100);
        QImage picture(file);
        QVERIFY(!picture.isNull());
        QCOMPARE(picture.width(), result.value("width").toInt());
        const QJsonObject view = ok("screenshot", {{"view", true}});
        QVERIFY(!view.value("png").toString().isEmpty());
        QVERIFY(view.value("width").toInt() < result.value("width").toInt() + 1);

        open(test::writeFile(*m_dir, "app.yaml", "user: admin\npassword: hunter2secret\n"));
        const QJsonObject refused = answer("screenshot", {{"file", m_dir->filePath("no.png")}});
        QVERIFY(!refused.value("ok").toBool());
        QVERIFY(refused.value("refused").toBool());
        QVERIFY(!QFile::exists(m_dir->filePath("no.png")));

        // A comparison on screen is no document, but the window can still be taken; a secret on
        // either side still refuses it.
        m_window->compareFiles(test::writeFile(*m_dir, "left.txt", "one\ntwo\n"), test::writeFile(*m_dir, "right.txt", "one\nthree\n"));
        QVERIFY(ok("screenshot", {{"file", m_dir->filePath("compare.png")}}).value("width").toInt() > 100);
        m_window->compareFiles(m_dir->filePath("left.txt"), m_dir->filePath("app.yaml"));
        QVERIFY(answer("screenshot", {{"file", m_dir->filePath("no2.png")}}).value("refused").toBool());
    }

    void waitUntilIdle()
    {
        open(test::writeFile(*m_dir, "d.json", "{\"a\": [1, 2, 3]}\n"));
        m_window->currentEditor()->pasteText(QStringLiteral(" "));
        const QJsonObject result = ok("wait", {{"seconds", 20}});
        QVERIFY(result.value("idle").toBool());
        QVERIFY(remote().busyWith().isEmpty());
    }

    void watchReportsEvents()
    {
        open(test::writeFile(*m_dir, "e.txt", "text\n"));
        QList<QJsonObject> events;
        QTimer::singleShot(300, this, [this] {
            m_window->currentEditor()->pasteText(QStringLiteral("more "));
            QTimer::singleShot(300, this, [this] { m_window->newDocument(); });
        });
        const QJsonObject done = remote().call("watch", {{"count", 3}, {"seconds", 10}}, m_dir->path(),
                                               [&](const QJsonObject &event) { events << event; });
        QVERIFY(done.value("ok").toBool());
        QCOMPARE(done.value("result").toObject().value("events").toInt(), 3);
        QStringList names;
        for (const QJsonObject &event : events)
            names << event.value("event").toString();
        QVERIFY2(names.contains("edited") && names.contains("modified") && names.contains("opened"), qPrintable(names.join(',')));
        QVERIFY(!events.first().value("time").toString().isEmpty());
        QVERIFY(!answer("watch", {{"events", "nonsense"}}).value("ok").toBool());

        // It stops when the command line went away.
        bool gone = false;
        QTimer::singleShot(300, this, [&] { gone = true; });
        QJsonObject stopped;
        remote().handle({{"command", "watch"}, {"args", QJsonObject{}}}, [&](const QJsonObject &reply) {
            if (!reply.contains("event"))
                stopped = reply;
        }, [&] { return !gone; });
        QTRY_VERIFY(stopped.value("ok").toBool());
    }

    void quitAsksFirst()
    {
        remote().setConfirm([](const QString &) { return false; });
        const QJsonObject refused = answer("quit");
        QVERIFY(refused.value("refused").toBool());
        QVERIFY(m_window->isVisible());
        // Headless: never asks (nobody could answer); other questions are answered "no".
        m_window->setHeadless(true);
        remote().setConfirm({});
        ok("profile.save", {{"name", "mine"}});
        const QJsonObject no = answer("profile.delete", {{"name", "mine"}});
        QVERIFY(!no.value("ok").toBool());
        QVERIFY(no.value("refused").toBool());
    }

    void headlessKeepsTheSession()
    {
        AppSettingsValues values = m_settings->values();
        values.restoreSession = true;
        m_settings->setValues(values);
        m_window->setHeadless(true);
        open(test::writeFile(*m_dir, "f.txt", "x\n"));
        m_window->saveSessionNow();
        QVERIFY(!QFile::exists(m_window->sessionDirectory() + "/session.json"));
    }

    void outlineAndQuery()
    {
        open(test::writeFile(*m_dir, "g.json", "{\n  \"users\": [\n    {\"name\": \"Ann\", \"age\": 31},\n    {\"name\": \"Bob\", \"age\": 25}\n  ]\n}\n"));
        const QJsonObject outline = ok("doc.outline");
        QCOMPARE(outline.value("format").toString(), QStringLiteral("json"));
        QVERIFY(outline.value("count").toInt() >= 3);
        QVERIFY2(outline.value("text").toString().contains("users"), qPrintable(outline.value("text").toString()));
        const QJsonObject query = ok("doc.query", {{"path", "$.users[?(@.age > 30)].name"}});
        QCOMPARE(query.value("count").toInt(), 1);
        const QJsonObject match = query.value("matches").toArray().first().toObject();
        QVERIFY(match.value("detail").toString().contains("Ann"));
        QCOMPARE(match.value("from").toObject().value("line").toInt(), 3);
        QVERIFY(!answer("doc.query", {{"path", "$..[["}}).value("ok").toBool());
        // A value alone is masked too: its name is elsewhere in the document.
        open(test::writeFile(*m_dir, "h.json", "{\"user\": \"ann\", \"password\": \"hunter2secret\"}\n"));
        const QJsonObject secret = ok("doc.query", {{"path", "$.password"}});
        QVERIFY2(!secret.value("text").toString().contains("hunter2secret"), qPrintable(secret.value("text").toString()));
        QVERIFY(secret.value("text").toString().contains(QStringLiteral("«WPLUS_SECRET_")));
        QVERIFY(!QJsonDocument(ok("doc.outline")).toJson().contains("hunter2secret"));
        // The assistant's query_document line keeps the name before the value: found by the patterns.
        QVERIFY(!SecretMask().mask(QStringLiteral("line 1: $.password = \"hunter2secret\"")).contains("hunter2secret"));
        m_window->newDocument();
        QVERIFY(!answer("doc.outline").value("ok").toBool()); // plain text has no structure
    }

    void commandLineSide()
    {
        // Global options may come before the command.
        QVERIFY(cli::isCommandLine({"--headless", "doc", "list"}));
        QVERIFY(cli::isCommandLine({"--timeout", "5", "--json", "wait"}));
        QVERIFY(!cli::isCommandLine({"--headless"}));
        QVERIFY(!cli::isCommandLine({"file.txt"}));
        const cli::Parsed parsed = cli::parse({"--headless", "point", "--lines", "3", "--note", "hi"}, {});
        QVERIFY(parsed.error.isEmpty());
        QVERIFY(parsed.headless);
        QCOMPARE(parsed.command->id, QStringLiteral("point"));
        QVERIFY(cli::find("watch")->streams);

        // MCP: every command w+ answers is a tool, except watch and quit.
        const QJsonArray tools = cli::mcpTools();
        QStringList names;
        for (const QJsonValue &tool : tools)
            names << tool.toObject().value("name").toString();
        QVERIFY(names.contains("doc_read") && names.contains("propose") && names.contains("re_disasm"));
        QVERIFY(!names.contains("watch") && !names.contains("quit") && !names.contains("help") && !names.contains("mcp"));
        for (const QJsonValue &tool : tools) {
            const QJsonObject object = tool.toObject();
            if (object.value("name") == "doc_read") {
                const QJsonObject properties = object.value("inputSchema").toObject().value("properties").toObject();
                QVERIFY(properties.contains("doc") && properties.contains("lines"));
            }
        }
        QJsonObject args;
        QString problem;
        const cli::Command *command = cli::mcpCommand("bytes_read", {{"offset", "0x10"}, {"dump", true}, {"doc", 2}}, &args, &problem);
        QVERIFY2(command, qPrintable(problem));
        QCOMPARE(command->id, QStringLiteral("bytes.read"));
        QCOMPARE(args.value("offset").toInteger(), 16);
        QCOMPARE(args.value("doc").toString(), QStringLiteral("2"));
        QVERIFY(args.value("dump").toBool());
        QVERIFY(!cli::mcpCommand("bytes_read", {{"nope", 1}}, &args, &problem));
        QVERIFY(!cli::mcpCommand("quit", {}, &args, &problem));
        QVERIFY(!cli::mcpCommand("propose", {}, &args, &problem)); // <text> is required
        // --tools: a selection.
        const QJsonArray some = cli::mcpTools({"re_*", "doc_query"});
        QStringList chosen;
        for (const QJsonValue &tool : some)
            chosen << tool.toObject().value("name").toString();
        QVERIFY(chosen.contains("re_disasm") && chosen.contains("doc_query"));
        QVERIFY(!chosen.contains("doc_read") && !chosen.contains("edit_insert"));
        QVERIFY(!cli::mcpCommand("edit_insert", {{"text", "x"}}, &args, &problem, {"re_*"}));
    }
};

QTEST_MAIN(CliSessionTest)
#include "tst_clisession.moc"
