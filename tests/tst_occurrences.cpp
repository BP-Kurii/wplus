// Occurrences of the selected text in the whole document: counted on a worker thread,
// whole words, the limit, again after edits, and through the view's selection.

#include "TestUtil.h"
#include "core/Document.h"
#include "editor/EditorView.h"
#include "editor/OccurrenceCounter.h"

#include <QSignalSpy>
#include <QtTest>

using namespace wplus;

namespace {

std::unique_ptr<Document> documentWith(const QByteArray &text)
{
    auto document = std::make_unique<Document>();
    document->insert(0, text);
    return document;
}

} // namespace

class TestOccurrences : public QObject
{
    Q_OBJECT

private slots:
    void countsWholeWordsAndLines()
    {
        auto document = documentWith("foo bar foo foobar\nnothing\nfoo\n");
        OccurrenceCounter counter(document.get());
        QCOMPARE(counter.result().count, -1);
        counter.setNeedle("foo", true);
        QTRY_COMPARE(counter.result().count, 3);
        QCOMPARE(counter.result().lines, (std::vector<qint64>{0, 2}));
        QVERIFY(!counter.result().capped);
        counter.setNeedle("foo", false); // part of "foobar" too
        QCOMPARE(counter.result().count, -1);
        QTRY_COMPARE(counter.result().count, 4);
        counter.setNeedle({}, false);
        QCOMPARE(counter.result().count, -1);
    }

    void stopsAtTheLimit()
    {
        QByteArray text;
        for (int i = 0; i < OccurrenceCounter::kLimit + 5; ++i)
            text += "ab\n";
        auto document = documentWith(text);
        OccurrenceCounter counter(document.get());
        counter.setNeedle("ab", true);
        QTRY_VERIFY(counter.result().count >= 0);
        QCOMPARE(counter.result().count, OccurrenceCounter::kLimit);
        QVERIFY(counter.result().capped);
        QCOMPARE(qsizetype(counter.result().lines.size()), qsizetype(OccurrenceCounter::kLimit));
    }

    void countsAgainAfterEdits()
    {
        auto document = documentWith("a x a\n");
        OccurrenceCounter counter(document.get());
        QSignalSpy counted(&counter, &OccurrenceCounter::counted);
        counter.setNeedle("a", true);
        QTRY_COMPARE(counter.result().count, 2);
        document->insert(0, "a ");
        QTRY_COMPARE(counter.result().count, 3);
        // A new needle while counting: only the last one's result arrives.
        counter.setNeedle("x", true);
        counter.setNeedle("a", true);
        QTRY_COMPARE(counter.result().count, 3);
        QTest::qWait(2 * OccurrenceCounter::kDelayMs);
        QCOMPARE(counter.result().count, 3);
    }

    // Bytes that are not valid UTF-8 are counted as they are.
    void exactBytes()
    {
        auto document = documentWith(QByteArray("x\xE4y x\xE4y xy\n"));
        OccurrenceCounter counter(document.get());
        counter.setNeedle("x\xE4y", false);
        QTRY_COMPARE(counter.result().count, 2);
    }

    void followsTheSelection()
    {
        auto document = documentWith("alpha beta alpha\nalphabet\n");
        EditorView view(document.get());
        view.setSelection(0, 5); // "alpha" as a whole word
        QTRY_COMPARE(view.occurrences()->result().count, 2);
        view.setSelection(0, 3); // "alp": part of a word, so everywhere
        QTRY_COMPARE(view.occurrences()->result().count, 3);
        view.setSelection(1, 1); // no selection: nothing counted
        QCOMPARE(view.occurrences()->result().count, -1);
        QVERIFY(view.occurrences()->needle().isEmpty());
    }
};

QTEST_MAIN(TestOccurrences)
#include "tst_occurrences.moc"
