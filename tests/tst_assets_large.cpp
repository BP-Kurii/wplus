// The large files in assets-test/large (5 GB log, 2 GB JSON, 64 MB single-line
// JSON). Skipped if they do not exist; create them with
//   python -I tools/testassets/generate_test_assets.py --large

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/MainWindow.h"
#include "core/Document.h"
#include "core/SearchJob.h"
#include "editor/DocumentStructure.h"
#include "editor/EditorView.h"
#include "plugins/JsonPlugin.h"

#include <QApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QSignalSpy>
#include <QTabWidget>
#include <QtTest>

using namespace wplus;

namespace {

constexpr int kIndexTimeoutMs = 20 * 60 * 1000;

QString largeDir()
{
    return QStringLiteral(WPLUS_TEST_ASSETS_DIR) + QStringLiteral("/large");
}

QJsonObject entry(const QString &name)
{
    QFile file(largeDir() + QStringLiteral("/manifest.json"));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(file.readAll()).object().value(name).toObject();
}

} // namespace

class TestAssetsLarge : public QObject
{
    Q_OBJECT

    // Loads a large file; skips the test if it was not generated.
    bool open(const QString &name, Document &document, QJsonObject &expected, qint64 &firstScreenMs)
    {
        expected = entry(name);
        const QString path = largeDir() + QLatin1Char('/') + name;
        if (expected.isEmpty() || QFileInfo(path).size() != expected.value(QStringLiteral("size")).toInteger())
            return false;
        QElapsedTimer timer;
        timer.start();
        if (!document.load(path))
            return false;
        document.read(0, 64 * 1024); // the first screen
        firstScreenMs = timer.elapsed();
        return true;
    }

private slots:
    void hugeLog()
    {
        Document document;
        QJsonObject expected;
        qint64 firstScreenMs = 0;
        if (!open(QStringLiteral("huge.log"), document, expected, firstScreenMs))
            QSKIP("assets-test/large/huge.log missing: run generate_test_assets.py --large");
        QVERIFY2(firstScreenMs < 500, "the first screen must appear immediately");
        QVERIFY(document.isIndexing());
        const QByteArray firstLine = expected.value(QStringLiteral("firstLine")).toString().toLatin1();
        QCOMPARE(document.read(0, firstLine.size()), firstLine);

        EditorView view(&document);
        view.resize(1000, 600);
        QVERIFY(!view.grab().isNull()); // drawing works while indexing

        QSignalSpy finished(&document, &Document::indexingFinished);
        QElapsedTimer timer;
        timer.start();
        QVERIFY(finished.wait(kIndexTimeoutMs));
        const qint64 newlines = expected.value(QStringLiteral("newlines")).toInteger();
        qInfo("%.2f GiB: first screen %lld ms, %lld lines indexed in %lld ms", document.size() / 1073741824.0,
              firstScreenMs, document.lineCount(), timer.elapsed());
        QCOMPARE(document.lineCount(), newlines + 1);

        // The last line, and jumping there in the editor.
        const QByteArray lastLine = expected.value(QStringLiteral("lastLine")).toString().toLatin1();
        QCOMPARE(document.read(document.lineStart(newlines - 1), lastLine.size()), lastLine);
        view.scrollToLine(newlines - 5);
        QVERIFY(!view.grab().isNull());

        // Editing in the middle of the file, and undo.
        const qint64 middle = document.lineStart(newlines / 2);
        document.insert(middle, "EDITED ");
        QCOMPARE(document.read(middle, 7), QByteArray("EDITED "));
        QCOMPARE(document.lineCount(), newlines + 1);
        document.undo();
        QVERIFY(!document.isModified());

        // A search over the whole file finds the marker in the last line.
        SearchJob job;
        QSignalSpy searchDone(&job, &SearchJob::finished);
        SearchQuery query;
        query.pattern = QStringLiteral("END OF LOG");
        const auto pattern = SearchPattern::compile(query);
        QVERIFY(pattern);
        timer.restart();
        job.searchText(document.snapshot(), QStringLiteral("huge.log"), 0, *pattern);
        QVERIFY(searchDone.wait(kIndexTimeoutMs));
        qInfo("search through the whole file: %lld ms", timer.elapsed());
        QCOMPARE(searchDone.first().at(0).toInt(), 1);
    }

    void windowOpensTheHugeLogReadOnly()
    {
        const QString path = largeDir() + QStringLiteral("/huge.log");
        if (entry(QStringLiteral("huge.log")).isEmpty() || !QFileInfo::exists(path))
            QSKIP("assets-test/large/huge.log missing: run generate_test_assets.py --large");
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.restoreSession = false;
        settings.setValues(values); // default: files over 256 MB open read-only
        MainWindow window(&settings);
        QElapsedTimer timer;
        timer.start();
        window.openFiles({test::writeFile(dir, "warm-up.txt", "first editor: fonts etc.")});
        qInfo("opening a small file first: %lld ms", timer.elapsed());
        timer.restart();
        window.openFiles({path});
        const qint64 openMs = timer.elapsed();
        qInfo("opening 5 GB in the window: %lld ms", openMs);
        QVERIFY2(openMs < 500, "a huge file must open immediately");
        auto *view = window.currentEditor();
        QVERIFY(view->document()->isWriteProtected());
        QVERIFY(!window.findChild<QWidget *>("readOnlyBar")->isHidden());
    }

