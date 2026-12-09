// The command line, phase 3: error lists, spelling, search, comparisons, bytes, the
// reverse engineering tools and plugins' commands, answered by RemoteControl.
#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/ComparePage.h"
#include "app/MainWindow.h"
#include "app/PluginManager.h"
#include "app/RemoteControl.h"
#include "app/SpellDictionaries.h"
#include "core/Document.h"
#include "editor/EditorView.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QSettings>
#include <QTest>

using namespace wplus;

namespace {

const QString kAssets = QStringLiteral(WPLUS_TEST_ASSETS_DIR "/");

} // namespace

class CliToolsTest : public QObject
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
    QString error(const QString &command, const QJsonObject &args = {})
    {
        const QJsonObject answer = remote().call(command, args, m_dir->path());
        return answer.value("ok").toBool() ? QString() : answer.value("error").toString();
    }
    void open(const QString &path)
    {
        m_window->openFiles({path});
        QVERIFY(m_window->currentEditor());
        QTRY_VERIFY(!m_window->currentEditor()->document()->isIndexing());
    }

private slots:
    void init()
    {
        m_dir = std::make_unique<QTemporaryDir>();
        m_settings = std::make_unique<AppSettings>(std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
        m_window = std::make_unique<MainWindow>(m_settings.get());
    }
    void cleanup()
    {
        m_window.reset();
        m_settings.reset();
    }

    void syntaxErrors()
    {
        open(test::writeFile(*m_dir, "broken.json", "{\n  \"a\": 1,\n  \"b\": [1, 2\n}\n"));
        const QJsonObject result = ok("issues.syntax");
        const QJsonArray issues = result.value("issues").toArray();
        QVERIFY(!issues.isEmpty());
        QCOMPARE(issues.first().toObject().value("severity").toString(), QStringLiteral("error"));
        QVERIFY(issues.first().toObject().value("line").toInt() >= 3);
        QVERIFY(result.value("text").toString().contains(": error: "));
        // Plain text has none.
        m_window->newDocument();
        QCOMPARE(ok("issues.syntax").value("count").toInt(), 0);
    }

    void spelling()
    {
        if (!QFile::exists(kAssets + "dictionaries/de/index.dic"))
            QSKIP("dictionary not downloaded (assets-test/dictionaries/README.md)");
        const QString target = SpellDictionaries::folder(m_settings->dataDirectory()) + "/de";
        QDir().mkpath(target);
        for (const char *file : {"index.aff", "index.dic"})
            QFile::copy(kAssets + "dictionaries/de/" + file, target + "/" + file);
        AppSettingsValues values = m_settings->values();
        values.spellLanguages = {QStringLiteral("de")};
        m_settings->setValues(values);
        m_window = std::make_unique<MainWindow>(m_settings.get());
        QTRY_VERIFY_WITH_TIMEOUT(m_window->spellChecker(), 30000);
        open(test::writeFile(*m_dir, "notes.txt", "Das ist ein Hauss.\nNoch ein Satz.\n"));
        const QJsonArray issues = ok("issues.spelling").value("issues").toArray();
        QCOMPARE(issues.size(), 1);
        const QJsonObject issue = issues.first().toObject();
        QCOMPARE(issue.value("text").toString(), QStringLiteral("Hauss"));
        QCOMPARE(issue.value("line").toInt(), 1);
        QCOMPARE(issue.value("column").toInt(), 13);
        QVERIFY(issue.value("suggestions").toArray().contains(QStringLiteral("Haus")));

        const QJsonObject checked = ok("spell.check", {{"text", "Haus Hauss Baum"}});
        QCOMPARE(checked.value("words").toInt(), 3);
        QCOMPARE(checked.value("wrong").toArray().size(), 1);
        QCOMPARE(checked.value("wrong").toArray().first().toObject().value("word").toString(), QStringLiteral("Hauss"));
    }

    void search()
    {
        const QString path = test::writeFile(*m_dir, "a.txt", "alpha beta\ngamma alpha\n");
        test::writeFile(*m_dir, "b.json", "{\"alpha\": 1}\n");
        test::writeFile(*m_dir, "c.log", "nothing here\n");
        open(path);
        const QJsonObject found = ok("search.find", {{"pattern", "alpha"}});
        QCOMPARE(found.value("count").toInt(), 2);
        const QJsonObject second = found.value("matches").toArray().at(1).toObject();
        QCOMPARE(second.value("line").toInt(), 2);
        QCOMPARE(second.value("column").toInt(), 7);
        QCOMPARE(second.value("lineText").toString(), QStringLiteral("gamma alpha"));
        QCOMPARE(ok("search.find", {{"pattern", "a\\w+a"}, {"mode", "regex"}, {"max", 1}}).value("truncated").toBool(), true);
        QVERIFY(error("search.find", {{"pattern", "x"}, {"mode", "fuzzy"}}).contains("--mode"));

        // Unsaved text of an open document counts in Find in Files.
        m_window->currentEditor()->document()->insert(0, "alpha ");
        const QJsonObject files = ok("search.files", {{"pattern", "alpha"}, {"filter", "*.txt;*.json"}});
        QCOMPARE(files.value("count").toInt(), 4);
        QCOMPARE(files.value("files").toInt(), 2);

        // Replace: one undo step.
        QCOMPARE(ok("search.replace", {{"pattern", "alpha"}, {"with", "omega"}}).value("replaced").toInt(), 3);
        Document *document = m_window->currentEditor()->document();
        QCOMPARE(document->read(0, document->size()), QByteArray("omega omega beta\ngamma omega\n"));
        document->undo();
        QCOMPARE(document->read(0, document->size()), QByteArray("alpha alpha beta\ngamma alpha\n"));
    }

    void comparisons()
    {
        const QString left = test::writeFile(*m_dir, "left.txt", "one\ntwo\nthree\nfour\n");
        const QString right = test::writeFile(*m_dir, "right.txt", "one\nTWO\nthree\nfour\nfive\n");
        QVERIFY(error("compare.diff").contains("No comparison"));
        QVERIFY(error("compare.open", {{"left", "left.txt"}, {"right", "missing.txt"}}).contains("no file"));
        const QJsonObject opened = ok("compare.open", {{"left", "left.txt"}, {"right", "right.txt"}});
        QVERIFY(qobject_cast<ComparePage *>(m_window->findChild<ComparePage *>()));
        QCOMPARE(opened.value("compare").toInt(), 0);
        const QJsonObject diff = ok("compare.diff", {{"text", true}});
        QCOMPARE(diff.value("count").toInt(), 2);
        const QJsonObject first = diff.value("differences").toArray().first().toObject();
        QCOMPARE(first.value("kind").toString(), QStringLiteral("changed"));
        QCOMPARE(first.value("left").toString(), QStringLiteral("2"));
        QCOMPARE(first.value("rightText").toArray().first().toString(), QStringLiteral("TWO"));
        QCOMPARE(diff.value("differences").toArray().at(1).toObject().value("kind").toString(), QStringLiteral("inserted"));

        ok("compare.next");
        QVERIFY(ok("compare.next").value("current").toInt() >= 0);
        QVERIFY(error("compare.copy", {{"to", "up"}}).contains("--to"));
        ok("compare.copy", {{"to", "left"}, {"all", true}});
        ComparePage *page = m_window->findChild<ComparePage *>();
        QCOMPARE(page->document(true)->read(0, page->document(true)->size()), QByteArray("one\nTWO\nthree\nfour\nfive\n"));
        QTRY_VERIFY(page->result() && page->result()->identical());
        QVERIFY(ok("compare.diff").value("identical").toBool());
        Q_UNUSED(left);
        Q_UNUSED(right);
    }

    void bytesAndPatches()
    {
        const QString path = test::writeFile(*m_dir, "data.bin", QByteArray("\x01\x02\x03\x04" "ABCDEFGH", 12));
        open(path);
        QCOMPARE(ok("bytes.read", {{"offset", 2}, {"length", 4}}).value("hex").toString(), QStringLiteral("03 04 41 42"));
        QVERIFY(ok("bytes.read", {{"dump", true}}).value("text").toString().startsWith("00000000  01 02 03 04 41"));
        QVERIFY(error("bytes.write", {{"hex", "9"}, {"offset", 0}}).contains("pairs"));
        QCOMPARE(ok("bytes.write", {{"hex", "90 90"}, {"offset", 1}}).value("written").toInt(), 2);
        QCOMPARE(ok("bytes.read", {{"length", 4}}).value("hex").toString(), QStringLiteral("01 90 90 04"));
        const QJsonObject patches = ok("re.patches");
        QCOMPARE(patches.value("count").toInt(), 1);
        const QJsonObject patch = patches.value("patches").toArray().first().toObject();
        QCOMPARE(patch.value("offset").toString(), QStringLiteral("0x1"));
        QCOMPARE(patch.value("original").toString(), QStringLiteral("02 03"));
        QCOMPARE(patch.value("patched").toString(), QStringLiteral("90 90"));
        QVERIFY(ok("re.patches", {{"dif", true}}).value("text").toString().contains("00000001: 02 90"));
    }

    void stringsEntropyAndYara()
    {
        QByteArray data(4096, '\0');
        data.replace(100, 12, "hello world!");
        data.replace(600, 10, QByteArray("s\0e\0c\0r\0t\0", 10));
        open(test::writeFile(*m_dir, "blob.bin", data));
        const QJsonArray strings = ok("re.strings").value("strings").toArray();
        QCOMPARE(strings.size(), 2);
        QCOMPARE(strings.at(0).toObject().value("text").toString(), QStringLiteral("hello world!"));
        QCOMPARE(strings.at(0).toObject().value("offset").toString(), QStringLiteral("0x64"));
        QVERIFY(strings.at(1).toObject().value("utf16").toBool());
        QCOMPARE(ok("re.strings", {{"contains", "WORLD"}}).value("strings").toArray().size(), 1);
        QCOMPARE(ok("re.strings", {{"no-utf16", true}}).value("strings").toArray().size(), 1);

        const QJsonObject entropy = ok("re.entropy", {{"blocks", 4}});
        QVERIFY(!entropy.value("values").toArray().isEmpty());
        QVERIFY(entropy.value("values").toArray().first().toDouble() < 1.0);

        test::writeFile(*m_dir, "rules.yar", "rule Hello : demo { strings: $a = \"hello\" condition: $a }\n"
                                             "rule Missing { strings: $b = \"absent\" condition: $b }\n");
        const QJsonObject yara = ok("re.yara", {{"rules", "rules.yar"}});
        QCOMPARE(yara.value("matched").toArray().size(), 1);
        QCOMPARE(yara.value("matched").toArray().first().toObject().value("rule").toString(), QStringLiteral("Hello"));
        test::writeFile(*m_dir, "bad.yar", "rule { nonsense\n");
        QVERIFY(error("re.yara", {{"rules", "bad.yar"}}).contains("No rule can run"));
    }

    void programs()
    {
        const QString elf = kAssets + "binary-formats/hello.elf";
        if (!QFile::exists(elf))
            QSKIP("hello.elf missing");
        open(elf);
        const QJsonObject map = ok("re.map");
        QVERIFY(map.value("format").toString().startsWith("ELF"));
        QVERIFY(!map.value("regions").toArray().isEmpty());
        const QJsonObject code = ok("re.disasm", {{"count", 5}});
        QCOMPARE(code.value("instructions").toArray().size(), 5);
        if (map.contains("entryPoint"))
            QCOMPARE(code.value("instructions").toArray().first().toObject().value("address").toString(), map.value("entryPoint").toString());
        QVERIFY(error("re.disasm", {{"bits", 8}}).contains("--bits"));

        // The format's parts (the ELF description) and a structure of our own.
        const QJsonObject parts = ok("re.structure", {{"offset", 0}});
        QVERIFY(!parts.value("parts").toArray().isEmpty());
        test::writeFile(*m_dir, "ident.h", "struct Ident { char magic[4]; unsigned char cls; unsigned char data; };\n");
        const QJsonObject run = ok("re.template", {{"file", "ident.h"}, {"type", "Ident"}});
        const QJsonArray nodes = run.value("parts").toArray();
        QVERIFY(nodes.size() >= 3);
        QVERIFY(run.value("text").toString().contains("magic"));
        QVERIFY(error("re.template", {{"file", "none.h"}}).contains("cannot be read"));
        m_window->newDocument();
        QVERIFY(error("re.map").contains("no program"));
    }

    void pluginCommands()
    {
        const QJsonArray commands = ok("plugin.list").value("commands").toArray();
        QVERIFY(std::any_of(commands.begin(), commands.end(), [](const QJsonValue &v) { return v.toObject().value("name") == "checksum"; }));
        open(test::writeFile(*m_dir, "abc.txt", "abc"));
        QCOMPARE(ok("plugin.run", {{"name", "checksum"}}).value("text").toString(),
                 QStringLiteral("sha256  ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad\n"));
        QCOMPARE(ok("plugin.run", {{"name", "checksum"}, {"input", "md5,crc32"}}).value("text").toString(),
                 QStringLiteral("crc32  352441c2\nmd5  900150983cd24fb0d6963f7d28e17f72\n")); // in the order of Tools > Checksums
        QVERIFY(error("plugin.run", {{"name", "checksum"}, {"input", "rot13"}}).contains("Unknown algorithm"));
        QVERIFY(error("plugin.run", {{"name", "nothing"}}).contains("No plugin command"));
        // Switched off: its commands go with it; on again: back.
        m_window->plugins()->applyEnabled({QStringLiteral("org.wplus.checksums")});
        QVERIFY(error("plugin.run", {{"name", "checksum"}}).contains("No plugin command"));
        m_window->plugins()->applyEnabled({});
        QVERIFY(error("plugin.run", {{"name", "checksum"}}).isEmpty());
    }
};

QTEST_MAIN(CliToolsTest)
#include "tst_clitools.moc"
