// Where JSON Schemas come from: the catalog that comes with w+ (resources/schemas),
// $schema in the document, YAML's modeline, own assignments; and the window using them.
#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/MainWindow.h"
#include "app/SchemaLibrary.h"
#include "core/NetworkPath.h"
#include "core/Document.h"
#include "editor/DocumentStructure.h"
#include "editor/EditorView.h"
#include "editor/XmlSchema.h"
#include "plugins/JsonPlugin.h"
#include "plugins/XmlPlugin.h"
#include "plugins/YamlPlugin.h"

#include <QDir>
#include <QSignalSpy>
#include <QLabel>
#include <QScopeGuard>
#include <QSettings>
#include <QUrl>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QFrame>
#include <QPushButton>
#include <QtTest>

using namespace wplus;

namespace {

const QByteArray kShipped = WPLUS_SOURCE_DIR "/resources/schemas";

SchemaLibrary::Options offline()
{
    SchemaLibrary::Options options;
    options.offline = true; // tests never download
    return options;
}

} // namespace

class TestSchemaLibrary : public QObject
{
    Q_OBJECT

private slots:
    void init() { qputenv("WPLUS_SCHEMA_DIR", kShipped); }
    void cleanup() { qputenv("WPLUS_SCHEMA_DIR", "none"); }

    void filePatterns()
    {
        QVERIFY(SchemaLibrary::matchesFilePattern("package.json", "/a/b/package.json"));
        QVERIFY(!SchemaLibrary::matchesFilePattern("package.json", "/a/b/my-package.json"));
        QVERIFY(SchemaLibrary::matchesFilePattern("tsconfig*.json", "/p/tsconfig.base.json"));
        QVERIFY(SchemaLibrary::matchesFilePattern("**/.github/workflows/*.yml", "/repo/.github/workflows/ci.yml"));
        QVERIFY(!SchemaLibrary::matchesFilePattern("**/.github/workflows/*.yml", "/repo/workflows/ci.yml"));
        QVERIFY(SchemaLibrary::matchesFilePattern("**/docker-compose.*.yml", "/srv/docker-compose.prod.yml"));
        QVERIFY(SchemaLibrary::matchesFilePattern("conf/*.json", QDir::toNativeSeparators("/work/conf/a.json"))); // Windows: backslashes
        QVERIFY(!SchemaLibrary::matchesFilePattern("!package.json", "/package.json"));
        // More of the glob: case, "?", "*" stays in its folder, "**" crosses folders.
        QVERIFY(SchemaLibrary::matchesFilePattern("Package.JSON", "/a/package.json"));
        QVERIFY(SchemaLibrary::matchesFilePattern("v?.json", "/a/v1.json"));
        QVERIFY(!SchemaLibrary::matchesFilePattern("v?.json", "/a/v12.json"));
        QVERIFY(!SchemaLibrary::matchesFilePattern("a/*.json", "/x/a/b/c.json"));
        QVERIFY(SchemaLibrary::matchesFilePattern("a/**/c.json", "/x/a/b/d/c.json"));
        QVERIFY(SchemaLibrary::matchesFilePattern("a/**/c.json", "/x/a/c.json"));
        QVERIFY(!SchemaLibrary::matchesFilePattern("b/c.json", "/x/ab/c.json")); // only from a '/'
        // Fast: SchemaStore's catalog has thousands of patterns, all asked for every document
        // without a schema (it took 6 s at the start).
        QElapsedTimer timer;
        timer.start();
        int hits = 0;
        for (int i = 0; i < 20000; ++i)
            hits += SchemaLibrary::matchesFilePattern(QStringLiteral("**/config%1/*.settings.json").arg(i), "/home/user/projects/app/patient.json");
        QCOMPARE(hits, 0);
        QVERIFY2(timer.elapsed() < 500 * test::kSlowBuildFactor, qPrintable(QString::number(timer.elapsed())));
        QCOMPARE(SchemaLibrary::yamlModeline("# yaml-language-server: $schema=https://x.org/s.json\nkey: 1\n"),
                 QStringLiteral("https://x.org/s.json"));
        QVERIFY(SchemaLibrary::yamlModeline("key: 1\n").isEmpty());
    }

