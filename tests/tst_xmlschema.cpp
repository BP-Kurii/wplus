// XML Schema on the structure tree of XML: content models, attributes, simple types,
// namespaces, includes; the XSDs that come with w+ (Maven, MSBuild, NuGet) on typical files;
// completion hints and tooltips.
#include "TestUtil.h"
#include "editor/XmlSchema.h"
#include "plugins/XmlPlugin.h"

#include <QElapsedTimer>
#include <QFile>
#include <QUrl>
#include <QtTest>

using namespace wplus;

namespace {

const QString kShipped = QStringLiteral(WPLUS_SOURCE_DIR "/resources/schemas/xsd/");

// A library-like schema in the namespace urn:books.
const QByteArray kBooks =
    "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\" targetNamespace=\"urn:books\" xmlns=\"urn:books\" elementFormDefault=\"qualified\">\n"
    "  <xs:element name=\"library\">\n"
    "    <xs:annotation><xs:documentation>All books. More.</xs:documentation></xs:annotation>\n"
    "    <xs:complexType>\n"
    "      <xs:sequence>\n"
    "        <xs:element name=\"name\" type=\"xs:string\"/>\n"
    "        <xs:element name=\"book\" type=\"Book\" minOccurs=\"0\" maxOccurs=\"unbounded\"/>\n"
    "      </xs:sequence>\n"
    "      <xs:attribute name=\"version\" type=\"xs:int\" use=\"required\"/>\n"
    "    </xs:complexType>\n"
    "  </xs:element>\n"
    "  <xs:complexType name=\"Book\">\n"
    "    <xs:sequence>\n"
    "      <xs:element name=\"title\" type=\"xs:string\"/>\n"
    "      <xs:choice>\n"
    "        <xs:element name=\"isbn\" type=\"Isbn\"/>\n"
    "        <xs:element name=\"issn\" type=\"xs:string\"/>\n"
    "      </xs:choice>\n"
    "      <xs:element name=\"price\" type=\"xs:decimal\" minOccurs=\"0\"/>\n"
    "    </xs:sequence>\n"
    "    <xs:attribute name=\"kind\" use=\"optional\">\n"
    "      <xs:annotation><xs:documentation>Printed or electronic.</xs:documentation></xs:annotation>\n"
    "      <xs:simpleType><xs:restriction base=\"xs:string\"><xs:enumeration value=\"print\"/><xs:enumeration value=\"ebook\"/></xs:restriction></xs:simpleType>\n"
    "    </xs:attribute>\n"
    "  </xs:complexType>\n"
    "  <xs:simpleType name=\"Isbn\"><xs:restriction base=\"xs:string\"><xs:pattern value=\"\\d{3}-\\d{10}\"/></xs:restriction></xs:simpleType>\n"
    "</xs:schema>\n";

XmlSchema::Bundle books()
{
    XmlSchema::Bundle b;
    b.root = QStringLiteral("file:///schemas/books.xsd");
    QString error;
    if (!b.add(b.root, kBooks, &error))
        qFatal("%s", qPrintable(error));
    return b;
}

QStringList check(const XmlSchema::Bundle &b, const QByteArray &text)
{
    std::atomic_bool cancelled = false;
    const StructureTree tree = XmlFormat(false).analyze(text, cancelled);
    QStringList out;
    for (const SyntaxError &e : XmlSchema::validate(b, tree, text).issues)
        out << e.message + " @ " + QString::fromUtf8(text.mid(e.offset, e.length));
    return out;
}

QByteArray readShipped(const QString &path)
{
    QFile file(kShipped + path);
    if (!file.open(QIODevice::ReadOnly))
        qFatal("missing %s", qPrintable(path));
    return file.readAll();
}

// The bundle of a shipped XSD with everything it includes.
XmlSchema::Bundle shipped(const QString &path, bool anyNamespace, bool lenientAttributes = false)
{
    XmlSchema::Bundle b;
    b.anyNamespace = anyNamespace;
    b.lenientAttributes = lenientAttributes;
    b.root = QUrl::fromLocalFile(kShipped + path).toString();
    b.add(b.root, readShipped(path));
    for (QStringList missing = b.missing(); !missing.isEmpty(); missing = b.missing()) {
        for (const QString &uri : missing) {
            QFile file(QUrl(uri).toLocalFile());
            if (!file.open(QIODevice::ReadOnly))
                qFatal("missing include %s", qPrintable(uri));
            b.add(uri, file.readAll());
        }
    }
    return b;
}


// Completion at "|" with the schema's hints, as the editor asks for them.
QStringList complete(const XmlSchema::Bundle &b, QByteArray marked)
{
    const qint64 offset = marked.indexOf('|');
    marked.remove(offset, 1);
    XmlFormat xml(false);
    std::atomic_bool cancelled = false;
    const StructureTree tree = xml.analyze(marked, cancelled);
    CompletionRequest request;
    request.tree = &tree;
    request.offset = offset;
    const qint64 lineStart = marked.lastIndexOf('\n', offset - 1) + 1;
    request.before = QByteArrayView(marked).sliced(lineStart, offset - lineStart);
    request.after = QByteArrayView(marked).sliced(offset);
    request.read = [marked](qint64 at, qint64 length) { return marked.mid(at, length); };
    const CompletionHints hints = [&](int node, const QString &key) {
        std::vector<XmlSchema::Hint> found;
        if (key.isEmpty())
            found = XmlSchema::elementHints(b, tree, marked, node);
        else if (!key.contains(' '))
            found = XmlSchema::attributeHints(b, tree, marked, node, key.mid(1));
        else
            found = XmlSchema::valueHints(b, tree, marked, node, key.mid(1).section(' ', 0, 0), key.section(' ', 1));
        std::vector<CompletionHint> out;
        for (const auto &h : found)
            out.push_back({CompletionHint::Kind::Key, h.name, h.detail, h.required});
        return out;
    };
    auto *hinted = static_cast<const HintedCompletion *>(xml.extension(kHintedCompletionExtension));
    QStringList texts;
    for (const CompletionItem &item : hinted->complete(request, hints).items)
        texts << QString::fromUtf8(item.text);
    return texts;
}

// The grey suggestion at "|" with the schema's hints: its text with "^" where the
// caret would go, or "-" for none.
QString ghost(const XmlSchema::Bundle &b, QByteArray marked)
{
    const qint64 offset = marked.indexOf('|');
    marked.remove(offset, 1);
    XmlFormat xml(false);
    std::atomic_bool cancelled = false;
    const StructureTree tree = xml.analyze(marked, cancelled);
    CompletionRequest request;
    request.tree = &tree;
    request.offset = offset;
    const qint64 lineStart = marked.lastIndexOf('\n', offset - 1) + 1;
    request.before = QByteArrayView(marked).sliced(lineStart, offset - lineStart);
    request.after = QByteArrayView(marked).sliced(offset);
    request.read = [marked](qint64 at, qint64 length) { return marked.mid(at, length); };
    const CompletionHints hints = [&](int node, const QString &key) {
        std::vector<XmlSchema::Hint> found;
        if (key.isEmpty())
            found = XmlSchema::elementHints(b, tree, marked, node);
        else if (!key.contains(' '))
            found = XmlSchema::attributeHints(b, tree, marked, node, key.mid(1));
        else
            found = XmlSchema::valueHints(b, tree, marked, node, key.mid(1).section(' ', 0, 0), key.section(' ', 1));
        std::vector<CompletionHint> out;
        for (const auto &h : found)
            out.push_back({CompletionHint::Kind::Key, h.name, h.detail, h.required});
        return out;
    };
    auto *hinted = static_cast<const HintedInlineSuggestion *>(xml.extension(kHintedInlineSuggestionExtension));
    const auto suggestion = hinted->suggestInline(request, hints);
    if (!suggestion)
        return QStringLiteral("-");
    QString text = QString::fromUtf8(suggestion->text);
    if (suggestion->caret >= 0)
        text.insert(int(suggestion->caret), QLatin1Char('^'));
    return text;
}
} // namespace

