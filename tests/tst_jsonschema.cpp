// JSON Schema on the structure trees of JSON and YAML: checks, $ref, combinations,
// completion hints and tooltips.
#include "TestUtil.h"
#include "core/Document.h"
#include "editor/DocumentStructure.h"
#include "editor/JsonSchema.h"
#include "plugins/JsonPlugin.h"
#include "plugins/YamlPlugin.h"

#include <QElapsedTimer>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QtTest>

using namespace wplus;

namespace {

QJsonValue json(const char *text)
{
    const QJsonDocument document = QJsonDocument::fromJson(text);
    return document.isObject() ? QJsonValue(document.object()) : QJsonValue(document.array());
}

JsonSchema::Bundle bundle(const char *schema)
{
    JsonSchema::Bundle b;
    b.root = QStringLiteral("file:///schemas/main.json");
    b.add(b.root, json(schema));
    return b;
}

// "message @ text" for each issue.
QStringList check(const JsonSchema::Bundle &b, const QByteArray &text, bool yaml = false, QStringList *missing = nullptr)
{
    std::atomic_bool cancelled = false;
    const StructureTree tree = yaml ? YamlFormat().analyze(text, cancelled) : JsonFormat().analyze(text, cancelled);
    const JsonSchema::Result result = JsonSchema::validate(b, tree, text, yaml);
    if (missing)
        *missing = result.missing;
    QStringList out;
    for (const SyntaxError &e : result.issues)
        out << e.message + " @ " + QString::fromUtf8(text.mid(e.offset, e.length));
    return out;
}

const char *kPerson = "{ \"type\": \"object\", \"required\": [\"name\", \"age\"], \"additionalProperties\": false, \"properties\": { \"name\": {\"type\": \"string\", \"minLength\": 2, \"description\": \"The full name. More text.\"}, \"age\": {\"type\": \"integer\", \"minimum\": 0, \"maximum\": 150}, \"role\": {\"enum\": [\"admin\", \"user\"], \"default\": \"user\"}, \"tags\": {\"type\": \"array\", \"items\": {\"type\": \"string\"}, \"uniqueItems\": true, \"maxItems\": 3}, \"old\": {\"deprecated\": true}, \"active\": {\"type\": \"boolean\"} } }";


// Completion at "|" in `marked` with the schema's hints, as the editor asks for them.
QStringList complete(const FormatPlugin &format, const JsonSchema::Bundle &b, QByteArray marked, QString *detail = nullptr)
{
    const qint64 offset = marked.indexOf('|');
    marked.remove(offset, 1);
    std::atomic_bool cancelled = false;
    const StructureTree tree = format.analyze(marked, cancelled);
    CompletionRequest request;
    request.tree = &tree;
    request.offset = offset;
    for (size_t i = 0; i < tree.nodes.size(); ++i) {
        const StructureNode &n = tree.nodes[i];
        if ((n.kind == StructureNode::Kind::Object || n.kind == StructureNode::Kind::Array) && n.start < offset && offset < n.end)
            request.container = int(i);
    }
    const qint64 lineStart = marked.lastIndexOf('\n', offset - 1) + 1;
    request.before = QByteArrayView(marked).sliced(lineStart, offset - lineStart);
    request.after = QByteArrayView(marked).sliced(offset);
    request.read = [marked](qint64 at, qint64 length) { return marked.mid(at, length); };
    const bool yaml = format.formatId() == "yaml";
    const CompletionHints hints = [&](int node, const QString &key) {
        std::vector<CompletionHint> out;
        if (key.isEmpty()) {
            for (const auto &h : JsonSchema::keyHints(b, tree, marked, node))
                out.push_back({CompletionHint::Kind::Key, h.name, h.detail, h.required});
        } else {
            for (const auto &h : JsonSchema::valueHints(b, tree, marked, node, key))
                out.push_back({h.value.type == ValuePath::Literal::Type::String ? CompletionHint::Kind::String : CompletionHint::Kind::Number,
                               h.value.text, h.detail, false});
        }
        return out;
    };
    Q_UNUSED(yaml);
    auto *hinted = static_cast<const HintedCompletion *>(const_cast<FormatPlugin &>(format).extension(kHintedCompletionExtension));
    const CompletionResult result = hinted->complete(request, hints);
    QStringList texts;
    for (const CompletionItem &item : result.items)
        texts << QString::fromUtf8(item.text);
    if (detail && !result.items.empty())
        *detail = result.items.front().detail;
    return texts;
}

// The grey suggestion at "|" with the schema's hints, or "-" for none.
QString ghost(const FormatPlugin &format, const JsonSchema::Bundle &b, QByteArray marked)
{
    const qint64 offset = marked.indexOf('|');
    marked.remove(offset, 1);
    std::atomic_bool cancelled = false;
    const StructureTree tree = format.analyze(marked, cancelled);
    CompletionRequest request;
    request.tree = &tree;
    request.offset = offset;
    for (size_t i = 0; i < tree.nodes.size(); ++i) {
        const StructureNode &n = tree.nodes[i];
        if ((n.kind == StructureNode::Kind::Object || n.kind == StructureNode::Kind::Array) && n.start <= offset && offset <= n.end)
            request.container = int(i);
    }
    const qint64 lineStart = marked.lastIndexOf('\n', offset - 1) + 1;
    request.before = QByteArrayView(marked).sliced(lineStart, offset - lineStart);
    request.after = QByteArrayView(marked).sliced(offset);
    request.read = [marked](qint64 at, qint64 length) { return marked.mid(at, length); };
    const CompletionHints hints = [&](int node, const QString &key) {
        std::vector<CompletionHint> out;
        if (key.isEmpty())
            for (const auto &h : JsonSchema::keyHints(b, tree, marked, node))
                out.push_back({CompletionHint::Kind::Key, h.name, h.detail, h.required});
        return out;
    };
    auto *hinted = static_cast<const HintedInlineSuggestion *>(const_cast<FormatPlugin &>(format).extension(kHintedInlineSuggestionExtension));
    const auto suggestion = hinted->suggestInline(request, hints);
    return suggestion ? QString::fromUtf8(suggestion->text) + (suggestion->replaceAfter ? QStringLiteral("[-%1]").arg(suggestion->replaceAfter) : QString())
                      : QStringLiteral("-");
}
} // namespace

