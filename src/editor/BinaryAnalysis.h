#pragma once

#include "core/BinaryTemplate.h"
#include "editor/wplus_editor_export.h"

#include <wplus/PluginApi.h>

#include <QObject>
#include <QTimer>

#include <atomic>
#include <memory>
#include <thread>
#include <vector>

namespace wplus {

class Document;

// The sections and fields of a binary document, shared by its text view and hex
// view. The format's analyze() runs on a worker thread on a snapshot of the document, again
// a moment after edits. Lookups by offset are fast enough for painting.
class WPLUS_EDITOR_EXPORT BinaryAnalysis : public QObject
{
    Q_OBJECT

public:
    explicit BinaryAnalysis(Document *document, QObject *parent = nullptr);
    ~BinaryAnalysis() override;

    void setFormat(BinaryFormat *format); // nullptr: none
    BinaryFormat *format() const { return m_format; }
    // Stops and waits for the worker threads and forgets the format, before the plugin that
    // owns the format goes away (the window unloads its plugins before its pages; a running
    // analysis would use a deleted format). Nothing starts again until setFormat().
    void shutdown();

    // Templates and C structures applied over the file: layers above the format's
    // parts. Each runs on the worker thread with the format; its parts lie under one section
    // named `label`, paint over the format's and win at the caret. They run again after edits.
    struct Overlay
    {
        std::shared_ptr<const BinaryTemplate> program;
        TemplateRunOptions options;
        QString label; // "HEADER @ 0x40"
    };
    struct OverlayStatus
    {
        QString label;
        QString error; // empty: it ran to the end
        QString errorFile;
        int errorLine = 0;
        QStringList output; // Printf
        bool complete = true;
        size_t parts = 0;
    };
    void setOverlays(std::vector<Overlay> overlays);
    const std::vector<Overlay> &overlays() const { return m_overlays; }
    // How each overlay ran (after changed(); empty while none ran).
    const std::vector<OverlayStatus> &overlayStatus() const { return m_overlayStatus; }
    // Whether the region (an index into the structure) belongs to an overlay.
    bool isOverlayRegion(int region) const;
    // The current result (nullptr while there is none yet).
    std::shared_ptr<const BinaryStructure> structure() const { return m_structure; }
    bool isPending() const { return m_running || m_timer.isActive() || m_lookTimer.isActive(); }

    // Large files: a structure has at most so many parts. With a format that splits
    // a file piece by piece (BinaryWindows), the parts are those of [windowStart, windowEnd);
    // show() asks for another piece when the views show bytes outside it.
    qint64 windowStart() const { return m_windowFrom; }
    qint64 windowEnd() const { return m_windowTo; }
    // Whether the parts cover only a piece of the file.
    bool isWindowed() const { return m_structure && (m_windowFrom > 0 || m_windowTo < m_analyzedSize); }
    // The views show [start, end): outside the window, the piece there is analyzed a moment
    // later (scrolling on does not start one analysis after another).
    void show(qint64 start, qint64 end);

    // Text fields whose length can change (BinaryTextEditing): whether the format can
    // write a field of this type, and writing it. editText() works a moment on a worker thread
    // (it walks the file to the field), then replaces the field and changes the size fields
    // around it as one undo step; textEdited() or textEditFailed() tell how it went.
    bool canEditText(const QString &fieldType) const;
    void editText(qint64 start, qint64 end, const QString &text);
    bool isEditingText() const { return m_editing; }

    // A run of bytes with the color of their innermost section.
    struct Segment
    {
        qint64 start = 0;
        qint64 end = 0;
        BinaryCategory category = BinaryCategory::Other;
        bool alternate = false; // every second sibling section, so neighbours can be told apart
    };
    // The segments that overlap [start, end), in order.
    std::vector<Segment> segmentsIn(qint64 start, qint64 end) const;
    // The innermost field / section containing `offset`, as an index into the regions, or -1.
    int fieldAt(qint64 offset) const;
    int sectionAt(qint64 offset) const;
    // The category whose color a field gets (its section's).
    BinaryCategory categoryOf(int region) const;
    // "APP1 Exif › Exif IFD › DateTimeOriginal" for the region at `offset`, with the value of a field.
    QString describe(qint64 offset) const;

signals:
    void changed();
    void textEdited(qint64 start, qint64 end); // the field's new bytes
    void textEditFailed(const QString &message);

private:
    struct OverlayResult; // the overlays' parts, kept while the document does not change
    struct Result;
    static void addOverlayRegions(const TemplateResult &result, const QString &label, const QString &file, qint64 start,
                                  quint8 layer, OverlayResult *out);
    void start();
    void accept(std::shared_ptr<const Result> result, quint64 generation);
    void stop();
    bool active() const { return m_format || !m_overlays.empty(); }
    static int sectionIn(const std::vector<BinaryRegion> &regions, const std::vector<int> &sections, qint64 offset);
    static int fieldIn(const std::vector<BinaryRegion> &regions, const std::vector<int> &fields, qint64 offset);

    Document *m_document;
    BinaryFormat *m_format = nullptr;
    std::shared_ptr<const BinaryStructure> m_structure;
    std::vector<Segment> m_segments;   // sorted, not overlapping
    std::vector<int> m_fields;         // field indices sorted by start
    std::vector<int> m_sections;       // section indices sorted by start
    std::vector<int> m_overlayFields;  // the same for the overlays' parts
    std::vector<int> m_overlaySections;
    std::vector<quint8> m_layers;      // per region: 0 the format, 1.. an overlay
    std::vector<Overlay> m_overlays;
    std::vector<OverlayStatus> m_overlayStatus;
    std::shared_ptr<const OverlayResult> m_overlayCache;
    quint64 m_overlayCacheContents = 0;
    quint64 m_overlayVersion = 0;
    QTimer m_timer;
    QTimer m_lookTimer;           // show(): the piece the user went to, after a pause
    qint64 m_from = 0;            // where the next analysis starts (BinaryWindows)
    qint64 m_windowFrom = 0;      // the current result's window
    qint64 m_windowTo = 0;
    qint64 m_analyzedSize = 0;    // the document's size it was made for
    std::thread m_thread;
    std::shared_ptr<std::atomic_bool> m_cancel;
    std::thread m_editThread;
    std::shared_ptr<std::atomic_bool> m_editCancel;
    quint64 m_contents = 0; // counts the document's changes (an edit for an older text is not written)
    bool m_editing = false;
    quint64 m_generation = 0;
    bool m_running = false;
};

} // namespace wplus
