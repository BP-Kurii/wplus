// Markers in the window: Edit > Markers, the .marker.wplus / user files with color and
// hash, reopening, a changed file, covering markers, and printing them.

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/DocumentPrinter.h"
#include "app/MainWindow.h"
#include "app/MarkerActions.h"
#include "app/NotesStore.h"
#include "core/Document.h"
#include "core/Notes.h"
#include "core/TextMarks.h"
#include "editor/EditorView.h"

#include <QImage>
#include <QPainter>
#include <QSettings>
#include <QtTest>

using namespace wplus;

class TestMarkers : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;

    void createWindow(int storage = 0)
    {
        m_window.reset();
        m_settings = std::make_unique<AppSettings>(
            std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = m_settings->values();
        values.notesStorage = storage;
        values.restoreSession = false;
        m_settings->setValues(values);
        m_window = std::make_unique<MainWindow>(m_settings.get());
        m_window->resize(1000, 500);
        m_window->show();
        QVERIFY(QTest::qWaitForWindowExposed(m_window.get()));
    }
    QString write(const QString &name, const QByteArray &content)
    {
        QDir().mkpath(QFileInfo(m_dir->filePath(name)).absolutePath());
        return test::writeFile(*m_dir, name, content);
    }
    EditorView *open(const QString &path)
    {
        m_window->openFiles({path});
        m_window->markerStore()->flush();
        return m_window->currentEditor();
    }
    QString mark(EditorView *view, qint64 start, qint64 end, const QColor &color)
    {
        view->setSelection(start, end);
        const QString id = m_window->markerActions()->markSelectionWith(color);
        m_window->markerStore()->flush();
        return id;
    }

private slots:
    void init()
    {
        m_dir = std::make_unique<QTemporaryDir>();
        QVERIFY(m_dir->isValid());
    }
    void cleanup()
    {
        m_window.reset();
        m_settings.reset();
        m_dir.reset();
    }

    void markersAreSavedOutsideTheFile()
    {
        createWindow(1); // beside the file
        const QString path = write("w/a.txt", "red green blue\n");
        EditorView *view = open(path);
        const QColor green = QColor::fromRgba(0x8040C040);
        QVERIFY(!mark(view, 4, 9, green).isEmpty());
        QCOMPARE(view->document()->marks()->markers().size(), size_t(1));
        QVERIFY(view->document()->marks()->notes().empty());
        QCOMPARE(m_window->markerActions()->color(), green); // remembered
        QCOMPARE(QColor::fromString(m_settings->values().markerColor), green);

        const QString local = m_dir->filePath("w/.marker.wplus");
        QVERIFY(QFileInfo::exists(local));
        QVERIFY(!QFileInfo::exists(m_dir->filePath("w/.notes.wplus")));
        NotesFile read;
        QVERIFY(NotesFile::read(local, &read, nullptr, AnnotationKind::Markers));
        QCOMPARE(read.files[0].sha256, fileSha256(path));
        QCOMPARE(read.files[0].notes[0].color, green.rgba());
        QCOMPARE(read.files[0].notes[0].anchor.selected, QByteArray("green"));
        QCOMPARE(test::readFile(path), QByteArray("red green blue\n"));

        // Back in another window; then after a change of the file, found again.
        createWindow(1);
        view = open(path);
        QTRY_COMPARE(view->document()->marks()->markers().size(), size_t(1));
        QCOMPARE(view->document()->marks()->markers().front().start, 4);
        QCOMPARE(view->document()->marks()->markers().front().color, green.rgba());
        m_window.reset();
        write("w/a.txt", "dark red green blue\n");
        createWindow(1);
        view = open(path);
        QTRY_COMPARE(view->document()->marks()->markers().size(), size_t(1));
        const TextNote &moved = view->document()->marks()->markers().front();
        QCOMPARE(moved.place, TextNote::Place::Found);
        QCOMPARE(view->document()->read(moved.start, moved.end - moved.start), QByteArray("green"));
    }

    void aMarkerOverOthersReplacesThem()
    {
        createWindow();
        EditorView *view = open(write("b.txt", "aaa bbb ccc\n"));
        mark(view, 0, 3, Qt::yellow);
        mark(view, 4, 7, Qt::yellow);
        mark(view, 0, 11, Qt::cyan);
        QCOMPARE(view->document()->marks()->markers().size(), size_t(1));
        QCOMPARE(view->document()->marks()->markers().front().color, QColor(Qt::cyan).rgba());
        // In the user's folder by default.
        QVERIFY(QFileInfo::exists(userNotesFile(m_dir->filePath("notes"), m_dir->filePath("b.txt"), AnnotationKind::Markers)));

        view->setSelection(5, 5);
        QCOMPARE(m_window->markerActions()->removeMarkersInSelection(), 1);
        m_window->markerStore()->flush();
        QVERIFY(view->document()->marks()->markers().empty());
        QVERIFY(!QFileInfo::exists(userNotesFile(m_dir->filePath("notes"), m_dir->filePath("b.txt"), AnnotationKind::Markers)));

        view->setSelection(2, 2); // nothing selected: nothing marked
        QVERIFY(m_window->markerActions()->markSelection().isEmpty());
    }

    void markersArePrinted()
    {
        Document document;
        document.insert(0, "printed with a marker\n");
        TextNote marker;
        marker.start = 0;
        marker.end = 7;
        marker.color = QColor(255, 0, 200).rgba();
        document.marks()->addMarker(marker);
        DocumentPrinter::Source source;
        source.document = &document;
        source.fileName = QStringLiteral("m.txt");
        DocumentPrinter printer(source, PrintSettings());
        QImage image(794, 1123, QImage::Format_RGB32);
        image.setDotsPerMeterX(3780);
        image.setDotsPerMeterY(3780);
        image.fill(Qt::white);
        QCOMPARE(printer.layout(image), 1);
        QPainter painter(&image);
        printer.paintPage(painter, 0);
        painter.end();
        bool found = false;
        for (int y = 0; y < image.height() && !found; ++y)
            for (int x = 0; x < image.width() && !found; ++x)
                found = image.pixelColor(x, y) == QColor(255, 0, 200);
        QVERIFY(found);
    }
};

QTEST_MAIN(TestMarkers)
#include "tst_markers.moc"