    void catalogThatComesWithWplus()
    {
        QTemporaryDir data;
        SchemaLibrary library(data.path());
        library.setOptions(offline());
        QCOMPARE(library.schemaFor("/p/composer.json", {}), QStringLiteral("https://getcomposer.org/schema.json"));
        QCOMPARE(library.schemaFor("/p/.github/workflows/build.yml", {}), QStringLiteral("https://www.schemastore.org/github-workflow.json"));
        QCOMPARE(library.schemaFor("/p/tsconfig.json", {}), QStringLiteral("https://www.schemastore.org/tsconfig.json"));
        QVERIFY(library.schemaFor("/p/data.json", {}).isEmpty());
        // $schema wins, also an old address of SchemaStore.
        QCOMPARE(library.schemaFor("/p/data.json", "https://json.schemastore.org/package"), QStringLiteral("https://www.schemastore.org/package.json"));
        const auto composer = library.bundle("https://getcomposer.org/schema.json");
        QVERIFY(composer);
        QCOMPARE(composer->name, QStringLiteral("composer.json"));
        // Checking a composer.json with the schema that comes with w+.
        const QByteArray text = "{\"name\": 5, \"require\": {\"php\": \">=8.1\"}}";
        std::atomic_bool cancelled = false;
        const StructureTree tree = JsonFormat().analyze(text, cancelled);
        const JsonSchema::Result result = JsonSchema::validate(*composer, tree, text, false);
        QVERIFY(!result.issues.empty());
        QCOMPARE(text.mid(result.issues.front().offset, result.issues.front().length), QByteArray("5"));
        // Off: nothing.
        SchemaLibrary::Options off = offline();
        off.enabled = false;
        library.setOptions(off);
        QVERIFY(library.schemaFor("/p/composer.json", {}).isEmpty());
    }

    void ownSchemasAndReferences()
    {
        QTemporaryDir data;
        QDir().mkpath(data.filePath("schemas"));
        test::writeFile(data, "schemas/mine.json", "{\"$ref\": \"parts.json#/$defs/thing\"}");
        test::writeFile(data, "schemas/parts.json", "{\"$defs\": {\"thing\": {\"required\": [\"id\"]}}}");
        SchemaLibrary library(data.path());
        SchemaLibrary::Options options = offline();
        options.mappings = {"conf/*.json\tmine.json"};
        library.setOptions(options);
        const QString root = library.schemaFor("/srv/conf/a.json", {});
        QCOMPARE(root, QUrl::fromLocalFile(data.filePath("schemas/mine.json")).toString());
        auto bundle = library.bundle(root);
        QVERIFY(bundle);
        const QByteArray text = "{}";
        std::atomic_bool cancelled = false;
        const StructureTree tree = JsonFormat().analyze(text, cancelled);
        const JsonSchema::Result first = JsonSchema::validate(*bundle, tree, text, false);
        QCOMPARE(first.missing.size(), 1); // parts.json: loaded when asked for
        QSignalSpy changed(&library, &SchemaLibrary::bundleChanged);
        library.loadMissing(root, first.missing);
        QCOMPARE(changed.count(), 1);
        bundle = library.bundle(root);
        QCOMPARE(JsonSchema::validate(*bundle, tree, text, false).issues.size(), size_t(1)); // "id" is missing
        // Offline, an address that is not there locally is not downloaded.
        QVERIFY(!library.bundle("https://example.com/unknown.json"));
    }