class TestXmlSchema : public QObject
{
    Q_OBJECT

private slots:
    void valid()
    {
        QCOMPARE(check(books(), "<library xmlns=\"urn:books\" version=\"2\"><name>City</name>"
                                "<book kind=\"print\"><title>A</title><isbn>978-3161484100</isbn><price>12.50</price></book>"
                                "<book><title>B</title><issn>x</issn></book></library>"),
                 QStringList());
    }

    void contentModel()
    {
        QCOMPARE(check(books(), "<library xmlns=\"urn:books\" version=\"2\"><book><title>A</title><isbn>978-3161484100</isbn></book></library>"),
                 QStringList{"The element <book> is not allowed here. Expected: <name>. @ book"});
        QCOMPARE(check(books(), "<library xmlns=\"urn:books\" version=\"2\"><name>x</name><book><title>A</title></book></library>"),
                 QStringList{"Missing in <book>: <isbn>, <issn>. @ book"});
        QCOMPARE(check(books(), "<library xmlns=\"urn:books\" version=\"2\"><name>x</name><name>y</name></library>"),
                 QStringList{"The element <name> is not allowed here. Expected: <book>. @ name"});
        QCOMPARE(check(books(), "<library xmlns=\"urn:other\" version=\"2\"/>"), QStringList{"The schema has no element <library>. @ library"});
    }

