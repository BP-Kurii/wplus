// The demo files in assets-test/demo (presentation of schemas): each file
// gets the schema the guide says, the clean ones have no findings, the ones with mistakes have
// exactly the findings the guide lists. Keeps the demo from rotting when the checks change.
#include "app/SchemaLibrary.h"
#include "editor/JsonSchema.h"
#include "editor/XmlSchema.h"
#include "plugins/JsonPlugin.h"
#include "plugins/XmlPlugin.h"
#include "plugins/YamlPlugin.h"

#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

using namespace wplus;

namespace {

const QString kDemo = QStringLiteral(WPLUS_SOURCE_DIR "/assets-test/demo/");

QByteArray readFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

} // namespace

class TestDemo : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase() { qputenv("WPLUS_SCHEMA_DIR", WPLUS_SOURCE_DIR "/resources/schemas"); }
    void cleanupTestCase() { qputenv("WPLUS_SCHEMA_DIR", "none"); }

    void files_data()
    {
        QTest::addColumn<QString>("file");
        QTest::addColumn<QString>("schema"); // the end of the schema's address
        QTest::addColumn<int>("findings");
        // 01: the catalog, by the file's name.
        QTest::newRow("package") << "01-katalog/package.json" << "package.json" << 0;
        QTest::newRow("composer") << "01-katalog/composer.json" << "schema.json" << 0;
        QTest::newRow("tsconfig") << "01-katalog/tsconfig.json" << "tsconfig.json" << 0;
        QTest::newRow("compose") << "01-katalog/docker-compose.yml" << "compose-spec.json" << 0;
        QTest::newRow("workflow") << "01-katalog/.github/workflows/build.yml" << "github-workflow.json" << 0;
        QTest::newRow("package wrong") << "01-katalog/mit-fehlern/package.json" << "package.json" << 4;
        QTest::newRow("compose wrong") << "01-katalog/mit-fehlern/docker-compose.yml" << "compose-spec.json" << 2;
        // 02: own schemas, by $schema, the YAML modeline and an assignment.
        QTest::newRow("kunde") << "02-eigene-schemas/kunde-04711.json" << "kunde.schema.json" << 0;
        QTest::newRow("kunde wrong") << "02-eigene-schemas/kunde-fehler.json" << "kunde.schema.json" << 9;
        QTest::newRow("kunde new") << "02-eigene-schemas/kunde-neu.json" << "kunde.schema.json" << 4;
        QTest::newRow("config") << "02-eigene-schemas/app-config.yaml" << "app-config.schema.json" << 0;
        QTest::newRow("config wrong") << "02-eigene-schemas/app-config-fehler.yaml" << "app-config.schema.json" << 5;
        QTest::newRow("order") << "02-eigene-schemas/bestellung-4711.json" << "bestellung.schema.json" << 2;
        // 03: XML.
        QTest::newRow("pom") << "03-xml/pom.xml" << "maven-4.0.0.xsd" << 0;
        QTest::newRow("pom wrong") << "03-xml/mit-fehlern/pom.xml" << "maven-4.0.0.xsd" << 1;
        QTest::newRow("csproj") << "03-xml/Demo.App.csproj" << ".xsd" << 0;
        QTest::newRow("nuspec") << "03-xml/Demo.Paket.nuspec" << ".xsd" << 0;
        QTest::newRow("xhtml") << "03-xml/seite.xhtml" << ".xsd" << 0;
        QTest::newRow("xhtml wrong") << "03-xml/mit-fehlern/seite.xhtml" << ".xsd" << 4;
        QTest::newRow("library") << "03-xml/bibliothek.xml" << "bibliothek.xsd" << 0;
        QTest::newRow("library wrong") << "03-xml/bibliothek-fehler.xml" << "bibliothek.xsd" << 7;
        // 04: FHIR, by its content.
        QTest::newRow("fhir patient") << "04-fhir/patient.json" << "json-schema/4.0" << 0;
        QTest::newRow("fhir observation") << "04-fhir/beobachtung.json" << "json-schema/4.0" << 0;
        QTest::newRow("fhir bundle") << "04-fhir/bundle.json" << "json-schema/4.0" << 0;
        QTest::newRow("fhir wrong") << "04-fhir/patient-fehler.json" << "json-schema/4.0" << 5;
        QTest::newRow("fhir xml") << "04-fhir/patient.xml" << "fhir-single.xsd" << 0;
        QTest::newRow("fhir xml wrong") << "04-fhir/patient-fehler.xml" << "fhir-single.xsd" << 4;
    }

    void files()
    {
        QFETCH(QString, file);
        QFETCH(QString, schema);
        QFETCH(int, findings);
        const QString path = kDemo + file;
        const QByteArray text = readFile(path);
        QVERIFY2(!text.isEmpty(), qPrintable(path));
        QTemporaryDir data;
        SchemaLibrary library(data.path());
        SchemaLibrary::Options options;
        options.offline = true;
        // The assignment the guide shows in the preferences.
        options.mappings << QStringLiteral("bestellung-*.json\t") + kDemo + QStringLiteral("02-eigene-schemas/bestellung.schema.json");
        library.setOptions(options);
        std::atomic_bool cancelled = false;
        QStringList issues;
        const QString suffix = QFileInfo(path).suffix();
        if (suffix == "json" || suffix == "yaml" || suffix == "yml") {
            const bool yaml = suffix != "json";
            const StructureTree tree = yaml ? YamlFormat().analyze(text, cancelled) : JsonFormat().analyze(text, cancelled);
            QStringList rootKeys;
            QString declared = yaml ? SchemaLibrary::yamlModeline(text) : QString();
            for (const StructureNode &node : tree.nodes) {
                if (node.parent != 0 || node.nameStart < 0)
                    continue;
                const QByteArray key = text.mid(node.nameStart, node.nameLength);
                rootKeys << QString::fromUtf8(key);
                if (key == "$schema" && declared.isEmpty())
                    declared = StructureValues::scalarValue(node, text, yaml).text;
            }
            const QString root = library.schemaFor(path, declared, rootKeys);
            QVERIFY2(root.endsWith(schema), qPrintable(root));
            const auto bundle = library.bundle(root);
            QVERIFY(bundle);
            for (const SyntaxError &e : JsonSchema::validate(*bundle, tree, text, yaml).issues)
                if (e.severity != SyntaxError::Severity::Hint)
                    issues << e.message + QStringLiteral(" @ ") + QString::fromUtf8(text.mid(e.offset, e.length));
        } else {
            XmlFormat xml(false);
            const StructureTree tree = xml.analyze(text, cancelled);
            QString declared, rootNamespace;
            int rootElement = -1; // the root element's attributes come right after it (as in MainWindow::updateSchema)
            for (size_t i = 0; i < tree.nodes.size() && rootElement < 0; ++i)
                if (tree.nodes[i].parent < 0 && tree.nodes[i].kind == StructureNode::Kind::Element)
                    rootElement = int(i);
            for (size_t i = size_t(rootElement + 1); rootElement >= 0 && i < tree.nodes.size() && tree.nodes[i].parent == rootElement
                                              && tree.nodes[i].kind == StructureNode::Kind::Scalar; ++i) {
                const StructureNode &node = tree.nodes[i];
                const QString raw = QString::fromUtf8(text.mid(node.nameStart, node.nameLength));
                const QString value = StructureValues::scalarValue(node, text, false).text;
                if (raw == "xmlns")
                    rootNamespace = value;
                else if (raw.endsWith("noNamespaceSchemaLocation"))
                    declared = value;
                else if (raw.endsWith("schemaLocation") && value.split(' ', Qt::SkipEmptyParts).size() >= 2)
                    declared = value.split(' ', Qt::SkipEmptyParts)[1];
            }
            const QString root = library.xmlSchemaFor(path, declared, rootNamespace);
            QVERIFY2(root.endsWith(schema), qPrintable(root));
            const auto bundle = library.xmlBundle(root);
            QVERIFY(bundle);
            for (const SyntaxError &e : XmlSchema::validate(*bundle, tree, text).issues)
                issues << e.message + QStringLiteral(" @ ") + QString::fromUtf8(text.mid(e.offset, e.length));
        }
        qInfo("%s: %lld\n  %s", qPrintable(file), qint64(issues.size()), qPrintable(issues.join("\n  ")));
        if (findings >= 0)
            QCOMPARE(issues.size(), findings);
        else
            QVERIFY2(!issues.isEmpty(), "the file with mistakes shows none");
    }

    // The starter files of the guide: the grey suggestion at "|".
    void ghostText_data()
    {
        QTest::addColumn<QString>("file");
        QTest::addColumn<QByteArray>("insert"); // typed at the marker line's end
        QTest::addColumn<QString>("expected");
        QTest::newRow("kunde") << "02-eigene-schemas/kunde-neu.json" << QByteArray(",\n  ") << "\"kundennummer\": ";
        QTest::newRow("kunde typed") << "02-eigene-schemas/kunde-neu.json" << QByteArray(",\n  \"ra") << "batt\": ";
        QTest::newRow("config") << "02-eigene-schemas/app-config-neu.yaml" << QByteArray("\n") << "datenbank: ";
        QTest::newRow("library") << "03-xml/bibliothek-neu.xml" << QByteArray() << "<name></name>";
        QTest::newRow("library attribute") << "03-xml/bibliothek-neu.xml" << QByteArray("<name>x</name>\n  <buch ") << "id=\"\"";
        QTest::newRow("fhir") << "04-fhir/neu.json" << QByteArray() << "\"code\": ";
        QTest::newRow("fhir typed") << "04-fhir/neu.json" << QByteArray("\"st") << "atus\": ";
    }

    void ghostText()
    {
        QFETCH(QString, file);
        QFETCH(QByteArray, insert);
        QFETCH(QString, expected);
        const QString path = kDemo + file;
        QByteArray text = readFile(path);
        // Where the guide types: the empty line, or the end of the line before the end (JSON/YAML).
        qint64 offset = text.indexOf("\n  \n");
        if (offset >= 0)
            offset += 3;
        else
            offset = text.endsWith("}\n") ? text.lastIndexOf('\n', text.size() - 3) : text.size();
        text.insert(offset, insert);
        offset += insert.size();
        QTemporaryDir data;
        SchemaLibrary library(data.path());
        SchemaLibrary::Options options;
        options.offline = true;
        library.setOptions(options);
        std::atomic_bool cancelled = false;
        const QString suffix = QFileInfo(path).suffix();
        std::unique_ptr<FormatPlugin> format;
        if (suffix == "json")
            format = std::make_unique<JsonFormat>();
        else if (suffix == "yaml")
            format = std::make_unique<YamlFormat>();
        else
            format = std::make_unique<XmlFormat>(false);
        const StructureTree tree = format->analyze(text, cancelled);
        CompletionRequest request;
        request.tree = &tree;
        request.offset = offset;
        for (size_t i = 0; i < tree.nodes.size(); ++i) {
            const StructureNode &n = tree.nodes[i];
            if ((n.kind == StructureNode::Kind::Object || n.kind == StructureNode::Kind::Array) && n.start < offset && offset < n.end)
                request.container = int(i);
        }
        const qint64 lineStart = text.lastIndexOf('\n', offset - 1) + 1;
        request.before = QByteArrayView(text).sliced(lineStart, offset - lineStart);
        request.after = QByteArrayView(text).sliced(offset);
        request.read = [text](qint64 at, qint64 length) { return text.mid(at, length); };
        CompletionHints hints;
        std::shared_ptr<const JsonSchema::Bundle> json;
        std::shared_ptr<const XmlSchema::Bundle> xsd;
        if (suffix == "xml") {
            xsd = library.xmlBundle(library.xmlSchemaFor(path, QStringLiteral("bibliothek.xsd")));
            QVERIFY(xsd);
            hints = [&](int node, const QString &key) {
                std::vector<XmlSchema::Hint> found = key.isEmpty() ? XmlSchema::elementHints(*xsd, tree, text, node)
                                                                   : XmlSchema::attributeHints(*xsd, tree, text, node, key.mid(1));
                std::vector<CompletionHint> out;
                for (const auto &h : found)
                    out.push_back({CompletionHint::Kind::Key, h.name, h.detail, h.required});
                return out;
            };
        } else {
            const QString declared = suffix == "yaml" ? SchemaLibrary::yamlModeline(text)
                                     : text.contains("$schema") ? QStringLiteral("./kunde.schema.json") : QString();
            json = library.bundle(library.schemaFor(path, declared, {"resourceType"}));
            QVERIFY(json);
            hints = [&](int node, const QString &key) {
                std::vector<CompletionHint> out;
                if (key.isEmpty())
                    for (const auto &h : JsonSchema::keyHints(*json, tree, text, node))
                        out.push_back({CompletionHint::Kind::Key, h.name, h.detail, h.required});
                return out;
            };
        }
        auto *hinted = static_cast<const HintedInlineSuggestion *>(format->extension(kHintedInlineSuggestionExtension));
        QVERIFY(hinted);
        const auto suggestion = hinted->suggestInline(request, hints);
        QCOMPARE(suggestion ? QString::fromUtf8(suggestion->text) : QStringLiteral("-"), expected);
    }
};

QTEST_GUILESS_MAIN(TestDemo)
#include "tst_demo.moc"