class TestJsonSchema : public QObject
{
    Q_OBJECT

private slots:
    // the grey suggestion from the schema: the next required key, a key completed.
    void ghostText()
    {
        const auto b = bundle(kPerson);
        JsonFormat json;
        QCOMPARE(ghost(json, b, "{\n  |\n}"), QStringLiteral("\"name\": "));
        QCOMPARE(ghost(json, b, "{\n  \"name\": \"Ann\",\n  |\n}"), QStringLiteral("\"age\": "));
        QCOMPARE(ghost(json, b, "{\n  \"name\": \"Ann\",\n  \"age\": 3,\n  |\n}"), QStringLiteral("-")); // all required there
        QCOMPARE(ghost(json, b, "{\n  \"ro|\n}"), QStringLiteral("le\": "));
        QCOMPARE(ghost(json, b, "{\n  \"ro|\"\n}"), QStringLiteral("le\": [-1]")); // the auto-closed quote is taken over
        QCOMPARE(ghost(json, b, "{\n  \"name\": |\n}"), QStringLiteral("-")); // a value: not here
        YamlFormat yaml;
        QCOMPARE(ghost(yaml, b, "name: Ann\n|"), QStringLiteral("age: "));
        QCOMPARE(ghost(yaml, b, "name: Ann\nac|"), QStringLiteral("tive: "));
    }

    void basicChecks()
    {
        const auto b = bundle(kPerson);
        QCOMPARE(check(b, "{\"name\": \"Anna\", \"age\": 34}"), QStringList());
        QCOMPARE(check(b, "{\"name\": \"A\", \"age\": 34.5, \"role\": \"boss\", \"extra\": 1}"),
                 (QStringList{"The text must have at least 2 character(s). @ \"A\"", "Expected integer, not number. @ 34.5",
                              "Allowed values: \"admin\", \"user\". @ \"boss\"", "The property \"extra\" is not allowed here. @ extra"}));
        QCOMPARE(check(b, "{\"name\": \"Anna\"}"), QStringList{"The property \"age\" is missing. @ {"});
        QCOMPARE(check(b, "{\"name\": \"Anna\", \"age\": 200, \"tags\": [\"a\", \"a\", \"b\", \"c\"], \"old\": 1}"),
                 (QStringList{"The value must be at most 150. @ 200", "At most 3 item(s) are allowed. @ tags",
                              "This item is there twice; the items must be unique. @ \"a\"", "\"old\" is deprecated. @ old"}));
        QCOMPARE(check(b, "[1]"), QStringList{"Expected object, not array. @ ["});
    }

