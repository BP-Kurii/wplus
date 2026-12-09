// The TOML format plugin: highlighting, the structure tree with its checks, the
// status bar path, key suggestions, and reading/writing data for Language > Convert To.

#include "plugins/TomlPlugin.h"

#include <QtTest>

using namespace wplus;

namespace {

QString kinds(const QByteArray &line)
{
    std::vector<Token> tokens;
    std::unique_ptr<SyntaxHighlighter>(TomlFormat().createHighlighter())->highlightLine(line, tokens);
    QStringList list;
    for (const Token &token : tokens) {
        const char *name = "?";
        switch (token.kind) {
        case TokenKind::Key: name = "key"; break;
        case TokenKind::String: name = "str"; break;
        case TokenKind::Number: name = "num"; break;
        case TokenKind::Boolean: name = "bool"; break;
        case TokenKind::Bracket: name = "br"; break;
        case TokenKind::Punctuation: name = "p"; break;
        case TokenKind::Comment: name = "com"; break;
        case TokenKind::Section: name = "sec"; break;
        case TokenKind::Invalid: name = "invalid"; break;
        case TokenKind::Timestamp: name = "time"; break;
        default: break;
        }
        list << QString::fromUtf8(line.mid(token.start, token.length)) + QLatin1Char('=') + QLatin1String(name);
    }
    return list.join(QLatin1Char(' '));
}

// Data as compact JSON-like text.
QString dump(const DataValue &value)
{
    switch (value.kind) {
    case DataValue::Kind::Null: return QStringLiteral("null");
    case DataValue::Kind::Bool:
    case DataValue::Kind::Number: return value.text;
    case DataValue::Kind::String: return QLatin1Char('"') + value.text + QLatin1Char('"');
    case DataValue::Kind::Array: {
        QStringList items;
        for (const DataValue &item : value.items)
            items << dump(item);
        return QLatin1Char('[') + items.join(QLatin1Char(',')) + QLatin1Char(']');
    }
    case DataValue::Kind::Object: {
        QStringList items;
        for (const auto &[key, item] : value.members)
            items << key + QLatin1Char(':') + dump(item);
        return QLatin1Char('{') + items.join(QLatin1Char(',')) + QLatin1Char('}');
    }
    }
    return {};
}

const DataConverter *converter(TomlFormat &format)
{
    return static_cast<const DataConverter *>(format.extension(kDataConverterExtension));
}

QStringList errors(const QByteArray &text)
{
    TomlFormat format;
    const std::atomic_bool cancelled = false;
    QStringList list;
    for (const SyntaxError &e : format.analyze(text, cancelled).errors)
        list << QString::fromUtf8(text.mid(e.offset, e.length)) + QLatin1Char('|') + e.message;
    return list;
}

const QByteArray kSample = "# Settings\n"
                           "title = \"w+\"\n"
                           "version = 1_000\n"
                           "\n"
                           "[server]\n"
                           "host = '127.0.0.1'\n"
                           "ports = [ 8080,\n"
                           "  8081, # second\n"
                           "]\n"
                           "limits = { cpu = 2, memory = \"1G\" }\n"
                           "\n"
                           "[server.tls]\n"
                           "enabled = true\n"
                           "\n"
                           "[[products]]\n"
                           "name = \"Hammer\"\n"
                           "sku = 0x10\n"
                           "\n"
                           "[[products]]\n"
                           "name = \"\"\"\n"
                           "Nail\"\"\"\n"
                           "released = 1979-05-27T07:32:00Z\n";

} // namespace

class TestToml : public QObject
{
    Q_OBJECT

private slots:
    void detection()
    {
        TomlFormat format;
        QCOMPARE(format.detect(QStringLiteral("Cargo.toml"), {}), 100);
        QCOMPARE(format.detect(QStringLiteral("/x/Pipfile"), {}), 100);
        QCOMPARE(format.detect(QStringLiteral("Cargo.lock"), {}), 100);
        QCOMPARE(format.detect(QStringLiteral("a.ini"), {}), 0);
    }