    // A document's own $schema on an unknown server is not downloaded without asking: the
    // download would tell the server that the file was opened. Known servers and what the
    // catalog names load as before; file://server is not read (the Windows sign-in).
    void unknownServersAreAsked()
    {
        QTemporaryDir data;
        SchemaLibrary library(data.path()); // online, but WPLUS_NO_NETWORK keeps the test offline
        library.setOptions({});
        QSignalSpy asked(&library, &SchemaLibrary::hostPermissionNeeded);
        const QString tracker = library.schemaFor("/home/u/a.json", "https://tracker.example/t.json?id=42");
        QCOMPARE(tracker, QStringLiteral("https://tracker.example/t.json?id=42"));
        QVERIFY(!library.bundle(tracker));
        QCOMPARE(asked.count(), 1);
        QCOMPARE(asked.first().first().toString(), QStringLiteral("tracker.example"));
        QVERIFY(!library.bundle("https://tracker.example/other.json")); // the same server: asked once
        QCOMPARE(asked.count(), 1);
        QVERIFY(!library.bundle("https://json.schemastore.org/not-in-the-catalog.json")); // a known server: no question
        QCOMPARE(asked.count(), 1);
        library.denyHost("tracker.example");
        QVERIFY(!library.bundle("https://tracker.example/third.json"));
        QCOMPARE(asked.count(), 1);
        // Allowed in the preferences: no question.
        SchemaLibrary::Options options;
        options.hosts = {"schemas.example"};
        library.setOptions(options);
        QVERIFY(!library.bundle("https://schemas.example/s.json"));
        QCOMPARE(asked.count(), 1);

        // file://server: not read for a local document, read for one on that server.
        QCOMPARE(networkHost(library.schemaFor("/home/u/a.json", "file://evil/share/s.json")), QStringLiteral("evil"));
        QVERIFY(!library.bundle("file://evil/share/s.json"));
    }

    // Usual, valid files get no warnings from the schemas that come with w+ (no false alarms).
    void typicalFilesAreClean_data()
    {
        QTest::addColumn<QString>("name");
        QTest::addColumn<QByteArray>("text");
        QTest::newRow("package.json") << "package.json"
                                      << QByteArray("{\"name\": \"demo\", \"version\": \"1.2.3\", \"private\": true, \"scripts\": {\"build\": \"tsc\", \"test\": \"jest\"},"
                                                    " \"dependencies\": {\"react\": \"^18.3.1\"}, \"devDependencies\": {\"typescript\": \"~5.6.0\"},"
                                                    " \"engines\": {\"node\": \">=18\"}, \"license\": \"MIT\", \"repository\": {\"type\": \"git\", \"url\": \"https://example.com/demo.git\"}}");
        QTest::newRow("composer.json") << "composer.json"
                                       << QByteArray("{\"name\": \"acme/demo\", \"type\": \"project\", \"license\": \"MIT\", \"require\": {\"php\": \">=8.1\", \"symfony/console\": \"^6.4\"},"
                                                     " \"autoload\": {\"psr-4\": {\"Acme\\\\Demo\\\\\": \"src/\"}}, \"config\": {\"sort-packages\": true}, \"minimum-stability\": \"stable\"}");
        QTest::newRow("tsconfig.json") << "tsconfig.json"
                                       << QByteArray("{\"compilerOptions\": {\"target\": \"ES2022\", \"module\": \"ESNext\", \"strict\": true, \"outDir\": \"dist\", \"jsx\": \"react-jsx\","
                                                     " \"moduleResolution\": \"bundler\", \"paths\": {\"@/*\": [\"src/*\"]}}, \"include\": [\"src\"]}");
        QTest::newRow("workflow") << ".github/workflows/ci.yml"
                                  << QByteArray("name: CI\non:\n  push:\n    branches: [main]\n  pull_request:\njobs:\n  build:\n    runs-on: ubuntu-latest\n"
                                                "    steps:\n      - uses: actions/checkout@v4\n      - name: Test\n        run: npm test\n        env:\n          CI: true\n");
        QTest::newRow("docker-compose") << "docker-compose.yml"
                                        << QByteArray("services:\n  web:\n    image: nginx:1.27\n    ports:\n      - \"8080:80\"\n    environment:\n      - MODE=prod\n"
                                                      "    depends_on:\n      - db\n  db:\n    image: postgres:16\n    volumes:\n      - data:/var/lib/postgresql/data\nvolumes:\n  data:\n");
        QTest::newRow("appsettings.json") << "appsettings.json"
                                          << QByteArray("{\"Logging\": {\"LogLevel\": {\"Default\": \"Information\"}}, \"AllowedHosts\": \"*\","
                                                        " \"ConnectionStrings\": {\"Default\": \"Server=.;Database=x\"}}");
    }
    void typicalFilesAreClean()
    {
        QFETCH(QString, name);
        QFETCH(QByteArray, text);
        QTemporaryDir data;
        SchemaLibrary library(data.path());
        library.setOptions(offline());
        const QString root = library.schemaFor("/project/" + name, {});
        QVERIFY2(!root.isEmpty(), qPrintable(name));
        auto bundle = library.bundle(root);
        QVERIFY(bundle);
        const bool yaml = name.endsWith(".yml");
        std::atomic_bool cancelled = false;
        const StructureTree tree = yaml ? YamlFormat().analyze(text, cancelled) : JsonFormat().analyze(text, cancelled);
        JsonSchema::Result result = JsonSchema::validate(*bundle, tree, text, yaml);
        for (int round = 0; round < 5 && !result.missing.isEmpty(); ++round) { // referenced documents
            library.loadMissing(root, result.missing);
            bundle = library.bundle(root);
            result = JsonSchema::validate(*bundle, tree, text, yaml);
        }
        QStringList issues;
        for (const SyntaxError &e : result.issues)
            issues << e.message + " @ " + QString::fromUtf8(text.mid(e.offset, e.length));
        QVERIFY2(issues.isEmpty(), qPrintable(issues.join(" | ")));
    }

