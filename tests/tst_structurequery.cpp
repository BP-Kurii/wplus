// Structure queries: JSONPath and XPath on the structure trees of JSON, YAML, INI,
// XML and HTML; the matches are text ranges. Also how fast they are on a large document.
#include "TestUtil.h"
#include "core/ValuePath.h"
#include "editor/StructureQuery.h"
#include "plugins/IniPlugin.h"
#include "plugins/JsonPlugin.h"
#include "plugins/XmlPlugin.h"
#include "plugins/YamlPlugin.h"

#include <QElapsedTimer>
#include <QtTest>

using namespace wplus;

namespace {

// The text of each match.
QStringList query(const FormatPlugin &format, const QByteArray &text, const QString &path, QString *error = nullptr)
{
    std::atomic_bool cancelled = false;
    const StructureTree tree = format.analyze(text, cancelled);
    QString parseError;
    const auto parsed = ValuePath::parse(path, &parseError);
    if (!parsed) {
        if (error)
            *error = parseError;
        return {QStringLiteral("<error>")};
    }
    StructureQuery::Options options;
    options.caseInsensitiveNames = format.formatId() == QLatin1String("html");
    QStringList out;
    for (const StructureQuery::Match &match : StructureQuery::run(tree, text, *parsed, options))
        out << QString::fromUtf8(text.mid(match.start, match.end - match.start));
    return out;
}

const QByteArray kJson = R"({
  "users": [
    {"name": "Anna", "age": 34, "admin": true, "tags": ["a", "b"]},
    {"name": "Bert", "age": 27, "admin": false, "mail": null},
    {"name": "Cem", "age": 51, "admin": false, "tags": []}
  ],
  "café": "open",
  "name": "top"
}
)";

} // namespace

class TestStructureQuery : public QObject
{
    Q_OBJECT

private slots:
    void jsonPaths()
    {
        const JsonFormat json;
        QCOMPARE(query(json, kJson, "$.users[0].name"), QStringList{"\"Anna\""});
        QCOMPARE(query(json, kJson, "$.users[-1].age"), QStringList{"51"});
        QCOMPARE(query(json, kJson, "$.users[*].name"), (QStringList{"\"Anna\"", "\"Bert\"", "\"Cem\""}));
        QCOMPARE(query(json, kJson, "$['users'][1]['name']"), QStringList{"\"Bert\""});
        // Descendants come in document order: the deep ones first here, "top" is at the end.
        QCOMPARE(query(json, kJson, "$..name"), (QStringList{"\"Anna\"", "\"Bert\"", "\"Cem\"", "\"top\""}));
        QCOMPARE(query(json, kJson, "$.users[0].tags"), QStringList{"[\"a\", \"b\"]"});
        QCOMPARE(query(json, kJson, "$.users[0].tags[*]"), (QStringList{"\"a\"", "\"b\""}));
        QCOMPARE(query(json, kJson, "$.café"), QStringList{"\"open\""}); // a key written with an escape
        QVERIFY(query(json, kJson, "$.missing").isEmpty());
        QCOMPARE(query(json, kJson, "$").size(), 1); // the whole document
    }

    void jsonFilters()
    {
        const JsonFormat json;
        QCOMPARE(query(json, kJson, "$.users[?(@.age > 30)].name"), (QStringList{"\"Anna\"", "\"Cem\""}));
        QCOMPARE(query(json, kJson, "$.users[?(@.age <= 27)].name"), QStringList{"\"Bert\""});
        QCOMPARE(query(json, kJson, "$.users[?(@.name == 'Cem')].age"), QStringList{"51"});
        QCOMPARE(query(json, kJson, "$.users[?(@.name != \"Cem\")].age"), (QStringList{"34", "27"}));
        QCOMPARE(query(json, kJson, "$.users[?(@.admin == true)].name"), QStringList{"\"Anna\""});
        QCOMPARE(query(json, kJson, "$.users[?(@.mail == null)].name"), QStringList{"\"Bert\""});
        QCOMPARE(query(json, kJson, "$.users[?(@.tags)].name"), (QStringList{"\"Anna\"", "\"Cem\""})); // exists
        QCOMPARE(query(json, kJson, "$.users[?(@.age > 30 && @.admin == false)].name"), QStringList{"\"Cem\""});
        QCOMPARE(query(json, kJson, "$..tags[?(@ == 'b')]"), QStringList{"\"b\""});
        QCOMPARE(query(json, kJson, "$..[?(@.age >= 51)].name"), QStringList{"\"Cem\""});
    }

    void errors()
    {
        const JsonFormat json;
        QString error;
        QCOMPARE(query(json, kJson, "users", &error), QStringList{"<error>"});
        QVERIFY(error.contains("$"));
        QCOMPARE(query(json, kJson, "$.users[", &error), QStringList{"<error>"});
        QVERIFY(!error.isEmpty());
        QCOMPARE(query(json, kJson, "$.users[?(@.age >)]", &error), QStringList{"<error>"});
        QVERIFY(error.contains("@.age >"));
        QCOMPARE(query(json, kJson, "//a/@b/c", &error), QStringList{"<error>"});
        QVERIFY(!error.isEmpty());
    }