    void highlighting()
    {
        QCOMPARE(kinds("name = \"w+\" # the name"), QStringLiteral("name=key ==p \"w+\"=str # the name=com"));
        QCOMPARE(kinds("[server.http]"), QStringLiteral("[=br server=sec .=p http=sec ]=br"));
        QCOMPARE(kinds("[[products]] # list"), QStringLiteral("[[=br products=sec ]]=br # list=com"));
        QCOMPARE(kinds("site.\"google.com\" = true"), QStringLiteral("site=key .=p \"google.com\"=key ==p true=bool"));
        QCOMPARE(kinds("n = [1, -2.5e3, 0xFF, inf]"),
                 QStringLiteral("n=key ==p [=br 1=num ,=p -2.5e3=num ,=p 0xFF=num ,=p inf=num ]=br"));
        QCOMPARE(kinds("t = 1979-05-27 07:32:00"), QStringLiteral("t=key ==p 1979-05-27 07:32:00=time"));
        QCOMPARE(kinds("p = { x = 1, 'y z' = 'a' }"),
                 QStringLiteral("p=key ==p {=br x=key ==p 1=num ,=p 'y z'=key ==p 'a'=str }=br"));
        QCOMPARE(kinds("  8081, # second"), QStringLiteral("8081=num ,=p # second=com")); // inside a multi-line array
        QCOMPARE(kinds("x = yes"), QStringLiteral("x=key ==p yes=invalid"));
    }

    void structure()
    {
        TomlFormat format;
        const std::atomic_bool cancelled = false;
        const StructureTree tree = format.analyze(kSample, cancelled);
        QVERIFY2(tree.errors.empty(), tree.errors.empty() ? "" : qPrintable(tree.errors.front().message));
        const auto read = [](qint64 offset, qint64 length) { return kSample.mid(offset, length); };
        const auto nodeAt = [&](const QByteArray &at) {
            const qint64 offset = kSample.indexOf(at);
            int found = -1;
            for (int i = 0; i < int(tree.nodes.size()); ++i)
                if (tree.nodes[size_t(i)].start <= offset && offset < tree.nodes[size_t(i)].end)
                    found = i; // the innermost (children come after their parents)
            return found;
        };
        QCOMPARE(format.path(tree, nodeAt("8081"), read), QStringLiteral("server.ports[1]"));
        QCOMPARE(format.path(tree, nodeAt("\"1G\""), read), QStringLiteral("server.limits.memory"));
        QCOMPARE(format.path(tree, nodeAt("0x10"), read), QStringLiteral("products[0].sku"));
        QCOMPARE(format.path(tree, nodeAt("1979"), read), QStringLiteral("products[1].released"));
        const StructureNode &ports = tree.nodes[size_t(tree.nodes[size_t(nodeAt("8081"))].parent)];
        QCOMPARE(ports.kind, StructureNode::Kind::Array);
        QCOMPARE(ports.childCount, 2);
        // The multi-line string is drawn as one.
        QCOMPARE(tree.ranges.size(), size_t(1));
        QCOMPARE(kSample.mid(tree.ranges[0].start, tree.ranges[0].end - tree.ranges[0].start), QByteArray("\"\"\"\nNail\"\"\""));
    }

    void checks()
    {
        QCOMPARE(errors("a = 1\na = 2\n"), QStringList{"a|Duplicate key a"});
        QCOMPARE(errors("[t]\n[t]\n"), QStringList{"t|The table [t] is defined twice"});
        QCOMPARE(errors("[a.b]\nx = 1\n[a]\ny = 2\n"), QStringList{}); // [a] defined after [a.b]: allowed
        QCOMPARE(errors("a.b = 1\n[a]\n"), QStringList{"a|a is already defined"});
        QCOMPARE(errors("x = yes\n"), QStringList{"yes|Invalid value"});
        QCOMPARE(errors("x = \"open\n"), QStringList{"\"open|The string is not closed"});
        QCOMPARE(errors("x = [1, 2\n"), (QStringList{"[|The array is not closed", "|Expected , or ]"}));
        QCOMPARE(errors("x = 1 2\n"), QStringList{"2|Expected the end of the line"});
        QCOMPARE(errors("x =\n"), QStringList{"|A value is missing"});
        QCOMPARE(errors("just text\n"), QStringList{"|Expected ="});
        QCOMPARE(errors("[[p]]\n[[p]]\nq = 1\n[p]\n"), QStringList{"p|p is already defined"});
    }