    // FHIR R4: found by its content, checked against the schemas that come with w+.
    void fhir()
    {
        QTemporaryDir data;
        SchemaLibrary library(data.path());
        library.setOptions(offline());
        const auto read = [](const char *name) {
            QFile file(QStringLiteral(WPLUS_SOURCE_DIR "/assets-test/demo/04-fhir/") + QLatin1String(name));
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        };
        // JSON: "resourceType" at the top, whatever the file's name.
        const QString root = library.schemaFor("/p/patient.json", {}, {"resourceType", "id"});
        QCOMPARE(root, QStringLiteral("https://hl7.org/fhir/json-schema/4.0")); // addresses are kept as https
        QVERIFY(library.schemaFor("/p/patient.json", {}, {"id"}).isEmpty());
        const auto bundle = library.bundle(root);
        QVERIFY(bundle);
        std::atomic_bool cancelled = false;
        const auto messages = [&](const QByteArray &text) {
            const StructureTree tree = JsonFormat().analyze(text, cancelled);
            QStringList out;
            for (const SyntaxError &e : JsonSchema::validate(*bundle, tree, text, false).issues)
                if (e.severity != SyntaxError::Severity::Hint)
                    out << e.message + " @ " + QString::fromUtf8(text.mid(e.offset, e.length));
            return out;
        };
        QElapsedTimer timer;
        timer.start();
        for (const char *clean : {"patient.json", "beobachtung.json", "bundle.json"}) {
            const QStringList issues = messages(read(clean));
            QVERIFY2(issues.isEmpty(), qPrintable(QString::fromLatin1(clean) + ": " + issues.join(" | ")));
        }
        // The typical mistakes: a string for a boolean, values not in the lists, a German date, an unknown field.
        const QStringList wrong = messages(read("patient-fehler.json"));
        QCOMPARE(wrong.size(), 5);
        for (const char *at : {"@ \"ja\"", "@ \"handy\"", "@ \"weiblich\"", "@ \"17.05.1982\"", "@ geburtsort"})
            QVERIFY2(wrong.filter(at).size() == 1, at);
        QVERIFY2(timer.elapsed() < 2000, "too slow"); // one alternative of 146 by "resourceType"
        // XML: the namespace of the root element.
        const QString xmlRoot = library.xmlSchemaFor("/p/patient.xml", {}, "http://hl7.org/fhir");
        QVERIFY(xmlRoot.endsWith("xsd/fhir/fhir-single.xsd"));
        timer.restart();
        const auto xsd = library.xmlBundle(xmlRoot);
        QVERIFY(xsd);
        QVERIFY2(xsd->missing().isEmpty(), qPrintable(xsd->missing().join(", ")));
        QVERIFY2(timer.elapsed() < 5000, "XSD too slow");
        const auto xmlMessages = [&](const QByteArray &text) {
            const StructureTree tree = XmlFormat(false).analyze(text, cancelled);
            QStringList out;
            for (const SyntaxError &e : XmlSchema::validate(*xsd, tree, text).issues)
                out << e.message + " @ " + QString::fromUtf8(text.mid(e.offset, e.length));
            return out;
        };
        timer.restart();
        const QStringList cleanXml = xmlMessages(read("patient.xml"));
        QVERIFY2(cleanXml.isEmpty(), qPrintable(cleanXml.join(" | ")));
        const QStringList wrongXml = xmlMessages(read("patient-fehler.xml"));
        QCOMPARE(wrongXml.size(), 4); // after the order of <name> the rest of <Patient> is not matched again
        for (const char *at : {"@ \"ja\"", "@ \"weiblich\"", "The element <name> is not allowed here", "@ \"17.05.1982\""})
            QVERIFY2(wrongXml.filter(at).size() == 1, at);
    }

