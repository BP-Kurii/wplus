// Language > Convert To: the formats' DataConverters (plugin API 1.28) and the
// window's command (a new tab in the target format).
#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/MainWindow.h"
#include "core/Document.h"
#include "core/YamlReader.h"
#include "editor/EditorView.h"
#include "editor/FormatRegistry.h"
#include "plugins/IniPlugin.h"
#include "plugins/JsonPlugin.h"
#include "plugins/XmlPlugin.h"
#include "plugins/YamlPlugin.h"

#include <QAction>
#include <QJsonObject>
#include <QMenu>
#include <QSettings>
#include <QTabWidget>
#include <QtTest>

using namespace wplus;

namespace {

JsonFormat g_json;
YamlFormat g_yaml;
XmlFormat g_xml(false);
IniFormat g_ini;

const DataConverter *converter(FormatPlugin &format)
{
    return FormatRegistry::dataConverter(&format);
}

// Reads `text` with `from` and writes it with `to`; the notes in `notes`.
QByteArray convert(FormatPlugin &from, FormatPlugin &to, const QByteArray &text, QStringList *notes = nullptr, QString *error = nullptr)
{
    DataValue value;
    QStringList collected;
    QString problem;
    QByteArray out;
    const bool ok = converter(from)->read(text, value, collected, problem)
                    && converter(to)->write(value, DataWriteOptions(), out, collected, problem);
    if (notes)
        *notes = collected;
    if (error)
        *error = problem;
    return ok ? out : QByteArray("<failed>");
}

const QByteArray kJson = "{\n"
                         "  \"name\": \"w+\",\n"
                         "  \"version\": 1.50,\n"
                         "  \"zip\": \"01234\",\n"
                         "  \"enabled\": true,\n"
                         "  \"nothing\": null,\n"
                         "  \"tags\": [\"a\", \"b: c\"],\n"
                         "  \"server\": {\"port\": 8080, \"hosts\": [{\"id\": 1}, {\"id\": 2}]}\n"
                         "}\n";

} // namespace

class TestDataConvert : public QObject
{
    Q_OBJECT

private slots:
    void formatsOffer()
    {
        for (FormatPlugin *format : std::initializer_list<FormatPlugin *>{&g_json, &g_yaml, &g_xml, &g_ini}) {
            QVERIFY2(converter(*format) && converter(*format)->canRead() && converter(*format)->canWrite(),
                     qPrintable(format->formatId()));
        }
        XmlFormat html(true);
        QVERIFY(!converter(html)); // a page, not data
    }

    void jsonRoundTrip()
    {
        // Order of keys and numbers as written stay.
        QCOMPARE(convert(g_json, g_json, kJson), QByteArray("{\n"
                                                            "  \"name\": \"w+\",\n"
                                                            "  \"version\": 1.50,\n"
                                                            "  \"zip\": \"01234\",\n"
                                                            "  \"enabled\": true,\n"
                                                            "  \"nothing\": null,\n"
                                                            "  \"tags\": [\n"
                                                            "    \"a\",\n"
                                                            "    \"b: c\"\n"
                                                            "  ],\n"
                                                            "  \"server\": {\n"
                                                            "    \"port\": 8080,\n"
                                                            "    \"hosts\": [\n"
                                                            "      {\n"
                                                            "        \"id\": 1\n"
                                                            "      },\n"
                                                            "      {\n"
                                                            "        \"id\": 2\n"
                                                            "      }\n"
                                                            "    ]\n"
                                                            "  }\n"
                                                            "}\n"));
        QStringList notes;
        convert(g_json, g_json, "{\n  // a comment\n  \"a\": 1,\n}", &notes);
        QVERIFY(notes.join(' ').contains("Comments"));
        QString error;
        QCOMPARE(convert(g_json, g_json, "{\"a\": }", nullptr, &error), QByteArray("<failed>"));
        QVERIFY(error.contains("line 1"));
    }

