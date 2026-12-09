#pragma once

#include "FindDialog.h"
#include "ProgressCenter.h"

#include "core/Macro.h"
#include "core/SearchJob.h"
#include "core/SearchPattern.h"
#include "core/ValuePath.h"
#include "editor/StructureQuery.h"

#include <QObject>
#include <QPointer>

#include <functional>
#include <memory>
#include <optional>
#include <thread>

class QSettings;
class QWidget;

namespace wplus {

class DisplayFilterSet;
class Document;
class EditorView;
class FindDialog;
class SearchResultsPanel;

// Carries out what the find dialog asks for: find next/previous, count,
// find all, replace, replace all and find in files.
//
// Small documents are searched directly. Documents larger than
// kSynchronousLimit, and all multi-result searches, run on a worker thread on
// a snapshot of the document, so the editor never freezes.
class SearchController : public QObject
{
    Q_OBJECT

public:
    static constexpr qint64 kSynchronousLimit = 64 * 1024 * 1024;

    SearchController(QSettings &storage, std::function<EditorView *()> currentView, SearchResultsPanel *panel,
                     QWidget *window);
    ~SearchController() override;

    FindDialog *dialog() const { return m_dialog; }

    void showFind();
    void showReplace();
    void showFindInFiles();
    void showFindInFiles(const QString &directory); // with this folder (the folder tree)
    // Find in structure-path mode with `path` (the status bar's path).
    void showStructureQuery(const QString &path);
    void findNext(bool forward); // also used by F3 / Shift+F3
    // Ctrl+F3 / Ctrl+Shift+F3: the selection or the word at the cursor becomes the search text
    // (normal mode, the dialog's other options) and the next one is found.
    void findSelected(bool forward);
    // For plugins (1.40): `text` as if typed into the dialog (normal mode, wrapping),
    // then Find Next or Count; a count is also reported through statusMessage().
    void findText(const QString &text, bool matchCase, bool wholeWord);
    void countText(const QString &text, bool matchCase, bool wholeWord);
    void cancel();
    // Macros: carries out a recorded search step with its own settings; the
    // dialog's fields take them over, as if the user had typed them.
    void perform(const MacroStep &step);
    // The editors of all loaded documents, so "Find in Files" searches their current text.
    void setOpenEditors(std::function<std::vector<EditorView *>()> editors) { m_openEditors = std::move(editors); }
    void setProgressCenter(ProgressCenter *center) { m_progress = center; }
    // Hidden text is never copied into the search field.
    void setDisplayFilters(const DisplayFilterSet *filters) { m_filters = filters; }
    // True while the current tab works in its hex view: the dialog then starts with the
    // selected bytes in hex mode.
    void setHexActive(std::function<bool()> hexActive) { m_hexActive = std::move(hexActive); }
    // The preferences' search settings (Preferences > Search).
    struct Settings
    {
        bool rememberOptions = true; // false: the dialog always opens with the options below
        SearchQuery::Mode mode = SearchQuery::Mode::Normal;
        bool matchCase = false;
        bool wholeWord = false;
        bool wrapAround = true;
        enum class Seed { Selection, SelectionOrWord, Nothing } seed = Seed::Selection;
        int historySize = 20;
        QStringList skipFolders; // Find in Files
        qint64 maxFileSize = 0;  // Find in Files, bytes; 0: no limit
    };
    void setSettings(const Settings &settings);

signals:
    void statusMessage(const QString &text); // the result of countText()
    // Find next/previous, replace or replace all was carried out (for recording macros):
    // a Search step with the dialog's settings.
    void searchPerformed(const wplus::MacroStep &step);

private:
    enum class JobKind { None, Count, FindAll, FindInFiles, ReplaceInFiles, Bookmark };
    void announce(MacroStep::SearchOp op);
    int m_announceBlocked = 0; // replace() calls findNext(): one step
    bool m_countForStatus = false; // the running count came from countText()

    // Structure paths: JSONPath/XPath on the current view's structure tree.
    struct StructureSetup
    {
        EditorView *view = nullptr;
        QString text;
        ValuePath::Query query;
        std::shared_ptr<const StructureTree> tree;
        StructureQuery::Options options;
        PieceTable snapshot;
        Encoding encoding = Encoding::Utf8;
    };
    bool structureMode() const;
    // Checks the path and the tree; waits for an analysis that is due and calls `retry` then.
    std::optional<StructureSetup> structureSetup(const std::function<void()> &retry);
    static SearchJob::RangeFinder structureFinder(const StructureSetup &setup);
    void findStructure(bool forward);
    void selectStructureMatch(EditorView *view, bool forward);
    void structureJob(JobKind kind);

    std::optional<SearchPattern> pattern(Encoding encoding = Encoding::Utf8);
    // The selection (one line) or, as `seed` (default: the settings') says, the word at the cursor.
    QString selectedSearchText(std::optional<Settings::Seed> seed = std::nullopt) const;
    void show(FindDialog::Tab tab);
    void select(EditorView *view, qint64 offset, qint64 length, bool wrapped);
    void count();
    void findAll();
    void bookmarkAll();
    void replace();
    void replaceAll();
    // Replace in Files: the search finds the files, then every match in them is replaced.
    void replaceInFiles();
    void replaceInFoundFiles(bool truncated);
    QStringList m_replaceFiles; // the files with matches of the running Replace in Files
    // Every match in `document` replaced, one undo step; the number of replacements.
    qint64 replaceAllIn(Document *document, const SearchPattern &compiled, const QString &replaceWith);
    void findInFiles();
    QString readOnlyMessage(const Document *document) const;

    std::function<EditorView *()> m_currentView;
    std::function<std::vector<EditorView *>()> m_openEditors;
    ProgressCenter *m_progress = nullptr;
    QPointer<ProgressTask> m_searchProgress; // Find in Files
    SearchResultsPanel *m_panel;
    FindDialog *m_dialog;
    SearchJob *m_job;
    const DisplayFilterSet *m_filters = nullptr;
    Settings m_settings;
    std::function<bool()> m_hexActive;
    std::jthread m_findThread;
    quint64 m_findGeneration = 0;
    JobKind m_jobKind = JobKind::None;
    // The matches of the last structure path, for Find Next/Previous while the tree stays.
    struct
    {
        std::shared_ptr<const StructureTree> tree;
        QString text;
        std::vector<std::pair<qint64, qint64>> ranges;
    } m_structureCache;
    QPointer<QObject> m_structureWait; // waiting for the current structure tree (destroyed: no more)
    QPointer<Document> m_bookmarkDocument; // "Bookmark Lines": the document and its hits
    std::vector<qint64> m_bookmarkHits;
};

} // namespace wplus