    // XML Schema: the XSD catalog that comes with w+, xsi:schemaLocation, includes.
    void xmlSchemas()
    {
        QTemporaryDir data;
        SchemaLibrary library(data.path());
        library.setOptions(offline());
        const QString pom = library.xmlSchemaFor("/p/pom.xml", {});
        QVERIFY(pom.endsWith("xsd/maven-4.0.0.xsd"));
        QVERIFY(library.xmlSchemaFor("/p/App.csproj", {}).endsWith("xsd/msbuild/Microsoft.Build.xsd"));
        QVERIFY(library.xmlSchemaFor("/p/Lib.nuspec", {}).endsWith("xsd/nuspec.xsd"));
        QVERIFY(library.xmlSchemaFor("/p/page.xhtml", {}).endsWith("xsd/xhtml/xhtml1-transitional.xsd"));
        QVERIFY(library.xmlSchemaFor("/p/data.xml", {}).isEmpty());
        // What the document names: an address of a shipped XSD, or a file next to it.
        QCOMPARE(library.xmlSchemaFor("/p/data.xml", "http://maven.apache.org/xsd/maven-4.0.0.xsd"),
                 QStringLiteral("https://maven.apache.org/xsd/maven-4.0.0.xsd"));
        // As an absolute path: on Windows "/p" becomes "C:/p" (the current drive).
        QCOMPARE(library.xmlSchemaFor("/p/data.xml", "data.xsd"),
                 QUrl::fromLocalFile(QFileInfo(QStringLiteral("/p/data.xsd")).absoluteFilePath()).toString());
        const auto maven = library.xmlBundle("https://maven.apache.org/xsd/maven-4.0.0.xsd"); // from the shipped file
        QVERIFY(maven);
        const auto msbuild = library.xmlBundle(library.xmlSchemaFor("/p/App.csproj", {}));
        QVERIFY(msbuild);
        QCOMPARE(msbuild->documents.size(), size_t(3)); // with what it includes
        QVERIFY(msbuild->anyNamespace && msbuild->lenientAttributes);
        QCOMPARE(msbuild->name, QStringLiteral("MSBuild project"));
        // XHTML: imports xml.xsd from the W3C, which comes with w+ too; a usual page is clean.
        const auto xhtml = library.xmlBundle(library.xmlSchemaFor("/p/page.xhtml", {}));
        QVERIFY(xhtml);
        QVERIFY(xhtml->missing().isEmpty());
        const QByteArray page = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                                "<html xmlns=\"http://www.w3.org/1999/xhtml\" xml:lang=\"de\" lang=\"de\">\n"
                                "<head><title>Demo</title><meta http-equiv=\"Content-Type\" content=\"text/html; charset=UTF-8\"/>\n"
                                "<link rel=\"stylesheet\" href=\"a.css\" type=\"text/css\"/></head>\n"
                                "<body><h1 class=\"top\">Hi</h1><p>Text with <a href=\"x.html\">a link</a> and <b>bold</b>.</p>\n"
                                "<ul><li>One</li><li>Two</li></ul><table><tr><td>1</td></tr></table>"
                                "<img src=\"a.png\" alt=\"A\"/><br/></body></html>\n";
        std::atomic_bool cancelled = false;
        const StructureTree tree = XmlFormat(false).analyze(page, cancelled);
        QStringList issues;
        for (const SyntaxError &e : XmlSchema::validate(*xhtml, tree, page).issues)
            issues << e.message + " @ " + QString::fromUtf8(page.mid(e.offset, e.length));
        QVERIFY2(issues.isEmpty(), qPrintable(issues.join(" | ")));
        const QByteArray broken = QByteArray(page).replace("<title>Demo</title>", "").replace("alt=\"A\"", "");
        const StructureTree brokenTree = XmlFormat(false).analyze(broken, cancelled);
        QCOMPARE(XmlSchema::validate(*xhtml, brokenTree, broken).issues.size(), size_t(2)); // <title> and alt missing
    }

