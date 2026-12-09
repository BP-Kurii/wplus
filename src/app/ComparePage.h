#pragma once

#include "core/TextDiff.h"

#include <QPointer>
#include <QTimer>
#include <QWidget>

#include <functional>
#include <memory>
#include <stop_token>

class QCheckBox;
class QFileSystemWatcher;
class QLabel;
class QPushButton;
class QSplitter;
class QTabBar;
class QVBoxLayout;

namespace wplus {

class Document;
class DiffDecorations;
class EditorView;

// A tab that compares two documents side by side, like WinMerge: each side has
// its own editor (line numbers, change bar, minimap); filler rows keep equal lines level;
// scrolling is synchronized and the caret is mirrored in equal lines. The comparison runs
// on a worker thread and again shortly after every edit.
class ComparePage : public QWidget
{
    Q_OBJECT

public:
    struct Side
    {
        Document *document = nullptr;
        bool owned = false; // the page deletes it (e.g. the saved version, the clipboard)
        QString title;      // shown above the side
    };

    // `prepare` sets up a new editor (settings, format, filters) like any other.
    ComparePage(Side left, Side right, std::function<void(EditorView *)> prepare, QWidget *parent = nullptr);
    ~ComparePage() override;

    EditorView *left() const { return m_views[0]; }
    EditorView *right() const { return m_views[1]; }
    // The side the user works in (the last one that had the focus).
    EditorView *activeView() const { return m_views[m_active]; }
    // The document compared on a side (not a formatted copy of it).
    Document *document(bool left) const { return m_base[left ? 0 : 1].document; }
    bool owns(const Document *document) const;
    QString title() const; // "a.txt ↔ b.txt"
    QString toolTip() const;

    const DiffOptions &options() const { return m_options; }
    void setOptions(const DiffOptions &options);
    // Compares again now (on a worker thread); compared() follows.
    void recompare();
    bool isComparing() const { return m_running; }
    // The last complete result, or nullptr.
    const DiffResult *result() const { return m_result.get(); }

    // Byte comparison: both documents in hex views, aligned (inserted and removed
    // bytes found) or at the same offsets. Off by default; the window switches it on for binary files.
    void setByteMode(bool on);
    bool isByteMode() const { return m_bytes != nullptr; }
    void setAlignBytes(bool on);
    bool alignsBytes() const { return m_alignBytes; }
    class ByteCompare *byteCompare() const { return m_bytes; }
    // Picture comparison: both documents decoded into a LoupeMediaBox view made by the
    // window (on layers or side by side); again after each edit. nullptr switches it off. Byte
    // mode and picture mode exclude each other.
    void setImageView(class ImageCompareView *view);
    class ImageCompareView *imageView() const { return m_image; }
    bool isImageMode() const { return m_image != nullptr; }
    // Decodes both documents into the picture view now (after edits it happens by itself).
    void refreshImages();
    // The hex view the user works in (byte mode), else nullptr.
    class HexView *activeHex() const;

    // The current difference (an index into result()->blocks), -1: none.
    int currentDifference() const { return m_current; }
    // Next (+1) or previous (-1) difference from the caret or the current one; first and
    // last. False if there is none.
    bool gotoDifference(int direction);
    bool gotoFirstDifference();
    bool gotoLastDifference();
    // Copies the difference at the caret (or the current one) to the other side; with
    // `all`, the whole text. False if nothing was copied (read-only, no difference).
    bool copyToOtherSide(bool toRight, bool all = false);
    void swapSides();
    // A side that shows a file version of its own (e.g. the version on disk): reload it and
    // compare again whenever the file changes.
    void setFollowChanges(bool on);
    bool followsChanges() const;
    // `side` (0 left, 1 right) is a proposed version of the other side (a plugin's):
    // Take All / Discard / Close Comparison above the sides; proposalDecided() follows.
    void setProposal(int side);
    int proposalSide() const { return m_proposalSide; }

    // Parts of call documents: one tab bar above both sides; a part is
    // a pair of documents, the first one the pair given to the constructor. Switching
    // shows and compares that pair on both sides. `owned` documents are deleted with the
    // page; `format` is applied to a new editor through `formatView`.
    struct PartPair
    {
        QString title;
        Document *left = nullptr;
        Document *right = nullptr;
        bool leftOwned = false;
        bool rightOwned = false;
        QString format;
    };
    void setParts(std::vector<PartPair> parts, std::function<void(EditorView *, const QString &)> formatView);
    QTabBar *partBar() const { return m_partBar; }
    int currentPart() const;
    void setCurrentPart(int index);