    void yaml()
    {
        const auto b = bundle(kPerson);
        QCOMPARE(check(b, "name: Anna\nage: 34\nactive: True\n", true), QStringList());
        QCOMPARE(check(b, "name: Anna\nage: \"34\"\ntags:\n  - x\n  - 3\n", true),
                 (QStringList{"Expected integer, not string. @ \"34\"", "Expected string, not integer. @ 3"}));
        QCOMPARE(check(b, "name: Anna\n", true), QStringList{"The property \"age\" is missing. @ n"}); // the first character: the top level has no key
    }

    void references()
    {
        JsonSchema::Bundle b;
        b.root = QStringLiteral("file:///schemas/main.json");
        b.add(b.root, json("{\"$defs\": {\"port\": {\"type\": \"integer\", \"maximum\": 65535}}, \"properties\": {\"port\": {\"$ref\": \"#/$defs/port\"}, \"db\": {\"$ref\": \"parts/db.json\"}, \"remote\": {\"$ref\": \"https://example.com/remote.json#/x\"}}}"));
        b.add(QStringLiteral("file:///schemas/parts/db.json"), json("{\"required\": [\"host\"]}"));
        QStringList missing;
        QCOMPARE(check(b, "{\"port\": 70000, \"db\": {}, \"remote\": 1}", false, &missing),
                 (QStringList{"The value must be at most 65535. @ 70000", "The property \"host\" is missing. @ db"}));
        QCOMPARE(missing, QStringList{"https://example.com/remote.json"}); // to be loaded, then checked again
    }

    void combinations()
    {
        const auto b = bundle("{ \"properties\": { \"a\": {\"anyOf\": [{\"type\": \"string\"}, {\"type\": \"integer\", \"minimum\": 10}]}, \"b\": {\"oneOf\": [{\"type\": \"number\"}, {\"type\": \"integer\"}]}, \"c\": {\"not\": {\"type\": \"null\"}}, \"d\": {\"if\": {\"properties\": {\"kind\": {\"const\": \"file\"}}}, \"then\": {\"required\": [\"path\"]}, \"else\": {\"required\": [\"url\"]}}, \"e\": {\"allOf\": [{\"minLength\": 2}, {\"maxLength\": 3}]} }}");
        QCOMPARE(check(b, "{\"a\": \"x\", \"b\": 1.5, \"c\": 1, \"d\": {\"kind\": \"file\", \"path\": \"/\"}, \"e\": \"ab\"}"), QStringList());
        QCOMPARE(check(b, "{\"a\": 5, \"b\": 2, \"c\": null, \"d\": {\"kind\": \"web\"}, \"e\": \"abcd\"}"),
                 (QStringList{"The value must be at least 10. @ 5", "The value fits more than one of the alternatives, but must fit exactly one. @ 2",
                              "This value is not allowed here. @ null", "The property \"url\" is missing. @ d",
                              "The text may have at most 3 character(s). @ \"abcd\""}));
    }

    void hints()
    {
        const auto b = bundle(kPerson);
        const QByteArray text = "{\"name\": \"Anna\", \"role\": \"user\"}";
        std::atomic_bool cancelled = false;
        const StructureTree tree = JsonFormat().analyze(text, cancelled);
        QStringList keys;
        for (const JsonSchema::KeyHint &hint : JsonSchema::keyHints(b, tree, text, -1))
            keys << hint.name + (hint.required ? "*" : "");
        QCOMPARE(keys, (QStringList{"age*", "active", "tags", "old"})); // required first, deprecated last
        QStringList values;
        for (const JsonSchema::ValueHint &hint : JsonSchema::valueHints(b, tree, text, -1, "role"))
            values << hint.value.text;
        QCOMPARE(values, (QStringList{"admin", "user"}));
        QCOMPARE(JsonSchema::valueHints(b, tree, text, -1, "active").size(), size_t(2)); // true, false
        const int nameNode = 1;
        QCOMPARE(JsonSchema::describe(b, tree, text, nameNode), QStringLiteral("Type: string\n\nThe full name. More text."));
    }

