#include "TestUtil.h"
#include "core/ChangeTracker.h"

#include <QtTest>

using namespace wplus;
using State = ChangeTracker::State;

class TestChangeTracker : public QObject
{
    Q_OBJECT

private slots:
    void unchangedByDefault()
    {
        ChangeTracker tracker;
        QCOMPARE(tracker.stateAt(0), State::Unchanged);
        QCOMPARE(tracker.stateAt(1000), State::Unchanged);
    }

    void editMarksLinesModified()
    {
        ChangeTracker tracker;
        tracker.applyEdit(5, 0, 2); // line 5 changed, two new lines after it
        QCOMPARE(tracker.stateAt(4), State::Unchanged);
        QCOMPARE(tracker.stateAt(5), State::Modified);
        QCOMPARE(tracker.stateAt(7), State::Modified);
        QCOMPARE(tracker.stateAt(8), State::Unchanged);
    }

    void insertedLinesShiftLaterRanges()
    {
        ChangeTracker tracker;
        tracker.applyEdit(10, 0, 0);
        tracker.applyEdit(2, 0, 3); // three new lines above line 10
        QCOMPARE(tracker.stateAt(10), State::Unchanged);
        QCOMPARE(tracker.stateAt(13), State::Modified);
    }

    void removedLinesShiftLaterRangesBack()
    {
        ChangeTracker tracker;
        tracker.applyEdit(10, 0, 0);
        tracker.applyEdit(2, 4, 0); // lines 3..6 joined into line 2
        QCOMPARE(tracker.stateAt(6), State::Modified);
        QCOMPARE(tracker.stateAt(10), State::Unchanged);
    }

    void saveTurnsModifiedIntoSaved()
    {
        ChangeTracker tracker;
        tracker.applyEdit(1, 0, 0);
        tracker.markSaved();
        QCOMPARE(tracker.stateAt(1), State::Saved);
        tracker.applyEdit(2, 0, 0);
        QCOMPARE(tracker.stateAt(1), State::Saved);
        QCOMPARE(tracker.stateAt(2), State::Modified);
    }

    void editingASavedLineMakesItModifiedAgain()
    {
        ChangeTracker tracker;
        tracker.applyEdit(1, 0, 2);
        tracker.markSaved();
        tracker.applyEdit(2, 0, 0);
        QCOMPARE(tracker.stateAt(1), State::Saved);
        QCOMPARE(tracker.stateAt(2), State::Modified);
        QCOMPARE(tracker.stateAt(3), State::Saved);
    }
};

QTEST_GUILESS_MAIN(TestChangeTracker)
#include "tst_changetracker.moc"