    // "Compare Formatted": both sides are shown as indented copies (JSON, XML;
    // only white space changes), so a changed value is a changed line. The copies are
    // read-only; switching off shows the documents again. `sortKeys`: JSON keys in order.
    void setFormatted(bool on, bool sortKeys = false);
    bool isFormatted() const { return m_formatted; }
    bool sortsKeys() const { return m_sortKeys; }
    // Whether a side's format can be shown formatted (JSON or XML).
    bool canFormat() const;
    // The editors got their formats later (e.g. from the window): take them over.
    void takeFormats();

    static constexpr int kRecompareDelayMs = 400;

signals:
    void compared();          // a new result is there
    void activeViewChanged(); // the other side got the focus
    void closeRequested();    // a document of a side was closed elsewhere
    void message(const QString &text);
    // Comparing with the file on disk: the user took the disk version over (`takeDisk`)
    // or kept the own one; the window marks the change as decided and closes the tab.
    void decided(bool takeDisk);
    // A proposal (setProposal): all of it taken over, or discarded; the window closes the tab.
    void proposalDecided(bool taken);
    void closeWanted(); // "Close Comparison"
    void hexCaretMoved(); // byte mode: the caret of a hex view moved

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void apply(std::shared_ptr<DiffResult> result);
    void createView(int side);
    void watchDocument(int side, Document *document, bool owned);
    void showPart(int index);
    void showCurrent(); // the base pair, formatted or not, with new editors
    QString formatIdOf(int side) const;
    void updateHeader();
    void syncScroll(int from);
    void mirrorCaret(int from);
    int blockAtCaret() const;
    void showDifference(int block);
    // Byte range of lines [line, line + count) of a document (with their line endings).
    static std::pair<qint64, qint64> lineRange(const Document *document, qint64 line, qint64 count);

    Side m_sides[2];
    EditorView *m_views[2] = {nullptr, nullptr};
    QLabel *m_titles[2] = {nullptr, nullptr};
    QLabel *m_summary;
    QSplitter *m_splitter;
    QVBoxLayout *m_sideLayouts[2] = {nullptr, nullptr};
    std::function<void(EditorView *)> m_prepare;
    QTabBar *m_partBar = nullptr;
    std::vector<PartPair> m_parts;
    std::function<void(EditorView *, const QString &)> m_formatView;
    // Formatted comparing
    Side m_base[2];                       // the documents compared (the part's pair)
    class FormatPlugin *m_formatPlugins[2] = {nullptr, nullptr};
    QString m_partFormat;                 // the format of the part shown (call documents)
    bool m_formatted = false;
    bool m_sortKeys = false;
    std::vector<Document *> m_formattedDocs;
    QCheckBox *m_formattedBox = nullptr;
    class ByteCompare *m_bytes = nullptr; // byte mode
    class ImageCompareView *m_image = nullptr; // picture mode
    QString m_imageError;
    void createByteCompare();
    bool m_alignBytes = true;
    QCheckBox *m_bytesBox = nullptr;
    QCheckBox *m_alignBox = nullptr;
    QCheckBox *m_sortKeysBox = nullptr;
    QTimer m_reformatTimer;               // a document changed while formatted
    int m_active = 0;
    DiffOptions m_options;
    std::shared_ptr<DiffResult> m_result;
    std::shared_ptr<DiffDecorations> m_decorations[2];
    int m_current = -1;
    qint64 m_shownCaret[2] = {-1, -1}; // where showDifference() put the carets
    QTimer m_recompareTimer;
    bool m_running = false;
    bool m_again = false; // an edit came in while comparing
    quint64 m_generation = 0;
    std::shared_ptr<std::stop_source> m_stop;
    bool m_syncing = false;
    QCheckBox *m_follow;
    QWidget *m_decision; // Take All / Discard / Close Comparison (comparing with the file on disk)
    QPushButton *m_takeAll = nullptr;
    QPushButton *m_discard = nullptr;
    int m_proposalSide = -1;
    QFileSystemWatcher *m_watcher = nullptr;
    QTimer m_reloadTimer; // collects bursts of file notifications
    int followSide() const; // the owned side with a file, -1: none
    void reloadFollowed();
};

} // namespace wplus
