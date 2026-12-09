// Every sample file in assets-test/samples (see its manifest.json): encoding and
// line-ending detection, format detection and syntax errors, byte-exact saving,
// drawing in the editor, and opening all of them in the main window.

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/MainWindow.h"
#include "core/Document.h"
#include "editor/DocumentStructure.h"
#include "editor/EditorView.h"
#include "editor/FormatRegistry.h"
#include "plugins/IniPlugin.h"
#include "plugins/JsonPlugin.h"
#include "plugins/MarkdownPlugin.h"
#include "plugins/XmlPlugin.h"
#include "plugins/LogPlugin.h"
#include "plugins/YamlPlugin.h"

#include <QDirIterator>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QtTest>

using namespace wplus;

namespace {

QString samplesDir()
{
    return QStringLiteral(WPLUS_TEST_ASSETS_DIR) + QStringLiteral("/samples");
}

QJsonObject manifest()
{
    QFile file(samplesDir() + QStringLiteral("/manifest.json"));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("files")).toObject();
}

} // namespace

class TestAssets : public QObject
{
    Q_OBJECT

    JsonFormat m_json;
    IniFormat m_ini;
    MarkdownFormat m_markdown;
    YamlFormat m_yaml;
    XmlFormat m_xml{false};
    XmlFormat m_html{true};
    LogFormat m_log;
    FormatRegistry m_formats;

private slots:
    void initTestCase()
    {
        QVERIFY2(!manifest().isEmpty(), "assets-test/samples/manifest.json is missing or invalid");
        m_formats.add(&m_json);
        m_formats.add(&m_ini);
        m_formats.add(&m_markdown);
        m_formats.add(&m_yaml);
        m_formats.add(&m_xml);
        m_formats.add(&m_html);
        m_formats.add(&m_log);
    }

    void everyFileIsDescribed()
    {
        const QJsonObject files = manifest();
        QStringList found;
        QDirIterator walk(samplesDir(), QDir::Files, QDirIterator::Subdirectories);
        while (walk.hasNext()) {
            const QString relative = QDir(samplesDir()).relativeFilePath(walk.next());
            if (relative != QStringLiteral("manifest.json"))
                found << relative;
        }
        for (const QString &file : std::as_const(found))
            QVERIFY2(files.contains(file), qPrintable(file + QStringLiteral(" is not in manifest.json")));
        for (auto it = files.begin(); it != files.end(); ++it)
            QVERIFY2(found.contains(it.key()), qPrintable(it.key() + QStringLiteral(" is listed but missing")));
    }

    void samples_data()
    {
        QTest::addColumn<QString>("file");
        const QJsonObject files = manifest();
        for (auto it = files.begin(); it != files.end(); ++it)
            QTest::newRow(qPrintable(it.key())) << it.key();
    }

    void samples()
    {
        QFETCH(QString, file);
        const QJsonObject expected = manifest().value(file).toObject();
        const QString path = samplesDir() + QLatin1Char('/') + file;
        const QByteArray original = test::readFile(path);

        Document document;
        QString error;
        QVERIFY2(document.load(path, &error), qPrintable(error));
        QCOMPARE(encodingKey(document.encoding()), expected.value(QStringLiteral("encoding")).toString());
        const QString ending = expected.value(QStringLiteral("lineEnding")).toString();
        if (ending != QStringLiteral("none"))
            QCOMPARE(document.lineEnding() == Document::LineEnding::CRLF ? QStringLiteral("crlf")
                     : document.lineEnding() == Document::LineEnding::CR ? QStringLiteral("cr")
                                                                          : QStringLiteral("lf"),
                     ending);
        QCOMPARE(document.hasMixedLineEndings(), expected.value(QStringLiteral("mixedLineEndings")).toBool());
        if (isByteCompatible(document.encoding().encoding))
            QCOMPARE(document.lineCount(), qint64(original.count(ending == QStringLiteral("cr") ? '\r' : '\n')) + 1);

        // Format and syntax errors.
        FormatPlugin *format = m_formats.formatFor(path, original.left(64 * 1024));
        QCOMPARE(format ? format->formatId() : QString(), expected.value(QStringLiteral("format")).toString());
        if (format) {
            const std::atomic_bool cancelled = false;
            const StructureTree tree = format->analyze(document.read(0, document.size()), cancelled);
            QStringList errors;
            for (const SyntaxError &e : tree.errors)
                errors << QStringLiteral("%1:%2").arg(document.lineOfOffset(e.offset) + 1).arg(e.message);
            QStringList wanted;
            for (const QJsonValue &value : expected.value(QStringLiteral("errors")).toArray())
                wanted << value.toString();
            QCOMPARE(errors, wanted);

            // Foldable regions, whatever the whitespace between the tokens.
            if (expected.contains(QStringLiteral("folds"))) {
                QStringList folds;
                for (const FoldRegion &region :
                     DocumentStructure::computeFoldRegions(tree, document.read(0, document.size())))
                    folds << QStringLiteral("%1-%2").arg(region.startLine + 1).arg(region.endLine + 1);
                QStringList wantedFolds;
                for (const QJsonValue &value : expected.value(QStringLiteral("folds")).toArray())
                    wantedFolds << value.toString();
                QCOMPARE(folds, wantedFolds);
            }
        }

        // Saving writes back exactly the same bytes.
        QTemporaryDir dir;
        const QString copy = dir.filePath(QFileInfo(file).fileName());
        QVERIFY2(document.saveAs(copy, &error), qPrintable(error));
        QVERIFY2(test::readFile(copy) == original, "saving changed the bytes");

        // The editor can draw it (binary files, control characters, long lines, ...).
        EditorView view(&document);
        view.resize(800, 400);
        view.setFormat(format);
        QVERIFY(!view.grab().isNull());
        view.setSelection(document.size(), document.size());
        QVERIFY(!view.grab().isNull());
    }

    void allSamplesOpenInTheWindow()
    {
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.restoreSession = false;
        settings.setValues(values);
        MainWindow window(&settings);
        QStringList paths;
        const QJsonObject files = manifest();
        for (auto it = files.begin(); it != files.end(); ++it)
            paths << samplesDir() + QLatin1Char('/') + it.key();
        window.openFiles(paths);
        QCOMPARE(window.documentCount(), paths.size());
    }
};

QTEST_MAIN(TestAssets)
#include "tst_assets.moc"
