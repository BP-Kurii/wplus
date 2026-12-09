// Sorting keys: JSON objects, YAML mappings and INI sections, on all levels, only the
// order changes; comments directly above an entry move with it; a selection sorts only what
// lies in it; Edit > Sort Keys is one undo step.
#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/MainWindow.h"
#include "core/Document.h"
#include "editor/DocumentStructure.h"
#include "editor/EditorView.h"
#include "editor/KeySort.h"
#include "plugins/IniPlugin.h"
#include "plugins/JsonPlugin.h"
#include "plugins/YamlPlugin.h"

#include <QAction>
#include <QMenu>
#include <QElapsedTimer>
#include <QSettings>
#include <QtTest>

using namespace wplus;

namespace {

QByteArray sorted(const FormatPlugin &format, const QByteArray &text, KeySort::Order order = KeySort::Order::Ascending,
                  qint64 from = 0, qint64 to = -1, QString *error = nullptr)
{
    std::atomic_bool cancelled = false;
    const StructureTree tree = format.analyze(text, cancelled);
    const KeySort::Result result = KeySort::sort(tree, text, format.formatId(), from, to < 0 ? text.size() : to, order);
    if (error)
        *error = result.error;
    return result.ok ? result.text : QByteArray("<not sorted>");
}

} // namespace

class TestKeySort : public QObject
{
    Q_OBJECT

private slots:
    void naturalOrder()
    {
        QStringList keys{"item10", "Item2", "item2", "beta", "Alpha", "item1", "a"};
        std::stable_sort(keys.begin(), keys.end(), [](const QString &a, const QString &b) { return KeySort::naturalCompare(a, b) < 0; });
        QCOMPARE(keys, (QStringList{"a", "Alpha", "beta", "item1", "Item2", "item2", "item10"}));
    }

    void json()
    {
        const JsonFormat json;
        const QByteArray text = "{\n"
                                "  \"zeta\": 1,\n"
                                "  \"b\": {\"y\": 2, \"x\": [{\"d\": 1, \"c\": 2}, 3]},\n"
                                "  \"a10\": true,\n"
                                "  \"a2\": null\n"
                                "}\n";
        QCOMPARE(sorted(json, text), QByteArray("{\n"
                                                "  \"a2\": null,\n"
                                                "  \"a10\": true,\n"
                                                "  \"b\": {\"x\": [{\"c\": 2, \"d\": 1}, 3], \"y\": 2},\n"
                                                "  \"zeta\": 1\n"
                                                "}\n"));
        QCOMPARE(sorted(json, text, KeySort::Order::Descending), QByteArray("{\n"
                                                                            "  \"zeta\": 1,\n"
                                                                            "  \"b\": {\"y\": 2, \"x\": [{\"d\": 1, \"c\": 2}, 3]},\n"
                                                                            "  \"a10\": true,\n"
                                                                            "  \"a2\": null\n"
                                                                            "}\n"));
        // Arrays keep their order; a sorted document stays as it is.
        QCOMPARE(sorted(json, "[3, 1, {\"b\": 1, \"a\": 2}]"), QByteArray("[3, 1, {\"a\": 2, \"b\": 1}]"));
        QCOMPARE(sorted(json, "{\"a\": 1, \"b\": 2}"), QByteArray("{\"a\": 1, \"b\": 2}"));
    }

    void jsonComments()
    {
        const JsonFormat json; // JSONC: comments are errors in JSON, but sorting works
        const QByteArray text = "{\n"
                                "  // the last one\n"
                                "  \"z\": 1,\n"
                                "  \"a\": 2\n"
                                "}\n";
        QCOMPARE(sorted(json, text), QByteArray("{\n"
                                                "  \"a\": 2,\n"
                                                "  // the last one\n"
                                                "  \"z\": 1\n"
                                                "}\n"));
        QString error;
        QCOMPARE(sorted(json, "{\"b\": 1 \"a\": 2}", KeySort::Order::Ascending, 0, -1, &error), QByteArray("<not sorted>"));
        QVERIFY(error.contains("syntax"));
    }

    void yaml()
    {
        const YamlFormat yaml;
        const QByteArray text = "server:\n"
                                "  port: 8080   # the default\n"
                                "  host: example\n"
                                "# about the users\n"
                                "users:\n"
                                "  - name: Anna\n"
                                "    age: 34\n"
                                "  - name: Bert\n"
                                "    age: 27\n"
                                "colors: {red: 1, blue: 2}\n";
        QCOMPARE(sorted(yaml, text), QByteArray("colors: {blue: 2, red: 1}\n"
                                                "server:\n"
                                                "  host: example\n"
                                                "  port: 8080   # the default\n"
                                                "# about the users\n"
                                                "users:\n"
                                                "  - age: 34\n"
                                                "    name: Anna\n"
                                                "  - age: 27\n"
                                                "    name: Bert\n"));
    }