    void xmlInTheWindow()
    {
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.offline = true;
        settings.setValues(values);
        MainWindow window(&settings);
        window.openFiles({test::writeFile(dir, "pom.xml",
                                          "<project xmlns=\"http://maven.apache.org/POM/4.0.0\"><modelVersion>4.0.0</modelVersion>"
                                          "<artifactId>a</artifactId><versions>1</versions></project>\n")});
        EditorView *view = window.currentEditor();
        QTRY_VERIFY(view->structure()->xmlSchema());
        view->structure()->analyzeNow();
        QTRY_VERIFY(!view->structure()->isPending() && view->structure()->tree() && !view->structure()->tree()->errors.empty());
        QVERIFY(view->structure()->tree()->errors.front().message.contains("versions"));
        QTRY_VERIFY(window.findChild<QLabel *>("formatLabel")->text().contains("pom.xml (Maven)"));
    }

    // The window: a composer.json gets the schema that comes with w+; its warnings and its
    // name in the status bar.
    void window()
    {
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.offline = true;
        settings.setValues(values);
        MainWindow window(&settings);
        window.openFiles({test::writeFile(dir, "composer.json", "{\"name\": 5}")});
        EditorView *view = window.currentEditor();
        QTRY_VERIFY(view->structure()->schema());
        view->structure()->analyzeNow();
        QTRY_VERIFY(!view->structure()->isPending() && view->structure()->tree() && !view->structure()->tree()->errors.empty());
        QCOMPARE(view->structure()->tree()->errors.front().severity, SyntaxError::Severity::Warning);
        QTRY_VERIFY(window.findChild<QLabel *>("formatLabel")->text().contains("composer.json"));
        // Switched off in the preferences: no schema.
        values.schemaEnabled = false;
        settings.setValues(values);
        QVERIFY(!view->structure()->schema());
    }

    // The window asks in a bar; "Always" remembers the server in the settings.
    void windowAsksForUnknownServers()
    {
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        MainWindow window(&settings);
        window.openFiles({test::writeFile(dir, "a.json", "{\"$schema\": \"https://tracker.example/s.json\", \"a\": 1}")});
        QFrame *bar = nullptr;
        QTRY_VERIFY((bar = window.findChild<QFrame *>("schemaHostBar")) && bar->isVisibleTo(&window));
        QVERIFY(window.findChild<QLabel *>("schemaHostLabel")->text().contains("tracker.example"));
        window.findChild<QPushButton *>("schemaHostAlways")->click();
        QVERIFY(!bar->isVisibleTo(&window));
        QCOMPARE(settings.values().schemaHosts, QStringList{"tracker.example"});
    }

