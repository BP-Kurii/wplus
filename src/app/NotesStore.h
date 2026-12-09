#pragma once

#include "core/Notes.h"

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QThreadPool>

#include <memory>

namespace wplus {

class Document;

// Where the notes of documents live. A document's notes come from two files: its own
// file in the user's notes folder and the nearest ".notes.wplus" in its folder or above. Each
// note goes back where it came from; new ones go where the settings say. Files are read and
// written on a worker thread, one after another, so a save never overtakes a read; finding the
// notes in the text happens on the GUI thread, where the document lives.
//
// Notes are written when one is added, changed or removed, and again when the document is saved
// (then with the saved file's size, time and SHA-256). On opening, the hash tells whether the
// file is still the one the notes were written for; if not, each note is found again by its text.
class NotesStore : public QObject
{
    Q_OBJECT

public:
    enum class Storage { User = 0, Local = 1 }; // also the index in sources
    struct Options
    {
        Storage storage = Storage::User; // where new notes go
        QString folder;                  // the user's notes folder
        QString author;                  // empty: login (computer)
    };

    // Notes (".notes.wplus") or markers (".marker.wplus"): one store each.
    explicit NotesStore(AnnotationKind kind = AnnotationKind::Notes, QObject *parent = nullptr);
    AnnotationKind kind() const { return m_kind; }
    ~NotesStore() override;

    void setOptions(const Options &options);
    const Options &options() const { return m_options; }
    QString author() const;

    // Follows the document: its notes are read when it has a file and written when they change
    // or the document is saved.
    void attach(Document *document);
    // Waits until every queued read and write is done (closing, tests).
    void flush();
    // The notes files of a file: [0] the user's, [1] the nearest existing ".notes.wplus" in its
    // folder or above, else the one beside it. Touches the disk.
    static QStringList sourcesFor(const QString &path, const QString &folder,
                                  AnnotationKind kind = AnnotationKind::Notes);

signals:
    void loaded(wplus::Document *document); // its notes are in TextMarks (also: none)
    void saved(wplus::Document *document);  // its notes are in the files
    void failed(const QString &message);
    // The file is not the one they were written for (its hash differs); `lost` were not found again.
    void fileChanged(wplus::Document *document, int found, int lost);

private:
    struct Tracked
    {
        QPointer<Document> document;
        QString path;                       // the file the notes belong to
        QStringList sources;                // as sourcesFor(), once known
        QHash<QString, NoteAnchor> anchors; // per note id: its place when last saved or loaded
        bool resetPending = false;          // Document::reset came, filePathChanged follows
        bool applying = false;              // TextMarks changed by us: no save
        quint64 generation = 0;             // a newer load wins over an older one
    };
    Tracked *find(const Document *document);
    void load(Tracked &tracked);
    void apply(Tracked &tracked, quint64 generation, const QStringList &sources, std::vector<NotedFile> entries,
               int fileState);
    void save(Tracked &tracked);
    void relocate(Tracked &tracked); // after a reload: every note found again by its anchor
    // The document's notes or markers.
    const std::vector<TextNote> &items(const Document *document) const;
    void setItems(Tracked &tracked, std::vector<TextNote> items);

    AnnotationKind m_kind;
    Options m_options;
    std::vector<std::unique_ptr<Tracked>> m_tracked;
    QThreadPool m_pool; // one thread: reads and writes in order
};

} // namespace wplus