    void ini()
    {
        const IniFormat ini;
        const QByteArray text = "top=1\n"
                                "alpha=2\n"
                                "[zserver]\n"
                                "; the port\n"
                                "port=8080\n"
                                "host = example\n"
                                "\n"
                                "[aclient]\n"
                                "timeout=5\n"
                                "retries=3\n";
        // Keys in each section; the sections keep their order.
        QCOMPARE(sorted(ini, text), QByteArray("alpha=2\n"
                                               "top=1\n"
                                               "[zserver]\n"
                                               "host = example\n"
                                               "; the port\n"
                                               "port=8080\n"
                                               "\n"
                                               "[aclient]\n"
                                               "retries=3\n"
                                               "timeout=5\n"));
    }

    void selection()
    {
        const JsonFormat json;
        const QByteArray text = "{\"d\": 1, \"c\": 2, \"b\": 3, \"a\": {\"y\": 1, \"x\": 2}}";
        // Only the entries in the selection change places, among their own places.
        const qint64 from = text.indexOf("\"c\"");
        const qint64 to = text.indexOf(", \"a\"");
        QCOMPARE(sorted(json, text, KeySort::Order::Ascending, from, to), QByteArray("{\"d\": 1, \"b\": 3, \"c\": 2, \"a\": {\"y\": 1, \"x\": 2}}"));
        // An object in the selection: all of its keys.
        const qint64 inner = text.indexOf("{\"y\"");
        QCOMPARE(sorted(json, text, KeySort::Order::Ascending, inner, text.size() - 1),
                 QByteArray("{\"d\": 1, \"c\": 2, \"b\": 3, \"a\": {\"x\": 2, \"y\": 1}}"));
    }

    // Edit > Sort Keys: one undo step, the selection stays, read-only documents are not changed.
    void command()
    {
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        MainWindow window(&settings);
        window.openFiles({test::writeFile(dir, "a.json", "{\"b\": 1, \"a\": 2}\n")});
        EditorView *view = window.currentEditor();
        Document *document = view->document();
        window.findChild<QAction *>("sortKeysAscending")->trigger();
        QTRY_COMPARE(document->read(0, document->size()), QByteArray("{\"a\": 2, \"b\": 1}\n"));
        window.findChild<QAction *>("sortKeysDescending")->trigger();
        QTRY_COMPARE(document->read(0, document->size()), QByteArray("{\"b\": 1, \"a\": 2}\n"));
        document->undo();
        QCOMPARE(document->read(0, document->size()), QByteArray("{\"a\": 2, \"b\": 1}\n"));
        document->setWriteProtected(true);
        window.findChild<QAction *>("sortKeysDescending")->trigger();
        QTest::qWait(50);
        QCOMPARE(document->read(0, document->size()), QByteArray("{\"a\": 2, \"b\": 1}\n"));
        // Plain text has no keys: the commands are off.
        window.openFiles({test::writeFile(dir, "b.txt", "b\na\n")});
        QAction *ascending = window.findChild<QAction *>("sortKeysAscending");
        auto *edit = qobject_cast<QMenu *>(ascending->parent());
        QVERIFY(edit);
        emit edit->aboutToShow(); // the states are set when the menu opens
        QVERIFY(!ascending->isEnabled());
    }

    // Speed: an 8 MB JSON document.
    void largeDocument()
    {
        QByteArray text = "{\"users\": [\n";
        int count = 0;
        while (text.size() < 8 * 1024 * 1024) {
            text += "  {\"name\": \"user" + QByteArray::number(count) + "\", \"id\": " + QByteArray::number(count)
                    + ", \"zip\": \"12345\", \"age\": " + QByteArray::number(count % 90) + "},\n";
            ++count;
        }
        text += "  {\"b\": 1, \"a\": 2}\n], \"count\": 1}\n";
        std::atomic_bool cancelled = false;
        const StructureTree tree = JsonFormat().analyze(text, cancelled);
        QElapsedTimer timer;
        timer.start();
        const KeySort::Result result = KeySort::sort(tree, text, QStringLiteral("json"), 0, text.size(), KeySort::Order::Ascending);
        const qint64 elapsed = timer.elapsed();
        qInfo().noquote() << QStringLiteral("%1 nodes sorted in %2 ms").arg(tree.nodes.size()).arg(elapsed);
        QVERIFY(result.ok);
        QCOMPARE(result.text.size(), text.size());
        QVERIFY(result.text.startsWith("{\"count\": 1, \"users\": [\n  {\"age\": 0, \"id\": 0, \"name\": \"user0\", \"zip\": \"12345\"},\n"));
        QVERIFY2(elapsed < 5000, "sorting is too slow");
    }
};

QTEST_MAIN(TestKeySort)
#include "tst_keysort.moc"