    void jsonToYamlAndBack()
    {
        const QByteArray yaml = convert(g_json, g_yaml, kJson);
        QCOMPARE(yaml, QByteArray("name: w+\n"
                                  "version: 1.50\n"
                                  "zip: \"01234\"\n"
                                  "enabled: true\n"
                                  "nothing: null\n"
                                  "tags:\n"
                                  "  - a\n"
                                  "  - \"b: c\"\n"
                                  "server:\n"
                                  "  port: 8080\n"
                                  "  hosts:\n"
                                  "    - id: 1\n"
                                  "    - id: 2\n"));
        QCOMPARE(convert(g_yaml, g_json, yaml), convert(g_json, g_json, kJson)); // the same data again
        // Texts that would read as something else are quoted; text blocks.
        QCOMPARE(convert(g_json, g_yaml, R"({"a": "yes", "b": "", "c": " x", "d": "line 1\nline 2\n", "e": "#x"})"),
                 QByteArray("a: \"yes\"\nb: \"\"\nc: \" x\"\nd: |\n  line 1\n  line 2\ne: \"#x\"\n"));
        QStringList notes;
        convert(g_yaml, g_json, "base: &b {x: 1}\ncopy: *b # c\n---\nsecond: 2\n", &notes);
        QCOMPARE(notes.size(), 3); // comments, more documents, anchors
    }

    void xml()
    {
        const QByteArray xml = "<?xml version=\"1.0\"?>\n<!-- c -->\n"
                               "<config version=\"2\">\n"
                               "  <user id=\"7\">Anna</user>\n"
                               "  <user id=\"8\">Bert</user>\n"
                               "  <port>8080</port>\n"
                               "  <empty/>\n"
                               "</config>\n";
        QStringList notes;
        QCOMPARE(convert(g_xml, g_json, xml, &notes), QByteArray("{\n"
                                                                 "  \"config\": {\n"
                                                                 "    \"version\": 2,\n"
                                                                 "    \"user\": [\n"
                                                                 "      {\n"
                                                                 "        \"id\": 7,\n"
                                                                 "        \"value\": \"Anna\"\n"
                                                                 "      },\n"
                                                                 "      {\n"
                                                                 "        \"id\": 8,\n"
                                                                 "        \"value\": \"Bert\"\n"
                                                                 "      }\n"
                                                                 "    ],\n"
                                                                 "    \"port\": 8080,\n"
                                                                 "    \"empty\": null\n"
                                                                 "  }\n"
                                                                 "}\n"));
        QCOMPARE(notes.size(), 2); // attributes became keys, comments left out
        // Back: elements only; lists repeat their element; names are made valid.
        QCOMPARE(convert(g_json, g_xml, R"({"list": {"item": [1, 2], "first name": "A & B", "none": null}})"),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                            "<list>\n"
                            "  <item>1</item>\n"
                            "  <item>2</item>\n"
                            "  <first_name>A &amp; B</first_name>\n"
                            "  <none/>\n"
                            "</list>\n"));
        QCOMPARE(convert(g_json, g_xml, R"({"a": 1, "b": 2})", &notes), QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                                                                                   "<root>\n  <a>1</a>\n  <b>2</b>\n</root>\n"));
        QString error;
        QCOMPARE(convert(g_xml, g_json, "<a><b></a>", nullptr, &error), QByteArray("<failed>"));
        QVERIFY(error.contains("XML"));
    }

    void ini()
    {
        const QByteArray ini = "; comment\n"
                               "top = 1\n"
                               "[server]\n"
                               "port=8080\n"
                               "zip=01234\n"
                               "name = \"  spaced  \"\n"
                               "debug=true\n";
        QStringList notes;
        QCOMPARE(convert(g_ini, g_json, ini, &notes), QByteArray("{\n"
                                                                 "  \"top\": 1,\n"
                                                                 "  \"server\": {\n"
                                                                 "    \"port\": 8080,\n"
                                                                 "    \"zip\": \"01234\",\n"
                                                                 "    \"name\": \"  spaced  \",\n"
                                                                 "    \"debug\": true\n"
                                                                 "  }\n"
                                                                 "}\n"));
        QCOMPARE(notes.size(), 1);
        // Deeper data: dotted sections and indexed keys; texts that look like numbers in quotes.
        QCOMPARE(convert(g_json, g_ini, R"({"a": 1, "db": {"host": "x", "main": {"port": 5}}, "list": [1, "2"], "users": [{"n": "A"}]})", &notes),
                 QByteArray("a=1\n"
                            "list[0]=1\n"
                            "list[1]=\"2\"\n"
                            "\n[db]\nhost=x\n"
                            "\n[db.main]\nport=5\n"
                            "\n[users[0]]\nn=A\n"));
        QVERIFY(notes.join(' ').contains("dotted"));
        QString error;
        QCOMPARE(convert(g_json, g_ini, "[1, 2]", nullptr, &error), QByteArray("<failed>"));
        QVERIFY(!error.isEmpty());
    }

    // The API import still reads YAML with the shared reader (wplus/YamlValue.h).
    void sharedYamlReader()
    {
        QString error;
        const QJsonValue value = readYaml("b: 2\na: [1, x]\n", &error);
        QVERIFY(error.isEmpty());
        QCOMPARE(value.toObject().value("b").toInt(), 2);
        QCOMPARE(value.toObject().value("a").toArray().at(1).toString(), QStringLiteral("x"));
    }

    // Found by fuzzing: aliases of lists of aliases ("billion laughs") filled gigabytes from
    // 1 KB of YAML, and "[a }" (the other bracket) looped forever adding empty items.
    void hostileYaml()
    {
        QByteArray bomb = "a0: &a0 [lol, lol, lol, lol, lol, lol, lol, lol, lol]\n";
        for (int i = 1; i < 9; ++i) {
            QByteArray list;
            for (int k = 0; k < 9; ++k)
                list += (k ? ", *a" : "*a") + QByteArray::number(i - 1);
            bomb += "a" + QByteArray::number(i) + ": &a" + QByteArray::number(i) + " [" + list + "]\n";
        }
        QString error;
        (void)readYaml(bomb, &error);
        QVERIFY(error.contains(QStringLiteral("too much data")));
        // A few aliases are fine.
        error.clear();
        const QJsonValue small = readYaml("a: &x [1, 2]\nb: [*x, *x]\n", &error);
        QVERIFY(error.isEmpty());
        QCOMPARE(small.toObject().value("b").toArray().at(1).toArray().at(1).toInt(), 2);

        for (const QByteArray &text : {QByteArray("a: [x }\n"), QByteArray("a: {x ]\n"), QByteArray("[ } ]")}) {
            error.clear();
            (void)readYaml(text, &error);
            QVERIFY2(!error.isEmpty(), text.constData());
        }
    }

    // Language > Convert To: a new tab in the target format; the original stays.
    void command()
    {
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        MainWindow window(&settings);
        window.openFiles({test::writeFile(dir, "config.json", "{\"a\": 1, \"b\": [true]}\n")});
        auto *language = window.findChild<QMenu *>("languageMenu");
        emit language->aboutToShow();
        auto *convertMenu = window.findChild<QMenu *>("convertMenu");
        QVERIFY(convertMenu && convertMenu->isEnabled());
        QVERIFY(!convertMenu->findChild<QAction *>("convertTo:json")); // not into itself
        QVERIFY(!convertMenu->findChild<QAction *>("convertTo:html"));
        auto *toYaml = convertMenu->findChild<QAction *>("convertTo:yaml");
        QVERIFY(toYaml);
        toYaml->trigger();
        QCOMPARE(window.findChild<QTabWidget *>()->count(), 2);
        EditorView *yaml = window.currentEditor();
        QCOMPARE(yaml->document()->read(0, yaml->document()->size()), QByteArray("a: 1\nb:\n  - true\n"));
        QCOMPARE(yaml->format()->formatId(), QStringLiteral("yaml"));
        QCOMPARE(yaml->document()->displayName(), QStringLiteral("config.yaml"));
        // Plain text cannot be converted.
        window.openFiles({test::writeFile(dir, "notes.txt", "text\n")});
        emit language->aboutToShow();
        QVERIFY(!window.findChild<QMenu *>("convertMenu")->isEnabled());
    }
};

QTEST_MAIN(TestDataConvert)
#include "tst_dataconvert.moc"
