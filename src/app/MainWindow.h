#pragma once

#include "core/Calculator.h"
#include "core/Document.h"
#include "core/Encoding.h"
#include "editor/EditorSettings.h"
#include "editor/EditorTheme.h"
#include "AppliedStructure.h"
#include "JumpHistory.h"

#include <wplus/PluginApi.h>

#include <QHash>
#include <QPointer>
#include <QMainWindow>

#include <memory>
#include <optional>

#include <utility>
#include <vector>

class QAction;
class QActionGroup;
class QFileSystemWatcher;
class QLibrary;
class QFrame;
class QPushButton;
class QLabel;
class QMenu;
class QSessionManager;
class QThreadPool;
class QTimer;
class QTabWidget;
class QToolBar;
class QToolButton;

class QNetworkAccessManager;
namespace wplus {

// The options of File > Export as HTML, for tests and the dialog.
struct HtmlExportChoice
{
    bool rendered = true; // Markdown: rendered; otherwise the source
    bool lineNumbers = false;
    bool tableOfContents = false;
    bool embedImages = false;
};

class AppSettings;
class DocumentPage;
class DocumentTabs;
class DisplayFilterSet;
class FormatPlugin;
class FormatRegistry;
class InlineSuggestionProviders;
class ProgressCenter;
class Document;
class PluginManager;
class EditorView;
class SchemaLibrary;
class SearchController;
class SearchResultsPanel;
class SessionStore;
class ZoomControl;
struct SearchResult;
struct SessionTab;

// Notepad++-style main window: menu bar, toolbar, document tabs and status bar.
// All user settings live in AppSettings; this window only applies them.
class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(AppSettings *settings, QWidget *parent = nullptr);
    ~MainWindow() override;
    // main() lets the windows load the bundled plugins on worker threads; tests
    // keep the default, so the plugins are running when the constructor returns.
    static void setLoadPluginsInBackground(bool background);
    // At the first start (main() only, never in tests): asks whether w+ should appear in the
    // file manager's context menu and "Open with".
    void offerFileAssociations();
    // At the first start (main() only): asks whether w+ works online or in offline mode
    //, unless the administrator's wplus-defaults.ini set it.
    void offerNetworkMode();
    // File > Print, Print Preview, Export as PDF. exportPdf asks for a file name when
    // `path` is empty; false if nothing was written.
    void printDocument();
    void printPreview();
    bool exportPdf(const QString &path = {});
    // File > Import Intel HEX / S-Record / Base64: the bytes as a new document in the hex view
    //; a given path shows errors in the status bar instead of a message box.
    EditorView *importBinaryText(const QString &path = {});
    // File > Export as Intel HEX / S-Record / Base64; `choice` replaces the dialog (tests).
    bool exportBinaryText(const QString &path = {}, const struct BinaryTextExport *choice = nullptr);
    // File > Export as HTML: asks for the options and the file unless given.
    bool exportHtml(const QString &path = {}, const struct HtmlExportChoice *choice = nullptr);
    // The files of File > Recent Files, the most recent first.
    QStringList recentFiles() const;
    // Waits up to `ms` for the plugins loaded in the background, so the first frame is
    // highlighted; longer loading (a virus scanner after an update) shows a progress bar.
    void waitForPlugins(int ms);
    // True when the first frame shows text that plugins color or filter: the current tab is a
    // file or has text. An empty new document needs no plugin, so the window shows at once.
    bool firstFrameNeedsPlugins();
    // The menu commands for plugins (1.40), and running one by id (false: none or disabled).
    std::vector<HostCommand> hostCommands() const;
    bool runCommand(const QString &id);