    void attributesAndValues()
    {
        QCOMPARE(check(books(), "<library xmlns=\"urn:books\" size=\"1\"><name>x</name>"
                                "<book kind=\"audio\"><title>A</title><isbn>12</isbn><price>cheap</price></book></library>"),
                 (QStringList{"The attribute \"version\" is missing. @ library", "The attribute \"size\" is not allowed in <library>. @ size",
                              "Allowed values: print, ebook. @ \"audio\"", "The value does not match the pattern \\d{3}-\\d{10}. @ isbn",
                              "\"cheap\" is no valid decimal. @ price"}));
        QCOMPARE(check(books(), "<library xmlns=\"urn:books\" version=\"two\"><name>x<b/></name></library>"),
                 (QStringList{"\"two\" is no valid int. @ \"two\"", "No child elements are allowed in <name>. @ b"}));
    }

    void hintsAndTooltips()
    {
        const auto b = books();
        const QByteArray text = "<library xmlns=\"urn:books\" version=\"1\"><name>x</name><book kind=\"print\"></book></library>";
        std::atomic_bool cancelled = false;
        const StructureTree tree = XmlFormat(false).analyze(text, cancelled);
        int library = -1, book = -1, kind = -1;
        for (size_t i = 0; i < tree.nodes.size(); ++i) {
            const QByteArray name = text.mid(tree.nodes[i].nameStart, tree.nodes[i].nameLength);
            if (name == "library") library = int(i);
            if (name == "book") book = int(i);
            if (name == "kind") kind = int(i);
        }
        QStringList names;
        for (const auto &h : XmlSchema::elementHints(b, tree, text, book))
            names << h.name + (h.required ? "*" : "");
        QCOMPARE(names, (QStringList{"title*", "isbn", "issn", "price"}));
        QCOMPARE(XmlSchema::elementHints(b, tree, text, -1).front().name, QStringLiteral("library"));
        QStringList attributes;
        for (const auto &h : XmlSchema::attributeHints(b, tree, text, library, "book"))
            attributes << h.name;
        QCOMPARE(attributes, QStringList{"kind"});
        QStringList values;
        for (const auto &h : XmlSchema::valueHints(b, tree, text, library, "book", "kind"))
            values << h.name;
        QCOMPARE(values, (QStringList{"print", "ebook"}));
        QCOMPARE(XmlSchema::describe(b, tree, text, library), QStringLiteral("All books. More."));
        QCOMPARE(XmlSchema::describe(b, tree, text, kind), QStringLiteral("Type: string\nAllowed: print, ebook\n\nPrinted or electronic."));
    }

    // The XML format completes with the schema's elements, attributes and values.
    void completion()
    {
        const auto b = books();
        const QStringList children = complete(b, "<library xmlns=\"urn:books\" version=\"1\"><name>x</name><book><|</book></library>");
        QVERIFY2(children.size() >= 4 && children.front() == "title", qPrintable(children.join(" ")));
        const QStringList attributes = complete(b, "<library xmlns=\"urn:books\" version=\"1\"><name>x</name><book |></book></library>");
        QVERIFY2(!attributes.isEmpty() && attributes.front().startsWith("kind"), qPrintable(attributes.join(" ")));
        QCOMPARE(complete(b, "<library xmlns=\"urn:books\" version=\"1\"><name>x</name><book kind=\"e|\"></book></library>"), QStringList{"ebook"});
        QVERIFY(complete(b, "<library xmlns=\"urn:books\" version=\"1\"><|").contains("name"));
    }

    // the grey suggestion from the schema.
    void ghostText()
    {
        const auto b = books();
        // The next required attribute; a partly typed name completed.
        QCOMPARE(ghost(b, "<library xmlns=\"urn:books\" |"), QStringLiteral("version=\"^\""));
        QCOMPARE(ghost(b, "<library xmlns=\"urn:books\" version=\"1\"><name>x</name><book k|"), QStringLiteral("ind=\"^\""));
        // An element's name.
        QCOMPARE(ghost(b, "<library xmlns=\"urn:books\" version=\"1\"><name>x</name><book><ti|"), QStringLiteral("tle"));
        // On an empty line: the next required child that is missing.
        QCOMPARE(ghost(b, "<library xmlns=\"urn:books\" version=\"1\">\n  |\n</library>"), QStringLiteral("<name>^</name>"));
        QCOMPARE(ghost(b, "<library xmlns=\"urn:books\" version=\"1\">\n  <name>x</name>\n  <book>\n    |\n  </book>\n</library>"),
                 QStringLiteral("<title>^</title>"));
        // A value completed.
        QCOMPARE(ghost(b, "<library xmlns=\"urn:books\" version=\"1\"><name>x</name><book kind=\"e|\"></book></library>"), QStringLiteral("book"));
        // Nothing the schema says: none (the format's own suggestion takes over).
        QCOMPARE(ghost(b, "<library xmlns=\"urn:books\" version=\"1\">\n  <name>x</name>\n  |\n</library>"), QStringLiteral("-"));
    }

