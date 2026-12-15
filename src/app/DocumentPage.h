#pragma once

#include <functional>

#include "AppliedStructure.h"
#include "editor/BinaryAnalysis.h"
#include "editor/EditorSettings.h"
#include "editor/HexView.h"

#include <wplus/PluginApi.h>

#include <QWidget>

class QHBoxLayout;
class QSplitter;
class QTimer;
class QStackedWidget;
class QTabBar;

class QMenu;

namespace wplus {

class EditorView;
class HexView;
class ImageView;

// One tab: a document in the text view, the hex view, or both side by side.
// Both views share the caret and the selection (byte offsets). The hex view is made the
// first time it is needed, so text documents cost nothing extra.
class DocumentPage : public QWidget
{
    Q_OBJECT

public:
    enum class Mode { Text, Hex, Split, Reading }; // Reading: the editor's reading view
    // The graphic view: off, alone, or beside the text/hex views of the mode.
    enum class Graphic { Off, Only, Beside };

    // Takes `editor` (its document belongs to it).
    explicit DocumentPage(EditorView *editor, QWidget *parent = nullptr);
    ~DocumentPage() override; // the second editor goes first: the document belongs to the first

    // Split editor: a second editor on the same document, below the first, with its
    // own caret, scroll position and folds. The page takes it; nullptr removes (deletes) it.
    // Not for call documents (parts).
    void setSecondEditor(EditorView *view);
    EditorView *secondEditor() const { return m_second; }

    EditorView *editor() const { return m_editor; }
    HexView *hex() const { return m_hex; } // nullptr until the hex view was shown once
    // The window's entries of the hex view's context menu, also for a hex view made later.
    void setHexContextMenuBuilder(std::function<void(QMenu *, qint64)> builder);
    Mode mode() const { return m_mode; }
    void setMode(Mode mode);
    bool hexShown() const { return m_mode == Mode::Hex || m_mode == Mode::Split; }
    // The hex view has (or last had) the focus, or it is the only view.
    bool hexActive() const;
    void setSettings(const EditorSettings &settings, int zoomPercent);
    // The binary format of the document, or nullptr: its sections color both views.
    void setBinaryFormat(BinaryFormat *format);
    // Labels from a disassembler's export for the hex view, also for one made later.
    void setLabels(std::vector<HexView::Label> labels);
    const std::vector<HexView::Label> &labels() const { return m_labels; }
    class BinaryAnalysis *binary() const { return m_binary; }
    // Made on first use (a structure applied to a file without a known format).
    class BinaryAnalysis *ensureBinary();
    // Structures and 010 templates applied over the file; `overlays` are the parsed
    // definitions, in the same order, given to the binary analysis.
    const std::vector<AppliedStructure> &structures() const { return m_structures; }
    // Structures were applied or removed in this tab once: no template is applied by itself any more.
    bool structuresDecided() const { return m_structuresDecided; }
    void setStructuresDecided(bool decided) { m_structuresDecided = decided; }
    void setStructures(std::vector<AppliedStructure> structures, std::vector<BinaryAnalysis::Overlay> overlays);
    void setFocusToView();

    // The page that holds `editor`, or nullptr.
    static DocumentPage *of(const EditorView *editor);

    // Parts of a call document: a second tab bar inside the tab. The
    // first part is the page's own editor (`view` null); the others bring their own
    // editors, which the page takes. editor() stays the page's own editor (the tab's
    // document); activeEditor() is the one shown.
    struct Part
    {
        QString id;
        QString title;
        EditorView *view = nullptr;
    };
    void setParts(const std::vector<Part> &parts);
    bool hasParts() const { return m_partBar != nullptr; }
    QStringList partIds() const;
    QString currentPart() const;
    void setCurrentPart(const QString &id);
    EditorView *partView(const QString &id) const;
    EditorView *activeEditor() const;
    void setPartMarked(const QString &id, bool marked); // e.g. edited by hand: "Request *"
    // A widget right-aligned in the part bar, level with the part tabs.
    void addPartButton(QWidget *button);
    QTabBar *partBar() const { return m_partBar; }

    // A view shown instead of the text and hex views (the CSV table view); nullptr
    // removes and deletes it and shows them again.
    void setAlternateView(QWidget *view);
    QWidget *alternateView() const { return m_alternate; }

    // A part below the views (the log filter); nullptr removes and deletes it.
    void setBottomPanel(QWidget *panel);
    QWidget *bottomPanel() const { return m_bottom; }

    static QString modeKey(Mode mode); // "text", "hex", "split", "reading" (session)
    static Mode modeFromKey(const QString &key);

    // The graphic view: the window makes it (the library is loaded on demand) and gives
    // it to the page, which shows the document's bytes in it and again 300 ms after each change
    // (edits, reloads), while it is shown. nullptr: none (no library).
    void setGraphicView(ImageView *view);
    ImageView *graphicView() const { return m_graphic; }
    Graphic graphicMode() const { return m_graphicMode; }
    void setGraphicMode(Graphic mode);
    bool graphicShown() const { return m_graphic && m_graphicMode != Graphic::Off; }
    // The last decoding failed: why (empty when the picture is current).
    QString graphicError() const { return m_graphicError; }
    // Decodes the bytes into the graphic view now (tests; the page does it by itself).
    void refreshGraphic();
    static QString graphicKey(Graphic mode); // "", "only", "beside" (session)
    static Graphic graphicFromKey(const QString &key);
    // Pictures larger than this are not decoded again after edits (only on demand).
    static constexpr qint64 kGraphicLiveLimit = 256LL * 1024 * 1024;

signals:
    void modeChanged();
    void hexCaretChanged(); // the caret or the selection of the hex view moved
    void hexModeChanged();  // overwrite or insert mode
    void goToRequested();   // from the hex view's context menu
    void zoomRequested(int steps);
    void partChanged(); // another part is shown, or the other half of a split editor got the focus
    void graphicChanged(); // the graphic view was shown, hidden or decoded again (or failed)

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    HexView *ensureHex();
    void applyVisibility();

    QSplitter *m_splitter;
    QSplitter *m_vertical = nullptr; // made with the first bottom panel
    QWidget *m_bottom = nullptr;
    QWidget *m_alternate = nullptr;
    EditorView *m_editor;
    EditorView *m_second = nullptr;       // split editor
    QSplitter *m_textSplitter = nullptr;  // holds m_editor and m_second while split
    bool m_secondFocusedLast = false;
    std::function<void(QMenu *, qint64)> m_hexMenuBuilder;
    HexView *m_hex = nullptr;
    class BinaryAnalysis *m_binary = nullptr; // made when the document has a binary format
    std::vector<AppliedStructure> m_structures;
    bool m_structuresDecided = false;
    std::vector<HexView::Label> m_labels;
    Mode m_mode = Mode::Text;
    ImageView *m_graphic = nullptr;
    Graphic m_graphicMode = Graphic::Off;
    QTimer *m_graphicTimer = nullptr;
    bool m_graphicStale = true;
    QString m_graphicError;
    EditorSettings m_settings;
    int m_zoomPercent = 100;
    bool m_syncing = false;
    bool m_hexFocusedLast = false;
    // Call parts
    QTabBar *m_partBar = nullptr;
    QStackedWidget *m_partStack = nullptr;
    QHBoxLayout *m_partButtons = nullptr;
    std::vector<Part> m_parts;
    QStringList m_partTitles;
};

} // namespace wplus
