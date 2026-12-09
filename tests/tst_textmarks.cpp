// Bookmarks and highlights: byte offsets that follow edits, undo and reloads.

#include "TestUtil.h"
#include "core/Document.h"
#include "core/TextMarks.h"

#include <QSignalSpy>
#include <QtTest>

using namespace wplus;

class TestTextMarks : public QObject
{
    Q_OBJECT

    static std::unique_ptr<Document> document(const QByteArray &text)
    {
        auto document = std::make_unique<Document>();
        document->insert(0, text);
        document->breakUndoGroup();
        return document;
    }
    static std::vector<qint64> starts(std::initializer_list<qint64> values) { return values; }

private slots:
    void bookmarksAreLineStarts()
    {
        auto doc = document("one\ntwo\nthree\n");
        TextMarks *marks = doc->marks();
        QSignalSpy spy(marks, &TextMarks::bookmarksChanged);
        QVERIFY(marks->toggleBookmark(6)); // inside "two"
        QCOMPARE(marks->bookmarks(), starts({4}));
        QVERIFY(marks->hasBookmark(4));
        QVERIFY(!marks->toggleBookmark(4));
        QVERIFY(marks->bookmarks().empty());
        QCOMPARE(spy.count(), 2);

        marks->addBookmarks({0, 1, 9, 10, 14}); // several hits in one line count once; 14 = the empty last line
        QCOMPARE(marks->bookmarks(), starts({0, 8, 14}));
        QCOMPARE(marks->nextBookmark(0, true), 8);
        QCOMPARE(marks->nextBookmark(9, true), 14);
        QCOMPARE(marks->nextBookmark(14, true), 0); // wraps around
        QCOMPARE(marks->nextBookmark(5, false), 0);
        QCOMPARE(marks->nextBookmark(0, false), 14);
        const auto lines = marks->bookmarkedLines();
        QCOMPARE(lines.size(), size_t(3));
        QCOMPARE(lines[1], (std::pair<qint64, qint64>(8, 14)));
        QCOMPARE(lines[2], (std::pair<qint64, qint64>(14, 14)));
        marks->clearBookmarks();
        QCOMPARE(marks->nextBookmark(0, true), -1);
    }

    void bookmarksFollowEdits()
    {
        auto doc = document("one\ntwo\nthree\n");
        TextMarks *marks = doc->marks();
        marks->addBookmarks({4, 8}); // "two", "three"
        doc->insert(0, "zero\n");
        QCOMPARE(marks->bookmarks(), starts({9, 13}));
        doc->insert(9, "X"); // typing at the start of "two" keeps the bookmark there
        QCOMPARE(marks->bookmarks(), starts({9, 14}));
        doc->insert(9, "new\n"); // Enter at the start of the line: the bookmark moves with its text
        QCOMPARE(marks->bookmarks(), starts({13, 18}));
        QCOMPARE(doc->read(13, 4), QByteArray("Xtwo"));
        // Joining "Xtwo" with the line before it: the bookmark goes to the joined line.
        doc->remove(12, 1);
        QCOMPARE(marks->bookmarks(), starts({9, 17}));
        // Deleting a bookmarked line with its line break merges into the line that is left.
        const qint64 three = 17;
        doc->remove(9, three - 9); // "newXtwo\n"
        QCOMPARE(marks->bookmarks(), starts({9}));
        QCOMPARE(doc->read(9, 5), QByteArray("three"));
        doc->undo();
        QCOMPARE(marks->bookmarks(), starts({17})); // the merged bookmark stays with "three"
        QCOMPARE(doc->read(17, 5), QByteArray("three"));
    }

    void highlightsFollowEdits()
    {
        auto doc = document("alpha beta gamma\n");
        TextMarks *marks = doc->marks();
        QSignalSpy spy(marks, &TextMarks::highlightsChanged);
        marks->addHighlight(6, 10, 1); // "beta"
        marks->addHighlight(0, 5, 0);  // "alpha"
        QCOMPARE(marks->highlights().size(), size_t(2));
        QCOMPARE(marks->highlights().front().start, 0); // sorted
        doc->insert(0, ">>");
        QCOMPARE(marks->highlights().back(), (TextHighlight{8, 12, 1}));
        doc->insert(10, "ee"); // inside "beta": it grows
        QCOMPARE(marks->highlights().back(), (TextHighlight{8, 14, 1}));
        doc->insert(14, "!"); // right after it: not part of it
        QCOMPARE(marks->highlights().back(), (TextHighlight{8, 14, 1}));
        doc->insert(8, "["); // right before it: not part of it
        QCOMPARE(marks->highlights().back(), (TextHighlight{9, 15, 1}));
        doc->remove(5, 6); // "ha [be" -> cuts both
        QCOMPARE(marks->highlights().front(), (TextHighlight{2, 5, 0}));
        QCOMPARE(marks->highlights().back(), (TextHighlight{5, 9, 1}));
        QCOMPARE(doc->read(5, 4), QByteArray("eeta"));
        doc->remove(0, doc->size()); // everything: nothing is left
        QVERIFY(marks->highlights().empty());
        QVERIFY(spy.count() >= 6);
    }

    void highlightsMergeAndFilter()
    {
        auto doc = document(QByteArray(400, 'x'));
        TextMarks *marks = doc->marks();
        marks->addHighlight(10, 20, 2);
        marks->addHighlight(20, 30, 2); // touching: one range
        marks->addHighlight(15, 25, 3); // another style overlaps
        QCOMPARE(marks->highlights().size(), size_t(2));
        QCOMPARE(marks->highlightsIn(0, 12).size(), size_t(1));
        QCOMPARE(marks->highlightsIn(16, 17).size(), size_t(2));
        QCOMPARE(marks->highlightsIn(30, 40).size(), size_t(0));
        QCOMPARE(marks->nextHighlight(10, true), 15);
        QCOMPARE(marks->nextHighlight(15, true), 10); // wraps
        QCOMPARE(marks->nextHighlight(15, false), 10);
        marks->removeHighlights(2);
        QCOMPARE(marks->highlights().size(), size_t(1));
        // Many ranges at once (all occurrences).
        std::vector<std::pair<qint64, qint64>> ranges;
        for (int i = 0; i < 390; i += 3)
            ranges.emplace_back(i, i + 2);
        marks->addHighlights(ranges, 0); // 130 ranges: merged in one pass
        QCOMPARE(marks->highlightsIn(0, 400).size(), size_t(131));
        marks->addHighlights({{1, 4}}, 0); // joins [0,2) and [3,5)
        QCOMPARE(marks->highlightsIn(0, 5).size(), size_t(1));
        marks->removeHighlights();
        QVERIFY(marks->highlights().empty());
    }

    void reloadKeepsWhatFits()
    {
        QTemporaryDir dir;
        const QString path = test::writeFile(dir, "a.txt", "one\ntwo\nthree\n");
        Document doc;
        QVERIFY(doc.load(path));
        doc.marks()->setBookmarks({4, 9, 100});
        QCOMPARE(doc.marks()->bookmarks(), starts({4, 8}));
        doc.marks()->setHighlights({{0, 3, 0}, {8, 13, 4}});
        test::writeFile(dir, "a.txt", "one\ntwo\n");
        QVERIFY(doc.reload());
        QCOMPARE(doc.marks()->bookmarks(), starts({4, 8}));
        QCOMPARE(doc.marks()->highlights().size(), size_t(1));
    }
};

QTEST_MAIN(TestTextMarks)
#include "tst_textmarks.moc"