    // The XSDs that come with w+, on typical valid files: no false warnings; a mistake is found.
    void shippedSchemas()
    {
        const auto pom = shipped("maven-4.0.0.xsd", false);
        const QByteArray pomText =
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            "<project xmlns=\"http://maven.apache.org/POM/4.0.0\" xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\"\n"
            "  xsi:schemaLocation=\"http://maven.apache.org/POM/4.0.0 https://maven.apache.org/xsd/maven-4.0.0.xsd\">\n"
            "  <modelVersion>4.0.0</modelVersion>\n  <groupId>de.example</groupId>\n  <artifactId>demo</artifactId>\n"
            "  <version>1.0-SNAPSHOT</version>\n  <packaging>jar</packaging>\n"
            "  <properties><maven.compiler.release>21</maven.compiler.release><my.own>x</my.own></properties>\n"
            "  <dependencies>\n    <dependency><groupId>junit</groupId><artifactId>junit</artifactId><version>4.13.2</version><scope>test</scope></dependency>\n"
            "  </dependencies>\n"
            "  <build><plugins><plugin><artifactId>maven-jar-plugin</artifactId><configuration><anything>here</anything></configuration></plugin></plugins></build>\n"
            "</project>\n";
        QCOMPARE(check(pom, pomText), QStringList());
        QCOMPARE(check(pom, QByteArray(pomText).replace("<packaging>jar</packaging>", "<packaging>jar</packaging><packages>x</packages>")).size(), 1);

        const auto msbuild = shipped("msbuild/Microsoft.Build.xsd", true, true);
        const QByteArray project =
            "<Project Sdk=\"Microsoft.NET.Sdk\">\n"
            "  <PropertyGroup>\n    <OutputType>Exe</OutputType>\n    <TargetFramework>net10.0</TargetFramework>\n"
            "    <Nullable>enable</Nullable>\n    <MyOwnProperty>yes</MyOwnProperty>\n  </PropertyGroup>\n"
            "  <ItemGroup>\n    <PackageReference Include=\"Newtonsoft.Json\" Version=\"13.0.3\" />\n"
            "    <Compile Remove=\"old/**\" />\n    <None Update=\"a.txt\" CopyToOutputDirectory=\"PreserveNewest\" />\n  </ItemGroup>\n"
            "  <Target Name=\"Hello\" AfterTargets=\"Build\">\n    <Message Text=\"Hello\" Importance=\"high\" />\n  </Target>\n"
            "</Project>\n";
        const QStringList projectIssues = check(msbuild, project);
        QVERIFY2(projectIssues.isEmpty(), qPrintable(projectIssues.join(" | ")));

        const auto nuspec = shipped("nuspec.xsd", true);
        const QByteArray package =
            "<?xml version=\"1.0\"?>\n<package xmlns=\"http://schemas.microsoft.com/packaging/2013/05/nuspec.xsd\">\n"
            "  <metadata>\n    <id>Demo</id>\n    <version>1.0.0</version>\n    <authors>me</authors>\n    <description>A demo.</description>\n"
            "    <dependencies><group targetFramework=\"net8.0\"><dependency id=\"X\" version=\"1.0.0\" /></group></dependencies>\n"
            "  </metadata>\n  <files><file src=\"bin\\**\" target=\"lib\" /></files>\n</package>\n";
        const QStringList packageIssues = check(nuspec, package);
        QVERIFY2(packageIssues.isEmpty(), qPrintable(packageIssues.join(" | ")));
        QVERIFY(!check(nuspec, QByteArray(package).replace("<id>Demo</id>", "")).isEmpty()); // <id> is required
    }

    void speed()
    {
        const auto msbuild = shipped("msbuild/Microsoft.Build.xsd", true, true);
        QByteArray text = "<Project Sdk=\"Microsoft.NET.Sdk\">\n  <ItemGroup>\n";
        for (int i = 0; i < 20000; ++i)
            text += "    <Compile Include=\"src/file" + QByteArray::number(i) + ".cs\" />\n";
        text += "  </ItemGroup>\n</Project>\n";
        std::atomic_bool cancelled = false;
        const StructureTree tree = XmlFormat(false).analyze(text, cancelled);
        QElapsedTimer timer;
        timer.start();
        const auto result = XmlSchema::validate(msbuild, tree, text);
        qInfo().noquote() << QStringLiteral("%1 nodes checked in %2 ms").arg(tree.nodes.size()).arg(timer.elapsed());
        QVERIFY2(result.issues.empty(), result.issues.empty() ? "" : qPrintable(result.issues.front().message));
        QVERIFY2(timer.elapsed() < 3000 * test::kSlowBuildFactor, "too slow"); // Release: about 70 ms (Linux), 230 ms (Windows)
    }
};

QTEST_MAIN(TestXmlSchema)
#include "tst_xmlschema.moc"