    void newDocument();
    void openFiles(const QStringList &paths);
    void compareFolders(const QString &left, const QString &right); // View > Folder Comparison
    int documentCount() const;
    // An address from decompiled code: shown in the hex view of the open program that
    // contains it (one named like `fromPath` first); false with a status message if none does.
    bool goToProgramAddress(quint64 address, const QString &fromPath);
    // View > Load Labels: names from an IDA/Ghidra export as labels in the current
    // document's hex view; `message` says how many (or why none).
    bool loadLabels(const QString &path, QString *message);
    // Macros: the Macro menu, playing, saving, the output of programs.
    class MacroController *macroController() const { return m_macros; }
    class MacroStore *macroStore() const { return m_macroStore.get(); }
    void rebuildMacroMenu();
    void playMacro(const struct Macro &macro, int times = 1, bool untilEnd = false);
    bool saveRecordedMacro();
    void editMacro(const struct Macro &macro);
    void showManageMacros();
    void newProgramMacro();
    void runMacroMultipleTimes();
    class OutputPanel *showOutputPanel();
    class OutputPanel *outputPanel() const { return m_output; }
    // File > Save All: the modified documents that have a file; false if one could not be saved.
    bool saveAll();
    // The project folder of a file (ProjectRoot with the preferences' markers), empty: none.
    QString projectFolderOf(const QString &path) const;
    // View > Disassembly; `at` >= 0: decode from that offset ("Disassemble Here").
    void showDisassemblyPanel(bool show, qint64 at = -1);
    class DisassemblyPanel *disassemblyPanel() const { return m_disassemblyPanel; }
    // Apply Structure: C structures and 010 templates over a document's bytes, as a
    // layer above its binary format. False with `message` if the definition cannot be read.
    bool applyStructure(DocumentPage *page, const AppliedStructure &structure, QString *message);
    void removeStructures(DocumentPage *page);
    // The template of <data>/structs whose File Mask / ID Bytes fit the tab's file, unless structures
    // were applied or removed there already.
    void applyAutomaticTemplate(DocumentPage *page);
    // Edit > Byte Operations... on the active hex view's selection or whole file.
    void showByteOperations();
    // Tools > Calculator: the dock, made when first shown; F8 puts the selection in,
    // Shift+F8 replaces a selected expression with its result.
    void showCalculator(bool show);
    // View > Histogram, a dock made when first shown.
    void showHistogramPanel(bool show);
    void selectionToCalculator();
    void calculateSelection();
    // The calculator's variables (cur, sel, selStart, selEnd, selSize, size) and the file it reads.
    Calculator::Context calculatorContext() const;
    // Search > Find Values / Structure Path...: the dock, made when first used.
    void showValueSearch();
    // Search > YARA Rules: a dock made when first used.
    void showYaraPanel();
    class YaraPanel *yaraPanel() const { return m_yaraPanel; }
    // The hex view the user works in (a document's or a byte comparison's), else nullptr.
    class HexView *activeHexView() const;

    // Session: reopens the tabs of the last session. Only the active
    // tab is loaded; the others load when they are selected.
    void restoreSession();
    // Writes the session and the backups of unsaved documents now (normally a
    // few seconds after a change; also used by tests to simulate a crash).
    void saveSessionNow();
    // The headless w+ of the command line: no session is restored or written and no
    // backups are made (the user's own session stays untouched); questions are answered "no".
    void setHeadless(bool on) { m_headless = on; }
    bool isHeadless() const { return m_headless; }
    // Windows (or the desktop session) is ending: saves the session and the
    // backups. Returns false if the shutdown should be stopped: unsaved documents
    // above the backup limit that the user wants to keep (asked only if
    // `interactive`).
    bool prepareForShutdown(bool interactive);
    QString sessionDirectory() const;
    // Compares all loaded documents with their files. Runs after file
    // system notifications and when the window is activated (network drives).
    void checkExternalChanges();
    // Opens the preferences, optionally at a page such as {"Plugins"}.
    void showPreferences(const QStringList &page = {});
    PluginManager *plugins() const { return m_plugins; }
    DisplayFilterSet *displayFilters() const { return m_filters; }
    FormatRegistry *formats() const { return m_formats; }
    InlineSuggestionProviders *inlineSuggestionProviders() const { return m_inlineProviders; }
    ProgressCenter *progress() const { return m_progress; }
    class GitActions *gitActions() const { return m_git; }
    SearchController *search() const { return m_search; }
    SearchResultsPanel *searchResults() const { return m_searchResults; }