    void yaml()
    {
        const YamlFormat yaml;
        const QByteArray text = "users:\n"
                                "  - name: Anna\n"
                                "    age: 34\n"
                                "  - name: \"Bert\"\n"
                                "    age: 27\n"
                                "server:\n"
                                "  port: 8080\n";
        QCOMPARE(query(yaml, text, "$.server.port"), QStringList{"port: 8080"});
        QCOMPARE(query(yaml, text, "$.users[*].name").size(), 2);
        QCOMPARE(query(yaml, text, "$.users[?(@.age > 30)].name"), QStringList{"name: Anna"});
        QCOMPARE(query(yaml, text, "$.users[?(@.name == 'Bert')].age"), QStringList{"age: 27"}); // quoted value
        QCOMPARE(query(yaml, text, "$..port"), QStringList{"port: 8080"});
    }

    void ini()
    {
        const IniFormat ini;
        const QByteArray text = "top=1\n[server]\nhost = example\nport=8080\n[client]\nport=9090\n";
        QCOMPARE(query(ini, text, "$.server.port"), QStringList{"8080"});
        QCOMPARE(query(ini, text, "$..port"), (QStringList{"8080", "9090"}));
        QCOMPARE(query(ini, text, "$.top"), QStringList{"1"});
        QCOMPARE(query(ini, text, "$[?(@.port > 9000)].port"), QStringList{"9090"});
        QCOMPARE(query(ini, text, "$.*[?(@ == 'example')]"), QStringList{"example"});
    }

    void xml()
    {
        const XmlFormat xml(false);
        const QByteArray text = "<?xml version=\"1.0\"?>\n"
                                "<s:Envelope xmlns:s=\"urn:x\"><s:Body>\n"
                                "  <login id=\"7\"><token>abc</token><token kind=\"refresh\">def</token></login>\n"
                                "  <login id=\"12\"><token>ghi</token><empty/></login>\n"
                                "</s:Body></s:Envelope>\n";
        QCOMPARE(query(xml, text, "//token/text()"), (QStringList{"abc", "def", "ghi"}));
        QCOMPARE(query(xml, text, "//token[2]"), QStringList{"<token kind=\"refresh\">def</token>"});
        QCOMPARE(query(xml, text, "//token[last()]/text()"), (QStringList{"def", "ghi"}));
        QCOMPARE(query(xml, text, "//token[@kind='refresh']/text()"), QStringList{"def"});
        QCOMPARE(query(xml, text, "//token[@kind]/text()"), QStringList{"def"});
        QCOMPARE(query(xml, text, "/Envelope/Body/login/@id"), (QStringList{"id=\"7\"", "id=\"12\""}));
        QCOMPARE(query(xml, text, "/s:Envelope/s:Body/login[@id > 10]/token/text()"), QStringList{"ghi"});
        QCOMPARE(query(xml, text, "//login[token='def']/@id"), QStringList{"id=\"7\""});
        QCOMPARE(query(xml, text, "//login[token/text()='ghi' and @id='12']/@id"), QStringList{"id=\"12\""});
        QCOMPARE(query(xml, text, "//*[@kind]/text()"), QStringList{"def"});
        QCOMPARE(query(xml, text, "//empty"), QStringList{"<empty/>"});
        QCOMPARE(query(xml, text, "//empty/text()"), QStringList{""});
        QVERIFY(query(xml, text, "/login").isEmpty()); // not the root
    }

    void html()
    {
        const XmlFormat html(true);
        const QByteArray text = "<!DOCTYPE html>\n<HTML><body><DIV class=\"a\">One</DIV><div class=\"b\">Two</div></body></HTML>\n";
        QCOMPARE(query(html, text, "//div/text()"), (QStringList{"One", "Two"})); // names ignore case
        QCOMPARE(query(html, text, "//div[@CLASS='b']/text()"), QStringList{"Two"});
    }

    // Speed: a JSON document of about 8 MB (the default size for structure analysis).
    void largeDocument()
    {
        QByteArray text = "{\"users\": [\n";
        int count = 0;
        while (text.size() < 8 * 1024 * 1024) {
            text += "  {\"id\": " + QByteArray::number(count) + ", \"name\": \"user" + QByteArray::number(count)
                    + "\", \"age\": " + QByteArray::number(count % 90) + ", \"address\": {\"city\": \"Town\", \"zip\": \"12345\"}},\n";
            ++count;
        }
        text += "  {\"id\": -1}\n]}\n";
        std::atomic_bool cancelled = false;
        QElapsedTimer timer;
        timer.start();
        const StructureTree tree = JsonFormat().analyze(text, cancelled);
        const qint64 analyzed = timer.restart();
        const auto all = StructureQuery::run(tree, text, *ValuePath::parse("$..name"));
        const qint64 descendants = timer.restart();
        const auto filtered = StructureQuery::run(tree, text, *ValuePath::parse("$.users[?(@.age > 80)].address.city"));
        const qint64 filter = timer.restart();
        qInfo().noquote() << QStringLiteral("%1 nodes: analysis %2 ms, $..name %3 ms, filter %4 ms")
                                 .arg(tree.nodes.size()).arg(analyzed).arg(descendants).arg(filter);
        QCOMPARE(int(all.size()), count);
        QCOMPARE(int(filtered.size()), (count / 90) * 9 + std::max(0, count % 90 - 81));
        // Generous for a Debug build; a Release build takes a fraction of it.
        QVERIFY2(descendants < 3000 && filter < 3000, "structure queries are too slow");
    }
};

QTEST_MAIN(TestStructureQuery)
#include "tst_structurequery.moc"