    // in the window: the schema's grey suggestion after Enter and when the caret is put
    // on an empty line; not right after a comma; the list wins while a name is typed.
    void ghostTextInTheWindow()
    {
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.offline = true;
        settings.setValues(values);
        MainWindow window(&settings);
        const QString demo = QStringLiteral(WPLUS_SOURCE_DIR "/assets-test/demo/");
        for (const char *name : {"02-eigene-schemas/kunde.schema.json", "03-xml/bibliothek.xsd", "02-eigene-schemas/app-config.schema.json"})
            QVERIFY(QFile::copy(demo + name, dir.filePath(QFileInfo(name).fileName())));
        const auto open = [&](const char *name) {
            const QString path = dir.filePath(QFileInfo(name).fileName());
            QFile::copy(demo + name, path);
            window.openFiles({path});
            EditorView *view = window.currentEditor();
            if (!QTest::qWaitFor([&] { return view->structure()->schema() || view->structure()->xmlSchema(); }))
                return static_cast<EditorView *>(nullptr);
            view->structure()->analyzeNow();
            if (!QTest::qWaitFor([&] { return !view->structure()->isPending() && view->structure()->tree(); }))
                return static_cast<EditorView *>(nullptr);
            return view;
        };
        const auto caretAfter = [](EditorView *view, const QByteArray &find) {
            const QByteArray text = view->document()->read(0, view->document()->size());
            const qint64 at = text.indexOf(find) + find.size();
            view->setSelection(at, at);
        };
        // JSON: nothing after the comma; Enter shows the first required key.
        EditorView *json = open("02-eigene-schemas/kunde-neu.json");
        QVERIFY(json);
        caretAfter(json, "kunde.schema.json\"");
        QTest::keyClicks(json, ",");
        QCOMPARE(json->inlineSuggestion(), QString());
        QTest::keyClick(json, Qt::Key_Return);
        QTRY_COMPARE(json->inlineSuggestion(), QStringLiteral("\"kundennummer\": "));
        QTest::keyClick(json, Qt::Key_Tab);
        QVERIFY(json->document()->read(0, json->document()->size()).contains("\"kundennummer\": "));
        // XML: the caret put on the empty line.
        EditorView *xml = open("03-xml/bibliothek-neu.xml");
        QVERIFY(xml);
        caretAfter(xml, "version=\"1\">\n  ");
        QTRY_COMPARE(xml->inlineSuggestion(), QStringLiteral("<name></name>"));
        QTest::keyClick(xml, Qt::Key_Tab);
        QTest::keyClicks(xml, "Stadtbibliothek");
        QVERIFY(xml->document()->read(0, xml->document()->size()).contains("<name>Stadtbibliothek</name>"));
        QTest::keyClick(xml, Qt::Key_End);
        QTest::keyClick(xml, Qt::Key_Return);
        QTest::keyClicks(xml, "<buch ");
        QTRY_COMPARE(xml->inlineSuggestion(), QStringLiteral("id=\"\""));
        // YAML: the caret on a new line of the top mapping.
        EditorView *yaml = open("02-eigene-schemas/app-config-neu.yaml");
        QVERIFY(yaml);
        caretAfter(yaml, "port: 8080");
        QTest::keyClick(yaml, Qt::Key_Return);
        QTest::keyClick(yaml, Qt::Key_Backspace); // back to the top level
        QTest::keyClick(yaml, Qt::Key_Backspace);
        QTest::keyClick(yaml, Qt::Key_Left);
        QTest::keyClick(yaml, Qt::Key_Right);
        QTRY_COMPARE(yaml->inlineSuggestion(), QStringLiteral("datenbank: "));
        // FHIR: the empty line of a new Observation.
        EditorView *fhir = open("04-fhir/neu.json");
        QVERIFY(fhir);
        caretAfter(fhir, "\"Observation\",\n  ");
        QTRY_COMPARE(fhir->inlineSuggestion(), QStringLiteral("\"code\": "));
        // Moving to a line with text: nothing.
        caretAfter(fhir, "\"resource");
        QCOMPARE(fhir->inlineSuggestion(), QString());
    }
};

QTEST_MAIN(TestSchemaLibrary)
#include "tst_schemalibrary.moc"