    // Bug 2026-11-11: in the 5 GB log, Page Up/Down, Home and End did nothing.
    void navigationKeysInTheWindow()
    {
        const QString path = largeDir() + QStringLiteral("/huge.log");
        if (entry(QStringLiteral("huge.log")).isEmpty() || !QFileInfo::exists(path))
            QSKIP("assets-test/large/huge.log missing: run generate_test_assets.py --large");
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.restoreSession = false;
        settings.setValues(values);
        MainWindow window(&settings);
        window.resize(1000, 700);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        window.activateWindow();
        window.openFiles({path});
        auto *view = window.currentEditor();
        QSignalSpy finished(view->document(), &Document::indexingFinished);

        // While the file is still being indexed.
        QVERIFY(view->document()->isIndexing());
        QElapsedTimer timer;
        timer.start();
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_PageDown);
        qInfo("during indexing: PageDown -> offset %lld, top %lld (%lld ms)", view->caretPosition(), view->topOffset(),
              timer.elapsed());
        QVERIFY(view->topOffset() > 1000); // the view moved by a page
        QVERIFY(view->caretPosition() > 1000);
        timer.restart();
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_End, Qt::ControlModifier);
        qInfo("during indexing: Ctrl+End -> offset %lld of %lld (%lld ms)", view->caretPosition(), view->document()->size(),
              timer.elapsed());
        QCOMPARE(view->caretPosition(), view->document()->size());
        QVERIFY(timer.elapsed() < 2000);
        QVERIFY(view->topOffset() > view->document()->size() - 10'000); // the end is on screen
        QVERIFY(!window.grab().isNull());                                  // drawn without line numbers
        timer.restart();
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_PageUp);
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Up);
        qInfo("during indexing: PageUp + Up at the end (%lld ms)", timer.elapsed());
        QVERIFY(view->caretPosition() < view->document()->size() - 1000);
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Home, Qt::ControlModifier);
        QCOMPARE(view->caretPosition(), 0);

        QVERIFY(finished.wait(kIndexTimeoutMs));
        QApplication::processEvents();
        qInfo("focus: %s", QApplication::focusWidget() ? QApplication::focusWidget()->metaObject()->className() : "none");

        const auto press = [](Qt::Key key, Qt::KeyboardModifiers modifiers = {}) {
            QWidget *target = QApplication::focusWidget();
            QVERIFY(target);
            QTest::keyClick(target, key, modifiers);
        };
        press(Qt::Key_PageDown);
        qInfo("after PageDown: line %lld first %lld", view->caretLine(), view->firstVisibleLine());
        QVERIFY(view->caretLine() > 10);
        QVERIFY(view->firstVisibleLine() > 10);
        press(Qt::Key_End);
        QCOMPARE(view->caretPosition(), view->document()->lineStart(view->caretLine() + 1) - 1); // before the line break
        press(Qt::Key_Home);
        QCOMPARE(view->caretPosition(), view->document()->lineStart(view->caretLine()));
        press(Qt::Key_End, Qt::ControlModifier);
        qInfo("after Ctrl+End: line %lld first %lld", view->caretLine(), view->firstVisibleLine());
        QCOMPARE(view->caretPosition(), view->document()->size());
        QVERIFY(view->firstVisibleLine() > 68'000'000);
        press(Qt::Key_PageUp);
        QVERIFY(view->caretLine() < 68'350'000);
        press(Qt::Key_Home, Qt::ControlModifier);
        QCOMPARE(view->caretPosition(), 0);
        QCOMPARE(view->firstVisibleLine(), 0);
    }

    void hugeJson()
    {
        Document document;
        QJsonObject expected;
        qint64 firstScreenMs = 0;
        if (!open(QStringLiteral("huge.json"), document, expected, firstScreenMs))
            QSKIP("assets-test/large/huge.json missing: run generate_test_assets.py --large");
        QVERIFY2(firstScreenMs < 500, "the first screen must appear immediately");

        JsonFormat json;
        QCOMPARE(json.detect(document.filePath(), document.read(0, 64 * 1024)), 100);
        EditorView view(&document);
        view.resize(1000, 600);
        view.setFormat(&json); // highlighting works line by line; no structure tree for such a file
        QVERIFY(!view.grab().isNull());
        QVERIFY(!view.structure()->tree());

        QSignalSpy finished(&document, &Document::indexingFinished);
        QVERIFY(finished.wait(kIndexTimeoutMs));
        const qint64 newlines = expected.value(QStringLiteral("newlines")).toInteger();
        QCOMPARE(document.lineCount(), newlines + 1);
        const QByteArray lastObject = document.read(document.lineStart(newlines - 2), 200);
        QVERIFY(lastObject.startsWith("  {\"id\": " + QByteArray::number(expected.value("lastId").toInteger()) + ","));
        view.scrollToLine(newlines - 3);
        QVERIFY(!view.grab().isNull());
        QVERIFY(!view.structure()->tree());
    }

    void longSingleLineJson()
    {
        Document document;
        QJsonObject expected;
        qint64 firstScreenMs = 0;
        if (!open(QStringLiteral("long-line.json"), document, expected, firstScreenMs))
            QSKIP("assets-test/large/long-line.json missing: run generate_test_assets.py --large");
        QSignalSpy finished(&document, &Document::indexingFinished);
        QVERIFY(finished.wait(kIndexTimeoutMs));
        QCOMPARE(document.lineCount(), 1);

        JsonFormat json;
        EditorView view(&document);
        view.resize(1000, 600);
        view.setFormat(&json);
        QElapsedTimer timer;
        timer.start();
        QVERIFY(!view.grab().isNull()); // only the first part of the line is laid out
        qInfo("drawing a %lld MB line: %lld ms", document.size() / (1024 * 1024), timer.elapsed());
        QVERIFY2(timer.elapsed() < 2000, "a huge line must not block drawing");
        view.setSelection(document.size(), document.size());
        QVERIFY(!view.grab().isNull());
    }
};

QTEST_MAIN(TestAssetsLarge)
#include "tst_assets_large.moc"