    // The formats complete with the schema's keys (required first, with descriptions) and values.
    void completion()
    {
        const auto b = bundle(kPerson);
        JsonFormat json;
        QString detail;
        const QStringList keys = complete(json, b, "{\"name\": \"Anna\", |}", &detail);
        QVERIFY(keys.size() >= 4);
        QVERIFY2(keys.front().startsWith("\"age\""), qPrintable(keys.join(" ")));
        QCOMPARE(detail, QStringLiteral("integer"));
        QCOMPARE(complete(json, b, "{\"role\": |}"), (QStringList{"\"admin\"", "\"user\""}));
        QCOMPARE(complete(json, b, "{\"role\": \"ad|\"}"), QStringList{"\"admin\""});
        YamlFormat yaml;
        const QStringList yamlKeys = complete(yaml, b, "name: Anna\na|\n");
        QVERIFY2(yamlKeys.contains("age: ") && yamlKeys.contains("active: "), qPrintable(yamlKeys.join(" ")));
        QVERIFY(yamlKeys.indexOf("age: ") < yamlKeys.indexOf("active: ")); // required first
        QCOMPARE(complete(yaml, b, "name: Anna\nrole: |\n"), (QStringList{"admin", "user"}));
        // A new item of a list of objects gets the item's keys.
        const auto list = bundle("{\"type\": \"array\", \"items\": {\"properties\": {\"id\": {}, \"url\": {}}, \"required\": [\"url\"]}}");
        QCOMPARE(complete(yaml, list, "- id: 1\n  url: x\n- |\n").mid(0, 2), (QStringList{"url: ", "id: "}));
    }

    // The document's structure carries the schema's warnings next to the syntax errors.
    void inTheDocumentStructure()
    {
        Document document;
        document.insert(0, "{\"name\": \"Anna\", \"age\": \"old\"}");
        JsonFormat json;
        DocumentStructure structure(&document);
        structure.setFormat(&json);
        structure.setSchema(std::make_shared<JsonSchema::Bundle>(bundle(kPerson)));
        structure.analyzeNow();
        QTRY_VERIFY(structure.tree() && !structure.isPending());
        QCOMPARE(structure.tree()->errors.size(), size_t(1));
        QCOMPARE(structure.tree()->errors.front().severity, SyntaxError::Severity::Warning);
        QCOMPARE(structure.tree()->errors.front().message, QStringLiteral("Expected integer, not string."));
        // A $ref to a document that is not loaded is reported.
        JsonSchema::Bundle remote = bundle("{\"$ref\": \"https://example.com/s.json\"}");
        QSignalSpy missing(&structure, &DocumentStructure::schemaDocumentsMissing);
        structure.setSchema(std::make_shared<JsonSchema::Bundle>(remote));
        structure.analyzeNow();
        QTRY_COMPARE(missing.count(), 1);
        QCOMPARE(missing.front().front().toStringList(), QStringList{"https://example.com/s.json"});
        structure.setSchema(nullptr);
        structure.analyzeNow();
        QTRY_VERIFY(!structure.isPending() && structure.tree()->errors.empty());
    }

    // Speed: an 8 MB document against a schema with a reference per item.
    void largeDocument()
    {
        const auto b = bundle("{\"type\": \"object\", \"properties\": {\"users\": {\"type\": \"array\", \"items\": {\"$ref\": \"#/$defs/user\"}}}, \"$defs\": {\"user\": {\"type\": \"object\", \"required\": [\"id\", \"name\"], \"properties\": {\"id\": {\"type\": \"integer\", \"minimum\": 0}, \"name\": {\"type\": \"string\"}, \"age\": {\"type\": \"integer\", \"maximum\": 120}}}}}");
        QByteArray text = "{\"users\": [\n";
        int count = 0;
        while (text.size() < 8 * 1024 * 1024) {
            text += "  {\"id\": " + QByteArray::number(count) + ", \"name\": \"user" + QByteArray::number(count) + "\", \"age\": "
                    + QByteArray::number(count % 130) + "},\n";
            ++count;
        }
        text += "  {\"id\": -1, \"name\": \"x\"}\n]}\n";
        std::atomic_bool cancelled = false;
        const StructureTree tree = JsonFormat().analyze(text, cancelled);
        QElapsedTimer timer;
        timer.start();
        const JsonSchema::Result result = JsonSchema::validate(b, tree, text, false);
        qInfo().noquote() << QStringLiteral("%1 nodes checked in %2 ms, %3 issues").arg(tree.nodes.size()).arg(timer.elapsed()).arg(result.issues.size());
        QCOMPARE(result.issues.size(), std::min<size_t>(JsonSchema::kMaxIssues, size_t(count / 130 * 9 + std::max(0, count % 130 - 121)) + 1));
        QVERIFY2(timer.elapsed() < 10000, "schema checks are too slow");
    }
};

QTEST_MAIN(TestJsonSchema)
#include "tst_jsonschema.moc"