    // The format a document is treated as (Language menu): a format id,
    // kPlainTextFormat, or empty to detect it from the name and content.
    void setDocumentFormat(EditorView *view, const QString &formatId);
    static constexpr const char *kPlainTextFormat = "text";

protected:
    void closeEvent(QCloseEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override; // a click on the format in the status bar
    void changeEvent(QEvent *event) override;
    // Files dragged onto the window open in tabs (several at once).
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dropEvent(QDropEvent *event) override;

public:
    // The text view of the current tab (also for tests), or nullptr.
    EditorView *currentEditor() const { return currentView(); }
    class DocumentPage *currentPage() const;
    class NotesStore *notesStore() const { return m_notesStore; }
    class NoteActions *noteActions() const { return m_noteActions; }
    class NotesStore *markerStore() const { return m_markerStore; }
    class MarkerActions *markerActions() const { return m_markerActions; }

private:
    static bool s_pluginsInBackground;
    void createActions();
    void createMenus();
    void createToolBar();
    void createStatusBar();
    QAction *makeAction(const QString &iconName, const QString &text, const QKeySequence &shortcut = {});
    // A checkable View-menu shortcut for one boolean editor setting.
    QAction *makeToggle(const QString &objectName, const QString &text, bool EditorSettings::*member,
                        const QString &iconName = {});

    EditorView *currentView() const;
    EditorView *viewAt(int index) const;
    class DocumentPage *pageAt(int index) const;
    int indexOfView(const EditorView *view) const;
    // Hex view: the view mode actions and the data inspector follow the current tab.
    void updateViewMode();
    // Search → Go To: line, character position or byte offset.
    void goTo(int target = -1); // a GoToDialog::Target, -1: by the active view
    void showCommandPalette();  // View > Command Palette
    void showOutlinePanel(bool show); // View > Outline
    void showFolderPanel(bool show);  // View > Folder Tree: made when first switched on
    // View > Folder Comparison: a dock at the bottom, made when first used.
    void showFolderCompare(bool show);
    void showStringsPanel(bool show);
    void showPatchesPanel(bool show); // View > Patches
    // View > Spelling and Grammar Errors / Syntax Errors: docks made when first shown.
    void showIssuesPanel(int kind, bool show); // IssuesPanel::Kind
    void followCurrentViewInPanels();          // outline and problem lists follow the current editor
    void checkSelectionSpelling();             // Edit > Check Spelling of the Selection
    // Settings per document type.
    QString formatIdOf(const EditorView *view) const; // "text" for plain text
    EditorSettings settingsFor(const EditorView *view) const;
    void applyViewSettings(EditorView *view); // the page's editors and hex view get settingsFor(view)
    void syncViewToggles();                   // the View menu shows what applies to the current document
    // A quick toggle or the wrap mode changed: the current type's own setting if it has one,
    // else the general one.
    void changeEditorSetting(const QString &typeKey, const std::function<void(EditorSettings &)> &general,
                             const QVariant &typeValue);
    // View > Split Editor: a second editor on the current document.
    void setSplitEditor(bool on);
    void prepareView(EditorView *view);     // filters, formats, context menu, settings of a new editor
    void connectViewSignals(EditorView *view); // the window follows its caret, structure, links

public:
    // A second start handed over its files: opens them and comes to the front.
    // Files of a second start or the command line; "path:line[:column]" goes there.
    void openFromOtherStart(const QStringList &files, bool readOnly = false);
    // The same without bringing the window to the front (the program's own arguments).
    void openFileArguments(const QStringList &files, bool readOnly = false);
    // Help > User Manual: the manual in a window of its own (HelpWindow).
    void showManual();
    class HelpWindow *helpWindow() const; // tests
    // Opens a file in the reading view, at a heading ("#anchor" without '#') if given.
    void openForReading(const QString &path, const QString &heading, bool writeProtect);
    // Opens a file (or goes to its tab) and to a heading if given.
    void openAtHeading(const QString &path, const QString &heading);
    // The manual's folder: <program>/manual, or share/wplus/manual when installed on Linux;
    // WPLUS_MANUAL_DIR overrides it (tests).
    static QString manualFolder();
    static bool isManualFile(const QString &path);
    // The command line's commands, answered by RemoteControl.
    class RemoteControl *remoteControl() const { return m_remote; }

private:
    // Back/forward through the places the caret jumped from.
    void trackJump();
    void navigateJump(bool forward);
    void updateJumpActions();
    void updateInspector();
    // Adds a tab (at `index`, or at the end) and makes it current.
    EditorView *addDocument(Document *document, int index = -1, const QString &tabId = {}, const QString &format = {});
    void onCurrentTabChanged();
    void loadRestoredTab(int index); // turns a placeholder tab into an editor
    QString tabFilePath(int index) const;
    SessionTab sessionTab(int index) const;
    void scheduleSessionSave();
    void writeSession(bool waitForBackups);
    qint64 backupLimitBytes() const;
    // Unsaved documents that would be lost when closing now without asking.
    QList<EditorView *> unsavedWithoutBackup() const;
    void commitData(QSessionManager &manager);

    // Changes by other programs
    void createExternalChangeBar();
    void createReadOnlyBar();
    // Colors of the notice bars for the light or dark palette; an icon on their left.
    void styleNoticeBars();
    void askSchemaHost(const QString &host);
    // Write-protects a newly loaded document if it is large (setting).
    void protectIfLarge(EditorView *view);
    void setWriteProtected(EditorView *view, bool on);
    void updateReadOnlyUi();
    void watchFiles(); // watches the files of all loaded documents
    void checkExternalChange(EditorView *view);
    void reloadFromDisk(EditorView *view);
    // Follow mode (tail -f): the document stays write-protected, appended data is
    // loaded as it comes (checked every half second through the open file, also without
    // notifications), and the view stays at the end while the caret is there.
public:
    bool isFollowing(const EditorView *view) const;
    void setFollowing(EditorView *view, bool on);
    // View > Log Filter: the part below the current tab's editor.
    class LogFilterPanel *logFilter() const;
    void setLogFilterShown(bool on);
    // View > Log Statistics: a tab next to the filter.
    class LogStatsPanel *logStatistics() const;
    void setLogStatisticsShown(bool on);
    // A new tab with `text` (UTF-8, LF), e.g. a conversion's result or a plugin's (PluginHost::openText).
    EditorView *openText(const QString &name, const QByteArray &text, const QString &formatId, bool crlf = false);

private:
    class LogPanels *logPanels(bool create);
    // A dock on the right, as a tab with what is there already; keeps `action` checked while shown.
    QDockWidget *addRightDock(const QString &title, const char *name, QWidget *widget, QAction *action);

public:

private:
    bool followStep(EditorView *view); // true: more data is waiting
    void followTick();
    void updateFollowUi();
    void keepDespiteExternalChange(EditorView *view);
    void reloadAllUnmodified();
    void updateExternalChangeUi();

    void openWithDialog();
    friend class GitActions; // saves, compares, opens
    bool save(EditorView *view);
    bool saveAs(EditorView *view);
    // Saves under `path` without asking (Save, Save As and the command line); false with `error`.
    bool saveTo(EditorView *view, const QString &path, QString *error);
    bool closeTab(int index);
    // Closes the pages one by one; stops when the user cancels. False if one stayed open.
    bool closePages(const QList<QWidget *> &pages);
    // File → Close All: every tab except the pinned ones.
    bool closeAllTabs();
    // Tab bar: the context menu of a tab, the Window menu and its dialog.
    void showTabMenu(int index, const QPoint &globalPos);
    void fillWindowMenu();
    void showWindowsDialog();
    void togglePinned(int index);
    bool maybeSave(EditorView *view);

    void applySettings();
    void setZoom(int percent);
    void updateTabTitle(EditorView *view);
    void applyFormat(EditorView *view); // picks the file format from the name and content
    void trackIndexing(Document *document); // a progress bar while a large file is indexed
    // Saves with a progress bar for large documents; false and a message on errors.
    bool saveDocument(Document *document, const QString &path, QString *error);
    void copyStructurePath();
    void updateWindowTitle();
    void updateActions();
    void updateStatusBar();
    void showAbout();
    void openSearchResult(const SearchResult &result);
    void interpretAs(TextEncoding encoding);
    void convertTo(TextEncoding encoding);
    void convertLineEndings(Document::LineEnding ending);
    // Indentation: .editorconfig on open, its save rules, the status bar field.
    void applyEditorConfig(EditorView *view);
    void applySaveRules(Document *document, const QString &path);
    void updateIndentButton(const EditorView *view);
    void fillIndentMenu(QMenu *menu);
    void updateEncodingMenu();
    void showLoadWarning(const Document *document);

    AppSettings *m_settings;
    DocumentTabs *m_tabs = nullptr;
    class MarkActions *m_markActions = nullptr; // bookmarks and highlights
    class NotesStore *m_notesStore = nullptr;    // notes files
    class NoteActions *m_noteActions = nullptr;  // Edit > Notes
    class NotesStore *m_markerStore = nullptr;   // marker files
    class MarkerActions *m_markerActions = nullptr; // Edit > Markers
    void applyNotesOptions();
    class ShortcutMap *m_shortcuts = nullptr;   // the user's keyboard shortcuts
    // Edit commands of the menu and the context menu.
    QAction *m_deleteAction = nullptr;
    QAction *m_beginEndSelectAction = nullptr;
    QAction *m_beginEndColumnAction = nullptr; // ... in column mode
    QAction *m_upperCaseAction = nullptr;
    QAction *m_lowerCaseAction = nullptr;
    QAction *m_reopenClosedAction = nullptr;
    QAction *m_fullScreenAction = nullptr;
    bool m_maximizedBeforeFullScreen = false;
    struct ClosedTab
    {
        QString path;
        qint64 caret = 0;
    };
    static constexpr int kClosedTabsKept = 20;
    QList<ClosedTab> m_closedTabs; // File > Reopen Closed Tab, the last one at the end
    void reopenClosedTab();
    Q_INVOKABLE void renameTab(int index); // the tab menu's Rename (tests call it directly)
    QAction *m_titleCaseAction = nullptr;
    QAction *m_invertCaseAction = nullptr;
    QMenu *m_commentMenu = nullptr;
    QMenu *m_lineMenu = nullptr; // Edit > Line Operations
    QMenu *m_blankMenu = nullptr;      // Edit > Blank Operations
    QMenu *m_lineEndingMenu = nullptr; // Edit > Line Endings, also behind m_lineEndingButton
    QAction *m_searchInternetAction = nullptr;
    QAction *m_spellingAction = nullptr; // Edit > Check Spelling, also in the toolbar
    QToolButton *m_spellingHint = nullptr; // "Spelling: no dictionary" in the status bar
    void installContextMenu(EditorView *view);
    class SpellService *m_spell = nullptr; // spell checking of all editors, from wplus_spelling
    // The theme: its editor colors for every view, the window light or dark.
    EditorTheme m_editorTheme;
    QString m_appliedTheme;   // the theme id last applied, "" before the first time
    bool m_applyingTheme = false;
    bool m_ownPalette = false; // applyTheme set the application palette (the platform ignored the scheme)
    void applyTheme(bool force = false);
    std::unique_ptr<QLibrary> m_spellLibrary;
    void loadSpelling();
    void applySpellSettings();
    void addSpellingEntries(QMenu *menu, EditorView *view, qint64 offset);
    void addCheckSelectionEntries(QMenu *menu, EditorView *view);
    void addGrammarEntries(QMenu *menu, EditorView *view, qint64 offset);
    void fillContextMenu(QMenu *menu, EditorView *view, qint64 offset);
    // The window's part of the hex view's context menu: highlighting, bookmarks, the
    // data inspector and the plugins' entries.
    void fillHexContextMenu(QMenu *menu, DocumentPage *page, qint64 offset);
    void showStructureDialog(DocumentPage *page, qint64 offset); // Apply Structure
    void addPluginEntries(QMenu *menu, const struct ContextMenuRequest &request);
    static void removeExtraSeparators(QMenu *menu);
    void searchOnTheInternet();
    QMenu *m_windowMenu = nullptr;
    QAction *m_closeAllAction = nullptr;
    QAction *m_pinAction = nullptr;
    QAction *m_nextTabAction = nullptr;
    QAction *m_previousTabAction = nullptr;
    QToolBar *m_toolBar = nullptr;
    class FormatToolBar *m_formatBar = nullptr; // the current format's commands
    class GraphicActions *m_graphicActions = nullptr; // the graphic view's commands
    class RemoteControl *m_remote = nullptr;          // the command line
    friend class RemoteControl;
    QActionGroup *m_viewModeGroup = nullptr;    // text, hex, text and hex
    QAction *m_goToAction = nullptr;
    QAction *m_inspectorAction = nullptr;
    class QDockWidget *m_inspectorDock = nullptr;
    class DataInspector *m_inspector = nullptr;
    QMenu *m_formatMenu = nullptr;
    SearchResultsPanel *m_searchResults = nullptr;
    SearchController *m_search = nullptr;
    DisplayFilterSet *m_filters = nullptr;
    FormatRegistry *m_formats = nullptr;
    InlineSuggestionProviders *m_inlineProviders = nullptr;
    ProgressCenter *m_progress = nullptr;
    QNetworkAccessManager *m_webSource = nullptr; // made with the first Ctrl+Shift+Click on a link
    QHash<QString, QUrl> m_webSourceBases;         // downloaded copy (path) -> the address it came from
    class RemoteFiles *m_remoteFiles = nullptr;    // FTP/SFTP copies, made on first use
    PluginManager *m_plugins = nullptr;
    std::unique_ptr<SessionStore> m_session;
    bool m_headless = false;
    QTimer *m_sessionTimer = nullptr;
    QTimer *m_countTimer = nullptr; // words and characters, a moment after the last edit
    struct
    {
        const Document *document = nullptr; // what `text` counts (compared only, never used)
        QString text;                       // "123 words | 456 characters"
        quint64 generation = 0;
    } m_counted;
    void countDocumentText();
    QThreadPool *m_backupPool = nullptr; // one thread: backups are written in order
    QStringList m_backupNeeded;          // tab ids whose text changed since their last backup
    QFileSystemWatcher *m_watcher = nullptr;
    QTimer *m_externalTimer = nullptr; // collects bursts of notifications
    QTimer *m_followTimer = nullptr;   // follow mode: runs while a document follows its file
    QAction *m_followAction = nullptr;
    QAction *m_logFilterAction = nullptr;
    QAction *m_exportHtmlAction = nullptr;
    QAction *m_importBinaryTextAction = nullptr;
    QAction *m_exportBinaryTextAction = nullptr;
    bool m_htmlRendered = true, m_htmlLineNumbers = false, m_htmlToc = false, m_htmlEmbed = false; // last choices
    QAction *m_logStatisticsAction = nullptr;
    QAction *m_csvSortAscending = nullptr;
    QAction *m_csvSortDescending = nullptr;
    QAction *m_csvHeaderAction = nullptr;
    QAction *m_csvTableAction = nullptr;
    QToolButton *m_followButton = nullptr; // status bar
    QHash<EditorView *, Document::DiskChange> m_external; // changes the user has not decided on yet
    QFrame *m_externalBar = nullptr;
    QLabel *m_externalLabel = nullptr;
    QPushButton *m_reloadButton = nullptr;
    QPushButton *m_keepButton = nullptr;
    QPushButton *m_closeTabButton = nullptr;
    QPushButton *m_reloadAllButton = nullptr;
    QFrame *m_readOnlyBar = nullptr; // "large file, opened read-only"
    QFrame *m_schemaHostBar = nullptr; // "load the schema from this server?" (made when first needed)
    QLabel *m_schemaHostLabel = nullptr;
    QStringList m_schemaHosts; // servers waiting for an answer, the first one shown
    QLabel *m_readOnlyLabel = nullptr;
    QAction *m_readOnlyAction = nullptr;
    QAction *m_autoSignAction = nullptr;
    QToolButton *m_readOnlyButton = nullptr; // status bar
    QMenu *m_pluginsMenu = nullptr;
    QAction *m_pluginsMenuAnchor = nullptr; // plugin entries are inserted above it
    QMenu *m_viewMenu = nullptr;
    QMenu *m_toolWindowsMenu = nullptr; // View > Tool Windows: every panel
    QAction *m_toolWindowsCalculatorAnchor = nullptr;
    QAction *m_pluginViewAnchor = nullptr; // plugins' panels (addViewAction) above it, in Tool Windows
    int m_untitledCount = 0;

    QAction *m_newAction = nullptr;
    QAction *m_openAction = nullptr;
    QAction *m_saveAction = nullptr;
    QAction *m_saveAsAction = nullptr;
    QAction *m_printAction = nullptr;
    QAction *m_printPreviewAction = nullptr;
    QAction *m_exportPdfAction = nullptr;
    QAction *m_closeAction = nullptr;
    QAction *m_exitAction = nullptr;
    QAction *m_undoAction = nullptr;
    QAction *m_redoAction = nullptr;
    QAction *m_cutAction = nullptr;
    QAction *m_copyAction = nullptr;
    QAction *m_pasteAction = nullptr;
    QAction *m_selectAllAction = nullptr;
    QAction *m_zoomInAction = nullptr;
    QAction *m_zoomOutAction = nullptr;
    QAction *m_zoomResetAction = nullptr;
    QAction *m_preferencesAction = nullptr;
    QAction *m_findAction = nullptr;
    QAction *m_findNextAction = nullptr;
    QAction *m_findPreviousAction = nullptr;
    QAction *m_replaceAction = nullptr;
    QAction *m_findInFilesAction = nullptr;
    QAction *m_showAllCharactersAction = nullptr;
    QActionGroup *m_wrapGroup = nullptr;
    QMenu *m_encodingMenu = nullptr;
    QMenu *m_languageMenu = nullptr; // the formats, by first letter
    QMenu *m_toolsMenu = nullptr;    // tools of plugins
    // Character table and clipboard history; the panels are made when first shown.
    class ClipboardHistory *m_clipboardHistory = nullptr;
    class CharacterPanel *m_characterPanel = nullptr;
    class QDockWidget *m_characterDock = nullptr;
    class QDockWidget *m_clipboardDock = nullptr;
    QAction *m_characterAction = nullptr;
    QAction *m_clipboardAction = nullptr;
    QAction *m_pasteHistoryAction = nullptr;
    void showCharacterPanel(bool show);
    void showClipboardPanel(bool show);
    void showPasteHistoryMenu();
    // Compare mode: compare tabs, the "Parallel" menu and "Compare With".
    class CompareActions *m_compareActions = nullptr;
    class GitActions *m_git = nullptr; // the Git menu
    bool m_formatsChangePending = false; // FormatRegistry::changed, handled once per event loop turn
    // API menu: definitions, the menu, and the comparison of each API's last call.
    std::unique_ptr<class ApiStore> m_apiStore;
    class ApiActions *m_apiActions = nullptr;
    class ApiRunPanel *m_apiRunPanel = nullptr; // made when a group runs first
    class ApiSecrets *m_apiSecrets = nullptr;
    QLabel *m_apiEnvironmentLabel = nullptr; // status bar, while an API response is current
    void updateApiEnvironmentLabel();
    QHash<QString, QPointer<class ComparePage>> m_apiCompares;
    // API calls: a new call document, or the answer replaces the one in
    // `target`; history entries open read-only.
    void showApiCall(const struct ApiCall &call, const struct ApiRequest &sent, QObject *target);
    EditorView *openCallDocument(const struct ApiCall &call, const struct ApiRequest &sent, bool fromHistory);
    void applyCallFormats(class DocumentPage *page, const struct ApiCall &call);
    void onPartChanged();
    // Edit -> Apply Formatting / Remove White Space: the document's text itself.
    void reformatDocument(bool pretty);
    // Edit > Sort Keys: the selection's entries, or all of the document.
    void sortKeys(bool descending);
    // CSV: sort the records by the column of the caret; the header row on/off.
public:
    bool sortCsv(bool descending);
    void setCsvHeader(bool on);
    void setCsvTableShown(bool on); // View > Table View
    class CsvTableView *csvTable() const;

private:
    // Language > Convert To: the document's data in another format, in a new tab.
    void convertDocument(const QString &targetFormatId);
    // JSON Schema: which schema the view's document uses (its $schema, the user's
    // assignments, the catalog); the library is made when the first JSON/YAML document needs it.
    void updateSchema(EditorView *view);
    SchemaLibrary *schemaLibrary();
    QAction *m_applyFormattingAction = nullptr;
    QAction *m_removeWhitespaceAction = nullptr;
    QAction *m_sortKeysAscending = nullptr;
    QAction *m_sortKeysDescending = nullptr;
    QPointer<QObject> m_sortWait; // waiting for the current structure tree
    QPointer<class HelpWindow> m_help; // Help > User Manual, made on first use
    SchemaLibrary *m_schemas = nullptr;
    // Gives a comparison of call documents the same part tabs on both sides; `page` shows
    // one side, `other` (a call that is no document) the other.
    void addCallParts(class ComparePage *compare, class DocumentPage *page, bool pageLeft, const struct ApiCall &other);
    QMenu *m_compareWithMenu = nullptr;
    QMenu *m_recentMenu = nullptr;
    int m_inspectorOrderApplied = -1; // the preference's byte order last given to the inspector
    class ComparePage *currentCompare() const;
public:
    class GraphicActions *graphicActions() const { return m_graphicActions; }
    void compareFiles(const QString &left, const QString &right);   // a compare tab (open documents as they are)
private:
    // Fills a "Compare With" menu for the document of tab `index`.
    void fillCompareWithMenu(QMenu *menu, int index);
    // File > Recent Files (stored in the settings file, at most recentFilesCount).
    void addRecentFile(const QString &path);
    bool checkPrintable(const EditorView *view); // false (with a message) for documents too large
public:
    // A plugin's proposal for the current document (1.43): a comparison with a copy of
    // it whose bytes [start, end) are `text` (all of it for start < 0), read-only on the right,
    // with Take All / Discard. Null without a document tab or for documents over 64 MB.
    class ComparePage *proposeChange(const QString &title, const QString &text, qint64 start, qint64 end);
    // 1.44: the same for a document by path or (unsaved) name, opening a file that is
    // not open; a proposal open for it already gets the new text. The proposal side is a working
    // copy the user may edit.
    class ComparePage *proposeDocumentChange(const QString &document, const QString &title, const QString &text, qint64 start,
                                             qint64 end);
    std::vector<OpenDocument> openDocumentList();
    std::optional<QString> openDocumentText(const QString &document); // as the editor has it
    std::optional<QString> proposalText(const QString &document);     // the working copy
    // The outline (empty path) or a JSONPath/XPath query's matches of an open document (1.45).
    void documentStructure(const QString &document, const QString &path, int maxEntries,
                           std::function<void(const StructureAnswer &)> done);
    // The API menu for plugins (1.46): its requests, a request sent without windows.
    std::vector<ApiRequestInfo> apiRequestList() const;
    void sendApiRequest(const ApiSendRequest &request, std::function<void(const ApiSendAnswer &)> done);
    // Web pages w+ opens (links, Search on the Internet); tests replace it so no browser opens.
    static void setUrlOpener(std::function<void(const QUrl &)> opener);
    static void openUrl(const QUrl &url);
    // A link in a document: http(s) and mailto at once, other schemes after asking.
    bool mayOpenLink(const QUrl &url);
    // Ctrl+Shift+Click on a web link: downloads the file (at most kMaxWebSource bytes) into a
    // temporary folder and opens it read-only, to read its source. Only on the user's click;
    // offline mode refuses.
    void openWebSource(const QUrl &url);
    // File > Open Address: asks for an address and shows its source (openWebSource).
    void openAddress();
    // An FTP, FTPS or SFTP address: downloads the file into a copy and opens it; saving the copy
    // uploads it again (RemoteFiles).
    void openRemote(const QUrl &url);
    RemoteFiles *remoteFiles();
    // The file as the user knows it: the address of a copy of a server's file, else the path.
    QString shownPath(const Document *document) const;
    static constexpr qint64 kMaxWebSource = 256LL * 1024 * 1024;
    class SpellService *spellChecker() const { return m_spell; } // nullptr until wplus_spelling is loaded
    const EditorTheme &editorTheme() const { return m_editorTheme; }
private:
    // Formats by language name, for Markdown's fenced code blocks.
    std::function<FormatPlugin *(const QString &)> languageFormats() const;
    void fillRecentMenu();
    // The tab of an open document: by its path, or an unsaved one by its name; -1: none.
    int documentTab(const QString &document) const;
    class ComparePage *proposeFor(EditorView *view, const QString &title, const QString &text, qint64 start, qint64 end);
    // The proposals (proposeChange) open, by the document they are for.
    QHash<const Document *, QPointer<class ComparePage>> m_proposals;
    // Opens a compare tab; `leftOwned`/`rightOwned`: the page deletes that document.
    class ComparePage *openCompare(Document *left, bool leftOwned, const QString &leftTitle, Document *right,
                                   bool rightOwned, const QString &rightTitle);
    // Closes compare tabs that show `document` (before it goes away). False if the user cancelled.
    bool closeComparesOf(const Document *document);
    bool closeComparePage(class ComparePage *page); // asks about changed files only it has
    EditorView *tabEditor(int index); // the editor of a tab, loading a restored one
    // The document against its file as it is on disk now (also after a change by another program).
    class ComparePage *compareWithDisk(EditorView *view, bool follow);
    QPushButton *m_compareButton = nullptr; // in the external change bar
    // Bars hidden with their ✕: the file's time then; a newer change shows the bar again.
    QHash<EditorView *, QDateTime> m_externalHidden;
    // The editor of the document tab that shows `document`, or nullptr.
    EditorView *tabViewOf(const Document *document) const;
    // Inserts text at the caret of the current editor like a paste.
    void insertIntoEditor(const QString &text);
    void fillLanguageMenu();
    QActionGroup *m_encodingGroup = nullptr; // "interpret as" entries, the current one is checked
    QMenu *m_convertMenu = nullptr;

    // Actions with themed icons, re-resolved when the icon theme changes.
    std::vector<std::pair<QAction *, QString>> m_themedActions;
    // View-menu toggles and the setting each one mirrors.
    std::vector<std::pair<QAction *, bool EditorSettings::*>> m_toggles;

    QLabel *m_positionLabel = nullptr;
    QLabel *m_selectionLabel = nullptr;
    QLabel *m_editModeLabel = nullptr; // OVR / INS (hex view and text)
    bool m_textOverwrite = false;      // the editors' overwrite mode (Insert), for the whole window
    QToolButton *m_lineEndingButton = nullptr; // opens the Line Endings menu
    QToolButton *m_indentButton = nullptr;     // spaces/tabs and width
    class CommandPalette *m_commandPalette = nullptr; // made when first shown
    class OutlinePanel *m_outlinePanel = nullptr;     // made when first shown
    QDockWidget *m_outlineDock = nullptr;
    QAction *m_outlineAction = nullptr;
    QAction *m_splitEditorAction = nullptr;
    class FolderPanel *m_folderPanel = nullptr; // made when first switched on
    QDockWidget *m_folderDock = nullptr;
    QAction *m_folderAction = nullptr;
    class FolderComparePanel *m_folderCompare = nullptr; // made when first used
    QString m_compareLeft; // the folders of the session until the panel is made
    QString m_compareRight;
    class StringsPanel *m_stringsPanel = nullptr; // made when first shown
    QDockWidget *m_stringsDock = nullptr;
    QAction *m_histogramAction = nullptr;
    QDockWidget *m_histogramDock = nullptr;
    class HistogramPanel *m_histogramPanel = nullptr;
    QAction *m_calculatorAction = nullptr;
    QDockWidget *m_calculatorDock = nullptr;
    class CalculatorPanel *m_calculatorPanel = nullptr;
    QAction *m_byteOperationsAction = nullptr;
    QAction *m_valueSearchAction = nullptr;
    QAction *m_valueSearchToggle = nullptr;
    QDockWidget *m_valueSearchDock = nullptr;
    class ValueSearchPanel *m_valueSearchPanel = nullptr;
    QAction *m_yaraAction = nullptr;
    QAction *m_yaraToggle = nullptr;
    QDockWidget *m_yaraDock = nullptr;
    class YaraPanel *m_yaraPanel = nullptr;
    void updateYaraPanel();
    QAction *m_stringsAction = nullptr;
    // Macros
    std::unique_ptr<class MacroStore> m_macroStore;
    class MacroController *m_macros = nullptr;
    QMenu *m_macroMenu = nullptr;
    QAction *m_macroRecordAction = nullptr;
    QAction *m_macroPlayAction = nullptr;
    QAction *m_macroSaveAction = nullptr;
    QAction *m_macroEntriesStart = nullptr; // the separator before the available macros
    std::vector<QAction *> m_macroEntries;
    QDockWidget *m_outputDock = nullptr;
    class OutputPanel *m_output = nullptr;
    class QLabel *m_recordingLabel = nullptr;
    QAction *m_saveAllAction = nullptr;
    void createMacroMenu();
    void updateMacroActions();
    void openOutputLocation(const QString &file, int line, int column);
    QAction *m_disassemblyAction = nullptr;
    QDockWidget *m_disassemblyDock = nullptr;
    class DisassemblyPanel *m_disassemblyPanel = nullptr;
    void syncDisassemblyPanel();
    class PatchPanel *m_patchPanel = nullptr; // made when first shown
    QDockWidget *m_patchDock = nullptr;
    QAction *m_patchAction = nullptr;
    AppliedStructure m_lastStructure; // the dialog starts with it
    QDockWidget *m_folderCompareDock = nullptr;
    QAction *m_folderCompareAction = nullptr;
    QString m_folderRoot; // the folder tree's folder, also while the panel was not made yet
    class IssuesPanel *m_issuesPanels[2] = {nullptr, nullptr}; // by IssuesPanel::Kind
    QDockWidget *m_issuesDocks[2] = {nullptr, nullptr};
    QAction *m_issuesActions[2] = {nullptr, nullptr};
    QAction *m_checkSelectionAction = nullptr;
    JumpHistory m_jumps;
    struct Place
    {
        QString tab;
        qint64 offset = 0;
        qint64 line = -1; // -1: not known (huge file still being indexed)
    } m_lastPlace;      // where the caret was at the last check
    bool m_navigating = false;
    QAction *m_backAction = nullptr;
    QAction *m_forwardAction = nullptr;
    QToolButton *m_encodingButton = nullptr; // opens the Encoding menu
    QLabel *m_indexingLabel = nullptr;
    QLabel *m_formatLabel = nullptr;
    QToolButton *m_pathButton = nullptr; // structure path, e.g. "$.users[3].name"; click copies it
    ZoomControl *m_zoomControl = nullptr;
};

} // namespace wplus