    void completion()
    {
        TomlFormat format;
        const QByteArray text = "[[package]]\nname = \"a\"\nversion = \"1\"\n\n[[package]]\nname = \"b\"\n\n[other]\nflag = 1\n\n[[package]]\nn";
        const std::atomic_bool cancelled = false;
        const StructureTree tree = format.analyze(text, cancelled);
        CompletionRequest request;
        request.tree = &tree;
        request.offset = text.size();
        request.before = "n";
        request.read = [&](qint64 offset, qint64 length) { return text.mid(offset, length); };
        QStringList labels;
        for (const CompletionItem &item : format.complete(request).items)
            labels << item.label;
        QCOMPARE(labels, (QStringList{"name", "version"}));
        request.before = "";
        labels.clear();
        for (const CompletionItem &item : format.complete(request).items)
            labels << item.label;
        QCOMPARE(labels, (QStringList{"name", "version", "flag"})); // the same tables first
    }

    void readData()
    {
        TomlFormat format;
        DataValue value;
        QStringList notes;
        QString error;
        QVERIFY2(converter(format)->read(kSample, value, notes, error), qPrintable(error));
        QCOMPARE(dump(value), QStringLiteral("{title:\"w+\",version:1000,server:{host:\"127.0.0.1\",ports:[8080,8081],"
                                             "limits:{cpu:2,memory:\"1G\"},tls:{enabled:true}},"
                                             "products:[{name:\"Hammer\",sku:16},{name:\"Nail\",released:\"1979-05-27T07:32:00Z\"}]}"));
        QCOMPARE(notes.size(), 1); // dates became text
        QVERIFY(converter(format)->read("s = \"a\\tb\\u00e4\"\nd.e.f = 1\n", value, notes, error));
        QCOMPARE(dump(value), QStringLiteral("{s:\"a\tb\u00e4\",d:{e:{f:1}}}"));
        QVERIFY(!converter(format)->read("a = 1\na = 2\n", value, notes, error));
        QVERIFY(error.startsWith("Line 2:"));
    }

    void writeData()
    {
        TomlFormat format;
        DataValue value;
        QStringList notes;
        QString error;
        QVERIFY(converter(format)->read(kSample, value, notes, error));
        QByteArray out;
        QVERIFY(converter(format)->write(value, DataWriteOptions(), out, notes, error));
        QCOMPARE(out, QByteArray("title = \"w+\"\n"
                                 "version = 1000\n"
                                 "\n[server]\n"
                                 "host = \"127.0.0.1\"\n"
                                 "ports = [8080, 8081]\n"
                                 "\n[server.limits]\n" // objects become tables
                                 "cpu = 2\n"
                                 "memory = \"1G\"\n"
                                 "\n[server.tls]\n"
                                 "enabled = true\n"
                                 "\n[[products]]\n"
                                 "name = \"Hammer\"\n"
                                 "sku = 16\n"
                                 "\n[[products]]\n"
                                 "name = \"Nail\"\n"
                                 "released = \"1979-05-27T07:32:00Z\"\n"));
        // Read back: the same data.
        DataValue again;
        QVERIFY(converter(format)->read(out, again, notes, error));
        QCOMPARE(dump(again), dump(value));
        // Null is left out; quoted keys; a list at the top is no TOML.
        DataValue object = DataValue::object();
        object.members.emplace_back(QStringLiteral("a b"), DataValue::string(QStringLiteral("say \"hi\"")));
        object.members.emplace_back(QStringLiteral("none"), DataValue::null());
        notes.clear();
        QVERIFY(converter(format)->write(object, DataWriteOptions(), out, notes, error));
        QCOMPARE(out, QByteArray("\"a b\" = \"say \\\"hi\\\"\"\n"));
        QCOMPARE(notes.size(), 1);
        QVERIFY(!converter(format)->write(DataValue::array(), DataWriteOptions(), out, notes, error));
    }
};

QTEST_GUILESS_MAIN(TestToml)
#include "tst_toml.moc"
