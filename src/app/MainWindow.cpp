#include "MainWindow.h"

#include "ApiActions.h"
#include "ApiCall.h"
#include "core/Reformat.h"
#include "CommandPalette.h"
#include "OutlinePanel.h"
#include "FolderComparePanel.h"
#include "FolderPanel.h"
#include "IssuesPanel.h"
#include "StringsPanel.h"
#include "MacroController.h"
#include "MacroDialogs.h"
#include "core/Macro.h"
#include "core/ProjectRoot.h"
#include "DisassemblyPanel.h"
#include "StructureDialog.h"
#include "ValueSearchPanel.h"
#include "YaraPanel.h"
#include "PatchPanel.h"
#include "core/ProgramSymbols.h"
#include "editor/OccurrenceCounter.h"
#include "ApiSecrets.h"
#include "AppSettings.h"
#include "DataInspector.h"
#include "DocumentPage.h"
#include "CharacterPanel.h"
#include "ClipboardHistory.h"
#include "CompareActions.h"
#include "BinaryTextDialog.h"
#include "ByteOperationsDialog.h"
#include "CalculatorPanel.h"
#include "HistogramPanel.h"
#include "ComparePage.h"
#include "Diagnostics.h"
#include "DocumentTabs.h"
#include "MarkActions.h"
#include "MarkerActions.h"
#include "NoteActions.h"
#include "NotesStore.h"
#include "core/TextMarks.h"
#include "core/ValuePath.h"
#include "editor/KeySort.h"
#include "SchemaLibrary.h"
#include "editor/JsonSchema.h"
#include "editor/XmlSchema.h"
#include "editor/StructureValues.h"
#include "WindowsDialog.h"
#include "GoToDialog.h"
#include "FormatToolBar.h"
#include "BundledLibrary.h"
#include "GraphicActions.h"
#include "RemoteControl.h"
#include "core/TextPosition.h"
#include "PluginManager.h"
#include "PluginStructure.h"
#include "PreferencesDialog.h"
#include "ProgressCenter.h"
#include "SearchController.h"
#include "FileAssociationsUi.h"
#include "DocumentPrinter.h"

#include <QPdfWriter>
#include <QPrintDialog>
#include <QPrintPreviewDialog>
#include <QPrinter>
#include <QProgressDialog>
#include "SearchResultsPanel.h"
#include "ApiRunPanel.h"
#include "SessionStore.h"
#include "ThemedIcons.h"
#include "ZoomControl.h"

#include "core/Document.h"
#include "core/NetworkPath.h"
#include "core/LineDecoder.h"
#include "editor/DisplayFilterSet.h"
#include "app/LogFilterPanel.h"
#include "app/LogStatsPanel.h"
#include "editor/ColorPicker.h"
#include "editor/CsvSort.h"
#include "app/CsvTableView.h"
#include "app/HtmlPage.h"
#include "app/GitActions.h"
#include "app/HelpWindow.h"
#include "app/RemoteFiles.h"

#include <QTableView>
#include "editor/DocumentStructure.h"
#include "editor/EditorView.h"
#include "ShortcutMap.h"
#include "wplus_version.h"
#include "SpellDictionaries.h"
#include "Themes.h"
#include "SystemColorScheme.h"
#include "editor/SpellService.h"

#include <QLibrary>
#include <QGuiApplication>
#include <QStyleHints>
#include <QThreadPool>

#include <wplus/TextStatistics.h>

#include "editor/TextCommands.h"
#include "editor/BinaryAnalysis.h"
#include "editor/FormatRegistry.h"
#include "editor/HexView.h"
#include "core/ByteInspector.h"
#include "core/ByteOps.h"
#include "core/PieceTable.h"
#include "editor/InlineSuggestionProviders.h"

#include <QAction>
#include <QActionGroup>
#include <QClipboard>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDockWidget>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QFileDialog>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QFrame>
#include <QHBoxLayout>
#include <QPointer>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QPushButton>
#include <QRadioButton>
#include <QSaveFile>
#include <QVBoxLayout>
#include <QLabel>
#include <QDateTime>
#include <QInputDialog>
#include <QLineEdit>
#include <QApplication>
#include <QMenu>
#include <QMenuBar>
#include <QMouseEvent>
#include <QMessageBox>
#include <QSettings>
#include <QSessionManager>
#include <QSignalBlocker>
#include <QStorageInfo>
#include <QStatusBar>
#include <QStyle>
#include <QStringDecoder>
#include <QRegularExpression>
#include <QTabBar>
#include <QTabWidget>
#include <QThreadPool>
#include <QEventLoop>
#include <QTimer>
#include <QUuid>
#include <QVBoxLayout>

#ifdef Q_OS_WIN
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#endif
#include <QToolBar>
#include <QToolButton>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QStandardPaths>
#include <QTemporaryDir>

namespace wplus {

namespace {

constexpr qint64 kMaxCountedSelection = 1024 * 1024;
constexpr int kSessionSaveDelayMs = 3000;
constexpr int kExternalCheckDelayMs = 300;
constexpr int kFollowIntervalMs = 500;            // follow mode: how often the file is looked at
constexpr qint64 kFollowChunk = 16 * 1024 * 1024; // at most this much appended data per step
constexpr char kFollowProperty[] = "wplusFollow";
constexpr char kFollowWasProtected[] = "wplusFollowWasProtected";
const char *const kTabIdProperty = "wplusTabId";
// The format chosen in the Language menu (see MainWindow::setDocumentFormat).
const char *const kNewFileProperty = "wplusNewFile"; // a document made for a proposal of a new file
const char *const kFormatProperty = "wplusFormat";
const char *const kIndentationFrom = "wplusIndentationFrom"; // "editorconfig" or "user"

QString newTabId()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

// A tab of a restored session whose document is loaded only when the tab is
// selected, so starting w+ stays fast however many tabs were open.
class RestoredTab : public QWidget
{
public:
    RestoredTab(const SessionTab &tab, QWidget *parent)
        : QWidget(parent)
        , state(tab)
    {
        setProperty(kTabIdProperty, tab.id);
    }
    SessionTab state;
};

} // namespace

bool MainWindow::s_pluginsInBackground = false;

void MainWindow::setLoadPluginsInBackground(bool background)
{
    s_pluginsInBackground = background;
}

void MainWindow::waitForPlugins(int ms)
{
    if (!m_plugins->isLoading())
        return;
    QEventLoop loop;
    connect(m_plugins, &PluginManager::loadingFinished, &loop, &QEventLoop::quit);
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec(QEventLoop::ExcludeUserInputEvents);
    if (!m_plugins->isLoading())
        return;
    QPointer<ProgressTask> task = m_progress->begin(tr("Loading plugins..."));
    connect(m_plugins, &PluginManager::loadingFinished, task, [task] {
        if (task)
            task->finish();
    });
}

std::vector<HostCommand> MainWindow::hostCommands() const
{
    std::vector<HostCommand> list;
    for (const ShortcutMap::Command &command : ShortcutMap::commands(menuBar())) {
        if (!command.action || !command.action->isVisible())
            continue;
        list.push_back({command.id, command.path, command.action->shortcut().toString(QKeySequence::NativeText),
                        command.action->isEnabled(), command.action->isCheckable(), command.action->isChecked()});
    }
    // The Language menu is filled when it opens (left out of the shortcuts): its formats by name,
    // "Language › C++" ("Setze Sprache auf C++").
    const EditorView *view = currentView();
    const QString chosen = view ? view->property(kFormatProperty).toString() : QString();
    const FormatPlugin *active = view ? view->format() : nullptr;
    const QString menu = ShortcutMap::displayText(m_languageMenu->title()) + QStringLiteral(" › ");
    list.push_back({QStringLiteral("format:auto"), menu + ShortcutMap::displayText(tr("&Detect Automatically")), QString(),
                    view != nullptr, true, view && chosen.isEmpty()});
    list.push_back({QStringLiteral("format:") + QString::fromLatin1(kPlainTextFormat),
                    menu + ShortcutMap::displayText(tr("&Normal Text")), QString(), view != nullptr, true, view && !active});
    for (const FormatPlugin *format : m_formats->formats())
        list.push_back({QStringLiteral("format:") + format->formatId(), menu + format->formatName(), QString(), view != nullptr,
                        true, format == active});
    return list;
}

bool MainWindow::runCommand(const QString &id)
{
    if (id.startsWith(QLatin1String("format:"))) { // the Language menu (hostCommands)
        EditorView *view = currentView();
        if (!view)
            return false;
        const QString format = id.mid(7);
        setDocumentFormat(view, format == QLatin1String("auto") ? QString() : format);
        return true;
    }
    for (const ShortcutMap::Command &command : ShortcutMap::commands(menuBar())) {
        if (command.id == id && command.action && command.action->isEnabled() && command.action->isVisible()) {
            command.action->trigger();
            return true;
        }
    }
    return false;
}

bool MainWindow::firstFrameNeedsPlugins()
{
    const EditorView *view = currentEditor();
    return !view || view->document()->size() > 0 || !view->document()->filePath().isEmpty();
}

MainWindow::MainWindow(AppSettings *settings, QWidget *parent)
    : QMainWindow(parent)
    , m_settings(settings)
{
    m_clipboardHistory = new ClipboardHistory(this); // records from the start, in memory only
    m_tabs = new DocumentTabs(this);
    connect(m_tabs, &DocumentTabs::contextMenuRequested, this, &MainWindow::showTabMenu);
    connect(m_tabs, &DocumentTabs::newDocumentRequested, this, &MainWindow::newDocument);
    setAcceptDrops(true); // files dropped anywhere on the window (the editors pass drops on)
    createExternalChangeBar();
    createReadOnlyBar();
    styleNoticeBars();
    auto *central = new QWidget(this);
    auto *centralLayout = new QVBoxLayout(central);
    centralLayout->setContentsMargins(0, 0, 0, 0);
    centralLayout->setSpacing(0);
    centralLayout->addWidget(m_tabs->bar());
    centralLayout->addWidget(m_externalBar);
    centralLayout->addWidget(m_readOnlyBar);
    centralLayout->addWidget(m_tabs);
    setCentralWidget(central);
    m_watcher = new QFileSystemWatcher(this);
    m_externalTimer = new QTimer(this);
    m_externalTimer->setSingleShot(true);
    m_externalTimer->setInterval(kExternalCheckDelayMs);
    connect(m_externalTimer, &QTimer::timeout, this, &MainWindow::checkExternalChanges);
    m_followTimer = new QTimer(this);
    m_followTimer->setInterval(kFollowIntervalMs);
    connect(m_followTimer, &QTimer::timeout, this, &MainWindow::followTick);
    connect(m_watcher, &QFileSystemWatcher::fileChanged, m_externalTimer, qOverload<>(&QTimer::start));
    connect(m_watcher, &QFileSystemWatcher::fileChanged, this,
            [](const QString &path) { diagnostics::log(QStringLiteral("file watcher: %1 changed").arg(path)); });
    connect(m_tabs, &QTabWidget::tabCloseRequested, this, &MainWindow::closeTab);
    connect(m_tabs, &QTabWidget::currentChanged, this, &MainWindow::onCurrentTabChanged);

    m_session = std::make_unique<SessionStore>(m_settings->dataDirectory() + QStringLiteral("/session"));
    m_sessionTimer = new QTimer(this);
    m_sessionTimer->setSingleShot(true);
    m_sessionTimer->setInterval(kSessionSaveDelayMs);
    connect(m_sessionTimer, &QTimer::timeout, this, [this] { writeSession(false); });
    m_backupPool = new QThreadPool(this);
    m_backupPool->setMaxThreadCount(1);
    // Windows shutdown / logoff (WM_QUERYENDSESSION) and desktop session end.
    connect(qApp, &QGuiApplication::commitDataRequest, this, &MainWindow::commitData, Qt::DirectConnection);

    m_filters = new DisplayFilterSet(this);
    m_formats = new FormatRegistry(this);
    m_inlineProviders = new InlineSuggestionProviders(this);
    // Plugins register their formats one by one (the binary formats about 90): the documents
    // are looked at again once, after all of them.
    connect(m_formats, &FormatRegistry::changed, this, [this] {
        if (m_formatsChangePending)
            return;
        m_formatsChangePending = true;
        QTimer::singleShot(0, this, [this] {
            m_formatsChangePending = false;
            for (int i = 0; i < m_tabs->count(); ++i) {
                if (EditorView *view = viewAt(i))
                    applyFormat(view);
            }
            updateStatusBar();
        });
    });
    m_searchResults = new SearchResultsPanel(this);
    m_searchResults->setDisplayFilters(m_filters);
    addDockWidget(Qt::BottomDockWidgetArea, m_searchResults);
    // The data inspector of the hex view; shown while the current tab shows hex.
    m_inspector = new DataInspector(this);
    m_inspectorDock = new QDockWidget(tr("Data Inspector"), this);
    m_inspectorDock->setObjectName(QStringLiteral("dataInspector"));
    m_inspectorDock->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable);
    m_inspectorDock->setWidget(m_inspector);
    // A value changed in the inspector: written over the bytes as one undo step.
    connect(m_inspector, &DataInspector::writeRequested, this, [this](qint64 offset, const QByteArray &bytes) {
        DocumentPage *page = currentPage();
        HexView *hex = page ? page->hex() : nullptr;
        if (!hex)
            return;
        hex->setSelection(offset, offset + bytes.size());
        if (!hex->writeBytes(bytes))
            m_inspector->setNote(tr("The file is read-only."));
        hex->setSelection(offset, offset);
    });
    // New text for a text field: the format writes it with the sizes around it.
    connect(m_inspector, &DataInspector::textEditRequested, this, [this](qint64 start, qint64 end, const QString &text) {
        DocumentPage *page = currentPage();
        BinaryAnalysis *binary = page ? page->binary() : nullptr;
        if (!binary)
            return;
        auto *once = new QObject(this); // the answer to this edit only
        connect(binary, &BinaryAnalysis::textEdited, once, [once, page](qint64 fieldStart, qint64) {
            once->deleteLater();
            if (HexView *hex = page->hex())
                hex->setSelection(fieldStart, fieldStart);
        });
        connect(binary, &BinaryAnalysis::textEditFailed, once, [this, once](const QString &message) {
            once->deleteLater();
            m_inspector->setNote(message);
        });
        connect(binary, &QObject::destroyed, once, &QObject::deleteLater);
        binary->editText(start, end, text);
    });
    // A part clicked in the structure tree: selected in the hex view, the caret at its start.
    connect(m_inspector, &DataInspector::regionActivated, this, [this](qint64 start, qint64 end) {
        DocumentPage *page = currentPage();
        if (HexView *hex = page ? page->hex() : nullptr)
            hex->setSelection(end, start);
    });
    addDockWidget(Qt::RightDockWidgetArea, m_inspectorDock);
    m_inspectorDock->hide();
    m_searchResults->hide();
    connect(m_searchResults, &SearchResultsPanel::resultActivated, this, &MainWindow::openSearchResult);
    m_search = new SearchController(m_settings->storage(), [this] { return currentView(); }, m_searchResults, this);
    m_search->setDisplayFilters(m_filters);
    m_search->setHexActive([this] {
        const DocumentPage *page = currentPage();
        return page && page->hexActive();
    });
    m_search->setOpenEditors([this] {
        std::vector<EditorView *> views;
        for (int i = 0; i < m_tabs->count(); ++i) {
            if (EditorView *view = viewAt(i))
                views.push_back(view);
        }
        return views;
    });

    createActions();
    m_notesStore = new NotesStore(AnnotationKind::Notes, this);
    m_markerStore = new NotesStore(AnnotationKind::Markers, this);
    applyNotesOptions();
    connect(m_notesStore, &NotesStore::failed, this,
            [this](const QString &error) { statusBar()->showMessage(tr("Notes: %1").arg(error), 8000); });
    connect(m_markerStore, &NotesStore::failed, this,
            [this](const QString &error) { statusBar()->showMessage(tr("Markers: %1").arg(error), 8000); });
    connect(m_markerStore, &NotesStore::fileChanged, this, [this](Document *, int found, int lost) {
        QString text = tr("The file has changed since its markers were saved.");
        if (lost > 0)
            text += QLatin1Char(' ') + tr("%n marker(s) not found again.", nullptr, lost);
        else if (found > 0)
            text += QLatin1Char(' ') + tr("%n marker(s) found again by their text.", nullptr, found);
        statusBar()->showMessage(text, 10000);
    });
    createMenus();
    createToolBar();
    createStatusBar();
    m_progress = new ProgressCenter(statusBar(), this);
    m_apiActions->setProgressCenter(m_progress);
    m_search->setProgressCenter(m_progress);

    if (!restoreGeometry(m_settings->storage().value(QStringLiteral("window/geometry")).toByteArray()))
        resize(1100, 750);

    connect(m_settings, &AppSettings::changed, this, &MainWindow::applySettings);
    applySettings();

    m_plugins = new PluginManager(m_settings->storage(), m_filters, m_formats, m_pluginsMenu, m_pluginsMenuAnchor,
                                  [this] { return currentView(); }, this, this);
    m_plugins->setProgressCenter(m_progress);
    m_plugins->setInlineSuggestionProviders(m_inlineProviders);
    m_plugins->setToolsMenu(m_toolsMenu);
    m_plugins->setViewMenu(m_toolWindowsMenu, m_pluginViewAnchor); // plugins' panels: View > Tool Windows
    m_plugins->setTextOpener([this](const QString &name, const QByteArray &text, const QString &formatId) {
        openText(name, text, formatId);
    });
    // What plugins may do in the window (1.40).
    PluginManager::WindowServices services;
    services.toolBar = m_toolBar;
    services.statusBar = statusBar();
    services.commands = [this] { return hostCommands(); };
    services.runCommand = [this](const QString &id) { return runCommand(id); };
    services.findText = [this](const QString &text, bool matchCase, bool wholeWord) { m_search->findText(text, matchCase, wholeWord); };
    services.countText = [this](const QString &text, bool matchCase, bool wholeWord) { m_search->countText(text, matchCase, wholeWord); };
    services.offline = [this] { return m_settings->values().offline; };
    services.statusMessage = [this](const QString &text, int milliseconds) { statusBar()->showMessage(text, milliseconds); };
    // Plugins' secrets in the store of the API menu (1.42).
    services.readSecret = [this](const QString &key) -> std::optional<QString> {
        SecretStore *store = m_apiSecrets ? m_apiSecrets->open(this) : nullptr;
        return store ? store->read(key) : std::nullopt;
    };
    services.proposeChange = [this](const QString &title, const QString &text, qint64 start, qint64 end) {
        return proposeChange(title, text, start, end) != nullptr;
    };
    services.openDocuments = [this] { return openDocumentList(); };
    services.documentText = [this](const QString &document) { return openDocumentText(document); };
    services.proposeDocumentChange = [this](const QString &document, const QString &title, const QString &text, qint64 start, qint64 end) {
        return proposeDocumentChange(document, title, text, start, end) != nullptr;
    };
    services.proposalText = [this](const QString &document) { return proposalText(document); };
    services.documentStructure = [this](const QString &document, const QString &path, int maxEntries,
                                        std::function<void(const StructureAnswer &)> done) {
        documentStructure(document, path, maxEntries, std::move(done));
    };
    services.apiRequests = [this] { return apiRequestList(); };
    services.apiEnvironment = [this] { return m_apiActions ? m_apiActions->activeEnvironmentName() : QString(); };
    services.sendApiRequest = [this](const ApiSendRequest &request, std::function<void(const ApiSendAnswer &)> done) {
        sendApiRequest(request, std::move(done));
    };
    services.writeSecret = [this](const QString &key, const QString &value) {
        SecretStore *store = m_apiSecrets ? m_apiSecrets->open(this) : nullptr;
        if (!store)
            return false;
        return value.isEmpty() ? (store->remove(key) || !store->read(key)) : store->write(key, value);
    };
    // A file opened for a plugin (1.50), e.g. one taken out of an archive.
    services.openFile = [this](const QString &path, bool readOnly) {
        if (!QFileInfo(path).isFile())
            return false;
        openFiles({path});
        EditorView *view = currentEditor();
        if (!view || QFileInfo(view->document()->filePath()) != QFileInfo(path))
            return false;
        if (readOnly)
            view->document()->setWriteProtected(true);
        return true;
    };
    m_plugins->setWindowServices(std::move(services));
    m_remote = new RemoteControl(this, m_settings);
    connect(m_search, &SearchController::statusMessage, this, [this](const QString &text) { statusBar()->showMessage(text, 8000); });
    m_plugins->loadAll(m_settings->values().disabledPlugins, PluginManager::defaultDirectories(m_settings->dataDirectory()),
                       s_pluginsInBackground ? PluginManager::Loading::InBackground : PluginManager::Loading::Now);
    updateWindowTitle();
    updateActions();
}

MainWindow::~MainWindow()
{
    delete m_help; // a window of its own, not a child
    // Compare tabs show documents of other tabs: they go first.
    for (int i = m_tabs->count() - 1; i >= 0; --i) {
        if (auto *compare = qobject_cast<ComparePage *>(m_tabs->widget(i)))
            delete compare;
    }
    m_sessionTimer->stop();
    m_backupPool->waitForDone();
    // Binary analyses run on workers with a format the plugins own: stopped before the plugins
    // go (a running analysis used a deleted format, tst_session crash).
    for (BinaryAnalysis *analysis : findChildren<BinaryAnalysis *>())
        analysis->shutdown();
    // Plugins first: they unregister their filters while everything still exists.
    delete m_plugins;
    m_plugins = nullptr;
}

// ---------------------------------------------------------------- setup

QAction *MainWindow::makeAction(const QString &iconName, const QString &text, const QKeySequence &shortcut)
{
    auto *action = new QAction(text, this);
    action->setShortcut(shortcut);
    if (!iconName.isEmpty()) {
        action->setIcon(themedIcon(iconName, palette()));
        m_themedActions.emplace_back(action, iconName);
    }
    return action;
}

QAction *MainWindow::makeToggle(const QString &objectName, const QString &text, bool EditorSettings::*member,
                                const QString &iconName)
{
    QAction *action = makeAction(iconName, text);
    action->setObjectName(objectName);
    action->setCheckable(true);
    connect(action, &QAction::toggled, this, [this, member](bool on) {
        changeEditorSetting(AppSettings::documentTypeKeyOf(member), [member, on](EditorSettings &e) { e.*member = on; }, on);
    });
    m_toggles.emplace_back(action, member);
    return action;
}

void MainWindow::createActions()
{
    m_newAction = makeAction(QStringLiteral("document-new"), tr("&New"), QKeySequence::New);
    m_openAction = makeAction(QStringLiteral("document-open"), tr("&Open..."), QKeySequence::Open);
    m_saveAction = makeAction(QStringLiteral("document-save"), tr("&Save"), QKeySequence::Save);
    m_saveAsAction = makeAction(QStringLiteral("document-save-as"), tr("Save &As..."), QKeySequence::SaveAs);
    m_closeAction = makeAction(QStringLiteral("window-close"), tr("&Close"), QKeySequence::Close);
    m_printAction = makeAction(QStringLiteral("document-print"), tr("&Print..."), QKeySequence::Print);
    m_printAction->setObjectName(QStringLiteral("print"));
    connect(m_printAction, &QAction::triggered, this, &MainWindow::printDocument);
    m_printPreviewAction = makeAction(QStringLiteral("document-print-preview"), tr("Print Pre&view..."));
    m_printPreviewAction->setObjectName(QStringLiteral("printPreview"));
    connect(m_printPreviewAction, &QAction::triggered, this, &MainWindow::printPreview);
    m_exportPdfAction = makeAction({}, tr("&Export as PDF..."));
    m_exportPdfAction->setObjectName(QStringLiteral("exportPdf"));
    connect(m_exportPdfAction, &QAction::triggered, this, [this] { exportPdf(); });
    m_exportHtmlAction = makeAction({}, tr("Export as &HTML..."));
    m_exportHtmlAction->setObjectName(QStringLiteral("exportHtml"));
    m_exportHtmlAction->setToolTip(tr("Saves the document as a web page: Markdown rendered or the text in the editor's colors"));
    connect(m_exportHtmlAction, &QAction::triggered, this, [this] { exportHtml(); });
    // Binary data as text for firmware tools and mail.
    m_importBinaryTextAction = makeAction({}, tr("&Import Intel HEX / S-Record / Base64..."));
    m_importBinaryTextAction->setObjectName(QStringLiteral("importBinaryText"));
    m_importBinaryTextAction->setToolTip(tr("Opens the bytes written in an Intel HEX, Motorola S-Record or Base64 file as a new binary document"));
    connect(m_importBinaryTextAction, &QAction::triggered, this, [this] { importBinaryText(); });
    m_exportBinaryTextAction = makeAction({}, tr("Export as Intel HEX / S-Record / Base&64..."));
    m_exportBinaryTextAction->setObjectName(QStringLiteral("exportBinaryText"));
    m_exportBinaryTextAction->setToolTip(tr("Saves the document's bytes (or the selected ones) as Intel HEX, Motorola S-Records or Base64"));
    connect(m_exportBinaryTextAction, &QAction::triggered, this, [this] { exportBinaryText(); });
    m_pasteHistoryAction = makeAction({}, tr("Paste from &History..."), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_V));
    m_pasteHistoryAction->setObjectName(QStringLiteral("pasteFromHistory"));
    connect(m_pasteHistoryAction, &QAction::triggered, this, &MainWindow::showPasteHistoryMenu);
    m_characterAction = makeAction({}, tr("Character &Table"));
    m_characterAction->setObjectName(QStringLiteral("characterTable"));
    m_characterAction->setCheckable(true);
    connect(m_characterAction, &QAction::toggled, this, &MainWindow::showCharacterPanel);
    m_clipboardAction = makeAction({}, tr("Clipboard Histor&y"));
    m_clipboardAction->setObjectName(QStringLiteral("clipboardHistory"));
    m_clipboardAction->setCheckable(true);
    connect(m_clipboardAction, &QAction::toggled, this, &MainWindow::showClipboardPanel);
    m_closeAllAction = makeAction({}, tr("Clos&e All"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_W));
    m_closeAllAction->setObjectName(QStringLiteral("closeAll"));
    connect(m_closeAllAction, &QAction::triggered, this, &MainWindow::closeAllTabs);
    m_pinAction = makeAction({}, tr("&Pin Tab"));
    m_pinAction->setObjectName(QStringLiteral("pinTab"));
    m_pinAction->setCheckable(true);
    connect(m_pinAction, &QAction::triggered, this, [this] { togglePinned(m_tabs->currentIndex()); });
    m_nextTabAction = makeAction({}, tr("&Next Tab"), QKeySequence(Qt::CTRL | Qt::Key_Tab));
    connect(m_nextTabAction, &QAction::triggered, this, [this] {
        if (m_tabs->count() > 1)
            m_tabs->setCurrentIndex((m_tabs->currentIndex() + 1) % m_tabs->count());
    });
    m_previousTabAction = makeAction({}, tr("P&revious Tab"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Tab));
    connect(m_previousTabAction, &QAction::triggered, this, [this] {
        if (m_tabs->count() > 1)
            m_tabs->setCurrentIndex((m_tabs->currentIndex() + m_tabs->count() - 1) % m_tabs->count());
    });
    m_exitAction = makeAction(QStringLiteral("application-exit"), tr("E&xit"), QKeySequence::Quit);
    m_undoAction = makeAction(QStringLiteral("edit-undo"), tr("&Undo"), QKeySequence::Undo);
    m_redoAction = makeAction(QStringLiteral("edit-redo"), tr("&Redo"), QKeySequence::Redo);
    m_cutAction = makeAction(QStringLiteral("edit-cut"), tr("Cu&t"), QKeySequence::Cut);
    m_copyAction = makeAction(QStringLiteral("edit-copy"), tr("&Copy"), QKeySequence::Copy);
    m_pasteAction = makeAction(QStringLiteral("edit-paste"), tr("&Paste"), QKeySequence::Paste);
    m_selectAllAction = makeAction(QStringLiteral("edit-select-all"), tr("Select &All"), QKeySequence::SelectAll);
    m_readOnlyAction = new QAction(tr("Read-&Only"), this);
    m_readOnlyAction->setObjectName(QStringLiteral("readOnlyAction"));
    m_readOnlyAction->setCheckable(true);
    m_readOnlyAction->setToolTip(tr("Protects the document against changes"));
    connect(m_readOnlyAction, &QAction::triggered, this, [this](bool on) { setWriteProtected(currentView(), on); });
    m_followAction = new QAction(tr("&Follow File (tail -f)"), this);
    m_followAction->setObjectName(QStringLiteral("followFile"));
    m_followAction->setCheckable(true);
    m_followAction->setToolTip(tr("Shows what other programs append to the file as it comes, e.g. a running log; "
                                  "the document is read-only meanwhile"));
    connect(m_followAction, &QAction::triggered, this, [this](bool on) { setFollowing(currentView(), on); });
    m_logFilterAction = new QAction(tr("&Log Filter"), this);
    m_logFilterAction->setObjectName(QStringLiteral("logFilter"));
    m_logFilterAction->setCheckable(true);
    m_logFilterAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_L));
    m_logFilterAction->setToolTip(tr("Shows only the lines with the chosen log levels below the editor; also for very "
                                     "large files and while following the file"));
    connect(m_logFilterAction, &QAction::triggered, this, &MainWindow::setLogFilterShown);
    m_logStatisticsAction = new QAction(tr("Log &Statistics"), this);
    m_logStatisticsAction->setObjectName(QStringLiteral("logStatistics"));
    m_logStatisticsAction->setCheckable(true);
    m_logStatisticsAction->setToolTip(tr("Groups entries that differ only in time stamps, numbers, IDs or addresses, "
                                         "with their count and their first and last occurrence"));
    connect(m_logStatisticsAction, &QAction::triggered, this, &MainWindow::setLogStatisticsShown);

    m_zoomInAction = makeAction(QStringLiteral("zoom-in"), tr("Zoom &In"), QKeySequence::ZoomIn);
    m_zoomOutAction = makeAction(QStringLiteral("zoom-out"), tr("Zoom &Out"), QKeySequence::ZoomOut);
    m_zoomResetAction = makeAction(QStringLiteral("zoom-original"), tr("&Restore Default Zoom"),
                                   QKeySequence(Qt::CTRL | Qt::Key_0));
    m_findAction = makeAction(QStringLiteral("edit-find"), tr("&Find..."), QKeySequence::Find);
    m_findNextAction = makeAction({}, tr("Find &Next"), QKeySequence::FindNext);
    m_findPreviousAction = makeAction({}, tr("Find &Previous"), QKeySequence::FindPrevious);
    m_replaceAction = makeAction(QStringLiteral("edit-find-replace"), tr("&Replace..."), QKeySequence(Qt::CTRL | Qt::Key_H));
    m_findInFilesAction = makeAction({}, tr("Find in F&iles..."), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F));
    for (auto [action, name] : {std::pair{m_findAction, "find"}, {m_findNextAction, "findNext"},
                                {m_findPreviousAction, "findPrevious"}, {m_replaceAction, "replace"},
                                {m_findInFilesAction, "findInFiles"}})
        action->setObjectName(QString::fromLatin1(name));
    connect(m_findAction, &QAction::triggered, m_search, &SearchController::showFind);
    connect(m_findNextAction, &QAction::triggered, m_search, [this] { m_search->findNext(true); });
    connect(m_findPreviousAction, &QAction::triggered, m_search, [this] { m_search->findNext(false); });
    connect(m_replaceAction, &QAction::triggered, m_search, &SearchController::showReplace);
    connect(m_findInFilesAction, &QAction::triggered, m_search, qOverload<>(&SearchController::showFindInFiles));

    m_preferencesAction = makeAction({}, tr("&Preferences..."), QKeySequence::Preferences);
    m_preferencesAction->setObjectName(QStringLiteral("preferences"));

    connect(m_newAction, &QAction::triggered, this, &MainWindow::newDocument);
    connect(m_openAction, &QAction::triggered, this, &MainWindow::openWithDialog);
    connect(m_saveAction, &QAction::triggered, this, [this] { save(currentView()); });
    connect(m_saveAsAction, &QAction::triggered, this, [this] { saveAs(currentView()); });
    connect(m_closeAction, &QAction::triggered, this, [this] { closeTab(m_tabs->currentIndex()); });
    connect(m_exitAction, &QAction::triggered, this, &QWidget::close);
    connect(m_zoomInAction, &QAction::triggered, this,
            [this] { setZoom(m_settings->values().zoomPercent + EditorView::kZoomStep); });
    connect(m_zoomOutAction, &QAction::triggered, this,
            [this] { setZoom(m_settings->values().zoomPercent - EditorView::kZoomStep); });
    connect(m_zoomResetAction, &QAction::triggered, this, [this] { setZoom(100); });
    connect(m_preferencesAction, &QAction::triggered, this, [this] { showPreferences(); });

    const auto forward = [this](QAction *action, void (EditorView::*slot)()) {
        connect(action, &QAction::triggered, this, [this, slot] {
            if (EditorView *view = currentView())
                (view->*slot)();
        });
    };
    forward(m_undoAction, &EditorView::undo);
    forward(m_redoAction, &EditorView::redo);
    // Cut, copy, paste and select all work in the hex view when it is the active view.
    const auto hexActive = [this] {
        if (const ComparePage *compare = currentCompare())
            return compare->activeHex(); // a byte comparison
        const DocumentPage *page = currentPage();
        return page && page->hexActive() && page->hex() ? page->hex() : nullptr;
    };
    connect(m_cutAction, &QAction::triggered, this, [this, hexActive] {
        if (HexView *hex = hexActive())
            hex->cut();
        else if (EditorView *view = currentView())
            view->cut();
    });
    connect(m_pasteAction, &QAction::triggered, this, [this, hexActive] {
        if (HexView *hex = hexActive())
            hex->paste();
        else if (EditorView *view = currentView())
            view->paste();
    });
    connect(m_copyAction, &QAction::triggered, this, [this, hexActive] {
        if (HexView *hex = hexActive())
            hex->copy();
        else if (EditorView *view = currentView())
            view->copy();
    });
    connect(m_selectAllAction, &QAction::triggered, this, [this, hexActive] {
        if (HexView *hex = hexActive())
            hex->selectAll();
        else if (EditorView *view = currentView())
            view->selectAll();
    });
}

void MainWindow::createMenus()
{
    QMenu *file = menuBar()->addMenu(tr("&File"));
    file->addActions({m_newAction, m_openAction});
    QAction *openAddress = file->addAction(tr("Open A&ddress..."), this, &MainWindow::openAddress);
    openAddress->setObjectName(QStringLiteral("openAddress"));
    openAddress->setIcon(themedIcon(QStringLiteral("network-server"), palette()));
    openAddress->setToolTip(tr("Opens a file on the web (http, https: its source, read-only) or on a server (ftp, ftps, sftp: "
                               "saving uploads it)"));
    file->addActions({m_saveAction, m_saveAsAction});
    m_saveAllAction = file->addAction(tr("Sa&ve All"), this, [this] { saveAll(); });
    m_saveAllAction->setObjectName(QStringLiteral("saveAll"));
    m_saveAllAction->setToolTip(tr("Saves all modified documents that have a file"));
    file->addSeparator();
    file->addActions({m_printAction, m_printPreviewAction, m_exportPdfAction, m_exportHtmlAction});
    file->addSeparator();
    file->addActions({m_importBinaryTextAction, m_exportBinaryTextAction});
    file->addSeparator();
    m_compareWithMenu = file->addMenu(tr("Co&mpare With"));
    m_compareWithMenu->setObjectName(QStringLiteral("compareWithMenu"));
    connect(m_compareWithMenu, &QMenu::aboutToShow, this, [this] { fillCompareWithMenu(m_compareWithMenu, m_tabs->currentIndex()); });
    QAction *compareFoldersAction = file->addAction(tr("Compare &Folders..."));
    compareFoldersAction->setObjectName(QStringLiteral("compareFolders"));
    compareFoldersAction->setToolTip(tr("Compares two folders: which files differ or exist on one side only"));
    connect(compareFoldersAction, &QAction::triggered, this, [this] {
        showFolderCompare(true);
        m_folderCompare->focusFolders();
    });
    m_recentMenu = file->addMenu(tr("&Recent Files"));
    m_recentMenu->setObjectName(QStringLiteral("recentFilesMenu"));
    connect(m_recentMenu, &QMenu::aboutToShow, this, &MainWindow::fillRecentMenu);
    m_reopenClosedAction = file->addAction(tr("Reopen Closed &Tab"), this, &MainWindow::reopenClosedTab);
    m_reopenClosedAction->setObjectName(QStringLiteral("reopenClosedTab"));
    m_reopenClosedAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_T));
    m_reopenClosedAction->setEnabled(false);
    file->addSeparator();
    file->addAction(m_closeAction);
    file->addAction(m_closeAllAction);
    file->addSeparator();
    file->addAction(m_exitAction);

    QMenu *edit = menuBar()->addMenu(tr("&Edit"));
    edit->addActions({m_undoAction, m_redoAction});
    edit->addSeparator();
    edit->addActions({m_cutAction, m_copyAction, m_pasteAction, m_pasteHistoryAction});
    edit->addSeparator();
    edit->addAction(m_selectAllAction);
    // Date and time at the cursor: ISO 8601 and the language's short and long forms.
    QMenu *dateMenu = edit->addMenu(tr("Insert Date and &Time"));
    dateMenu->setObjectName(QStringLiteral("insertDateMenu"));
    const auto addDate = [this, dateMenu](const char *id, const QString &text, const std::function<QString()> &format) {
        QAction *item = dateMenu->addAction(text, this, [this, format] {
            if (EditorView *view = currentView(); view && !view->document()->isReadOnly())
                view->pasteText(format());
        });
        item->setObjectName(QLatin1String(id));
    };
    addDate("insertDateIso", tr("&ISO 8601 (2026-12-31 14:30)"),
            [] { return QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm")); });
    addDate("insertDateShort", tr("&Short"), [] { return QLocale().toString(QDateTime::currentDateTime(), QLocale::ShortFormat); });
    addDate("insertDateLong", tr("&Long"), [] { return QLocale().toString(QDateTime::currentDateTime(), QLocale::LongFormat); });
    addDate("insertDateOnly", tr("&Date Only (2026-12-31)"),
            [] { return QDate::currentDate().toString(Qt::ISODate); });
    // Delete, Begin/End Select, case and comments; also in the context menu.
    m_deleteAction = edit->addAction(tr("&Delete"), this, [this] {
        if (EditorView *view = currentView())
            view->deleteSelection();
    });
    m_deleteAction->setObjectName(QStringLiteral("delete"));
    m_beginEndSelectAction = edit->addAction(tr("&Begin/End Select"), this, [this] {
        if (EditorView *view = currentView()) {
            view->beginEndSelect();
            updateActions();
        }
    });
    m_beginEndSelectAction->setObjectName(QStringLiteral("beginEndSelect"));
    m_beginEndSelectAction->setCheckable(true);
    m_beginEndSelectAction->setToolTip(tr("The first time remembers the cursor, the second time selects from there to the cursor"));
    m_beginEndColumnAction = edit->addAction(tr("Begin/End Select in Colu&mn Mode"), this, [this] {
        if (EditorView *view = currentView()) {
            view->beginEndSelect(true);
            updateActions();
        }
    });
    m_beginEndColumnAction->setObjectName(QStringLiteral("beginEndSelectColumn"));
    m_beginEndColumnAction->setCheckable(true);
    m_beginEndColumnAction->setShortcut(QKeySequence(Qt::ALT | Qt::SHIFT | Qt::Key_B));
    m_beginEndColumnAction->setToolTip(tr("Like Begin/End Select, but selects the column between the two positions (several cursors)"));
    QMenu *caseMenu = edit->addMenu(tr("Convert C&ase"));
    caseMenu->setObjectName(QStringLiteral("caseMenu"));
    const auto convertSelection = [this](EditorView::TextCase to) {
        EditorView *view = currentView();
        if (view && view->hasSelection() && !view->document()->isReadOnly() && !view->convertCase(to))
            statusBar()->showMessage(tr("The selection contains bytes that are not valid text in this encoding; it was left unchanged."), 6000);
    };
    m_upperCaseAction = caseMenu->addAction(tr("&UPPERCASE"), this, [convertSelection] { convertSelection(EditorView::TextCase::Upper); });
    m_upperCaseAction->setObjectName(QStringLiteral("upperCase"));
    m_upperCaseAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_U));
    m_lowerCaseAction = caseMenu->addAction(tr("&lowercase"), this, [convertSelection] { convertSelection(EditorView::TextCase::Lower); });
    m_lowerCaseAction->setObjectName(QStringLiteral("lowerCase"));
    m_lowerCaseAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_U));
    m_titleCaseAction = caseMenu->addAction(tr("&Title Case"), this, [convertSelection] { convertSelection(EditorView::TextCase::Title); });
    m_titleCaseAction->setObjectName(QStringLiteral("titleCase"));
    m_invertCaseAction = caseMenu->addAction(tr("&iNVERT cASE"), this, [convertSelection] { convertSelection(EditorView::TextCase::Invert); });
    m_invertCaseAction->setObjectName(QStringLiteral("invertCase"));
    // Comments with the markers of the document's format. Only the toggle has a default key
    // (Notepad++'s Ctrl+Q; Ctrl+/ on Linux and macOS, where Ctrl+Q quits): Notepad++'s Ctrl+K and
    // Ctrl+Shift+Q are Markdown's Link and Quote (tst_shortcuts checks for such clashes).
    m_commentMenu = edit->addMenu(tr("Co&mment"));
    m_commentMenu->setObjectName(QStringLiteral("commentMenu"));
    const auto addComment = [this](const char *id, const QString &text, const QKeySequence &key, CommentAction action) {
        QAction *item = m_commentMenu->addAction(text, this, [this, action] {
            if (EditorView *view = currentView(); view && !view->comment(action) && !view->commentSyntax())
                statusBar()->showMessage(tr("This format has no comments."), 5000);
        });
        item->setObjectName(QLatin1String(id));
        item->setShortcut(key);
    };
#ifdef Q_OS_WIN
    const QKeySequence toggleKey(Qt::CTRL | Qt::Key_Q);
#else
    const QKeySequence toggleKey(Qt::CTRL | Qt::Key_Slash);
#endif
    addComment("toggleComment", tr("&Toggle Line Comment"), toggleKey, CommentAction::Toggle);
    addComment("addComment", tr("&Comment Lines"), {}, CommentAction::Add);
    addComment("removeComment", tr("&Uncomment Lines"), {}, CommentAction::Remove);
    m_commentMenu->addSeparator();
    addComment("blockComment", tr("&Block Comment"), {}, CommentAction::Block);
    addComment("removeBlockComment", tr("&Remove Block Comment"), {}, CommentAction::RemoveBlock);
    // Line operations, keys as in Notepad++ (Ctrl+D is "next occurrence").
    m_lineMenu = edit->addMenu(tr("&Line Operations"));
    m_lineMenu->setObjectName(QStringLiteral("lineMenu"));
    const auto addLineAction = [this](const char *id, const QString &text, const QKeySequence &key,
                                      const std::function<bool(EditorView *)> &run) {
        QAction *item = m_lineMenu->addAction(text, this, [this, run] {
            if (EditorView *view = currentView(); view && !view->document()->isReadOnly())
                run(view);
        });
        item->setObjectName(QLatin1String(id));
        item->setShortcut(key);
    };
    const auto lineAction = [](LineAction action) { return [action](EditorView *view) { return view->lineOperation(action); }; };
    addLineAction("duplicateLines", tr("&Duplicate Lines"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_D),
                  lineAction(LineAction::Duplicate));
    addLineAction("moveLinesUp", tr("Move Lines &Up"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Up),
                  lineAction(LineAction::MoveUp));
    addLineAction("moveLinesDown", tr("Move Lines Do&wn"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Down),
                  lineAction(LineAction::MoveDown));
    addLineAction("joinLines", tr("&Join Lines"), QKeySequence(Qt::CTRL | Qt::Key_J), lineAction(LineAction::Join));
    addLineAction("deleteLines", tr("De&lete Lines"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_K),
                  [](EditorView *view) { return view->deleteLines(); });
    m_lineMenu->addSeparator();
    addLineAction("sortLinesAscending", tr("Sort Lines &Ascending"), {},
                  [](EditorView *view) { return view->sortSelectedLines(false); });
    addLineAction("sortLinesDescending", tr("Sort Lines D&escending"), {},
                  [](EditorView *view) { return view->sortSelectedLines(true); });
    addLineAction("removeDuplicateLines", tr("&Remove Duplicate Lines"), {}, lineAction(LineAction::RemoveDuplicates));
    addLineAction("reverseLines", tr("Re&verse Lines"), {}, lineAction(LineAction::Reverse));
    m_lineMenu->addSeparator();
    addLineAction("indentLines", tr("&Indent Lines (Tab)"), {}, [](EditorView *view) { return view->indentLines(false); });
    addLineAction("outdentLines", tr("&Outdent Lines (Shift+Tab)"), {}, [](EditorView *view) { return view->indentLines(true); });
    m_lineMenu->addSeparator();
    addLineAction("trimTrailingSpace", tr("&Trim Trailing Space"), {}, lineAction(LineAction::TrimTrailing));
    // Tabs and spaces, with the view's tab width; the whole document without a selection.
    m_blankMenu = edit->addMenu(tr("&Blank Operations"));
    m_blankMenu->setObjectName(QStringLiteral("blankMenu"));
    const auto addTabAction = [this](const char *id, const QString &text, TabConversion conversion) {
        QAction *item = m_blankMenu->addAction(text, this, [this, conversion] {
            if (EditorView *view = currentView(); view && !view->document()->isReadOnly())
                view->convertTabs(conversion);
        });
        item->setObjectName(QLatin1String(id));
    };
    addTabAction("leadingTabsToSpaces", tr("&Leading Tabs to Spaces"), TabConversion::LeadingTabsToSpaces);
    addTabAction("allTabsToSpaces", tr("&All Tabs to Spaces"), TabConversion::AllTabsToSpaces);
    addTabAction("leadingSpacesToTabs", tr("Leading &Spaces to Tabs"), TabConversion::LeadingSpacesToTabs);
    // Line endings: converts every line break; also behind the status bar field.
    m_lineEndingMenu = edit->addMenu(tr("Line &Endings"));
    m_lineEndingMenu->setObjectName(QStringLiteral("lineEndingMenu"));
    auto *endings = new QActionGroup(m_lineEndingMenu);
    const auto addEnding = [this, endings](const char *id, const QString &text, Document::LineEnding ending) {
        QAction *item = m_lineEndingMenu->addAction(text, this, [this, ending] { convertLineEndings(ending); });
        item->setObjectName(QLatin1String(id));
        item->setCheckable(true);
        item->setData(int(ending));
        endings->addAction(item);
    };
    addEnding("lineEndingsCrlf", tr("&Windows (CR LF)"), Document::LineEnding::CRLF);
    addEnding("lineEndingsLf", tr("&Unix (LF)"), Document::LineEnding::LF);
    addEnding("lineEndingsCr", tr("&Macintosh (CR)"), Document::LineEnding::CR);
    connect(edit, &QMenu::aboutToShow, this, &MainWindow::updateActions);
    edit->addSeparator();
    m_markActions = new MarkActions([this] { return currentView(); }, this);
    connect(m_markActions, &MarkActions::message, this, [this](const QString &text) { statusBar()->showMessage(text, 5000); });
    edit->addMenu(m_markActions->highlightMenu());
    m_noteActions = new NoteActions([this] { return currentView(); }, [this] { return currentPage(); }, m_notesStore, this);
    connect(m_noteActions, &NoteActions::message, this, [this](const QString &text) { statusBar()->showMessage(text, 5000); });
    edit->addMenu(m_noteActions->menu());
    m_markerActions = new MarkerActions([this] { return currentView(); }, m_markerStore, this);
    m_markerActions->setColor(QColor::fromString(m_settings->values().markerColor));
    connect(m_markerActions, &MarkerActions::message, this, [this](const QString &text) { statusBar()->showMessage(text, 5000); });
    connect(m_markerActions, &MarkerActions::colorChanged, this, [this](const QColor &color) {
        AppSettingsValues values = m_settings->values();
        values.markerColor = ColorButton::colorName(color);
        m_settings->setValues(values);
    });
    edit->addMenu(m_markerActions->menu());
    edit->addSeparator();
    edit->addActions({m_characterAction, m_clipboardAction});
    edit->addSeparator();
    // JSON and XML: indent the text, or put it on one line. Only white space changes.
    m_applyFormattingAction = edit->addAction(tr("Apply &Formatting"), this, [this] { reformatDocument(true); });
    m_applyFormattingAction->setObjectName(QStringLiteral("applyFormatting"));
    m_applyFormattingAction->setToolTip(tr("Indents the JSON or XML text itself (not only the display); can be undone"));
    m_removeWhitespaceAction = edit->addAction(tr("Remove &White Space"), this, [this] { reformatDocument(false); });
    m_removeWhitespaceAction->setObjectName(QStringLiteral("removeWhitespace"));
    m_removeWhitespaceAction->setToolTip(tr("Puts the JSON or XML text on one line; strings and values stay as they are"));
    // JSON, YAML, INI: the keys in order, on all levels; only the order changes.
    m_sortKeysAscending = edit->addAction(tr("Sort &Keys A-Z"), this, [this] { sortKeys(false); });
    m_sortKeysAscending->setObjectName(QStringLiteral("sortKeysAscending"));
    m_sortKeysAscending->setProperty("wplusSymbol", QStringLiteral("AZ"));
    m_sortKeysDescending = edit->addAction(tr("Sort Keys Z-&A"), this, [this] { sortKeys(true); });
    m_sortKeysDescending->setObjectName(QStringLiteral("sortKeysDescending"));
    m_sortKeysDescending->setProperty("wplusSymbol", QStringLiteral("ZA"));
    for (QAction *action : {m_sortKeysAscending, m_sortKeysDescending})
        action->setToolTip(tr("Sorts the keys of JSON objects, YAML mappings and INI sections, in the selection or in the "
                              "whole document; only the order changes, comments above a key move with it"));
    connect(edit, &QMenu::aboutToShow, this, [this] {
        const EditorView *view = currentView();
        const bool editable = view && view->format() && !view->document()->isReadOnly();
        const bool can = editable && Reformat::supports(view->format()->formatId());
        m_applyFormattingAction->setEnabled(can);
        m_removeWhitespaceAction->setEnabled(can && Reformat::supportsCompact(view->format()->formatId()));
        const bool sortable = editable && KeySort::supports(view->format()->formatId());
        m_sortKeysAscending->setEnabled(sortable);
        m_sortKeysDescending->setEnabled(sortable);
    });
    edit->addSeparator();
    // Arithmetic and bit operations on bytes in the hex view.
    m_byteOperationsAction = edit->addAction(tr("&Byte Operations..."), this, [this] { showByteOperations(); });
    m_byteOperationsAction->setObjectName(QStringLiteral("byteOperations"));
    m_byteOperationsAction->setToolTip(tr("XOR, add, shift, swap byte order, fill or insert bytes in the hex view; on the "
                                          "selection or the whole file"));
    m_autoSignAction = makeToggle(QStringLiteral("toggleAutoSign"), tr("Auto-Si&gn"), &EditorSettings::autoSign);
    m_autoSignAction->setToolTip(tr("Auto-Sign: close brackets and quotes, indent and add commas while typing"));
    edit->addAction(m_autoSignAction);
    edit->addAction(m_readOnlyAction);
    // Spelling on and off (Preferences > Spelling has the languages); F7 as in office programs.
    m_spellingAction = edit->addAction(tr("Check &Spelling"));
    m_spellingAction->setObjectName(QStringLiteral("toggleSpelling"));
    m_spellingAction->setCheckable(true);
    m_spellingAction->setChecked(m_settings->values().spellEnabled);
    m_spellingAction->setShortcut(QKeySequence(Qt::Key_F7));
    m_spellingAction->setToolTip(tr("Check spelling while typing (F7); languages in Preferences > Spelling"));
    m_spellingAction->setIcon(QIcon::hasThemeIcon(QStringLiteral("tools-check-spelling"))
                                  ? themedIcon(QStringLiteral("tools-check-spelling"), palette())
                                  : FormatToolBar::symbolIcon(QStringLiteral("spelling"), palette().color(QPalette::WindowText)));
    connect(m_spellingAction, &QAction::toggled, this, [this](bool on) {
        AppSettingsValues values = m_settings->values();
        if (values.spellEnabled == on)
            return;
        values.spellEnabled = on;
        m_settings->setValues(values);
    });
    // The selection as text in the first spelling language, by keyboard; other
    // languages in the context menu's "Check Spelling In".
    m_checkSelectionAction = edit->addAction(tr("Check Spelling of the Se&lection"), this, &MainWindow::checkSelectionSpelling);
    m_checkSelectionAction->setObjectName(QStringLiteral("checkSelectionSpelling"));
    m_checkSelectionAction->setShortcut(QKeySequence(Qt::SHIFT | Qt::Key_F7));
    m_checkSelectionAction->setToolTip(tr("Checks the selected text in the first spelling language, also words the format normally skips"));

    QMenu *search = menuBar()->addMenu(tr("&Search"));
    search->addAction(m_findAction);
    search->addActions({m_findNextAction, m_findPreviousAction});
    // The selection (or the word at the cursor) searched at once, as in Notepad++.
    QAction *findSelectedNext = search->addAction(tr("Find Selected &Text Next"), this, [this] { m_search->findSelected(true); });
    findSelectedNext->setObjectName(QStringLiteral("findSelectedNext"));
    findSelectedNext->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_F3));
    QAction *findSelectedPrevious =
        search->addAction(tr("Find Selected Text Pre&vious"), this, [this] { m_search->findSelected(false); });
    findSelectedPrevious->setObjectName(QStringLiteral("findSelectedPrevious"));
    findSelectedPrevious->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F3));
    search->addAction(m_replaceAction);
    search->addSeparator();
    search->addAction(m_findInFilesAction);
    m_searchInternetAction = search->addAction(tr("Search on the &Internet"), this, &MainWindow::searchOnTheInternet);
    m_searchInternetAction->setObjectName(QStringLiteral("searchInternet"));
    search->addSeparator();
    search->addMenu(m_markActions->bookmarkMenu());
    // Numbers and structure paths in binary files.
    m_valueSearchAction = search->addAction(tr("Find &Values / Structure Path..."), this, [this] { showValueSearch(); });
    m_valueSearchAction->setObjectName(QStringLiteral("findValues"));
    m_valueSearchAction->setToolTip(tr("Finds numbers in the bytes (integers, floats, ranges) or parts of a binary file by "
                                       "XPath/JSONPath"));
    m_yaraAction = search->addAction(tr("&YARA Rules..."), this, [this] { showYaraPanel(); });
    m_yaraAction->setObjectName(QStringLiteral("yaraRules"));
    m_yaraAction->setToolTip(tr("Runs YARA rules over the document and lists the matches"));
    search->addSeparator();
    m_goToAction = search->addAction(tr("&Go To..."));
    m_goToAction->setObjectName(QStringLiteral("goTo"));
    m_goToAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_G));
    connect(m_goToAction, &QAction::triggered, this, [this] { goTo(); });
    const auto addBracketAction = [this, search](const char *id, const QString &text, const QKeySequence &key, bool select) {
        QAction *item = search->addAction(text, this, [this, select] {
            if (EditorView *view = currentView(); view && !view->goToMatchingBracket(select))
                statusBar()->showMessage(tr("There is no bracket with a match at the cursor."), 4000);
        });
        item->setObjectName(QLatin1String(id));
        item->setShortcut(key);
    };
    addBracketAction("goToMatchingBracket", tr("Go To &Matching Bracket"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_B), false);
    addBracketAction("selectToMatchingBracket", tr("Select to Matching Brac&ket"), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_B), true);
    // The jump history. Alt+Left/Right is "copy to the left/right" in compare tabs;
    // only one of them is ever enabled, so the keys do not clash.
    m_backAction = search->addAction(tr("Navigate &Back"), this, [this] { navigateJump(false); });
    m_backAction->setObjectName(QStringLiteral("navigateBack"));
    m_backAction->setShortcut(QKeySequence(Qt::ALT | Qt::Key_Left));
    m_backAction->setEnabled(false);
    m_forwardAction = search->addAction(tr("Navigate &Forward"), this, [this] { navigateJump(true); });
    m_forwardAction->setObjectName(QStringLiteral("navigateForward"));
    m_forwardAction->setShortcut(QKeySequence(Qt::ALT | Qt::Key_Right));
    m_forwardAction->setEnabled(false);
    qApp->installEventFilter(this); // the mouse's back and forward buttons
    // Ctrl+Click does the same with the mouse.
    QAction *definition = search->addAction(tr("Go To &Definition"));
    definition->setObjectName(QStringLiteral("goToDefinition"));
    definition->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_F12)); // F12 is the BadWord filter's (2026-11-17)
    connect(definition, &QAction::triggered, this, [this] {
        if (EditorView *view = currentView())
            view->goToDefinition(view->caretPosition());
    });
    search->addSeparator();
    QAction *showResults = m_searchResults->toggleViewAction();
    showResults->setText(tr("Search &Results"));
    showResults->setObjectName(QStringLiteral("showSearchResults"));
    search->addAction(showResults);

    // View: quick access to the most used view settings. Everything here is
    // also in the preferences, often with more detail. Kept short (it has to fit on a screen,
    // user 2026-12-08): the panels in "Tool Windows", the editor's parts in "Show", the hex
    // view's names and structures in their own sub-menu.
    QMenu *viewMenu = menuBar()->addMenu(tr("&View"));
    m_viewMenu = viewMenu;
    // Every command by name.
    QAction *palette = viewMenu->addAction(tr("Command &Palette..."), this, &MainWindow::showCommandPalette);
    palette->setObjectName(QStringLiteral("commandPalette"));
    palette->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_P));
    viewMenu->addSeparator();
    // Every panel (dock or tab below the editor) switched on and off in one place.
    QMenu *view = viewMenu->addMenu(tr("Tool &Windows"));
    view->setObjectName(QStringLiteral("toolWindowsMenu"));
    m_toolWindowsMenu = view;
    // The structure of the document as a side panel.
    m_outlineAction = view->addAction(tr("&Outline"));
    m_outlineAction->setObjectName(QStringLiteral("outline"));
    m_outlineAction->setCheckable(true);
    connect(m_outlineAction, &QAction::toggled, this, &MainWindow::showOutlinePanel);
    // A folder's files as a side panel: off by default, nothing made until switched on.
    m_folderAction = view->addAction(tr("&Folder Tree"));
    m_folderAction->setObjectName(QStringLiteral("folderTree"));
    m_folderAction->setCheckable(true);
    connect(m_folderAction, &QAction::toggled, this, &MainWindow::showFolderPanel);
    // Two folders compared: a dock at the bottom, nothing made until used.
    m_folderCompareAction = view->addAction(tr("Folder &Comparison"));
    m_folderCompareAction->setObjectName(QStringLiteral("folderComparison"));
    m_folderCompareAction->setCheckable(true);
    connect(m_folderCompareAction, &QAction::toggled, this, &MainWindow::showFolderCompare);
    view->addSeparator();
    // Lists of the document's problems: off by default, also on the toolbar.
    const auto addIssuesAction = [&](IssuesPanel::Kind kind, const char *id, const QString &text, const QString &symbol,
                                     const QString &tip) {
        QAction *action = view->addAction(text);
        action->setObjectName(QLatin1String(id));
        action->setCheckable(true);
        action->setToolTip(tip);
        action->setIcon(FormatToolBar::symbolIcon(symbol, this->palette().color(QPalette::WindowText)));
        connect(action, &QAction::toggled, this, [this, kind](bool on) { showIssuesPanel(int(kind), on); });
        m_issuesActions[int(kind)] = action;
    };
    addIssuesAction(IssuesPanel::Kind::Spelling, "spellingIssues", tr("Spelling and Grammar &Errors"),
                    QStringLiteral("spellingIssues"), tr("Shows the spelling and grammar mistakes of the document as a list"));
    addIssuesAction(IssuesPanel::Kind::Syntax, "syntaxIssues", tr("S&yntax Errors"), QStringLiteral("syntaxIssues"),
                    tr("Shows the syntax errors and warnings of the document as a list"));
    view->addSeparator();
    view->addAction(m_logFilterAction);
    view->addAction(m_logStatisticsAction);
    view->addSeparator();
    // The hex view's panels: the values at the caret first, then the binary tools.
    m_inspectorAction = view->addAction(tr("Data &Inspector"));
    m_inspectorAction->setObjectName(QStringLiteral("toggleInspector"));
    m_inspectorAction->setCheckable(true);
    m_inspectorAction->setChecked(m_settings->values().showInspector);
    connect(m_inspectorAction, &QAction::toggled, this, [this](bool on) {
        if (m_settings->values().showInspector != on) { // remembered (Preferences > Hex View)
            AppSettingsValues values = m_settings->values();
            values.showInspector = on;
            m_settings->setValues(values);
        }
        updateInspector();
    });
    // The readable strings of a binary file.
    m_stringsAction = view->addAction(tr("&Strings"));
    m_stringsAction->setObjectName(QStringLiteral("stringsPanel"));
    m_stringsAction->setCheckable(true);
    m_stringsAction->setToolTip(tr("Lists the readable texts (ASCII, UTF-16) of the document, like the strings program"));
    connect(m_stringsAction, &QAction::toggled, this, &MainWindow::showStringsPanel);
    // x86/x64 instructions with our own decoder.
    m_disassemblyAction = view->addAction(tr("&Disassembly"));
    m_disassemblyAction->setObjectName(QStringLiteral("disassemblyPanel"));
    m_disassemblyAction->setCheckable(true);
    m_disassemblyAction->setToolTip(tr("Shows the x86/x64 instructions at the caret of the hex view; Enter follows jumps and calls"));
    connect(m_disassemblyAction, &QAction::toggled, this, [this](bool show) { showDisassemblyPanel(show); });
    // The bytes changed against the file on disk, IDA .dif and IPS.
    m_histogramAction = view->addAction(tr("&Histogram"));
    m_histogramAction->setObjectName(QStringLiteral("histogramPanel"));
    m_histogramAction->setCheckable(true);
    m_histogramAction->setToolTip(tr("How often each byte value occurs in the document or the selection, with the entropy"));
    connect(m_histogramAction, &QAction::toggled, this, &MainWindow::showHistogramPanel);
    m_patchAction = view->addAction(tr("&Patches"));
    m_patchAction->setObjectName(QStringLiteral("patchesPanel"));
    m_patchAction->setCheckable(true);
    m_patchAction->setToolTip(tr("Lists the bytes that differ from the file on disk; exports and imports patch files (IDA .dif, IPS)"));
    connect(m_patchAction, &QAction::toggled, this, &MainWindow::showPatchesPanel);
    // The panels of other menus (Edit, Tools) here too: the same actions.
    view->addSeparator();
    view->addAction(m_characterAction);
    view->addAction(m_clipboardAction);
    m_toolWindowsCalculatorAnchor = view->addSeparator(); // the calculator (made with the Tools menu) goes above
    // Plugins' panels (PluginHost::addViewAction) come here, after w+'s own.
    m_pluginViewAnchor = view->addSeparator();
    view = viewMenu;
    view->addSeparator();

    // Names of functions and data from IDA or Ghidra as labels in the hex view,
    // C structures and 010 Editor templates over the bytes.
    QMenu *labelsMenu = view->addMenu(tr("&Labels and Structures"));
    labelsMenu->setObjectName(QStringLiteral("labelsMenu"));
    QAction *loadLabels = labelsMenu->addAction(tr("Load &Labels (IDA, Ghidra)..."));
    loadLabels->setObjectName(QStringLiteral("loadLabels"));
    loadLabels->setToolTip(tr("Shows the names from a .map, .lst or symbol table export at their bytes in the hex view"));
    connect(loadLabels, &QAction::triggered, this, [this] {
        const DocumentPage *page = currentPage();
        if (!page)
            return;
        const QString path = QFileDialog::getOpenFileName(
            this, tr("Load Labels"), QFileInfo(page->editor()->document()->filePath()).absolutePath(),
            tr("Symbol files (*.map *.lst *.csv *.txt *.sym);;All files (*)"));
        if (path.isEmpty())
            return;
        QString message;
        if (!this->loadLabels(path, &message))
            QMessageBox::warning(this, tr("Load Labels"), message);
        else
            statusBar()->showMessage(message, 8000);
    });
    QAction *clearLabels = labelsMenu->addAction(tr("Remove Labels"));
    clearLabels->setObjectName(QStringLiteral("clearLabels"));
    connect(clearLabels, &QAction::triggered, this, [this] {
        if (DocumentPage *page = currentPage())
            page->setLabels({});
        syncDisassemblyPanel();
    });
    labelsMenu->addSeparator();
    QAction *applyStructure = labelsMenu->addAction(tr("Apply S&tructure / Template..."));
    applyStructure->setObjectName(QStringLiteral("applyStructure"));
    applyStructure->setToolTip(tr("Shows the bytes as C structures or an 010 Editor template (.bt), from the caret or the start"));
    connect(applyStructure, &QAction::triggered, this, [this] {
        if (DocumentPage *page = currentPage())
            showStructureDialog(page, page->editor()->caretPosition());
    });
    QAction *removeStructures = labelsMenu->addAction(tr("Remove Structures"));
    removeStructures->setObjectName(QStringLiteral("removeStructures"));
    connect(removeStructures, &QAction::triggered, this, [this] {
        if (DocumentPage *page = currentPage())
            this->removeStructures(page);
    });
    view->addAction(m_followAction);
    view->addSeparator();

    // Rendered Markdown, CSV columns, formatted JSON/XML, or the raw text: a view mode of its own
    // (it changes far more than line breaks), switched quickly with Ctrl+Shift+M.
    QAction *formatted = makeToggle(QStringLiteral("toggleAutoFormat"), tr("&Formatted View"), &EditorSettings::autoFormat);
    formatted->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_M));
    formatted->setToolTip(tr("Markdown rendered, CSV in columns, long JSON and XML lines indented. "
                             "Off: the text exactly as it is in the file"));
    view->addAction(formatted);

    QMenu *wrap = view->addMenu(tr("&Word Wrap"));
    m_wrapGroup = new QActionGroup(this);
    const std::tuple<WrapMode, QString, const char *> wrapModes[] = {
        {WrapMode::Off, tr("&Off"), "wrapOff"},
        {WrapMode::WindowWidth, tr("At the &Window Width"), "wrapWindowWidth"},
        {WrapMode::PageWidth, tr("At the &Page Width"), "wrapPageWidth"}};
    for (const auto &[mode, title, id] : wrapModes) {
        QAction *action = wrap->addAction(title);
        action->setObjectName(QLatin1String(id));
        action->setCheckable(true);
        action->setData(int(mode));
        m_wrapGroup->addAction(action);
    }
    connect(m_wrapGroup, &QActionGroup::triggered, this, [this](QAction *action) {
        const WrapMode mode = WrapMode(action->data().toInt());
        changeEditorSetting(QStringLiteral("wrapMode"), [mode](EditorSettings &e) { e.wrapMode = mode; },
                            AppSettings::wrapModeKey(mode));
    });

    // Folding, with the shortcuts of Notepad++.
    QMenu *folding = view->addMenu(tr("&Folding"));
    folding->setObjectName(QStringLiteral("foldingMenu"));
    const auto addFoldAction = [this, folding](const char *name, const QString &text, const QKeySequence &key,
                                               std::function<void(EditorView *)> run) {
        QAction *action = folding->addAction(text);
        action->setObjectName(QLatin1String(name));
        action->setShortcut(key);
        connect(action, &QAction::triggered, this, [this, run] {
            if (EditorView *view = currentView())
                run(view);
        });
    };
    addFoldAction("foldCurrent", tr("&Fold Current Level"), QKeySequence(tr("Ctrl+Alt+F")),
                  [](EditorView *view) { view->foldAt(view->caretLine()); });
    addFoldAction("unfoldCurrent", tr("&Unfold Current Level"), QKeySequence(tr("Ctrl+Alt+Shift+F")),
                  [](EditorView *view) { view->unfoldAt(view->caretLine()); });
    folding->addSeparator();
    addFoldAction("foldAll", tr("Fold &All"), QKeySequence(tr("Alt+0")), [](EditorView *view) { view->foldAll(); });
    addFoldAction("unfoldAll", tr("U&nfold All"), QKeySequence(tr("Alt+Shift+0")),
                  [](EditorView *view) { view->unfoldAll(); });

    QMenu *invisible = view->addMenu(tr("&Invisible Characters"));
    invisible->addAction(makeToggle(QStringLiteral("toggleWhitespace"), tr("Show &Spaces and Tabs"),
                                    &EditorSettings::showWhitespace, QStringLiteral("view-whitespace")));
    invisible->addAction(makeToggle(QStringLiteral("toggleLineEndings"), tr("Show &Line Endings"),
                                    &EditorSettings::showLineEndings, QStringLiteral("view-line-endings")));
    invisible->addAction(makeToggle(QStringLiteral("toggleControlCharacters"), tr("Show &Control Characters"),
                                    &EditorSettings::showControlCharacters));
    invisible->addSeparator();
    m_showAllCharactersAction = invisible->addAction(tr("Show &All Characters"));
    m_showAllCharactersAction->setCheckable(true);
    connect(m_showAllCharactersAction, &QAction::toggled, this, [this](bool on) {
        AppSettingsValues values = m_settings->values();
        values.editor.showWhitespace = values.editor.showLineEndings = values.editor.showControlCharacters = on;
        m_settings->setValues(values);
    });

    // The editor's parts and hints.
    QMenu *show = view->addMenu(tr("&Show"));
    show->setObjectName(QStringLiteral("showMenu"));
    show->addAction(makeToggle(QStringLiteral("toggleLineNumbers"), tr("Show Line &Numbers"),
                               &EditorSettings::showLineNumbers));
    show->addAction(makeToggle(QStringLiteral("toggleReadingLineNumbers"), tr("Line Numbers in the &Reading View"),
                               &EditorSettings::readingLineNumbers));
    show->addAction(makeToggle(QStringLiteral("togglePageGuide"), tr("Show Page &Guide"),
                               &EditorSettings::showPageGuide));
    show->addAction(makeToggle(QStringLiteral("toggleMinimap"), tr("Show &Minimap"), &EditorSettings::showMinimap));
    show->addAction(makeToggle(QStringLiteral("toggleNotesColumn"), tr("Show N&otes Column"), &EditorSettings::showNotes));
    show->addSeparator();
    show->addAction(makeToggle(QStringLiteral("toggleHints"), tr("Show Hints (&Unknown Variables ...)"),
                               &EditorSettings::showHints));
    show->addAction(makeToggle(QStringLiteral("toggleInlayHints"), tr("Show &Parameter Names"),
                               &EditorSettings::showInlayHints));

    view->addSeparator();
    m_viewModeGroup = new QActionGroup(this);
    const auto addMode = [&](DocumentPage::Mode mode, const QString &text, const QKeySequence &shortcut) {
        QAction *action = view->addAction(text);
        action->setObjectName(QStringLiteral("viewMode:") + DocumentPage::modeKey(mode));
        action->setCheckable(true);
        action->setShortcut(shortcut);
        m_viewModeGroup->addAction(action);
        connect(action, &QAction::triggered, this, [this, mode] {
            DocumentPage *page = currentPage();
            if (!page)
                return;
            // A text or hex view instead of the graphic one: one view mode of four.
            if (page->graphicShown()) {
                page->setGraphicMode(DocumentPage::Graphic::Off);
                page->setMode(mode);
                updateViewMode();
                return;
            }
            // The hex and reading shortcuts switch back and forth.
            page->setMode(mode != DocumentPage::Mode::Text && page->mode() == mode ? DocumentPage::Mode::Text : mode);
            updateViewMode();
        });
    };
    addMode(DocumentPage::Mode::Text, tr("&Text View"), {});
    addMode(DocumentPage::Mode::Reading, tr("&Reading View"), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_R));
    addMode(DocumentPage::Mode::Hex, tr("&Hex View"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_H));
    addMode(DocumentPage::Mode::Split, tr("Text and Hex &Side by Side"), {});
    // The graphic view: pictures and videos with LoupeMediaBox, loaded on first use.
    m_graphicActions = new GraphicActions(m_settings,
                                          {[this] { return currentPage(); }, [this] { return currentCompare(); },
                                           [this](const QString &text, int timeout) { statusBar()->showMessage(text, timeout); },
                                           [this] { showPreferences({PreferencesDialog::tr("View"), PreferencesDialog::tr("Graphic View")}); },
                                           [this] { return m_viewModeGroup->actions(); }},
                                          this);
    for (QAction *action : m_graphicActions->viewActions()) {
        m_viewModeGroup->addAction(action); // Text, Hex, side by side, Graphic, Graphic beside: one choice
        view->addAction(action);
    }
    view->addMenu(m_graphicActions->menu());
    m_splitEditorAction = view->addAction(tr("Split &Editor"));
    m_splitEditorAction->setObjectName(QStringLiteral("splitEditor"));
    m_splitEditorAction->setCheckable(true);
    connect(m_splitEditorAction, &QAction::triggered, this, &MainWindow::setSplitEditor);

    view->addSeparator();
    QMenu *zoom = view->addMenu(tr("&Zoom"));
    zoom->addActions({m_zoomInAction, m_zoomOutAction, m_zoomResetAction});
    m_fullScreenAction = view->addAction(tr("&Full Screen"));
    m_fullScreenAction->setObjectName(QStringLiteral("fullScreen"));
    m_fullScreenAction->setCheckable(true);
    m_fullScreenAction->setShortcut(QKeySequence(Qt::Key_F11));
    connect(m_fullScreenAction, &QAction::toggled, this, [this](bool on) {
        if (on == isFullScreen())
            return;
        if (on) {
            m_maximizedBeforeFullScreen = isMaximized();
            showFullScreen();
        } else if (m_maximizedBeforeFullScreen) {
            showMaximized();
        } else {
            showNormal();
        }
    });

    view->addSeparator();
    view->addAction(m_preferencesAction);
    // Settings profiles and restore points are a page of the preferences (user 2026-12-08).
    view->addAction(tr("&Keyboard Shortcuts..."), this, [this] {
        showPreferences({PreferencesDialog::tr("Keyboard Shortcuts")});
    })->setObjectName(QStringLiteral("keyboardShortcuts"));

    // Encoding: "interpret as" keeps the bytes and shows them differently;
    // "convert to" changes the bytes (one undoable step).
    // The format's commands (Markdown: bold, headings, lists, ...); hidden for other formats.
    m_formatMenu = menuBar()->addMenu(tr("F&ormat"));
    m_formatMenu->setObjectName(QStringLiteral("formatMenu"));

    m_encodingMenu = menuBar()->addMenu(tr("&Encoding"));
    m_encodingGroup = new QActionGroup(this);
    m_convertMenu = new QMenu(tr("&Convert To"), m_encodingMenu);
    const auto encodingLabel = [this](TextEncoding encoding) {
        switch (encoding.encoding) {
        case Encoding::Windows1252: return tr("%1 (Western European)").arg(encodingName(encoding));
        case Encoding::Iso8859_1: return tr("%1 (Latin-1)").arg(encodingName(encoding));
        case Encoding::Iso8859_15: return tr("%1 (Latin-9, with the euro sign)").arg(encodingName(encoding));
        case Encoding::Ibm850: return tr("%1 (DOS, Western European)").arg(encodingName(encoding));
        case Encoding::Ibm858: return tr("%1 (DOS, with the euro sign)").arg(encodingName(encoding));
        case Encoding::Ibm437: return tr("%1 (DOS, US)").arg(encodingName(encoding));
        case Encoding::Ebcdic273: return tr("%1 (IBM mainframe, German)").arg(encodingName(encoding));
        case Encoding::Ebcdic037: return tr("%1 (IBM mainframe, US/Canada)").arg(encodingName(encoding));
        case Encoding::Ebcdic1140: return tr("%1 (IBM mainframe, US with the euro sign)").arg(encodingName(encoding));
        case Encoding::Ebcdic500: return tr("%1 (IBM mainframe, international)").arg(encodingName(encoding));
        default: return encodingName(encoding);
        }
    };
    for (const TextEncoding &encoding : supportedEncodings()) {
        QAction *interpret = m_encodingMenu->addAction(encodingLabel(encoding));
        interpret->setCheckable(true);
        interpret->setData(encodingKey(encoding));
        interpret->setObjectName(QStringLiteral("interpret:") + encodingKey(encoding));
        m_encodingGroup->addAction(interpret);
        connect(interpret, &QAction::triggered, this, [this, encoding] { interpretAs(encoding); });

        QAction *convert = m_convertMenu->addAction(encodingLabel(encoding));
        convert->setObjectName(QStringLiteral("convert:") + encodingKey(encoding));
        connect(convert, &QAction::triggered, this, [this, encoding] { convertTo(encoding); });
    }
    m_encodingMenu->addSeparator();
    m_encodingMenu->addMenu(m_convertMenu);

    // Language: the format the document is treated as.
    m_languageMenu = menuBar()->addMenu(tr("&Language"));
    m_languageMenu->setObjectName(QStringLiteral("languageMenu"));
    connect(m_languageMenu, &QMenu::aboutToShow, this, &MainWindow::fillLanguageMenu);

    // Tools: filled by plugins (checksums, ...); hidden while empty.
    m_toolsMenu = menuBar()->addMenu(tr("&Tools"));
    m_toolsMenu->setObjectName(QStringLiteral("toolsMenu"));
    // The programmer's calculator; F8/Shift+F8 can be changed in Preferences > Shortcuts.
    m_calculatorAction = m_toolsMenu->addAction(tr("&Calculator"));
    m_calculatorAction->setObjectName(QStringLiteral("calculator"));
    m_calculatorAction->setCheckable(true);
    m_calculatorAction->setToolTip(tr("A programmer's calculator: C expressions, hex/decimal/binary, bits, values from the document"));
    connect(m_calculatorAction, &QAction::toggled, this, &MainWindow::showCalculator);
    m_toolWindowsMenu->insertAction(m_toolWindowsCalculatorAnchor, m_calculatorAction); // also View > Tool Windows
    QAction *toCalculator = m_toolsMenu->addAction(tr("Selection &to Calculator"), this, &MainWindow::selectionToCalculator);
    toCalculator->setObjectName(QStringLiteral("selectionToCalculator"));
    toCalculator->setShortcut(QKeySequence(Qt::Key_F8));
    toCalculator->setToolTip(tr("Puts the selected bytes' value (hex view) or the selected text (an expression) into the calculator"));
    QAction *calculateSelection = m_toolsMenu->addAction(tr("C&alculate Selection"), this, &MainWindow::calculateSelection);
    calculateSelection->setObjectName(QStringLiteral("calculateSelection"));
    calculateSelection->setShortcut(QKeySequence(Qt::SHIFT | Qt::Key_F8));
    calculateSelection->setToolTip(tr("Replaces the selected expression (e.g. 0x400 * 3) with its result"));
    m_toolsMenu->addSeparator();

    createMacroMenu();

    // Plugins add their entries above the separator (see PluginManager).
    m_pluginsMenu = menuBar()->addMenu(tr("&Plugins"));
    // API: REST requests the user defined, between Tools and Plugins.
    // One file per top-level entry in <data>/apis; the apis.json of the first version is split once.
    m_apiStore = std::make_unique<ApiStore>(m_settings->dataDirectory() + QStringLiteral("/apis"),
                                            m_settings->dataDirectory() + QStringLiteral("/apis.json"));
    // Secrets (tokens, passwords) in the keychain or an own encrypted vault.
    m_apiSecrets = new ApiSecrets(m_settings->dataDirectory() + QStringLiteral("/api-secrets.vault"), this);
    m_apiSecrets->setKind(ApiSecrets::kindOf(m_settings->values().apiSecretStorage));
    m_apiActions = new ApiActions(m_apiStore.get(), m_settings->dataDirectory() + QStringLiteral("/api-environments.json"),
                                  m_apiSecrets, menuBar(), m_pluginsMenu->menuAction(), this);
    connect(m_apiActions, &ApiActions::callFinished, this, &MainWindow::showApiCall);
    connect(m_apiActions, &ApiActions::statusMessage, this, [this](const QString &text) { statusBar()->showMessage(text, 8000); });
    m_apiActions->setCurrentCall([this] { return ApiCallController::of(currentPage()); });
    connect(m_apiActions, &ApiActions::historyOpenRequested, this,
            [this](const ApiCall &call) { openCallDocument(call, ApiRequest{}, true); });
    connect(m_apiActions, &ApiActions::historyCompareRequested, this, [this](const ApiCall &old, ApiCallController *current) {
        // The old answer next to the current one.
        auto *document = new Document;
        document->setUntitledName(tr("%1 (%2)").arg(old.apiName, QLocale().toString(old.time, QLocale::ShortFormat)));
        document->insert(0, old.responseText());
        document->breakUndoGroup();
        document->markUnmodified();
        document->setWriteProtected(true);
        EditorView *view = current->page()->editor();
        ComparePage *page = openCompare(document, true, document->displayName(), view->document(), false, view->document()->displayName());
        for (EditorView *side : {page->left(), page->right()}) {
            side->setProperty("wplusApi", old.apiId);
            side->setProperty(kFormatProperty, old.responseTextFormat());
            applyFormat(side);
        }
        addCallParts(page, current->page(), false, old);
        // Answers: compared formatted, so changed values stand out.
        page->takeFormats();
        if (page->canFormat())
            page->setFormatted(true);
    });
    connect(m_apiActions, &ApiActions::environmentChanged, this, &MainWindow::updateApiEnvironmentLabel);
    // Running a whole group: the results below the documents, like Find in Files.
    connect(m_apiActions, &ApiActions::groupRunStarted, this,
            [this](const QString &groupId, const QString &name, const QStringList &requests) {
                if (!m_apiRunPanel) {
                    m_apiRunPanel = new ApiRunPanel(this);
                    addDockWidget(Qt::BottomDockWidgetArea, m_apiRunPanel);
                    if (m_searchResults)
                        tabifyDockWidget(m_searchResults, m_apiRunPanel);
                    connect(m_apiRunPanel, &ApiRunPanel::openRequested, this,
                            [this](const ApiCall &call) { openCallDocument(call, ApiRequest{}, true); });
                    connect(m_apiRunPanel, &ApiRunPanel::stopRequested, m_apiActions, &ApiActions::stopGroupRun);
                }
                disconnect(m_apiRunPanel, &ApiRunPanel::runAgainRequested, nullptr, nullptr);
                connect(m_apiRunPanel, &ApiRunPanel::runAgainRequested, m_apiActions, [this, groupId] { m_apiActions->runGroup(groupId); });
                m_apiRunPanel->start(name, requests);
                m_apiRunPanel->show();
                m_apiRunPanel->raise();
            });
    connect(m_apiActions, &ApiActions::groupRunResult, this,
            [this](int index, bool ok, bool skipped, const QString &text, const std::optional<ApiCall> &call) {
                if (m_apiRunPanel)
                    m_apiRunPanel->addResult(index, ok, skipped, text, call);
            });
    connect(m_apiActions, &ApiActions::groupRunFinished, this, [this](bool stopped) {
        if (m_apiRunPanel)
            m_apiRunPanel->finish(stopped);
    });
    m_pluginsMenu->setObjectName(QStringLiteral("pluginsMenu"));
    m_pluginsMenuAnchor = m_pluginsMenu->addSeparator();
    QAction *manager = m_pluginsMenu->addAction(tr("Plugin &Manager..."), this,
                                                [this] { showPreferences({PreferencesDialog::tr("Plugins")}); });
    manager->setObjectName(QStringLiteral("pluginManager"));

    m_windowMenu = menuBar()->addMenu(tr("&Window"));
    m_windowMenu->setObjectName(QStringLiteral("windowMenu"));
    connect(m_windowMenu, &QMenu::aboutToShow, this, &MainWindow::fillWindowMenu);
    fillWindowMenu(); // the shortcuts work before the menu was opened
    m_compareActions = new CompareActions([this] { return currentCompare(); }, menuBar(), m_windowMenu->menuAction(), this);
    connect(m_compareActions, &CompareActions::message, this, [this](const QString &text) { statusBar()->showMessage(text, 5000); });
    m_git = new GitActions(this, menuBar(), m_windowMenu->menuAction()); // hidden until a document lies in a repository
    connect(m_git, &GitActions::message, this, [this](const QString &text) { statusBar()->showMessage(text, 8000); });

    QMenu *help = menuBar()->addMenu(tr("&Help"));
    QAction *manual = help->addAction(themedIcon(QStringLiteral("help-contents"), QWidget::palette()), tr("&User Manual"), this,
                                      &MainWindow::showManual);
    manual->setObjectName(QStringLiteral("userManual"));
    manual->setShortcut(QKeySequence(Qt::Key_F1));
    help->addSeparator();
    help->addAction(tr("&About w+"), this, &MainWindow::showAbout)->setObjectName(QStringLiteral("about"));

    // Keyboard shortcuts: every named command can get one; these menus come and go.
    for (QMenu *dynamic : {m_recentMenu, m_compareWithMenu, m_languageMenu})
        ShortcutMap::markDynamic(dynamic);
    m_shortcuts = new ShortcutMap(menuBar(), this);
    m_shortcuts->setCustom(m_settings->values().shortcuts);
    loadSpelling(); // in the background
    // "System": the theme follows when the system switches between light and dark.
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, [this] {
        if (m_settings->values().theme == QLatin1String("system"))
            applyTheme(true);
    });
    SystemColorScheme::watch(this, [this] { // the same through the desktop portal (Linux)
        if (m_settings->values().theme == QLatin1String("system"))
            applyTheme(true);
    });
    for (const auto &[action, id] : std::initializer_list<std::pair<QAction *, const char *>>{
             {m_newAction, "new"},           {m_openAction, "open"},         {m_saveAction, "save"},
             {m_saveAsAction, "saveAs"},     {m_closeAction, "close"},       {m_exitAction, "exit"},
             {m_undoAction, "undo"},         {m_redoAction, "redo"},         {m_cutAction, "cut"},
             {m_copyAction, "copy"},         {m_pasteAction, "paste"},       {m_selectAllAction, "selectAll"},
             {m_zoomInAction, "zoomIn"},     {m_zoomOutAction, "zoomOut"},   {m_zoomResetAction, "zoomReset"},
             {m_nextTabAction, "nextTab"},   {m_previousTabAction, "previousTab"},
             {m_showAllCharactersAction, "showAllCharacters"}}) {
        if (action->objectName().isEmpty())
            action->setObjectName(QLatin1String(id));
    }
}

void MainWindow::createToolBar()
{
    m_toolBar = addToolBar(tr("Standard"));
    m_toolBar->setObjectName(QStringLiteral("standardToolBar"));
    m_toolBar->setMovable(false);
    m_toolBar->addActions({m_newAction, m_openAction, m_saveAction, m_saveAsAction, m_printAction});
    m_toolBar->addSeparator();
    m_toolBar->addActions({m_cutAction, m_copyAction, m_pasteAction});
    m_toolBar->addSeparator();
    m_toolBar->addActions({m_undoAction, m_redoAction});
    m_toolBar->addSeparator();
    m_toolBar->addActions({m_findAction, m_replaceAction});
    m_toolBar->addSeparator();
    m_toolBar->addAction(m_autoSignAction); // shown as text: "Auto-Sign"
    m_toolBar->addAction(m_spellingAction);
    m_toolBar->addActions({m_issuesActions[int(IssuesPanel::Kind::Spelling)], m_issuesActions[int(IssuesPanel::Kind::Syntax)]});

    m_formatBar = new FormatToolBar(m_formatMenu, this);
    // CSV: sort by the column of the caret, the header row.
    m_csvSortAscending = new QAction(tr("Sort by Column A-Z"), this);
    m_csvSortAscending->setObjectName(QStringLiteral("csvSortAscending"));
    m_csvSortAscending->setProperty("wplusSymbol", QStringLiteral("AZ"));
    m_csvSortAscending->setProperty("wplusEdits", true);
    m_csvSortAscending->setToolTip(tr("Sorts the rows by the column of the cursor (numbers and dates by value); the header row stays on top"));
    connect(m_csvSortAscending, &QAction::triggered, this, [this] { sortCsv(false); });
    m_csvSortDescending = new QAction(tr("Sort by Column Z-A"), this);
    m_csvSortDescending->setObjectName(QStringLiteral("csvSortDescending"));
    m_csvSortDescending->setProperty("wplusSymbol", QStringLiteral("ZA"));
    m_csvSortDescending->setProperty("wplusEdits", true);
    m_csvSortDescending->setToolTip(m_csvSortAscending->toolTip());
    connect(m_csvSortDescending, &QAction::triggered, this, [this] { sortCsv(true); });
    m_csvHeaderAction = new QAction(tr("Header Row"), this);
    m_csvHeaderAction->setObjectName(QStringLiteral("csvHeader"));
    m_csvHeaderAction->setProperty("wplusSymbol", QStringLiteral("H"));
    m_csvHeaderAction->setCheckable(true);
    m_csvHeaderAction->setToolTip(tr("The first row holds the column titles (found automatically; switch it here for this file)"));
    connect(m_csvHeaderAction, &QAction::triggered, this, &MainWindow::setCsvHeader);
    m_csvTableAction = new QAction(tr("Table View"), this);
    m_csvTableAction->setObjectName(QStringLiteral("csvTable"));
    m_csvTableAction->setProperty("wplusSymbol", QStringLiteral("▦"));
    m_csvTableAction->setCheckable(true);
    m_csvTableAction->setToolTip(tr("Shows the rows as a table: sorting and filtering there change only the view; a double click edits a cell"));
    connect(m_csvTableAction, &QAction::triggered, this, &MainWindow::setCsvTableShown);
    for (QAction *action : {m_sortKeysAscending, m_sortKeysDescending})
        action->setProperty("wplusEdits", true);
    m_formatBar->setHostActions({m_sortKeysAscending, m_sortKeysDescending, m_csvSortAscending, m_csvSortDescending, m_csvHeaderAction,
                                 m_csvTableAction},
                                [this](const FormatPlugin *format, const QAction *action) {
                                    if (action == m_sortKeysAscending || action == m_sortKeysDescending)
                                        return KeySort::supports(format->formatId());
                                    return format->formatId() == QLatin1String("csv");
                                });
    addToolBar(m_formatBar);
    addToolBarBreak(); // a row of its own: it comes and goes with pictures
    addToolBar(m_graphicActions->toolBar()); // shown only while a picture is
}

void MainWindow::createStatusBar()
{
    m_indexingLabel = new QLabel(this);
    m_indexingLabel->setObjectName(QStringLiteral("linesLabel")); // lines, words, characters
    m_pathButton = new QToolButton(this);
    m_pathButton->setObjectName(QStringLiteral("structurePath"));
    m_pathButton->setAutoRaise(true);
    m_pathButton->setToolTip(tr("Path at the cursor: click to copy it, right-click to search with it"));
    connect(m_pathButton, &QToolButton::clicked, this, &MainWindow::copyStructurePath);
    // Right-click: copy, or search with the path in structure-path mode.
    m_pathButton->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_pathButton, &QToolButton::customContextMenuRequested, this, [this](const QPoint &position) {
        const QString path = m_pathButton->text();
        if (path.isEmpty())
            return;
        QMenu menu(this);
        menu.addAction(tr("&Copy Path"), this, &MainWindow::copyStructurePath);
        QAction *query = menu.addAction(tr("&Search with This Path..."), this, [this, path] { m_search->showStructureQuery(path); });
        query->setObjectName(QStringLiteral("searchWithPath"));
        query->setEnabled(ValuePath::parse(path).has_value());
        menu.exec(m_pathButton->mapToGlobal(position));
    });
    statusBar()->addWidget(m_pathButton);
    m_formatLabel = new QLabel(this);
    m_formatLabel->setObjectName(QStringLiteral("formatLabel"));
    m_formatLabel->setToolTip(tr("Format: click to choose another one"));
    m_formatLabel->setCursor(Qt::PointingHandCursor);
    m_formatLabel->installEventFilter(this); // a click opens the Language menu
    m_positionLabel = new QLabel(this);
    m_positionLabel->setObjectName(QStringLiteral("positionLabel"));
    m_selectionLabel = new QLabel(this);
    m_selectionLabel->setObjectName(QStringLiteral("selectionLabel"));
    m_editModeLabel = new QLabel(this);
    m_editModeLabel->setObjectName(QStringLiteral("editModeLabel"));
    m_editModeLabel->hide();
    statusBar()->addWidget(m_indexingLabel, 1);
    for (QLabel *label : {m_positionLabel, m_selectionLabel, m_editModeLabel, m_formatLabel}) {
        label->setContentsMargins(8, 0, 8, 0);
        statusBar()->addPermanentWidget(label);
    }
    m_lineEndingButton = new QToolButton(this);
    m_lineEndingButton->setObjectName(QStringLiteral("lineEndingButton"));
    m_lineEndingButton->setAutoRaise(true);
    m_lineEndingButton->setPopupMode(QToolButton::InstantPopup);
    m_lineEndingButton->setMenu(m_lineEndingMenu);
    m_lineEndingButton->setToolTip(tr("Line endings: click to convert"));
    connect(m_lineEndingMenu, &QMenu::aboutToShow, this, &MainWindow::updateActions);
    statusBar()->addPermanentWidget(m_lineEndingButton);
    // Indentation: spaces or tabs and the width; the menu is filled when it opens.
    m_indentButton = new QToolButton(this);
    m_indentButton->setObjectName(QStringLiteral("indentButton"));
    m_indentButton->setAutoRaise(true);
    m_indentButton->setPopupMode(QToolButton::InstantPopup);
    auto *indentMenu = new QMenu(m_indentButton);
    indentMenu->setObjectName(QStringLiteral("indentMenu"));
    connect(indentMenu, &QMenu::aboutToShow, this, [this, indentMenu] { fillIndentMenu(indentMenu); });
    m_indentButton->setMenu(indentMenu);
    statusBar()->addPermanentWidget(m_indentButton);
    m_encodingButton = new QToolButton(this);
    m_encodingButton->setObjectName(QStringLiteral("encodingButton"));
    m_encodingButton->setAutoRaise(true);
    m_encodingButton->setPopupMode(QToolButton::InstantPopup);
    m_encodingButton->setMenu(m_encodingMenu);
    m_encodingButton->setToolTip(tr("Encoding: click to interpret or convert"));
    statusBar()->addPermanentWidget(m_encodingButton);
    // Spelling is on but no dictionary is installed: say so, a click opens the preferences.
    m_spellingHint = new QToolButton(this);
    m_spellingHint->setObjectName(QStringLiteral("spellingHint"));
    m_spellingHint->setAutoRaise(true);
    m_spellingHint->setText(tr("Spelling: no dictionary"));
    m_spellingHint->setToolTip(tr("No dictionary is installed: click to download one"));
    m_spellingHint->hide();
    connect(m_spellingHint, &QToolButton::clicked, this, [this] { showPreferences({PreferencesDialog::tr("Spelling")}); });
    statusBar()->addPermanentWidget(m_spellingHint);
    m_readOnlyButton = new QToolButton(this);
    m_readOnlyButton->setObjectName(QStringLiteral("readOnlyButton"));
    m_readOnlyButton->setAutoRaise(true);
    m_readOnlyButton->setText(tr("Read-only"));
    m_readOnlyButton->setToolTip(tr("The document is write-protected: click to allow editing"));
    connect(m_readOnlyButton, &QToolButton::clicked, this, [this] { setWriteProtected(currentView(), false); });
    statusBar()->addPermanentWidget(m_readOnlyButton);
    m_readOnlyButton->hide();
    m_followButton = new QToolButton(this);
    m_followButton->setObjectName(QStringLiteral("followButton"));
    m_followButton->setAutoRaise(true);
    m_followButton->setText(tr("Following"));
    m_followButton->setToolTip(tr("New data in the file is shown as it comes: click to stop following"));
    connect(m_followButton, &QToolButton::clicked, this, [this] { setFollowing(currentView(), false); });
    statusBar()->addPermanentWidget(m_followButton);
    m_followButton->hide();
    m_apiEnvironmentLabel = new QLabel(this);
    m_apiEnvironmentLabel->setObjectName(QStringLiteral("apiEnvironmentLabel"));
    m_apiEnvironmentLabel->setContentsMargins(8, 0, 8, 0);
    m_apiEnvironmentLabel->setToolTip(tr("The active environment of the API menu"));
    statusBar()->addPermanentWidget(m_apiEnvironmentLabel);
    m_apiEnvironmentLabel->hide();
    m_zoomControl = new ZoomControl(EditorView::kMinZoom, EditorView::kMaxZoom, this);
    statusBar()->addPermanentWidget(m_zoomControl);
    connect(m_zoomControl, &ZoomControl::zoomRequested, this, &MainWindow::setZoom);
    // Words and characters of the document, counted on a worker a moment after the last edit.
    m_countTimer = new QTimer(this);
    m_countTimer->setSingleShot(true);
    m_countTimer->setInterval(400);
    connect(m_countTimer, &QTimer::timeout, this, &MainWindow::countDocumentText);
}

void MainWindow::countDocumentText()
{
    constexpr qint64 kCountLimit = 64 * 1024 * 1024; // larger files: no count (a 10 GB log has no use for it)
    const EditorView *view = currentView();
    const Document *document = view ? view->document() : nullptr;
    const quint64 generation = ++m_counted.generation;
    if (!document || document->isIndexing() || document->size() > kCountLimit || (currentPage() && currentPage()->hexActive())) {
        m_counted.document = document;
        m_counted.text.clear();
        updateStatusBar();
        return;
    }
    QPointer<MainWindow> self(this);
    QThreadPool::globalInstance()->start([self, generation, document, text = document->snapshot(),
                                          encoding = document->textEncoding()] {
        TextStatistics statistics;
        constexpr qint64 kPiece = 1024 * 1024;
        QByteArray carry;
        for (qint64 at = 0; at < text.size(); at += kPiece) {
            QByteArray piece = carry + text.read(at, std::min(kPiece, text.size() - at));
            // Pieces end at a line break, so no character is cut in two.
            const qsizetype cut = at + kPiece < text.size() ? piece.lastIndexOf('\n') + 1 : piece.size();
            carry = piece.mid(cut > 0 ? cut : piece.size());
            piece.truncate(cut > 0 ? cut : piece.size());
            statistics.add(decodeToString(piece, encoding));
        }
        statistics.add(decodeToString(carry, encoding));
        statistics.finish();
        QMetaObject::invokeMethod(qApp, [self, generation, document, words = statistics.words, characters = statistics.characters] {
            if (!self || self->m_counted.generation != generation)
                return; // edited or another tab meanwhile
            self->m_counted.document = document;
            self->m_counted.text = tr("%1 words | %2 characters").arg(QLocale().toString(words), QLocale().toString(characters));
            self->updateStatusBar();
        });
    });
}

// ---------------------------------------------------------------- settings

void MainWindow::updateApiEnvironmentLabel()
{
    // Only while an API response is current (the environments file is read then, not at start).
    const EditorView *view = currentView();
    const bool api = view && !view->property("wplusApi").toString().isEmpty();
    if (api) {
        const QString name = m_apiActions->activeEnvironmentName();
        QString text = name.isEmpty() ? tr("No environment") : tr("Environment: %1").arg(name);
        // A call document: status, duration and size of its answer first.
        if (const ApiCallController *call = ApiCallController::of(currentPage()))
            text = call->call().statusSummary() + QStringLiteral(" · ") + text;
        m_apiEnvironmentLabel->setText(text);
    }
    m_apiEnvironmentLabel->setVisible(api);
}

void MainWindow::applyNotesOptions()
{
    const AppSettingsValues &values = m_settings->values();
    NotesStore::Options options;
    options.storage = values.notesStorage == 1 ? NotesStore::Storage::Local : NotesStore::Storage::User;
    options.folder = values.notesFolder.trimmed().isEmpty() ? QDir(m_settings->dataDirectory()).filePath(QStringLiteral("notes"))
                                                            : values.notesFolder.trimmed();
    options.author = values.notesAuthor;
    m_notesStore->setOptions(options);
    m_markerStore->setOptions(options); // markers live beside the notes
    if (m_markerActions)
        m_markerActions->setColor(QColor::fromString(values.markerColor));
}

void MainWindow::applySettings()
{
    applyNotesOptions();
    if (m_help)
        m_help->reapply();
    if (m_git)
        m_git->setOptions({m_settings->values().gitEnabled, m_settings->values().gitChangeBar, m_settings->values().gitBlame,
                           m_settings->values().gitIssueUrl, m_settings->values().gitProtect});
    { // the color picker starts with what was chosen last
        const AppSettingsValues &values = m_settings->values();
        ColorDialog::Defaults colors;
        colors.channel = ColorPicker::channelFromKey(values.colorChannel);
        colors.alpha = values.colorAlpha;
        for (const QString &name : values.colorRecent)
            if (const QColor color = QColor::fromString(name); color.isValid())
                colors.recent.push_back(color);
        ColorDialog::setDefaults(colors);
        ColorDialog::setDefaultsChanged([this](const ColorDialog::Defaults &changed) {
            AppSettingsValues values = m_settings->values();
            values.colorChannel = ColorPicker::channelKey(changed.channel);
            values.colorRecent.clear();
            for (const QColor &color : changed.recent)
                values.colorRecent << color.name(QColor::HexArgb);
            if (values != m_settings->values())
                m_settings->setValues(values);
        });
    }
    const AppSettingsValues &values = m_settings->values();
    // Another secret storage: the secrets move there (the vault may ask for its password).
    if (const ApiSecrets::Kind kind = ApiSecrets::kindOf(values.apiSecretStorage); m_apiSecrets && kind != m_apiSecrets->kind()) {
        if (!m_apiSecrets->moveTo(kind, this)) {
            const QString error = m_apiSecrets->lastError();
            AppSettingsValues back = values;
            back.apiSecretStorage = ApiSecrets::keyOf(m_apiSecrets->kind());
            QTimer::singleShot(0, this, [this, back, error] {
                m_settings->setValues(back);
                QMessageBox::warning(this, tr("Secret Storage"),
                                     tr("The secrets could not be moved; the storage stays as it was.\n\n%1").arg(error));
            });
        }
    }
    m_clipboardHistory->setLimit(values.clipboardHistorySize);
    if (m_searchInternetAction) // offline mode: not in the menus at all
        m_searchInternetAction->setVisible(!values.offline);
    if (m_schemas) { // JSON Schema: other assignments, offline mode
        m_schemas->setOptions({values.schemaEnabled, values.schemaCatalog, values.schemaMappings, values.offline, values.schemaHosts});
        for (EditorView *view : findChildren<EditorView *>())
            updateSchema(view);
    }
    for (LogPanels *panels : findChildren<LogPanels *>()) // where entries start, variable parts
        panels->setRules(values.logEntryRules, values.logVariableParts);
    if (m_folderPanel) // the folders Find in Files skips are hidden in the folder tree too
        m_folderPanel->setHiddenFolders(SearchJob::splitList(values.searchSkipFolders));
    if (m_folderCompare) // and left out of folder comparisons
        m_folderCompare->setSkipFolders(SearchJob::splitList(values.searchSkipFolders));
    m_sessionTimer->setInterval(values.backupDelaySeconds * 1000);
    {
        SearchController::Settings search;
        search.rememberOptions = values.rememberSearchOptions;
        search.mode = SearchQuery::Mode(values.searchMode);
        search.matchCase = values.searchMatchCase;
        search.wholeWord = values.searchWholeWord;
        search.wrapAround = values.searchWrapAround;
        search.seed = values.searchSeed == AppSettingsValues::SearchSeed::SelectionOrWord ? SearchController::Settings::Seed::SelectionOrWord
                      : values.searchSeed == AppSettingsValues::SearchSeed::Nothing        ? SearchController::Settings::Seed::Nothing
                                                                                           : SearchController::Settings::Seed::Selection;
        search.historySize = values.searchHistorySize;
        search.skipFolders = SearchJob::splitList(values.searchSkipFolders);
        search.maxFileSize = qint64(values.searchMaxFileSizeMb) * 1024 * 1024;
        m_search->setSettings(search);
    }
    if (m_inspectorAction && m_inspectorAction->isChecked() != values.showInspector)
        m_inspectorAction->setChecked(values.showInspector);
    if (m_inspector && m_inspectorOrderApplied != values.inspectorByteOrder) {
        // The preference is the box's start; changing the box afterwards is for the moment.
        m_inspectorOrderApplied = values.inspectorByteOrder;
        m_inspector->setChosenByteOrder(values.inspectorByteOrder);
    }
    m_recentMenu->menuAction()->setVisible(values.recentFilesCount > 0);

    // The themes are compiled in as resources (see resources/icons).
    if (QIcon::themeName() != values.iconTheme) {
        QIcon::setThemeSearchPaths({QStringLiteral(":/icons")});
        QIcon::setThemeName(values.iconTheme);
        for (const auto &[action, iconName] : m_themedActions)
            action->setIcon(themedIcon(iconName, palette()));
        m_formatBar->reload();
    }
    if (m_shortcuts)
        m_shortcuts->setCustom(values.shortcuts);
    applySpellSettings();
    applyTheme();
    m_toolBar->setVisible(values.showToolbar);
    m_toolBar->setIconSize(QSize(values.toolbarIconSize, values.toolbarIconSize));
    m_formatBar->setIconSize(QSize(values.toolbarIconSize, values.toolbarIconSize));
    m_formatBar->setAllowed(values.showToolbar);

    for (int i = 0; i < m_tabs->count(); ++i) {
        if (DocumentPage *page = pageAt(i)) { // restored tabs get the settings when they are loaded
            page->editor()->setZoomPercent(values.zoomPercent);
            applyViewSettings(page->editor()); // with its document type's
        } else if (auto *compare = qobject_cast<ComparePage *>(m_tabs->widget(i))) {
            // Compare tabs: the same, but always line by line (no wrapping or rendered rows).
            EditorSettings editor = values.editor;
            editor.wrapMode = WrapMode::Off;
            editor.autoFormat = false;
            for (EditorView *view : {compare->left(), compare->right()}) {
                view->setSettings(editor);
                view->setZoomPercent(values.zoomPercent);
            }
            for (HexView *hex : compare->findChildren<HexView *>()) {
                hex->setSettings(editor);
                hex->setZoomPercent(values.zoomPercent);
            }
        }
    }

    syncViewToggles();

    if (m_plugins) // not yet during construction; loadAll() applies it then
        m_plugins->applyEnabled(values.disabledPlugins);

    m_zoomControl->setZoom(values.zoomPercent);
    m_zoomInAction->setEnabled(values.zoomPercent < EditorView::kMaxZoom);
    m_zoomOutAction->setEnabled(values.zoomPercent > EditorView::kMinZoom);
}

void MainWindow::setZoom(int percent)
{
    AppSettingsValues values = m_settings->values();
    values.zoomPercent = std::clamp(percent, EditorView::kMinZoom, EditorView::kMaxZoom);
    m_settings->setValues(values);
}

void MainWindow::showPreferences(const QStringList &page)
{
    PreferencesDialog dialog(m_settings, this);
    addDefaultPreferencesPages(dialog, m_plugins, menuBar());
    if (!page.isEmpty())
        dialog.showPage(page);
    dialog.exec();
}

// ---------------------------------------------------------------- documents

DocumentPage *MainWindow::currentPage() const
{
    return qobject_cast<DocumentPage *>(m_tabs->currentWidget());
}

DocumentPage *MainWindow::pageAt(int index) const
{
    return qobject_cast<DocumentPage *>(m_tabs->widget(index));
}

EditorView *MainWindow::currentView() const
{
    if (const DocumentPage *page = currentPage())
        return page->activeEditor(); // a call document: the part shown
    if (const ComparePage *compare = currentCompare())
        return compare->activeView(); // the side the user works in
    return nullptr;
}

ComparePage *MainWindow::currentCompare() const
{
    return qobject_cast<ComparePage *>(m_tabs->currentWidget());
}

EditorView *MainWindow::viewAt(int index) const
{
    const DocumentPage *page = pageAt(index);
    return page ? page->editor() : nullptr;
}

int MainWindow::indexOfView(const EditorView *view) const
{
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (viewAt(i) == view)
            return i;
    }
    return -1;
}

void MainWindow::updateViewMode()
{
    const DocumentPage *page = currentPage();
    m_viewModeGroup->setEnabled(page != nullptr);
    for (QAction *action : m_viewModeGroup->actions())
        action->setChecked(page && !page->graphicShown()
                           && action->objectName() == QStringLiteral("viewMode:") + DocumentPage::modeKey(page->mode()));
    m_goToAction->setEnabled(page != nullptr);
    if (m_splitEditorAction) {
        m_splitEditorAction->setEnabled(page && !page->hasParts());
        m_splitEditorAction->setChecked(page && page->secondEditor());
    }
    if (m_graphicActions)
        m_graphicActions->update();
    updateInspector();
}

// The section map of a document's program, read from its headers.
static std::optional<ExecutableMap> executableMapOf(const Document *document)
{
    return readExecutableMap(
        [document](qint64 at, qint64 length) {
            return at < 0 || at >= document->size() || length <= 0
                ? QByteArray() : document->read(at, std::min(length, document->size() - at));
        },
        document->size());
}

void MainWindow::goTo(int target)
{
    DocumentPage *page = currentPage();
    if (!page)
        return;
    EditorView *view = page->editor();
    Document *document = view->document();
    const qint64 caret = page->hexActive() && page->hex() ? page->hex()->caretPosition() : view->caretPosition();
    const Encoding encoding = document->textEncoding();

    GoToDialog::Totals totals;
    totals.lines = document->isIndexing() ? -1 : document->lineCount();
    totals.bytes = document->size();
    GoToDialog::Position current;
    const qint64 line = document->lineOfOffset(caret);
    current.line = line >= 0 ? line + 1 : -1;
    current.offset = caret;
    // Characters: counted at once in small documents, on a worker thread in large ones.
    constexpr qint64 kCountAtOnce = 32 * 1024 * 1024;
    auto cancelled = std::make_shared<std::atomic_bool>(false);
    GoToDialog dialog(this);
    if (document->size() <= kCountAtOnce) {
        const PieceTable text = document->snapshot();
        totals.characters = countCharacters(text, encoding);
        current.character = countCharacters(text, encoding, nullptr, caret);
    } else {
        QPointer<GoToDialog> receiver(&dialog);
        QThreadPool::globalInstance()->start([text = document->snapshot(), encoding, caret, cancelled, receiver] {
            const qint64 total = countCharacters(text, encoding, cancelled.get());
            const qint64 before = total < 0 ? -1 : countCharacters(text, encoding, cancelled.get(), caret);
            if (total < 0 || *cancelled)
                return;
            QMetaObject::invokeMethod(qApp, [receiver, total, before] {
                if (receiver)
                    receiver->setCharacters(total, before);
            });
        });
    }
    // Program files: addresses too (only the headers are read, a few KB).
    dialog.setExecutable(executableMapOf(document));
    dialog.setup(target >= 0 ? GoToDialog::Target(target)
                 : page->hexActive() ? GoToDialog::Target::Offset
                                     : GoToDialog::Target::Line,
                 totals, current);
    const bool accepted = dialog.exec() == QDialog::Accepted;
    *cancelled = true;
    const auto value = dialog.value();
    if (!accepted || !value)
        return;
    qint64 offset = 0;
    switch (dialog.target()) {
    case GoToDialog::Target::Line:
        offset = document->lineStart(*value - 1);
        break;
    case GoToDialog::Target::Character:
        offset = offsetOfCharacter(document->snapshot(), encoding, *value);
        break;
    case GoToDialog::Target::Offset:
    case GoToDialog::Target::Address: // the dialog maps addresses to file offsets
    case GoToDialog::Target::Rva:
        offset = *value;
        break;
    }
    view->setSelection(offset, offset); // the hex view follows
    page->setFocusToView();
}

void MainWindow::updateInspector()
{
    const DocumentPage *page = currentPage();
    const bool show = page && page->hexShown() && page->hex() && m_inspectorAction->isChecked();
    m_inspectorDock->setVisible(show);
    if (!show)
        return;
    const Document *document = page->editor()->document();
    // With a selection its start: four selected bytes are the Int32 there, not the bytes
    // after the caret that stands behind them.
    const HexView *hex = page->hex();
    const qint64 at = hex->hasSelection() ? hex->selectionStart() : hex->caretPosition();
    m_inspector->showBytes(document->read(at, 16), at, hex->hasSelection() ? hex->selectionEnd() - at : 0);
    m_inspector->setEditable(!document->isReadOnly());
    // The binary format's field there (e.g. a GVAS property's value), the rows of the
    // innermost part that has some, and the byte order "Automatic" uses.
    std::optional<DataInspector::Field> field;
    std::optional<ByteOrder> formatOrder;
    std::shared_ptr<const BinaryStructure> shown;
    int current = -1;
    if (const BinaryAnalysis *binary = page->binary(); binary && binary->structure()) {
        shown = binary->structure();
        const BinaryStructure &structure = *shown;
        if (structure.byteOrder != BinaryStructure::ByteOrder::Unknown)
            formatOrder = structure.byteOrder == BinaryStructure::ByteOrder::Big ? ByteOrder::Big : ByteOrder::Little;
        const auto &regions = structure.regions;
        // The part the structure tree selects: the field at the caret (or its section); a part
        // selected as a whole (clicked in the tree) is that part, not its first field.
        current = binary->fieldAt(at);
        if (current < 0)
            current = binary->sectionAt(at);
        if (hex->hasSelection())
            for (int r = current; r >= 0; r = regions[size_t(r)].parent)
                if (regions[size_t(r)].start == at && regions[size_t(r)].end == hex->selectionEnd()) {
                    current = r;
                    break;
                }
        if (const int index = binary->fieldAt(at); index >= 0) {
            const BinaryRegion &region = regions[size_t(index)];
            DataInspector::Field found{region.name, region.type, region.value, region.start, region.end - region.start, {}};
            found.textEditable = binary->canEditText(region.type); // e.g. a save game's strings
            for (int parent = region.parent; parent >= 0; parent = regions[size_t(parent)].parent) {
                if (found.details.empty())
                    found.details = regions[size_t(parent)].details;
            }
            if (!region.details.empty())
                found.details = region.details;
            // A field whose type names its byte order decides.
            if (region.type.endsWith(QLatin1String(" BE")))
                formatOrder = ByteOrder::Big;
            else if (region.type.endsWith(QLatin1String(" LE")))
                formatOrder = ByteOrder::Little;
            field = found;
        }
    }
    m_inspector->setFormatByteOrder(formatOrder);
    m_inspector->setField(field);
    m_inspector->setStructure(std::move(shown), current);
    const TextEncoding encoding = document->encoding();
    if (!isByteCompatible(encoding.encoding))
        m_inspector->setNote(tr("The hex view shows the text as UTF-8; the file is stored as %1.").arg(encodingName(encoding)));
    else if (encoding.bom)
        m_inspector->setNote(tr("The byte order mark (%1) at the start of the file is not shown; offsets count after it.")
                                 .arg(hexString(bomBytes(encoding))));
    else
        m_inspector->setNote(QString());
}

EditorView *MainWindow::addDocument(Document *document, int index, const QString &tabId, const QString &format)
{
    auto *view = new EditorView(document);
    document->setParent(view);
    view->setProperty(kFormatProperty, format);
    auto *page = new DocumentPage(view, m_tabs);
    prepareView(view);
    applyFormat(view);
    applyEditorConfig(view);

    page->setSettings(settingsFor(view), m_settings->values().zoomPercent);
    view->setProperty(kTabIdProperty, tabId.isEmpty() ? newTabId() : tabId);
    page->setProperty(kTabIdProperty, view->property(kTabIdProperty));
    // Binary files open in the hex view.
    if (m_settings->values().openBinaryInHex && isByteCompatible(document->encoding().encoding)
        && looksBinary(document->read(0, 8192)))
        page->setMode(DocumentPage::Mode::Hex);
    // Pictures and videos: the graphic view, the hex view behind it.
    if (!document->filePath().isEmpty())
        m_graphicActions->openAsPicture(page);
    connect(page, &DocumentPage::modeChanged, this, [this, page] {
        if (page == currentPage()) {
            updateViewMode();
            updateStatusBar();
        }
        scheduleSessionSave();
    });
    connect(page, &DocumentPage::goToRequested, this, [this] { goTo(int(GoToDialog::Target::Offset)); });
    page->setHexContextMenuBuilder([this, guard = QPointer<DocumentPage>(page)](QMenu *menu, qint64 offset) {
        if (guard)
            fillHexContextMenu(menu, guard, offset);
    });
    connect(page, &DocumentPage::partChanged, this, [this, page] { // the other half of a split editor
        if (page == currentPage() && page->secondEditor())
            onPartChanged();
    });
    connect(page, &DocumentPage::hexModeChanged, this, [this, page] {
        if (page == currentPage())
            updateStatusBar();
    });
    connect(page, &DocumentPage::hexCaretChanged, this, [this, page] {
        if (page == currentPage()) {
            updateStatusBar();
            updateInspector();
        }
    });
    connect(page, &DocumentPage::zoomRequested, this,
            [this](int steps) { setZoom(m_settings->values().zoomPercent + steps * EditorView::kZoomStep); });
    index = index < 0 ? m_tabs->addTab(page, document->displayName())
                      : m_tabs->insertTab(index, page, document->displayName());
    updateTabTitle(view);

    // Plugins hear when the active document was loaded, reloaded or saved (1.50).
    const auto documentNotice = [this, view] {
        if (m_plugins && currentEditor() && currentEditor()->document() == view->document())
            m_plugins->activeDocumentChanged();
    };
    connect(document, &Document::reset, this, documentNotice);
    connect(document, &Document::filePathChanged, this, documentNotice);
    connect(document, &Document::modificationChanged, this, [documentNotice](bool modified) {
        if (!modified)
            documentNotice();
    });
    connect(document, &Document::modificationChanged, this, [this, view] {
        updateTabTitle(view);
        updateWindowTitle();
    });
    connect(document, &Document::contentsChanged, this, [this, document] {
        if (currentView() && currentView()->document() == document)
            m_countTimer->start();
    });
    connect(document, &Document::filePathChanged, this, [this, view] {
        updateTabTitle(view);
        updateWindowTitle();
        watchFiles();
        applyFormat(view); // "Save As" may change the extension
        applyEditorConfig(view);
    });
    connectViewSignals(view);
    connect(document, &Document::undoAvailabilityChanged, this, &MainWindow::updateActions);
    connect(document->marks(), &TextMarks::bookmarksChanged, this, &MainWindow::scheduleSessionSave);
    connect(document->marks(), &TextMarks::highlightsChanged, this, &MainWindow::scheduleSessionSave);
    m_notesStore->attach(document); // its notes from the notes files
    m_markerStore->attach(document); // and its markers
    // Search results of this document follow its edits (and become stale on reload or close).
    const auto tag = reinterpret_cast<quintptr>(document);
    connect(document, &Document::textEdited, m_searchResults,
            [panel = m_searchResults, tag](qint64 position, qint64 removed, qint64 inserted, qint64 lineDelta) {
                panel->documentEdited(tag, position, removed, inserted, lineDelta);
            });
    connect(document, &Document::reset, m_searchResults, [panel = m_searchResults, tag] { panel->documentReplaced(tag); });
    connect(document, &Document::reset, this, [this, document] { trackIndexing(document); }); // a reload
    trackIndexing(document);
    connect(document, &QObject::destroyed, m_searchResults, [panel = m_searchResults, tag] { panel->documentReplaced(tag); });
    connect(document, &Document::writeProtectionChanged, this, [this, view] {
        updateTabTitle(view);
        if (view == currentView()) {
            updateActions();
            updateReadOnlyUi();
        }
        scheduleSessionSave();
    });
    connect(document, &Document::encodingChanged, this, [this, view] {
        if (view == currentView()) {
            updateStatusBar();
            updateEncodingMenu();
        }
    });
    connect(document, &Document::indexingProgress, this, &MainWindow::updateStatusBar);
    connect(document, &Document::indexingFinished, this, [this] {
        updateActions();
        updateStatusBar();
    });
    connect(document, &Document::textEdited, this, [this, view](qint64 position, qint64 removed, qint64 inserted, qint64) {
        const QString tab = view->property(kTabIdProperty).toString();
        m_jumps.edited(tab, position, removed, inserted);
        if (m_lastPlace.tab == tab && m_lastPlace.offset > position)
            m_lastPlace.offset = m_lastPlace.offset >= position + removed ? m_lastPlace.offset + inserted - removed : position;
    });
    connect(document, &Document::contentsChanged, this, [this, view] {
        const QString id = view->property(kTabIdProperty).toString();
        if (!m_backupNeeded.contains(id))
            m_backupNeeded << id;
        scheduleSessionSave();
    });

    m_tabs->setCurrentIndex(index);
    page->setFocusToView();
    watchFiles();
    return view;
}

void MainWindow::prepareView(EditorView *view)
{
    if (m_git)
        m_git->addView(view);
    view->setDisplayFilters(m_filters);
    view->setLanguageFormats(languageFormats()); // fenced code blocks in Markdown
    installContextMenu(view);
    view->setInlineSuggestionProviders(m_inlineProviders);
    view->setSettings(m_settings->values().editor);
    view->setZoomPercent(m_settings->values().zoomPercent);
    view->setReadingGutter(!isManualFile(view->document()->filePath())); // the manual reads like a page
    if (const auto base = m_webSourceBases.constFind(view->document()->filePath()); base != m_webSourceBases.cend())
        view->setLinkBase(*base); // a page from the web: its relative links lead back there
    // Insert switches overwrite mode for every editor of the window, as in other editors.
    view->setOverwriteMode(m_textOverwrite);
    connect(view, &EditorView::overwriteModeChanged, this, [this, view] {
        if (view->overwriteMode() == m_textOverwrite)
            return;
        m_textOverwrite = view->overwriteMode();
        for (EditorView *other : findChildren<EditorView *>())
            other->setOverwriteMode(m_textOverwrite);
        updateStatusBar();
    });
}

void MainWindow::connectViewSignals(EditorView *view)
{
    connect(view->structure(), &DocumentStructure::structureChanged, this, [this, view] {
        updateSchema(view); // its $schema may have changed
        if (view == currentView()) {
            updateStatusBar();
            if (m_csvHeaderAction) // CSV: the header row found by the analysis
                m_csvHeaderAction->setChecked(view->csvHeaderShown());
        }
    });
    connect(view->structure(), &DocumentStructure::schemaDocumentsMissing, this, [this, view](const QStringList &uris) {
        if (const auto schema = view->structure()->schema())
            schemaLibrary()->loadMissing(schema->root, uris);
    });
    connect(view, &EditorView::linkActivated, this, [this, view](const QUrl &url) {
        if (url.scheme() == QLatin1String("wplus-address")) { // decompiled code
            if (const auto address = parseAddress(url.path()))
                goToProgramAddress(*address, view->document()->filePath());
            return;
        }
        if (url.isLocalFile()) {
            // A folder (on this computer) opens in the file manager; from the reading view a
            // file opens for reading too (the manual's pages).
            if (networkHost(url.toLocalFile()).isEmpty() && QFileInfo(url.toLocalFile()).isDir())
                openUrl(QUrl::fromLocalFile(url.toLocalFile()));
            else if (view->readingView())
                openForReading(url.toLocalFile(), url.fragment(), isManualFile(url.toLocalFile()));
            else
                openAtHeading(url.toLocalFile(), url.fragment());
        } else if (mayOpenLink(url))
            openUrl(url);
    });
    connect(view, &EditorView::linkSourceRequested, this, &MainWindow::openWebSource);
    connect(view, &EditorView::zoomRequested, this,
            [this](int steps) { setZoom(m_settings->values().zoomPercent + steps * EditorView::kZoomStep); });
    connect(view, &EditorView::caretPositionChanged, this, [this, view] {
        updateActions();
        updateStatusBar();
        scheduleSessionSave(); // remembers the caret
        if (view == currentView())
            trackJump();
    });
    connect(view, &EditorView::indentationChanged, this, [this, view] {
        if (view == currentView())
            updateStatusBar();
    });
    connect(view->occurrences(), &OccurrenceCounter::counted, this, [this, view] {
        if (view == currentView())
            updateStatusBar();
    });
}

void MainWindow::setSplitEditor(bool on)
{
    DocumentPage *page = currentPage();
    if (!page || page->hasParts() || on == (page->secondEditor() != nullptr))
        return;
    if (!on) {
        page->setSecondEditor(nullptr);
        updateViewMode();
        scheduleSessionSave();
        return;
    }
    EditorView *first = page->editor();
    auto *second = new EditorView(first->document()); // the document stays the first's
    second->setProperty(kFormatProperty, first->property(kFormatProperty));
    second->setProperty(kTabIdProperty, first->property(kTabIdProperty));
    prepareView(second);
    second->setFormat(first->format());
    applyEditorConfig(second);
    connectViewSignals(second);
    page->setSecondEditor(second);
    second->setSelection(first->anchorPosition(), first->caretPosition());
    second->setFocus();
    updateViewMode();
    scheduleSessionSave();
}

void MainWindow::newDocument()
{
    auto *document = new Document;
    document->setUntitledName(tr("new %1").arg(++m_untitledCount));
    document->setLineEnding(m_settings->values().newDocumentLineEnding);
    document->setInitialEncoding(m_settings->values().newDocumentEncoding);
    addDocument(document);
}

void MainWindow::openFiles(const QStringList &paths)
{
    for (const QString &path : paths) {
        const QFileInfo info(path);
        bool alreadyOpen = false;
        for (int i = 0; i < m_tabs->count() && !alreadyOpen; ++i) {
            if (QFileInfo(tabFilePath(i)) == info) {
                m_tabs->setCurrentIndex(i); // also loads a restored tab
                alreadyOpen = true;
            }
        }
        if (alreadyOpen) {
            addRecentFile(info.absoluteFilePath());
            continue;
        }

        auto *document = new Document;
        QString error;
        Document::LoadOptions options;
        options.detectEncoding = m_settings->values().detectEncoding;
        if (!document->load(info.absoluteFilePath(), &error, options)) {
            delete document;
            QMessageBox::warning(this, tr("Open File"),
                                 tr("Cannot open %1:\n%2").arg(QDir::toNativeSeparators(path), error));
            continue;
        }
        protectIfLarge(addDocument(document));
        showLoadWarning(document);
        addRecentFile(info.absoluteFilePath());
    }
}

std::function<FormatPlugin *(const QString &)> MainWindow::languageFormats() const
{
    // The word after ``` names a language: found as a file extension, with common aliases.
    return [formats = QPointer<FormatRegistry>(m_formats)](const QString &language) -> FormatPlugin * {
        if (!formats || language.isEmpty())
            return nullptr;
        static const QHash<QString, QString> aliases{
            {"bash", "sh"},          {"shell", "sh"},       {"zsh", "sh"},        {"console", "sh"},
            {"powershell", "ps1"},   {"pwsh", "ps1"},       {"batch", "bat"},     {"cmd", "bat"},
            {"javascript", "js"},    {"typescript", "ts"},  {"python", "py"},     {"csharp", "cs"},
            {"c#", "cs"},            {"c++", "cpp"},        {"markdown", "md"},   {"golang", "go"},
            {"rust", "rs"},          {"text", "txt"},       {"plaintext", "txt"}, {"nsis", "nsi"},
            {"vbscript", "vbs"},     {"jscript", "js"},     {"actionscript", "as"}, {"objc", "m"}, // also embedded languages
        };
        const QString extension = aliases.value(language, language);
        return formats->formatFor(QStringLiteral("code.") + extension, {});
    };
}

// ---------------------------------------------------------------- printing

namespace {

DocumentPrinter::Source printSource(const EditorView *view, bool selectionOnly, const EditorSettings &editor,
                                    std::function<FormatPlugin *(const QString &)> languages)
{
    DocumentPrinter::Source source;
    Document *document = view->document();
    source.document = document;
    source.format = view->structure()->format();
    source.editor = editor;
    source.languageFormats = languages;
    if (selectionOnly && view->hasSelection()) {
        source.start = view->selectionStart();
        source.end = view->selectionEnd();
    }
    source.fileName = document->displayName();
    source.filePath = QDir::toNativeSeparators(document->filePath());
    return source;
}

} // namespace

bool MainWindow::checkPrintable(const EditorView *view)
{
    if (!view)
        return false;
    if (view->document()->size() > DocumentPrinter::kMaxBytes || view->document()->isIndexing()) {
        QMessageBox::information(this, tr("Print"),
                                 tr("The document is too large to be printed (more than %1 MB).").arg(DocumentPrinter::kMaxBytes / (1024 * 1024)));
        return false;
    }
    return true;
}

void MainWindow::printDocument()
{
    const EditorView *view = currentView();
    if (!checkPrintable(view))
        return;
    QPrinter printer(QPrinter::HighResolution);
    printer.setFullPage(true); // the margins of the settings, from the paper's edge
    printer.setDocName(view->document()->displayName());
    QPrintDialog dialog(&printer, this);
    dialog.setOption(QAbstractPrintDialog::PrintSelection, view->hasSelection());
    if (dialog.exec() != QDialog::Accepted)
        return;
    const bool selection = printer.printRange() == QPrinter::Selection;
    DocumentPrinter printing(printSource(view, selection, view->settings(), languageFormats()), m_settings->values().print);
    QProgressDialog progress(tr("Printing..."), tr("Cancel"), 0, 0, this);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(500);
    const bool printed = printing.print(printer, [&progress](int page, int pages) {
        progress.setMaximum(pages);
        progress.setValue(page);
        return !progress.wasCanceled();
    });
    if (!printed)
        QMessageBox::warning(this, tr("Print"), tr("The printer could not be used."));
}

void MainWindow::printPreview()
{
    const EditorView *view = currentView();
    if (!checkPrintable(view))
        return;
    QPrinter printer(QPrinter::HighResolution);
    printer.setFullPage(true);
    printer.setDocName(view->document()->displayName());
    QPrintPreviewDialog preview(&printer, this);
    preview.setWindowTitle(tr("Print Preview - %1").arg(view->document()->displayName()));
    connect(&preview, &QPrintPreviewDialog::paintRequested, this, [this, view](QPrinter *target) {
        DocumentPrinter printing(printSource(view, false, view->settings(), languageFormats()), m_settings->values().print);
        printing.print(*target);
    });
    preview.resize(size() * 0.9);
    preview.exec();
}

EditorView *MainWindow::importBinaryText(const QString &path)
{
    QString source = path;
    if (source.isEmpty()) {
        const QString folder = currentView() && !currentView()->document()->filePath().isEmpty()
                                   ? QFileInfo(currentView()->document()->filePath()).absolutePath()
                                   : QString();
        source = QFileDialog::getOpenFileName(this, tr("Import Intel HEX / S-Record / Base64"), folder,
                                              tr("Intel HEX (*.hex *.ihx *.ihex *.h86 *.mcs);;Motorola S-Records (*.s19 *.s28 *.s37 "
                                                 "*.srec *.mot *.s *.sx);;Base64 (*.b64 *.base64 *.pem *.txt);;All files (*)"));
        if (source.isEmpty())
            return nullptr;
    }
    const auto complain = [this, &path](const QString &message) {
        if (path.isEmpty())
            QMessageBox::warning(this, tr("Import"), message);
        else
            statusBar()->showMessage(message, 5000);
        return nullptr;
    };
    QFile file(source);
    if (file.size() > BinaryText::kMaxSpan * 4)
        return complain(tr("%1 is too large to import.").arg(QDir::toNativeSeparators(source)));
    if (!file.open(QIODevice::ReadOnly))
        return complain(tr("%1 could not be read.").arg(QDir::toNativeSeparators(source)));
    const QByteArray text = file.readAll();
    const std::optional<BinaryText::Kind> kind = BinaryText::detect(text);
    if (!kind)
        return complain(tr("%1 is neither Intel HEX, S-Records nor Base64.").arg(QFileInfo(source).fileName()));
    QGuiApplication::setOverrideCursor(Qt::WaitCursor);
    const BinaryText::Decoded decoded = BinaryText::decode(*kind, text);
    QGuiApplication::restoreOverrideCursor();
    if (!decoded.error.isEmpty()) {
        return complain(decoded.errorLine > 0 ? tr("%1, line %2: %3").arg(QFileInfo(source).fileName()).arg(decoded.errorLine).arg(decoded.error)
                                              : tr("%1: %2").arg(QFileInfo(source).fileName(), decoded.error));
    }
    auto *document = new Document;
    document->setUntitledName(QFileInfo(source).completeBaseName() + QStringLiteral(".bin"));
    document->insert(0, decoded.bytes);
    document->breakUndoGroup();
    EditorView *view = addDocument(document);
    if (DocumentPage *page = DocumentPage::of(view))
        page->setMode(DocumentPage::Mode::Hex);
    QString message = tr("%1: %L2 bytes").arg(BinaryText::name(*kind)).arg(decoded.bytes.size());
    if (*kind != BinaryText::Kind::Base64) {
        message += tr(" from address 0x%1").arg(QString::number(decoded.address, 16).toUpper());
        if (decoded.gapBytes > 0)
            message += tr(", %L1 bytes between the records filled with FF").arg(decoded.gapBytes);
        if (decoded.start)
            message += tr(", start address 0x%1").arg(QString::number(*decoded.start, 16).toUpper());
    }
    statusBar()->showMessage(message, 10000);
    return view;
}

bool MainWindow::exportBinaryText(const QString &path, const BinaryTextExport *given)
{
    const EditorView *view = currentView();
    if (!view)
        return false;
    const Document *document = view->document();
    const HexView *hex = activeHexView();
    const qint64 selectionStart = hex && hex->hasSelection() ? hex->selectionStart() : view->selectionStart();
    const qint64 selection = (hex && hex->hasSelection() ? hex->selectionEnd() : view->selectionEnd()) - selectionStart;
    BinaryTextExport choice;
    if (given) {
        choice = *given;
    } else {
        BinaryTextDialog dialog(document->size(), selection, selectionStart, this);
        if (dialog.exec() != QDialog::Accepted)
            return false;
        choice = dialog.choice();
    }
    const qint64 from = choice.selectionOnly && selection > 0 ? selectionStart : 0;
    const qint64 length = choice.selectionOnly && selection > 0 ? selection : document->size();
    if (length > BinaryText::kMaxSpan) {
        QMessageBox::warning(this, tr("Export"), tr("More than %L1 MB cannot be exported as text.").arg(BinaryText::kMaxSpan >> 20));
        return false;
    }
    if (choice.options.header.isEmpty())
        choice.options.header = document->displayName().toUtf8().left(60);
    QString error;
    const QByteArray text = BinaryText::encode(choice.kind, document->read(from, length), choice.options, &error);
    if (!error.isEmpty()) {
        if (path.isEmpty())
            QMessageBox::warning(this, tr("Export"), error);
        return false;
    }
    QString target = path;
    if (target.isEmpty()) {
        const QString suffix = BinaryTextDialog::suffix(choice.kind);
        const QFileInfo info(document->filePath());
        const QString suggested = document->filePath().isEmpty() ? document->displayName() + QLatin1Char('.') + suffix
                                                                 : info.absolutePath() + QLatin1Char('/') + info.completeBaseName()
                                                                       + QLatin1Char('.') + suffix;
        target = QFileDialog::getSaveFileName(this, tr("Export as %1").arg(BinaryText::name(choice.kind)), suggested,
                                              tr("%1 files (*.%2);;All files (*)").arg(BinaryText::name(choice.kind), suffix));
        if (target.isEmpty())
            return false;
    }
    QSaveFile file(target);
    if (!file.open(QIODevice::WriteOnly) || file.write(text) != text.size() || !file.commit()) {
        if (path.isEmpty())
            QMessageBox::warning(this, tr("Export"), tr("%1 could not be written.").arg(QDir::toNativeSeparators(target)));
        return false;
    }
    statusBar()->showMessage(tr("Exported %1").arg(QDir::toNativeSeparators(target)), 5000);
    return true;
}

bool MainWindow::exportPdf(const QString &path)
{
    const EditorView *view = currentView();
    if (!checkPrintable(view))
        return false;
    QString target = path;
    if (target.isEmpty()) {
        const QString suggested = view->document()->filePath().isEmpty()
                                      ? view->document()->displayName() + QStringLiteral(".pdf")
                                      : QFileInfo(view->document()->filePath()).absolutePath() + QLatin1Char('/')
                                            + QFileInfo(view->document()->filePath()).completeBaseName() + QStringLiteral(".pdf");
        target = QFileDialog::getSaveFileName(this, tr("Export as PDF"), suggested, tr("PDF files (*.pdf)"));
        if (target.isEmpty())
            return false;
    }
    const PrintSettings &settings = m_settings->values().print;
    QPdfWriter writer(target);
    writer.setTitle(view->document()->displayName());
    writer.setCreator(QStringLiteral("w+"));
    writer.setResolution(300);
    const QString size = settings.pdfPageSize;
    writer.setPageSize(QPageSize(size == QLatin1String("A3")       ? QPageSize::A3
                                 : size == QLatin1String("A5")     ? QPageSize::A5
                                 : size == QLatin1String("Letter") ? QPageSize::Letter
                                 : size == QLatin1String("Legal")  ? QPageSize::Legal
                                                                   : QPageSize::A4));
    DocumentPrinter printing(printSource(view, false, view->settings(), languageFormats()), settings);
    QGuiApplication::setOverrideCursor(Qt::WaitCursor);
    const bool written = printing.print(writer);
    QGuiApplication::restoreOverrideCursor();
    if (!written && path.isEmpty())
        QMessageBox::warning(this, tr("Export as PDF"), tr("%1 could not be written.").arg(QDir::toNativeSeparators(target)));
    else if (written)
        statusBar()->showMessage(tr("Exported %1").arg(QDir::toNativeSeparators(target)), 5000);
    return written;
}

bool MainWindow::exportHtml(const QString &path, const HtmlExportChoice *given)
{
    const EditorView *view = currentView();
    if (!view)
        return false;
    const Document *document = view->document();
    if (document->isIndexing() || document->size() > Reformat::kMaxBytes) {
        statusBar()->showMessage(tr("The document is too large for the HTML export (at most %1 MB).").arg(Reformat::kMaxBytes / (1024 * 1024)), 8000);
        return false;
    }
    FormatPlugin *format = view->format();
    const bool renderable = format && format->extension(kHtmlExporterExtension);
    HtmlExportChoice choice;
    if (given) {
        choice = *given;
    } else {
        choice = {m_htmlRendered, m_htmlLineNumbers, m_htmlToc, m_htmlEmbed};
        // The options: rendered or source (when the format can be rendered), and what each has.
        QDialog dialog(this);
        dialog.setObjectName(QStringLiteral("exportHtmlDialog"));
        dialog.setWindowTitle(tr("Export as HTML"));
        auto *layout = new QVBoxLayout(&dialog);
        auto *rendered = new QRadioButton(tr("As a page, rendered like on GitHub"), &dialog);
        auto *source = new QRadioButton(tr("As text in the editor's colors"), &dialog);
        auto *toc = new QCheckBox(tr("Table of contents of the headings"), &dialog);
        auto *embed = new QCheckBox(tr("Embed images (one file to pass on)"), &dialog);
        auto *numbers = new QCheckBox(tr("Line numbers"), &dialog);
        rendered->setChecked(choice.rendered && renderable);
        source->setChecked(!rendered->isChecked());
        toc->setChecked(choice.tableOfContents);
        embed->setChecked(choice.embedImages);
        numbers->setChecked(choice.lineNumbers);
        if (renderable) {
            layout->addWidget(rendered);
            auto *renderedOptions = new QVBoxLayout;
            renderedOptions->setContentsMargins(24, 0, 0, 0);
            renderedOptions->addWidget(toc);
            renderedOptions->addWidget(embed);
            layout->addLayout(renderedOptions);
            layout->addWidget(source);
        }
        auto *sourceOptions = new QVBoxLayout;
        sourceOptions->setContentsMargins(renderable ? 24 : 0, 0, 0, 0);
        sourceOptions->addWidget(numbers);
        layout->addLayout(sourceOptions);
        layout->addWidget(new QLabel(tr("The page has its style sheet inside and follows the reader's light or dark mode."), &dialog));
        const auto update = [&] {
            toc->setEnabled(rendered->isChecked());
            embed->setEnabled(rendered->isChecked());
            numbers->setEnabled(!rendered->isChecked() || !renderable);
        };
        connect(rendered, &QRadioButton::toggled, &dialog, update);
        update();
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        buttons->button(QDialogButtonBox::Ok)->setText(tr("Export..."));
        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        layout->addWidget(buttons);
        if (dialog.exec() != QDialog::Accepted)
            return false;
        choice = {rendered->isChecked() && renderable, numbers->isChecked(), toc->isChecked(), embed->isChecked()};
        if (renderable) // the choice of a renderable format is kept for the next one
            m_htmlRendered = choice.rendered;
        m_htmlLineNumbers = choice.lineNumbers;
        m_htmlToc = choice.tableOfContents;
        m_htmlEmbed = choice.embedImages;
    }
    QString target = path;
    if (target.isEmpty()) {
        const QString suggested = document->filePath().isEmpty()
                                      ? document->displayName() + QStringLiteral(".html")
                                      : QFileInfo(document->filePath()).absolutePath() + QLatin1Char('/')
                                            + QFileInfo(document->filePath()).completeBaseName() + QStringLiteral(".html");
        target = QFileDialog::getSaveFileName(this, tr("Export as HTML"), suggested, tr("Web pages (*.html *.htm)"));
        if (target.isEmpty())
            return false;
    }
    // The text as UTF-8 (the page is UTF-8 whatever the document's encoding).
    const QByteArray text = decodeToString(document->read(0, document->size()), document->textEncoding()).toUtf8();
    HtmlPage::Options options;
    options.rendered = choice.rendered && renderable;
    options.lineNumbers = choice.lineNumbers;
    options.tableOfContents = choice.tableOfContents;
    options.embedImages = choice.embedImages;
    const QString directory = document->filePath().isEmpty() ? QString() : QFileInfo(document->filePath()).absolutePath();
    QGuiApplication::setOverrideCursor(Qt::WaitCursor);
    const QString html = HtmlPage::build(text, format, m_formats, options, QFileInfo(document->displayName()).fileName(), directory);
    QGuiApplication::restoreOverrideCursor();
    QSaveFile file(target);
    const bool written = file.open(QIODevice::WriteOnly) && file.write(html.toUtf8()) >= 0 && file.commit();
    if (!written && path.isEmpty())
        QMessageBox::warning(this, tr("Export as HTML"), tr("%1 could not be written.").arg(QDir::toNativeSeparators(target)));
    else if (written)
        statusBar()->showMessage(tr("Exported %1").arg(QDir::toNativeSeparators(target)), 5000);
    return written;
}

void MainWindow::offerFileAssociations()
{
    if (m_settings->values().associationsOffered)
        return;
    FileAssociationsOffer offer(this);
    offer.exec();
    AppSettingsValues values = m_settings->values();
    switch (offer.answer()) {
    case FileAssociationsOffer::Answer::Later:
        return; // asked again at the next start
    case FileAssociationsOffer::Answer::Never:
        break;
    case FileAssociationsOffer::Answer::SetUp: {
        values.associationContextMenu = int(offer.contextMenu() ? AssociationOptions::ContextMenu::AllFiles
                                                                : AssociationOptions::ContextMenu::Off);
        values.associationOpenWith = offer.openWith();
        QString error;
        if (!registerAssociations(associationOptions(values), false, &error))
            QMessageBox::warning(this, tr("File Associations"), error);
        break;
    }
    }
    values.associationsOffered = true;
    m_settings->setValues(values);
}

void MainWindow::offerNetworkMode()
{
    if (m_settings->values().networkAsked)
        return;
    QMessageBox box(QMessageBox::Question, tr("Internet Access"),
                    tr("Does this computer have access to the Internet?"), QMessageBox::NoButton, this);
    box.setInformativeText(tr("In offline mode w+ never connects to the Internet by itself: spelling dictionaries "
                              "are not downloaded (German and English come with w+) and \"Search on the Internet\" "
                              "is hidden. API requests work in both modes.\n\nYou can change this later in "
                              "Preferences > Network."));
    QPushButton *online = box.addButton(tr("&Online"), QMessageBox::AcceptRole);
    QPushButton *offline = box.addButton(tr("O&ffline Mode"), QMessageBox::RejectRole);
    online->setObjectName(QStringLiteral("networkOnline"));
    offline->setObjectName(QStringLiteral("networkOffline"));
    box.setDefaultButton(online);
    box.exec();
    AppSettingsValues values = m_settings->values();
    values.offline = box.clickedButton() == offline;
    values.networkAsked = true;
    m_settings->setValues(values);
}

QStringList MainWindow::recentFiles() const
{
    return m_settings->storage().value(QStringLiteral("recent/files")).toStringList();
}

void MainWindow::addRecentFile(const QString &path)
{
    const int limit = m_settings->values().recentFilesCount;
    if (limit <= 0 || path.isEmpty())
        return;
    // Downloaded copies (web pages, files on servers) are not the user's files.
    const QString clean0 = QFileInfo(path).absoluteFilePath();
    for (const QString &copies : {RemoteFiles::copiesFolder(),
                                  QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation)).filePath(QStringLiteral("wplus-web"))})
        if (clean0.startsWith(QFileInfo(copies).absoluteFilePath() + QLatin1Char('/')))
            return;
    QStringList files = recentFiles();
    const QString clean = QDir::cleanPath(path);
    files.erase(std::remove_if(files.begin(), files.end(),
                               [&](const QString &file) { return QFileInfo(file) == QFileInfo(clean); }),
                files.end());
    files.prepend(clean);
    while (files.size() > limit)
        files.removeLast();
    m_settings->storage().setValue(QStringLiteral("recent/files"), files);
}

void MainWindow::fillRecentMenu()
{
    m_recentMenu->clear();
    const QStringList files = recentFiles();
    int number = 0;
    for (const QString &file : files) {
        if (++number > m_settings->values().recentFilesCount)
            break;
        // "&1 C:\path\file.txt": a number to choose it with the keyboard (1 to 9, then 0).
        const QString prefix = number <= 10 ? QStringLiteral("&%1 ").arg(number % 10) : QString();
        QString shown = QDir::toNativeSeparators(file);
        shown.replace(QLatin1Char('&'), QLatin1String("&&"));
        QAction *action = m_recentMenu->addAction(prefix + shown);
        action->setObjectName(QStringLiteral("recentFile"));
        action->setEnabled(QFileInfo::exists(file));
        connect(action, &QAction::triggered, this, [this, file] { openFiles({file}); });
    }
    if (files.isEmpty())
        m_recentMenu->addAction(tr("(no files yet)"))->setEnabled(false);
    m_recentMenu->addSeparator();
    QAction *clear = m_recentMenu->addAction(tr("&Clear List"));
    clear->setObjectName(QStringLiteral("clearRecentFiles"));
    clear->setEnabled(!files.isEmpty());
    connect(clear, &QAction::triggered, this, [this] { m_settings->storage().remove(QStringLiteral("recent/files")); });
}

void MainWindow::openWithDialog()
{
    const EditorView *view = currentView();
    const QString directory = view && !view->document()->filePath().isEmpty()
                                  ? QFileInfo(view->document()->filePath()).absolutePath()
                                  : QString();
    openFiles(QFileDialog::getOpenFileNames(this, tr("Open"), directory));
}

bool MainWindow::save(EditorView *view)
{
    if (!view)
        return false;
    Document *document = view->document();
    if (document->filePath().isEmpty())
        return saveAs(view);
    QString error;
    if (!saveTo(view, document->filePath(), &error)) {
        QMessageBox::warning(this, tr("Save"), tr("Cannot save %1:\n%2").arg(document->displayName(), error));
        return false;
    }
    return true;
}

bool MainWindow::saveTo(EditorView *view, const QString &path, QString *error)
{
    if (!saveDocument(view->document(), path, error))
        return false;
    // A copy of a file on a server: it goes back there. If that fails, the text counts as
    // unsaved again (the copy on this computer is written).
    if (const QUrl address = m_remoteFiles ? m_remoteFiles->addressOf(path) : QUrl(); address.isValid()) {
        QString problem;
        if (!m_remoteFiles->upload(path, address, &problem)) {
            view->document()->markUnsaved();
            if (error)
                *error = problem.isEmpty() ? tr("The upload to %1 was cancelled.").arg(address.host())
                                           : tr("The upload to %1 failed: %2").arg(RemoteFiles::displayAddress(address), problem);
            return false;
        }
        statusBar()->showMessage(tr("Uploaded to %1").arg(RemoteFiles::displayAddress(address)), 5000);
    }
    m_external.remove(view); // the file is ours again
    watchFiles();
    updateExternalChangeUi();
    return true;
}

bool MainWindow::saveAs(EditorView *view)
{
    if (!view)
        return false;
    Document *document = view->document();
    const QString suggestion = document->filePath().isEmpty() ? document->displayName() : document->filePath();
    const QString path = QFileDialog::getSaveFileName(this, tr("Save As"), suggestion);
    if (path.isEmpty())
        return false;
    QString error;
    if (!saveTo(view, path, &error)) {
        QMessageBox::warning(this, tr("Save As"),
                             tr("Cannot save %1:\n%2").arg(QDir::toNativeSeparators(path), error));
        return false;
    }
    return true;
}

bool MainWindow::maybeSave(EditorView *view)
{
    if (!view->document()->isModified())
        return true;
    m_tabs->setCurrentWidget(view);
    const auto answer = QMessageBox::question(
        this, tr("Save Changes"), tr("Save changes to %1?").arg(view->document()->displayName()),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    if (answer == QMessageBox::Save)
        return save(view);
    return answer == QMessageBox::Discard;
}

bool MainWindow::closeComparePage(ComparePage *page)
{
    // Files opened only for the comparison and changed there: save them?
    for (const bool left : {true, false}) {
        Document *document = page->document(left);
        if (!page->owns(document) || !document->isModified() || document->filePath().isEmpty())
            continue;
        const auto answer = QMessageBox::question(this, tr("Save Changes"), tr("Save changes to %1?").arg(document->displayName()),
                                                  QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
        if (answer == QMessageBox::Cancel)
            return false;
        if (answer == QMessageBox::Save) {
            QString error;
            if (!saveDocument(document, document->filePath(), &error)) {
                QMessageBox::warning(this, tr("Save"), tr("Cannot save %1:\n%2").arg(document->displayName(), error));
                return false;
            }
        }
    }
    const int index = m_tabs->indexOf(page);
    if (index >= 0)
        m_tabs->removeTab(index);
    delete page;
    return true;
}

bool MainWindow::closeComparesOf(const Document *document)
{
    for (int i = m_tabs->count() - 1; i >= 0; --i) {
        auto *compare = qobject_cast<ComparePage *>(m_tabs->widget(i));
        if (compare && (compare->document(true) == document || compare->document(false) == document)
            && !closeComparePage(compare))
            return false;
    }
    return true;
}

EditorView *MainWindow::tabViewOf(const Document *document) const
{
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (EditorView *view = viewAt(i); view && view->document() == document)
            return view;
    }
    return nullptr;
}

EditorView *MainWindow::tabEditor(int index)
{
    if (dynamic_cast<RestoredTab *>(m_tabs->widget(index)))
        loadRestoredTab(index);
    return viewAt(index);
}

ComparePage *MainWindow::openCompare(Document *left, bool leftOwned, const QString &leftTitle, Document *right, bool rightOwned,
                                     const QString &rightTitle)
{
    const auto prepare = [this](EditorView *view) {
        installContextMenu(view);
        view->setDisplayFilters(m_filters);
        view->setInlineSuggestionProviders(m_inlineProviders);
        view->setSettings(m_settings->values().editor);
        view->setZoomPercent(m_settings->values().zoomPercent);
        applyFormat(view);
        connect(view, &EditorView::caretPositionChanged, this, [this, view] {
            if (view == currentView()) {
                updateActions();
                updateStatusBar();
            }
        });
        connect(view->document(), &Document::undoAvailabilityChanged, this, &MainWindow::updateActions);
    };
    auto *page = new ComparePage({left, leftOwned, leftTitle}, {right, rightOwned, rightTitle}, prepare, m_tabs);
    connect(page, &ComparePage::message, this, [this](const QString &text) { statusBar()->showMessage(text, 5000); });
    connect(page, &ComparePage::closeWanted, this, [this, page] {
        QTimer::singleShot(0, this, [this, guard = QPointer<ComparePage>(page)] {
            if (guard)
                closeComparePage(guard);
        });
    });
    connect(page, &ComparePage::decided, this, [this, page](bool takeDisk) {
        // The change on disk is decided: no notice any more; then the comparison closes.
        for (const bool left : {true, false}) {
            if (page->owns(page->document(left)))
                continue;
            if (EditorView *view = tabViewOf(page->document(left)); view && m_external.contains(view))
                keepDespiteExternalChange(view); // the file as it is now counts as known
        }
        statusBar()->showMessage(takeDisk ? tr("The version on disk was taken over; save to keep it.")
                                          : tr("Your version was kept; saving it overwrites the file."),
                                 8000);
        QTimer::singleShot(0, this, [this, guard = QPointer<ComparePage>(page)] {
            if (guard)
                closeComparePage(guard);
        });
    });
    connect(page, &ComparePage::compared, this, [this, page] {
        if (page == currentCompare())
            m_compareActions->update();
    });
    connect(page, &ComparePage::hexCaretMoved, this, [this, page] {
        if (page == currentCompare())
            updateStatusBar();
    });
    connect(page, &ComparePage::activeViewChanged, this, [this, page] {
        if (page != currentCompare())
            return;
        updateActions();
        updateStatusBar();
        updateEncodingMenu();
        m_formatBar->setView(currentView());
    });
    // Binary files are compared byte by byte.
    if (looksBinary(left->read(0, 8192)) || looksBinary(right->read(0, 8192)))
        page->setByteMode(true);
    // Two pictures: pixel by pixel.
    m_graphicActions->prepareCompare(page);
    connect(page, &ComparePage::compared, m_graphicActions, [this, page] {
        if (page == currentCompare())
            m_graphicActions->update();
    });
    const int index = m_tabs->addTab(page, page->title());
    m_tabs->setTitle(index, page->title(), QString());
    m_tabs->setTabToolTip(index, page->toolTip());
    m_tabs->setCurrentIndex(index);
    return page;
}

void MainWindow::applyCallFormats(DocumentPage *page, const ApiCall &call)
{
    const std::pair<QString, QString> formats[] = {{QStringLiteral("response"), call.responseBinary ? QString() : call.responseTextFormat()},
                                                   {QStringLiteral("request"), call.requestFormat}};
    for (const auto &[part, format] : formats) {
        if (EditorView *view = page->partView(part); view && view->property(kFormatProperty).toString() != format) {
            view->setProperty(kFormatProperty, format);
            applyFormat(view);
        }
    }
}

EditorView *MainWindow::openCallDocument(const ApiCall &call, const ApiRequest &sent, bool fromHistory)
{
    QString title = call.summary.isEmpty() ? call.apiName : QStringLiteral("%1 (%2)").arg(call.apiName, call.summary);
    if (fromHistory)
        title = tr("%1 [%2]").arg(title, QLocale().toString(call.time, QLocale::ShortFormat));
    auto *document = new Document;
    document->setUntitledName(title);
    document->insert(0, call.responseText());
    document->breakUndoGroup();
    document->markUnmodified(); // a response: closing it does not ask
    EditorView *view = addDocument(document, -1, {}, call.responseBinary ? QString() : call.responseTextFormat());
    view->setProperty("wplusApi", call.apiId);
    DocumentPage *page = DocumentPage::of(view);
    // The other parts get editors like any other (settings, format, status bar).
    const auto makeView = [this, apiId = call.apiId](Document *partDocument, const QString &format) {
        auto *partView = new EditorView(partDocument);
        partDocument->setParent(partView);
        partView->setProperty(kFormatProperty, format);
        partView->setProperty("wplusApi", apiId);
        prepareView(partView); // also the window's theme and the context menu
        applyFormat(partView);
        connect(partView, &EditorView::caretPositionChanged, this, [this, partView] {
            if (partView == currentView()) {
                updateActions();
                updateStatusBar();
            }
        });
        connect(partDocument, &Document::undoAvailabilityChanged, this, &MainWindow::updateActions);
        return partView;
    };
    auto *controller = new ApiCallController(page, makeView);
    controller->show(call, sent);
    controller->setReadOnlyCall(fromHistory);
    connect(page, &DocumentPage::partChanged, this, [this, page] {
        if (page == currentPage())
            onPartChanged();
    });
    connect(controller, &ApiCallController::sendAgainRequested, this, [this, controller] {
        m_apiActions->runWith(controller->call().apiId, controller->call().values, controller->page());
    });
    connect(controller, &ApiCallController::sendRequested, this, [this, controller] {
        QString error;
        const std::optional<ApiRequest> request = controller->editedRequest(&error);
        if (!request) {
            QMessageBox::warning(this, tr("Send"), error);
            controller->page()->setCurrentPart(QStringLiteral("requestHeader"));
            return;
        }
        m_apiActions->sendEdited(controller->call(), *request, controller->page());
    });
    // Images, PDF, archives: the hex view (showing them comes later).
    if (call.responseBinary)
        page->setMode(DocumentPage::Mode::Hex);
    updateApiEnvironmentLabel();
    return view;
}

void MainWindow::showApiCall(const ApiCall &call, const ApiRequest &sent, QObject *target)
{
    statusBar()->showMessage(tr("%1: %2").arg(call.apiName, call.statusSummary()), 8000);
    // Sent from a call document: the answer replaces the one there (the old one is in the history).
    if (auto *page = qobject_cast<DocumentPage *>(target)) {
        if (ApiCallController *controller = ApiCallController::of(page)) {
            controller->show(call, sent);
            applyCallFormats(page, call);
            if (call.responseBinary)
                page->setMode(DocumentPage::Mode::Hex);
            m_tabs->setCurrentWidget(page);
            updateStatusBar();
            return;
        }
    }
    // A document of the same API is open: compare its answer with the new one; an older
    // comparison of this API makes room for the new one.
    EditorView *existing = nullptr;
    for (int i = 0; i < m_tabs->count() && !existing; ++i) {
        const ApiCallController *controller = ApiCallController::of(pageAt(i));
        if (EditorView *view = viewAt(i); view && view->property("wplusApi").toString() == call.apiId
                                            && !(controller && controller->sendButton() && controller->sendButton()->isHidden()))
            existing = view;
    }
    if (!existing) {
        openCallDocument(call, sent, false);
        return;
    }
    if (ComparePage *old = m_apiCompares.value(call.apiId))
        closeComparePage(old);
    const QString title = call.summary.isEmpty() ? call.apiName : QStringLiteral("%1 (%2)").arg(call.apiName, call.summary);
    auto *document = new Document;
    document->setUntitledName(title);
    document->insert(0, call.responseText());
    document->breakUndoGroup();
    document->markUnmodified();
    ComparePage *page = openCompare(existing->document(), false, existing->document()->displayName(), document, true, title);
    page->left()->setProperty("wplusApi", call.apiId);
    page->right()->setProperty("wplusApi", call.apiId);
    page->left()->setProperty(kFormatProperty, existing->property(kFormatProperty));
    applyFormat(page->left());
    page->right()->setProperty(kFormatProperty, call.responseTextFormat());
    applyFormat(page->right());
    if (DocumentPage *existingPage = DocumentPage::of(existing); existingPage && ApiCallController::of(existingPage))
        addCallParts(page, existingPage, true, call);
    page->takeFormats();
    if (page->canFormat())
        page->setFormatted(true);
    m_apiCompares.insert(call.apiId, page);
}

void MainWindow::addCallParts(ComparePage *compare, DocumentPage *page, bool pageLeft, const ApiCall &other)
{
    std::vector<ComparePage::PartPair> parts;
    for (const QString &id : ApiCallController::partIds()) {
        ComparePage::PartPair pair;
        pair.title = ApiCallController::partTitle(id);
        pair.format = ApiCallController::partFormat(other, id);
        if (id != QLatin1String("response")) { // the first pair is the one already shown
            auto *document = new Document;
            document->insert(0, ApiCallController::partText(other, id));
            document->breakUndoGroup();
            document->markUnmodified();
            document->setWriteProtected(true);
            Document *shown = page->partView(id)->document();
            pair.left = pageLeft ? shown : document;
            pair.right = pageLeft ? document : shown;
            pair.leftOwned = !pageLeft;
            pair.rightOwned = pageLeft;
        }
        parts.push_back(pair);
    }
    compare->setParts(std::move(parts), [this, apiId = other.apiId](EditorView *view, const QString &format) {
        view->setProperty("wplusApi", apiId);
        view->setProperty(kFormatProperty, format);
        applyFormat(view);
    });
}

void MainWindow::reformatDocument(bool pretty)
{
    EditorView *view = currentView();
    if (!view || !view->format() || !Reformat::supports(view->format()->formatId()))
        return;
    Document *document = view->document();
    if (document->isReadOnly()) {
        statusBar()->showMessage(tr("The document is read-only."), 5000);
        return;
    }
    if (document->isIndexing() || document->size() > Reformat::kMaxBytes) {
        statusBar()->showMessage(tr("The document is too large to be reformatted (at most %1 MB).").arg(Reformat::kMaxBytes / (1024 * 1024)), 8000);
        return;
    }
    Reformat::Options options;
    options.style = pretty ? Reformat::Style::Pretty : Reformat::Style::Compact;
    options.indent = QByteArray(std::max(1, m_settings->values().editor.tabWidth), ' ');
    options.newline = document->lineEnding() == Document::LineEnding::CRLF ? QByteArray("\r\n") : QByteArray("\n");
    const Reformat::Result result = Reformat::byFormat(view->format()->formatId(), document->read(0, document->size()), options);
    if (!result.ok) {
        QMessageBox::warning(this, pretty ? tr("Apply Formatting") : tr("Remove White Space"),
                             tr("The text cannot be reformatted: %1").arg(result.error));
        return;
    }
    if (result.text == document->read(0, document->size())) {
        statusBar()->showMessage(tr("The text is formatted like that already."), 5000);
        return;
    }
    // One step to undo.
    document->breakUndoGroup();
    document->replace(0, document->size(), result.text);
    document->breakUndoGroup();
    view->setSelection(0, 0);
    statusBar()->showMessage(pretty ? tr("Formatting applied (Ctrl+Z undoes it).") : tr("White space removed (Ctrl+Z undoes it)."), 5000);
}

bool MainWindow::sortCsv(bool descending)
{
    EditorView *view = currentView();
    if (!view)
        return false;
    const BlockDecoration *block = view->csvBlock();
    Document *document = view->document();
    if (!block || block->language.size() != 1) {
        statusBar()->showMessage(tr("Analyzing the columns..."), 3000);
        return false;
    }
    if (document->isReadOnly()) {
        statusBar()->showMessage(tr("The document is read-only."), 5000);
        return false;
    }
    if (document->size() > Reformat::kMaxBytes) {
        statusBar()->showMessage(tr("The document is too large to be sorted (at most %1 MB).").arg(Reformat::kMaxBytes / (1024 * 1024)), 8000);
        return false;
    }
    // The column of the cursor, or in the table view the column of its current cell.
    const CsvTableView *table = csvTable();
    const int column = table ? table->table()->currentIndex().column() : view->csvColumnAt(view->caretPosition());
    if (column < 0) {
        statusBar()->showMessage(tr("Put the cursor into the column to sort by."), 5000);
        return false;
    }
    const QByteArray text = document->read(0, document->size());
    const auto sorted = CsvSort::sort(text, char(block->language[0].unicode()), column, descending, view->csvHeaderShown());
    if (!sorted || *sorted == text)
        return false;
    // One undo step; the cursor stays in the same column of the first data row.
    const qint64 caretLine = view->csvHeaderShown() ? 1 : 0;
    document->breakUndoGroup();
    document->replace(0, document->size(), *sorted);
    document->breakUndoGroup();
    const qint64 start = document->lineStart(std::min<qint64>(caretLine, document->lineCount() - 1));
    view->setSelection(start, start);
    statusBar()->showMessage(descending ? tr("Sorted by column %1, Z-A.").arg(column + 1) : tr("Sorted by column %1, A-Z.").arg(column + 1), 4000);
    return true;
}

CsvTableView *MainWindow::csvTable() const
{
    const EditorView *view = currentView();
    const DocumentPage *page = view ? DocumentPage::of(view) : nullptr;
    return page ? qobject_cast<CsvTableView *>(page->alternateView()) : nullptr;
}

void MainWindow::setCsvTableShown(bool on)
{
    EditorView *current = currentView();
    DocumentPage *page = current ? DocumentPage::of(current) : nullptr;
    if (!page || (csvTable() != nullptr) == on) {
        updateActions();
        return;
    }
    if (!on) {
        page->setAlternateView(nullptr);
    } else {
        EditorView *view = page->editor();
        auto *table = new CsvTableView(view, m_filters);
        connect(table, &CsvTableView::showInText, this, [this, page, view](qint64 offset) {
            page->setAlternateView(nullptr);
            view->setSelection(offset, offset);
            view->setFocus();
            updateActions();
            scheduleSessionSave();
        });
        page->setAlternateView(table);
    }
    updateActions();
    scheduleSessionSave();
}

void MainWindow::setCsvHeader(bool on)
{
    if (EditorView *view = currentView()) {
        view->setCsvHeader(on);
        scheduleSessionSave();
    }
    updateActions();
}

void MainWindow::sortKeys(bool descending)
{
    EditorView *view = currentView();
    if (!view || !view->format() || !KeySort::supports(view->format()->formatId()))
        return;
    Document *document = view->document();
    if (document->isReadOnly()) {
        statusBar()->showMessage(tr("The document is read-only."), 5000);
        return;
    }
    DocumentStructure *structure = view->structure();
    if (structure->isPending()) { // sort the text as it is now: wait for its tree
        statusBar()->showMessage(tr("Analyzing the structure..."));
        delete m_sortWait;
        auto *wait = new QObject(this);
        m_sortWait = wait;
        QPointer<EditorView> target(view);
        structure->whenReady(wait, [this, wait, target, descending] {
            wait->deleteLater();
            if (target && currentView() == target)
                sortKeys(descending);
        });
        return;
    }
    const std::shared_ptr<const StructureTree> tree = structure->tree();
    if (!tree) {
        statusBar()->showMessage(tr("The document is too large for the structure analysis (see Preferences > Performance)."), 8000);
        return;
    }
    const QByteArray text = document->read(0, document->size());
    const qint64 selectionStart = view->selectionStart();
    const qint64 selectionEnd = view->selectionEnd();
    const bool selection = view->hasSelection();
    const Encoding encoding = internalEncoding(document->textEncoding());
    const KeySort::Result result = KeySort::sort(*tree, text, view->format()->formatId(), selection ? selectionStart : 0,
                                                 selection ? selectionEnd : text.size(),
                                                 descending ? KeySort::Order::Descending : KeySort::Order::Ascending,
                                                 [encoding](QByteArrayView bytes) { return decodeToString(bytes.toByteArray(), encoding); });
    if (!result.ok) {
        QMessageBox::warning(this, tr("Sort Keys"), result.error);
        return;
    }
    if (result.moved == 0 || result.text == text) {
        statusBar()->showMessage(tr("The keys are in this order already."), 5000);
        return;
    }
    // Only the part that changed, as one step to undo; the text keeps its length.
    qint64 prefix = 0;
    while (prefix < text.size() && text[prefix] == result.text[prefix])
        ++prefix;
    qint64 suffix = 0;
    while (suffix < text.size() - prefix && text[text.size() - 1 - suffix] == result.text[text.size() - 1 - suffix])
        ++suffix;
    const qint64 length = text.size() - prefix - suffix;
    document->breakUndoGroup();
    document->replace(prefix, length, result.text.mid(prefix, length));
    document->breakUndoGroup();
    view->setSelection(selectionStart, selectionEnd);
    statusBar()->showMessage(tr("%n key(s) moved (Ctrl+Z undoes it).", nullptr, result.moved), 5000);
}

void MainWindow::onPartChanged()
{
    updateActions();
    updateStatusBar();
    updateEncodingMenu();
    m_formatBar->setView(currentView());
    updateViewMode();
    followCurrentViewInPanels();
    trackJump();
    if (DocumentPage *page = currentPage())
        page->setFocusToView();
}

ComparePage *MainWindow::proposeChange(const QString &title, const QString &text, qint64 start, qint64 end)
{
    return proposeFor(currentCompare() ? nullptr : currentView(), title, text, start, end);
}

int MainWindow::documentTab(const QString &document) const
{
    if (document.isEmpty())
        return -1;
    const QFileInfo wanted(document);
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (!pageAt(i) && !dynamic_cast<RestoredTab *>(m_tabs->widget(i)))
            continue;
        const QString path = tabFilePath(i);
        if (!path.isEmpty() && wanted.isAbsolute() && QFileInfo(path) == wanted)
            return i;
        if (path.isEmpty()) {
            if (EditorView *view = viewAt(i); view && view->document()->displayName() == document)
                return i;
        }
    }
    // A name of a saved document ("a.txt") when it is the only one with that name.
    int found = -1;
    for (int i = 0; i < m_tabs->count(); ++i) {
        if ((pageAt(i) || dynamic_cast<RestoredTab *>(m_tabs->widget(i))) && !tabFilePath(i).isEmpty()
            && QFileInfo(tabFilePath(i)).fileName() == document) {
            if (found >= 0)
                return -1;
            found = i;
        }
    }
    return found;
}

std::vector<OpenDocument> MainWindow::openDocumentList()
{
    std::vector<OpenDocument> list;
    EditorView *active = currentCompare() ? nullptr : currentView();
    for (int i = 0; i < m_tabs->count(); ++i) {
        const bool restored = dynamic_cast<RestoredTab *>(m_tabs->widget(i)) != nullptr;
        if (!pageAt(i) && !restored)
            continue;
        OpenDocument entry;
        entry.filePath = tabFilePath(i);
        entry.name = m_tabs->tabText(i);
        if (EditorView *view = viewAt(i)) {
            Document *document = view->document();
            entry.name = document->displayName();
            entry.size = document->size();
            entry.modified = document->isModified();
            entry.active = view == active || (active && active->document() == document);
            if (const FormatPlugin *format = view->format())
                entry.formatId = format->formatId();
            entry.proposal = !m_proposals.value(document).isNull();
        }
        list.push_back(entry);
    }
    return list;
}

std::optional<QString> MainWindow::openDocumentText(const QString &document)
{
    const int index = documentTab(document);
    EditorView *view = index >= 0 ? tabEditor(index) : nullptr;
    if (!view || view->document()->size() > 16 * 1024 * 1024)
        return std::nullopt;
    const Document *d = view->document();
    return decodeToString(d->read(0, d->size()), d->textEncoding());
}

void MainWindow::documentStructure(const QString &document, const QString &path, int maxEntries,
                                   std::function<void(const StructureAnswer &)> done)
{
    const int index = document.isEmpty() ? -1 : documentTab(document);
    EditorView *view = document.isEmpty() ? (currentCompare() ? nullptr : currentView()) : index >= 0 ? tabEditor(index) : nullptr;
    answerStructure(this, view, path, maxEntries, std::move(done));
}

std::vector<ApiRequestInfo> MainWindow::apiRequestList() const
{
    std::vector<ApiRequestInfo> list;
    if (!m_apiStore)
        return list;
    static const char *const typeNames[] = {"text", "integer", "number", "boolean"};
    std::function<void(const std::vector<ApiNode> &, const QString &)> add = [&](const std::vector<ApiNode> &nodes, const QString &prefix) {
        for (const ApiNode &node : nodes) {
            const QString path = prefix.isEmpty() ? node.name() : prefix + QStringLiteral(" / ") + node.name();
            if (node.group) {
                add(node.children, path);
                continue;
            }
            const ApiDefinition &api = node.api;
            ApiRequestInfo info;
            info.id = api.id;
            info.path = path;
            info.method = api.method;
            info.url = api.url;
            for (const auto &[name, value] : api.headers)
                info.headers << name + QStringLiteral(": ") + value;
            if (api.hasBody()) {
                if (api.bodyKind == ApiDefinition::BodyKind::Raw) {
                    info.body = api.body;
                } else if (api.bodyKind == ApiDefinition::BodyKind::Binary) {
                    info.body = QStringLiteral("(the file %1)").arg(api.bodyFile);
                } else {
                    QStringList fields;
                    for (const ApiFormField &field : api.formFields)
                        fields << field.name + QLatin1Char('=') + (field.file ? QStringLiteral("(file %1)").arg(field.value) : field.value);
                    info.body = fields.join(QLatin1Char('\n'));
                }
            }
            for (const ApiParameter &p : api.parameters) {
                QString text = QStringLiteral("%1 (%2%3)").arg(p.name, QLatin1String(typeNames[int(p.type)]),
                                                               p.required ? QStringLiteral(", required") : QString());
                if (!p.defaultValue.isEmpty())
                    text += QStringLiteral(" default %1").arg(p.defaultValue);
                if (!p.description.isEmpty())
                    text += QStringLiteral(": ") + p.description;
                info.parameters << text;
            }
            list.push_back(std::move(info));
        }
    };
    add(m_apiStore->roots(), {});
    return list;
}

void MainWindow::sendApiRequest(const ApiSendRequest &request, std::function<void(const ApiSendAnswer &)> done)
{
    if (!m_apiActions) {
        ApiSendAnswer answer;
        answer.error = QStringLiteral("There is no API menu here.");
        done(answer);
        return;
    }
    std::optional<ApiDefinition> adHoc;
    if (request.requestId.isEmpty()) {
        ApiDefinition api;
        api.id = QStringLiteral("plugin-request");
        api.name = request.method.toUpper() + QLatin1Char(' ') + request.url;
        api.method = request.method.toUpper();
        api.url = request.url.trimmed();
        for (const QString &header : request.headers) {
            const qsizetype colon = header.indexOf(QLatin1Char(':'));
            if (colon > 0)
                api.headers.emplace_back(header.left(colon).trimmed(), header.mid(colon + 1).trimmed());
        }
        api.body = request.body;
        api.contentType = request.contentType;
        api.timeoutSeconds = std::clamp(request.timeoutSeconds, 1, 600);
        // The values fill {name} placeholders (or become query items) like a menu request's parameters.
        for (auto it = request.values.cbegin(); it != request.values.cend(); ++it) {
            ApiParameter parameter;
            parameter.name = it.key();
            parameter.required = false;
            api.parameters.push_back(parameter);
        }
        if (const QStringList problems = Api::validate(api); !problems.isEmpty()) {
            ApiSendAnswer answer;
            answer.error = problems.join(QLatin1Char(' '));
            done(answer);
            return;
        }
        adHoc = std::move(api);
    } else if (!m_apiStore || !m_apiStore->find(request.requestId)) {
        ApiSendAnswer answer;
        answer.error = QStringLiteral("There is no request %1 in the API menu.").arg(request.requestId);
        done(answer);
        return;
    }
    m_apiActions->runQuietly(request.requestId, request.values, [done = std::move(done)](const ApiActions::QuietResult &result) {
        ApiSendAnswer answer;
        answer.error = result.problem;
        if (const std::optional<ApiCall> &call = result.call) {
            answer.sent = true;
            if (answer.error.isEmpty())
                answer.error = call->error;
            answer.status = call->status;
            answer.reason = QString::fromUtf8(call->reason);
            for (const auto &[name, value] : call->responseHeaders)
                answer.headers << QString::fromUtf8(name + ": " + value);
            answer.body = call->responseBody;
            answer.binary = call->responseBinary;
            answer.elapsedMs = call->elapsedMs;
            answer.method = call->method;
            answer.url = call->url;
        }
        done(answer);
    }, std::move(adHoc));
}

std::optional<QString> MainWindow::proposalText(const QString &document)
{
    const int index = documentTab(document);
    EditorView *view = index >= 0 ? viewAt(index) : nullptr;
    const ComparePage *page = view ? m_proposals.value(view->document()).data() : nullptr;
    if (!page)
        return std::nullopt;
    const Document *copy = page->document(false);
    return decodeToString(copy->read(0, copy->size()), copy->textEncoding());
}

ComparePage *MainWindow::proposeDocumentChange(const QString &document, const QString &title, const QString &text, qint64 start, qint64 end)
{
    if (document.isEmpty())
        return proposeChange(title, text, start, end);
    int index = documentTab(document);
    const QFileInfo file(document);
    if (index < 0 && file.isAbsolute() && file.isFile()) {
        openFiles({document});
        index = documentTab(document);
    } else if (index < 0 && file.isAbsolute() && !file.exists() && file.dir().exists()) {
        // A new file: an empty tab for its path, nothing on disk until the user saves. It
        // closes again when the proposal goes without being taken over.
        auto *created = new Document;
        created->restoreUnsaved(file.absoluteFilePath(), {}, m_settings->values().newDocumentEncoding,
                                m_settings->values().newDocumentLineEnding);
        created->markUnmodified();
        created->setProperty(kNewFileProperty, true);
        addDocument(created);
        index = documentTab(document);
    }
    return proposeFor(index >= 0 ? tabEditor(index) : nullptr, title, text, start, end);
}

ComparePage *MainWindow::proposeFor(EditorView *view, const QString &title, const QString &text, qint64 start, qint64 end)
{
    if (!view)
        return nullptr;
    Document *document = view->document();
    const qint64 size = document->size();
    if (size > 64 * 1024 * 1024)
        return nullptr;
    if (start < 0 || end < start || end > size) {
        start = 0;
        end = size;
    }
    QString proposal = text;
    proposal.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    // The line breaks the text has (a new document says CRLF on Windows, yet may hold LF lines).
    const QByteArray head = document->read(0, std::min<qint64>(size, 64 * 1024));
    const bool crlf = head.contains('\n') ? head.contains("\r\n") : document->lineEnding() == Document::LineEnding::CRLF;
    if (crlf)
        proposal.replace(QStringLiteral("\n"), QStringLiteral("\r\n"));
    const QByteArray bytes = document->read(0, start) + document->encodeText(proposal) + document->read(end, size - end);
    // A proposal open for it already: the new text in its working copy (one undo step there).
    if (ComparePage *open = m_proposals.value(document)) {
        Document *copy = open->document(false);
        copy->breakUndoGroup();
        copy->replace(0, copy->size(), bytes);
        copy->breakUndoGroup();
        open->recompare();
        m_tabs->setCurrentWidget(open);
        return open;
    }
    auto *copy = new Document;
    copy->setUntitledName(document->displayName()); // the same name: the same language
    copy->setInitialEncoding(document->encoding());
    copy->insert(0, bytes);
    ComparePage *page = openCompare(document, false, document->displayName(), copy, true, title);
    page->setProposal(1);
    m_proposals.insert(document, page);
    connect(page, &QObject::destroyed, this, [this, document] {
        if (m_proposals.value(document).isNull())
            m_proposals.remove(document);
        // A new file's empty tab that the proposal did not fill (discarded or closed).
        if (document->property(kNewFileProperty).toBool())
            QTimer::singleShot(0, this, [this, guard = QPointer<Document>(document)] {
                if (!guard || guard->isModified() || guard->size() > 0 || QFileInfo::exists(guard->filePath()))
                    return;
                for (int i = 0; i < m_tabs->count(); ++i)
                    if (EditorView *view = viewAt(i); view && view->document() == guard) {
                        closeTab(i);
                        return;
                    }
            });
    });
    connect(page, &ComparePage::proposalDecided, this, [this, page, document](bool taken) {
        // Decided: a new proposal gets a comparison of its own, not this closing one.
        if (m_proposals.value(document) == page)
            m_proposals.remove(document);
        statusBar()->showMessage(taken ? tr("The proposal was taken over (Edit > Undo takes it back).") : tr("The proposal was discarded."),
                                 8000);
        QTimer::singleShot(0, this, [this, guard = QPointer<ComparePage>(page)] {
            if (guard)
                closeComparePage(guard);
        });
    });
    // The first difference in view once it is compared.
    auto *first = new QMetaObject::Connection;
    *first = connect(page, &ComparePage::compared, this, [page, first] {
        QObject::disconnect(*first);
        delete first;
        page->gotoFirstDifference();
    });
    return page;
}

ComparePage *MainWindow::compareWithDisk(EditorView *view, bool follow)
{
    if (!view)
        return nullptr;
    const QString path = view->document()->filePath();
    auto *disk = new Document;
    Document::LoadOptions options;
    options.encoding = view->document()->encoding();
    QString error;
    if (path.isEmpty() || !disk->load(path, &error, options)) {
        delete disk;
        QMessageBox::warning(this, tr("Compare"), tr("%1 could not be read: %2").arg(QDir::toNativeSeparators(path), error));
        return nullptr;
    }
    disk->setWriteProtected(true);
    ComparePage *page = openCompare(view->document(), false, view->document()->displayName(), disk, true,
                                    tr("%1 (on disk)").arg(QFileInfo(path).fileName()));
    page->setFollowChanges(follow);
    return page;
}

void MainWindow::fillCompareWithMenu(QMenu *menu, int index)
{
    menu->clear();
    const bool isDocument = index >= 0 && (pageAt(index) || dynamic_cast<RestoredTab *>(m_tabs->widget(index)));
    // The other open documents.
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (i == index || !(pageAt(i) || dynamic_cast<RestoredTab *>(m_tabs->widget(i))))
            continue;
        QString name = m_tabs->tabText(i);
        name.replace(QLatin1Char('&'), QStringLiteral("&&"));
        QAction *action = menu->addAction(name);
        action->setObjectName(QStringLiteral("compareWithTab:%1").arg(i));
        action->setEnabled(isDocument);
        connect(action, &QAction::triggered, this, [this, index, i] {
            // Loading a restored tab replaces its widget at the same index.
            EditorView *a = tabEditor(index);
            EditorView *b = tabEditor(i);
            if (!a || !b)
                return;
            openCompare(a->document(), false, a->document()->displayName(), b->document(), false, b->document()->displayName());
        });
    }
    if (!menu->isEmpty())
        menu->addSeparator();
    EditorView *view = isDocument ? viewAt(index) : nullptr;
    const QString path = view ? view->document()->filePath() : QString();
    QAction *saved = menu->addAction(tr("&Saved Version"));
    saved->setObjectName(QStringLiteral("compareWithSaved"));
    saved->setEnabled(view && !path.isEmpty() && QFileInfo::exists(path));
    connect(saved, &QAction::triggered, this, [this, view] { compareWithDisk(view, false); });
    QAction *clipboard = menu->addAction(tr("&Clipboard"));
    clipboard->setObjectName(QStringLiteral("compareWithClipboard"));
    clipboard->setEnabled(view && !QGuiApplication::clipboard()->text().isEmpty());
    connect(clipboard, &QAction::triggered, this, [this, view] {
        auto *copied = new Document;
        copied->setUntitledName(tr("Clipboard"));
        copied->setInitialEncoding(view->document()->encoding());
        copied->insert(0, copied->encodeText(QGuiApplication::clipboard()->text()));
        openCompare(view->document(), false, view->document()->displayName(), copied, true, tr("Clipboard"));
    });
    QAction *file = menu->addAction(tr("&File..."));
    file->setObjectName(QStringLiteral("compareWithFile"));
    file->setEnabled(view != nullptr);
    connect(file, &QAction::triggered, this, [this, view] {
        const QString chosen = QFileDialog::getOpenFileName(this, tr("Compare With"), QFileInfo(view->document()->filePath()).absolutePath());
        if (chosen.isEmpty())
            return;
        // A file that is open already is compared as it is in its tab.
        for (int i = 0; i < m_tabs->count(); ++i) {
            if (QFileInfo(tabFilePath(i)) == QFileInfo(chosen)) {
                if (EditorView *other = tabEditor(i); other && other != view) {
                    openCompare(view->document(), false, view->document()->displayName(), other->document(), false,
                                other->document()->displayName());
                    return;
                }
            }
        }
        auto *document = new Document;
        QString error;
        if (!document->load(chosen, &error)) {
            delete document;
            QMessageBox::warning(this, tr("Compare"), tr("%1 could not be read: %2").arg(QDir::toNativeSeparators(chosen), error));
            return;
        }
        openCompare(view->document(), false, view->document()->displayName(), document, true, document->displayName());
    });
}

bool MainWindow::closeTab(int index)
{
    if (auto *compare = qobject_cast<ComparePage *>(m_tabs->widget(index))) {
        if (!closeComparePage(compare))
            return false;
        scheduleSessionSave();
        return true;
    }
    if (auto *restored = dynamic_cast<RestoredTab *>(m_tabs->widget(index))) {
        if (restored->state.modified) { // load it, so the user can decide about the changes
            m_tabs->setCurrentIndex(index);
            loadRestoredTab(index);
        }
    }
    QWidget *widget = m_tabs->widget(index);
    if (!widget)
        return false;
    if (EditorView *view = viewAt(index); view && !maybeSave(view))
        return false;
    if (EditorView *view = viewAt(index); view && !closeComparesOf(view->document()))
        return false;
    index = m_tabs->indexOf(widget); // closing compare tabs may have moved it
    if (const QString path = m_tabs->info(index).path; !path.isEmpty()) { // Reopen Closed Tab
        const EditorView *closed = viewAt(index);
        m_closedTabs.removeIf([&path](const ClosedTab &tab) { return tab.path == path; });
        m_closedTabs.append({path, closed ? closed->caretPosition() : 0});
        while (m_closedTabs.size() > kClosedTabsKept)
            m_closedTabs.removeFirst();
        m_reopenClosedAction->setEnabled(true);
    }
    const QString id = widget->property(kTabIdProperty).toString();
    m_external.remove(viewAt(index));
    m_externalHidden.remove(viewAt(index));
    m_tabs->removeTab(index);
    widget->deleteLater();
    watchFiles();
    updateExternalChangeUi();
    m_backupNeeded.removeAll(id);
    m_session->removeBackup(id);
    scheduleSessionSave();
    return true;
}

bool MainWindow::closePages(const QList<QWidget *> &pages)
{
    // Guarded before closing anything: closing a document also closes its compare tabs,
    // which may be in the list too.
    QList<QPointer<QWidget>> guarded;
    for (QWidget *page : pages)
        guarded << page;
    for (const QPointer<QWidget> &page : guarded) {
        const int index = page ? m_tabs->indexOf(page) : -1;
        if (index >= 0 && !closeTab(index))
            return false;
    }
    return true;
}

bool MainWindow::closeAllTabs()
{
    QList<QWidget *> pages;
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (!m_tabs->isPinned(i))
            pages << m_tabs->widget(i);
    }
    return closePages(pages);
}

void MainWindow::togglePinned(int index)
{
    if (index < 0 || index >= m_tabs->count())
        return;
    m_tabs->setPinned(index, !m_tabs->isPinned(index));
    scheduleSessionSave();
}

void MainWindow::showTabMenu(int index, const QPoint &globalPos)
{
    QMenu menu(this);
    if (index < 0) {
        menu.addAction(m_newAction);
        menu.addAction(tr("&More Windows..."), this, &MainWindow::showWindowsDialog);
        menu.exec(globalPos);
        return;
    }
    QWidget *page = m_tabs->widget(index);
    const auto pagesWhere = [this, page](auto keep) {
        QList<QWidget *> pages;
        const int at = m_tabs->indexOf(page);
        for (int i = 0; i < m_tabs->count(); ++i) {
            if (i != at && !m_tabs->isPinned(i) && keep(i, at))
                pages << m_tabs->widget(i);
        }
        return pages;
    };
    menu.addAction(tr("&Close"), this, [this, page] { closePages({page}); });
    menu.addAction(tr("Close &Others"), this, [this, pagesWhere] { closePages(pagesWhere([](int, int) { return true; })); });
    menu.addAction(tr("Close All to the &Left"), this,
                   [this, pagesWhere] { closePages(pagesWhere([](int i, int at) { return i < at; })); });
    menu.addAction(tr("Close All to the &Right"), this,
                   [this, pagesWhere] { closePages(pagesWhere([](int i, int at) { return i > at; })); });
    menu.addAction(m_closeAllAction);
    menu.addSeparator();
    if (!qobject_cast<ComparePage *>(page)) {
        QMenu *compareWith = menu.addMenu(tr("Co&mpare With"));
        fillCompareWithMenu(compareWith, index);
        menu.addSeparator();
    }
    QAction *pin = menu.addAction(m_tabs->isPinned(index) ? tr("Un&pin Tab") : tr("&Pin Tab"), this,
                                  [this, page] { togglePinned(m_tabs->indexOf(page)); });
    pin->setObjectName(QStringLiteral("pinTab"));
    menu.addSeparator();
    const QString path = m_tabs->info(index).path;
    QAction *copyPath = menu.addAction(tr("Copy &Full Path"), this, [path] { QGuiApplication::clipboard()->setText(path); });
    QAction *copyName = menu.addAction(tr("Copy File &Name"), this,
                                       [name = m_tabs->tabText(index)] { QGuiApplication::clipboard()->setText(name); });
    QAction *folder = menu.addAction(tr("Open Containing &Folder"), this, [path] {
        QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).absolutePath()));
    });
    QAction *rename = menu.addAction(tr("Rena&me..."), this, [this, page] { renameTab(m_tabs->indexOf(page)); });
    rename->setObjectName(QStringLiteral("renameFile"));
    rename->setEnabled(!path.isEmpty() && viewAt(index));
    copyPath->setEnabled(!path.isEmpty());
    folder->setEnabled(!path.isEmpty());
    Q_UNUSED(copyName);
    menu.exec(globalPos);
}

void MainWindow::reopenClosedTab()
{
    while (!m_closedTabs.isEmpty()) {
        const ClosedTab tab = m_closedTabs.takeLast();
        if (!QFileInfo(tab.path).isFile())
            continue; // deleted or moved meanwhile
        openFiles({tab.path});
        if (EditorView *view = currentView(); view && view->document()->filePath() == QFileInfo(tab.path).absoluteFilePath()) {
            const qint64 caret = std::min(tab.caret, view->document()->size());
            view->setSelection(caret, caret);
        }
        break;
    }
    m_reopenClosedAction->setEnabled(!m_closedTabs.isEmpty());
}

void MainWindow::renameTab(int index)
{
    EditorView *view = viewAt(index);
    if (!view || view->document()->filePath().isEmpty())
        return;
    Document *document = view->document();
    const QFileInfo info(document->filePath());
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("Rename"), tr("New name of %1:").arg(info.fileName()),
                                               QLineEdit::Normal, info.fileName(), &ok).trimmed();
    if (!ok || name.isEmpty() || name == info.fileName())
        return;
    if (name.contains(QLatin1Char('/')) || name.contains(QLatin1Char('\\')) || name == QLatin1String(".")
        || name == QLatin1String("..")) {
        QMessageBox::warning(this, tr("Rename"), tr("The name must not contain a folder."));
        return;
    }
    QString error;
    if (!document->renameFile(info.dir().filePath(name), &error)) {
        QMessageBox::warning(this, tr("Rename"), tr("Cannot rename %1:\n%2").arg(QDir::toNativeSeparators(info.filePath()), error));
        return;
    }
    addRecentFile(document->filePath());
    scheduleSessionSave();
}

void MainWindow::fillWindowMenu()
{
    for (QMenu *sub : m_windowMenu->findChildren<QMenu *>(Qt::FindDirectChildrenOnly))
        delete sub; // clear() would keep the old "Sort Tabs By"
    m_windowMenu->clear();
    QMenu *sort = m_windowMenu->addMenu(tr("&Sort Tabs By"));
    sort->setObjectName(QStringLiteral("sortTabs"));
    const std::pair<DocumentTabs::SortOrder, QString> orders[] = {
        {DocumentTabs::SortOrder::Name, tr("&Name")},
        {DocumentTabs::SortOrder::Type, tr("File &Type")},
        {DocumentTabs::SortOrder::Path, tr("&Path")},
        {DocumentTabs::SortOrder::Opened, tr("&Opening Order")},
        {DocumentTabs::SortOrder::LastUsed, tr("&Last Used")},
        {DocumentTabs::SortOrder::Modified, tr("&Unsaved Changes First")},
    };
    for (const auto &[order, text] : orders) {
        QAction *action = sort->addAction(text, this, [this, order] {
            m_tabs->sortTabs(order);
            scheduleSessionSave();
        });
        action->setObjectName(QStringLiteral("sort:%1").arg(int(order)));
    }
    m_pinAction->setChecked(m_tabs->currentIndex() >= 0 && m_tabs->isPinned(m_tabs->currentIndex()));
    m_windowMenu->addAction(m_pinAction);
    m_windowMenu->addAction(m_nextTabAction);
    m_windowMenu->addAction(m_previousTabAction);
    m_windowMenu->addSeparator();
    // The open documents; with many of them, the rest in the dialog.
    constexpr int kListed = 10;
    for (int i = 0; i < m_tabs->count() && i < kListed; ++i) {
        const QString number = i < 9 ? QStringLiteral("&%1 ").arg(i + 1) : QStringLiteral("1&0 ");
        QString name = m_tabs->tabText(i);
        name.replace(QLatin1Char('&'), QStringLiteral("&&"));
        QAction *action = m_windowMenu->addAction(number + name);
        action->setObjectName(QStringLiteral("window:%1").arg(i));
        action->setCheckable(true);
        action->setChecked(i == m_tabs->currentIndex());
        action->setToolTip(m_tabs->info(i).path);
        QWidget *page = m_tabs->widget(i);
        connect(action, &QAction::triggered, this, [this, page] { m_tabs->setCurrentWidget(page); });
    }
    if (m_tabs->count() > 0)
        m_windowMenu->addSeparator();
    QAction *more = m_windowMenu->addAction(tr("&More Windows..."), this, &MainWindow::showWindowsDialog);
    more->setObjectName(QStringLiteral("moreWindows"));
}

void MainWindow::showWindowsDialog()
{
    WindowsDialog dialog(m_tabs, this);
    connect(&dialog, &WindowsDialog::closeRequested, this, [this](const QList<QWidget *> &pages) { closePages(pages); });
    dialog.exec();
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    const AppSettingsValues &values = m_settings->values();
    // With hot exit, unsaved changes are kept in backups; only the others need a decision.
    for (EditorView *view : unsavedWithoutBackup()) {
        if (!maybeSave(view)) {
            event->ignore();
            return;
        }
    }
    m_sessionTimer->stop();
    if (values.restoreSession)
        writeSession(true);
    else
        m_session->clear();
    m_settings->storage().setValue(QStringLiteral("window/geometry"), saveGeometry());
    event->accept();
}

int MainWindow::documentCount() const
{
    return m_tabs->count();
}

QString MainWindow::sessionDirectory() const
{
    return m_session->directory();
}

QString MainWindow::tabFilePath(int index) const
{
    if (const EditorView *view = viewAt(index))
        return view->document()->filePath();
    if (const auto *restored = dynamic_cast<const RestoredTab *>(m_tabs->widget(index)))
        return restored->state.path;
    return {};
}

void MainWindow::onCurrentTabChanged()
{
    const int index = m_tabs->currentIndex();
    if (index >= 0 && dynamic_cast<RestoredTab *>(m_tabs->widget(index))) {
        loadRestoredTab(index); // calls this again once the editor is there
        return;
    }
    updateWindowTitle();
    updateActions();
    updateStatusBar();
    updateEncodingMenu();
    if (m_plugins)
        m_plugins->activeDocumentChanged(); // 1.50
    trackJump(); // a tab switch is a jump
    syncViewToggles(); // the settings of this document's type
    rebuildMacroMenu(); // the macros of this file, its folders and project
    followCurrentViewInPanels();
    m_formatBar->setView(currentView());
    updateViewMode();
    if (m_compareActions)
        m_compareActions->update();
    if (m_git)
        m_git->setCurrent(currentPage() ? currentView() : nullptr);
    if (ComparePage *compare = currentCompare())
        compare->activeView()->setFocus();
    if (EditorView *view = currentPage() ? currentView() : nullptr) {
        currentPage()->setFocusToView();
        checkExternalChange(view);
    }
    updateExternalChangeUi();
    updateReadOnlyUi();
    scheduleSessionSave();
}

void MainWindow::restoreSession()
{
    if (!m_settings->values().restoreSession || m_headless)
        return;
    const Session session = m_session->load();
    // panels open again once the window is up (the start does not wait for them).
    m_folderRoot = session.folderRoot;
    m_compareLeft = session.compareLeft;
    m_compareRight = session.compareRight;
    if (session.folderCompare) // compared again once the window is up
        QTimer::singleShot(0, this, [this] {
            showFolderCompare(true);
            if (QFileInfo(m_folderCompare->leftFolder()).isDir() && QFileInfo(m_folderCompare->rightFolder()).isDir())
                m_folderCompare->compare();
        });
    // The lists of spelling and syntax errors are not among them: they open when wanted (View).
    if (session.outline || session.folderTree) {
        QTimer::singleShot(0, this, [this, session] {
            if (session.outline)
                m_outlineAction->setChecked(true);
            if (session.folderTree)
                m_folderAction->setChecked(true);
        });
    }
    if (session.tabs.empty())
        return;
    m_jumps.restore(session.jumpsBack, session.jumpsForward);
    {
        const QSignalBlocker blocker(m_tabs);
        static const QRegularExpression trailingNumber(QStringLiteral("(\\d+)$"));
        for (const SessionTab &tab : session.tabs) {
            const QString name = tab.path.isEmpty() ? tab.untitledName : QFileInfo(tab.path).fileName();
            const int index = m_tabs->addTab(new RestoredTab(tab, m_tabs), name);
            DocumentTabInfo info = m_tabs->info(index);
            info.path = QDir::toNativeSeparators(tab.path);
            info.modified = tab.modified;
            info.readOnly = tab.readOnly;
            info.pinned = tab.pinned;
            if (const QUrl address(tab.remote); !tab.remote.isEmpty() && RemoteFiles::isRemote(address) && !tab.path.isEmpty()) {
                remoteFiles()->track(tab.path, address); // saving the copy uploads it again
                info.path = RemoteFiles::displayAddress(address);
            }
            m_tabs->setInfo(index, info);
            m_tabs->setTabToolTip(index, info.path);
            if (tab.path.isEmpty()) // continue "new N" numbering after the restored ones
                m_untitledCount = std::max(m_untitledCount, trailingNumber.match(tab.untitledName).captured(1).toInt());
        }
        m_tabs->setCurrentIndex(std::max(0, session.active));
    }
    onCurrentTabChanged(); // loads the active tab
}

void MainWindow::loadRestoredTab(int index)
{
    auto *restored = dynamic_cast<RestoredTab *>(m_tabs->widget(index));
    if (!restored)
        return;
    const SessionTab tab = restored->state;
    const QString shownName = QDir::toNativeSeparators(tab.path.isEmpty() ? tab.untitledName : tab.path);
    const TextEncoding encoding = encodingFromKey(tab.encoding).value_or(TextEncoding{});
    auto *document = new Document;
    document->setUntitledName(tab.untitledName);
    QString message;
    bool loaded = true;
    if (tab.hasBackup) {
        document->restoreUnsaved(tab.path, m_session->readBackup(tab.id), encoding,
                                 tab.crlf ? Document::LineEnding::CRLF
                                 : tab.cr ? Document::LineEnding::CR
                                          : Document::LineEnding::LF);
        const QFileInfo file(tab.path);
        if (!tab.path.isEmpty() && file.exists()
            && (file.size() != tab.fileSize || file.lastModified() != tab.fileModified))
            message = tr("%1 was changed on disk since the last session. Your unsaved version was restored; "
                         "saving it overwrites the file.")
                          .arg(shownName);
    } else {
        Document::LoadOptions options;
        options.encoding = encoding; // keeps an encoding the user chose
        QString error;
        loaded = document->load(tab.path, &error, options);
        document->setWriteProtected(loaded && tab.readOnly);
        if (!loaded)
            message = tr("%1 could not be reopened: %2").arg(shownName, error);
    }

    {
        const QSignalBlocker blocker(m_tabs);
        const DocumentTabInfo info = m_tabs->info(index); // pinned, opening order, ...
        m_tabs->removeTab(index);
        restored->deleteLater();
        if (loaded) {
            EditorView *view = addDocument(document, index, tab.id, tab.format);
            m_tabs->setInfo(indexOfView(view), info);
            updateTabTitle(view);
            if (!tab.view.isEmpty())
                pageAt(indexOfView(view))->setMode(DocumentPage::modeFromKey(tab.view));
            // The graphic view as it was: also switched off for a picture.
            if (DocumentPage *restoredPage = pageAt(indexOfView(view));
                restoredPage->graphicView() || !tab.graphic.isEmpty()) {
                const DocumentPage::Graphic graphic = DocumentPage::graphicFromKey(tab.graphic);
                if (graphic == DocumentPage::Graphic::Off || m_graphicActions->ensureView(restoredPage))
                    restoredPage->setGraphicMode(graphic);
            }
            // an indentation chosen in the status bar, the split editor.
            if (const QStringList parts = tab.indentation.split(QLatin1Char(':')); parts.size() == 2 && parts[1].toInt() > 0) {
                const bool tabs = parts[0] == QLatin1String("tabs");
                view->setFixedIndentation(Indentation{tabs, parts[1].toInt()});
                view->setProperty(kIndentationFrom, QStringLiteral("user"));
                if (tabs)
                    view->setTabWidth(parts[1].toInt());
            }
            if (tab.split)
                setSplitEditor(true); // the tab being restored is the current one
            if (tab.readOnly && !tab.hasBackup && document->size() > qint64(m_settings->values().readOnlyLimitMb) * 1024 * 1024)
                view->setProperty("wplusLargeFile", true);
            const bool marks = m_settings->values().rememberMarks;
            const auto restorePosition = [view, tab, marks] {
                if (marks) {
                    view->document()->marks()->setBookmarks(tab.bookmarks);
                    view->document()->marks()->setHighlights(tab.highlights);
                }
                view->setSelection(tab.anchor, tab.caret);
                view->scrollToLine(tab.firstLine);
                if (const DocumentPage *page = DocumentPage::of(view); page && page->secondEditor()) {
                    page->secondEditor()->setSelection(tab.secondAnchor, tab.secondCaret);
                    page->secondEditor()->scrollToLine(tab.secondFirstLine);
                }
            };
            if (document->isIndexing())
                connect(document, &Document::indexingFinished, view, restorePosition, Qt::SingleShotConnection);
            else
                restorePosition();
            if (tab.follow && !tab.hasBackup)
                setFollowing(view, true);
            if (tab.csvHeader >= 0)
                view->setCsvHeader(tab.csvHeader == 1);
            if (tab.csvTable) // the tab being restored is the current one
                setCsvTableShown(true);
            pageAt(indexOfView(view))->setStructuresDecided(tab.structuresDecided);
            for (const AppliedStructure &structure : tab.structures) {
                QString error;
                if (!applyStructure(pageAt(indexOfView(view)), structure, &error))
                    message = error;
            }
            if (tab.logFilter) { // the tab being restored is the current one
                setLogFilterShown(true);
                if (LogFilterPanel *panel = logFilter()) {
                    panel->setLevels(quint8(tab.logLevels));
                    panel->setText(tab.logText);
                }
            }
            if (tab.logStatistics) {
                setLogStatisticsShown(true);
                if (LogStatsPanel *panel = logStatistics())
                    panel->setSevereOnly(tab.logSevereOnly);
            }
        } else {
            delete document;
        }
    }
    if (!message.isEmpty())
        statusBar()->showMessage(message, 15000);
    onCurrentTabChanged();
}

SessionTab MainWindow::sessionTab(int index) const
{
    if (const auto *restored = dynamic_cast<const RestoredTab *>(m_tabs->widget(index))) {
        SessionTab tab = restored->state;
        tab.pinned = m_tabs->isPinned(index); // may have been pinned since
        return tab;
    }
    SessionTab tab;
    const EditorView *view = viewAt(index);
    if (!view)
        return tab;
    const Document *document = view->document();
    tab.id = view->property(kTabIdProperty).toString();
    tab.path = document->filePath();
    tab.untitledName = tab.path.isEmpty() ? document->displayName() : QString();
    tab.modified = document->isModified();
    tab.hasBackup = tab.modified && m_settings->values().backupUnsaved && !document->isIndexing()
                    && document->size() <= backupLimitBytes();
    if (!tab.hasBackup)
        tab.modified = false; // the changes cannot be restored; the file is reopened as it is
    tab.encoding = encodingKey(document->encoding());
    tab.crlf = document->lineEnding() == Document::LineEnding::CRLF;
    tab.cr = document->lineEnding() == Document::LineEnding::CR;
    tab.follow = isFollowing(view);
    if (const auto *panels = qobject_cast<const LogPanels *>(pageAt(index)->bottomPanel())) {
        if (const LogFilterPanel *panel = panels->filter()) {
            tab.logFilter = true;
            tab.logLevels = panel->levels();
            tab.logText = panel->text();
        }
        if (const LogStatsPanel *panel = panels->statistics()) {
            tab.logStatistics = true;
            tab.logSevereOnly = panel->severeOnly();
        }
    }
    tab.readOnly = tab.follow ? document->property(kFollowWasProtected).toBool() : document->isWriteProtected();
    tab.caret = view->caretPosition();
    tab.anchor = view->caretPosition() == view->selectionEnd() ? view->selectionStart() : view->selectionEnd();
    tab.firstLine = std::max<qint64>(0, view->firstVisibleLine()); // -1 while a huge file is indexed
    tab.view = DocumentPage::modeKey(pageAt(index)->mode());
    tab.graphic = pageAt(index)->graphicShown() ? DocumentPage::graphicKey(pageAt(index)->graphicMode()) : QString();
    tab.pinned = m_tabs->isPinned(index);
    tab.format = view->property(kFormatProperty).toString();
    if (m_remoteFiles)
        tab.remote = m_remoteFiles->addressOf(view->document()->filePath()).toString();
    // the split editor's second half and an indentation chosen in the status bar.
    if (const EditorView *second = pageAt(index)->secondEditor()) {
        tab.split = true;
        tab.secondCaret = second->caretPosition();
        tab.secondAnchor = second->caretPosition() == second->selectionEnd() ? second->selectionStart() : second->selectionEnd();
        tab.secondFirstLine = std::max<qint64>(0, second->firstVisibleLine());
    }
    if (view->property(kIndentationFrom).toString() == QLatin1String("user")) {
        const Indentation chosen = view->indentation();
        tab.indentation = chosen.tabs ? QStringLiteral("tabs:%1").arg(view->tabWidth()) : QStringLiteral("spaces:%1").arg(chosen.size);
    }
    if (view->csvHeader()) // CSV
        tab.csvHeader = *view->csvHeader() ? 1 : 0;
    tab.csvTable = qobject_cast<const CsvTableView *>(pageAt(index)->alternateView()) != nullptr;
    tab.structures = pageAt(index)->structures();
    tab.structuresDecided = pageAt(index)->structuresDecided();
    if (m_settings->values().rememberMarks) {
        tab.bookmarks = document->marks()->bookmarks();
        // At most this many highlights are kept (all occurrences of a common word can be many).
        constexpr size_t kSavedHighlights = 20000;
        const std::vector<TextHighlight> &highlights = document->marks()->highlights();
        tab.highlights.assign(highlights.begin(), highlights.begin() + std::min(highlights.size(), kSavedHighlights));
    }
    const QFileInfo file(tab.path);
    if (!tab.path.isEmpty() && file.exists()) {
        tab.fileSize = file.size();
        tab.fileModified = file.lastModified();
    }
    return tab;
}

void MainWindow::scheduleSessionSave()
{
    if (m_settings->values().restoreSession && !m_headless)
        m_sessionTimer->start();
}

qint64 MainWindow::backupLimitBytes() const
{
    return qint64(m_settings->values().backupLimitMb) * 1024 * 1024;
}

QList<EditorView *> MainWindow::unsavedWithoutBackup() const
{
    const AppSettingsValues &values = m_settings->values();
    const bool hotExit = values.restoreSession && values.backupUnsaved;
    QList<EditorView *> views;
    for (int i = 0; i < m_tabs->count(); ++i) {
        EditorView *view = viewAt(i); // restored tabs that were never loaded keep their state
        if (view && view->document()->isModified()
            && !(hotExit && view->document()->size() <= backupLimitBytes()))
            views << view;
    }
    return views;
}

bool MainWindow::prepareForShutdown(bool interactive)
{
    m_sessionTimer->stop();
    writeSession(true); // everything that can be kept is on disk before anything else happens
    const QList<EditorView *> pending = unsavedWithoutBackup();
    if (pending.isEmpty())
        return true;
    if (!interactive)
        return false;

    QStringList names;
    for (const EditorView *view : pending)
        names << QStringLiteral("  ") + view->document()->displayName();
#ifdef Q_OS_WIN
    // Shown by Windows on its "apps are preventing shutdown" screen.
    const std::wstring reason = tr("w+ has unsaved documents.").toStdWString();
    ShutdownBlockReasonCreate(reinterpret_cast<HWND>(winId()), reason.c_str());
#endif
    QMessageBox box(QMessageBox::Warning, tr("Shutting down"),
                    tr("These documents have unsaved changes that w+ does not keep automatically (larger than "
                       "%1 MB):\n\n%2\n\nSave them before shutting down?")
                        .arg(m_settings->values().backupLimitMb)
                        .arg(names.join(QLatin1Char('\n'))),
                    QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, this);
    box.button(QMessageBox::Cancel)->setText(tr("Cancel Shutdown"));
    bool proceed = false;
    switch (box.exec()) {
    case QMessageBox::Save:
        proceed = std::all_of(pending.begin(), pending.end(), [this](EditorView *view) { return save(view); });
        break;
    case QMessageBox::Discard:
        proceed = true;
        break;
    default:
        break;
    }
#ifdef Q_OS_WIN
    ShutdownBlockReasonDestroy(reinterpret_cast<HWND>(winId()));
#endif
    writeSession(true);
    return proceed;
}

void MainWindow::commitData(QSessionManager &manager)
{
    const bool interactive = manager.allowsInteraction();
    if (!prepareForShutdown(interactive))
        manager.cancel();
    if (interactive)
        manager.release();
}

void MainWindow::saveSessionNow()
{
    m_sessionTimer->stop();
    writeSession(true);
}

void MainWindow::writeSession(bool waitForBackups)
{
    if (!m_settings->values().restoreSession || m_headless)
        return;
    Session session;
    QStringList keep;
    for (int i = 0; i < m_tabs->count(); ++i) {
        const SessionTab tab = sessionTab(i);
        if (tab.id.isEmpty() || (tab.path.isEmpty() && !tab.hasBackup))
            continue; // e.g. an empty "new 1": nothing worth restoring
        if (i == m_tabs->currentIndex())
            session.active = int(session.tabs.size());
        if (tab.hasBackup) {
            keep << tab.id;
            const EditorView *view = viewAt(i);
            const bool missing = !QFile::exists(m_session->backupPath(tab.id));
            if (view && (m_backupNeeded.contains(tab.id) || missing)) {
                // Written on a worker thread from a snapshot, so typing never waits.
                m_backupPool->start([store = *m_session, id = tab.id, text = view->document()->snapshot()] {
                    store.writeBackup(id, text);
                });
                m_backupNeeded.removeAll(tab.id);
            }
        }
        session.tabs.push_back(tab);
    }
    session.outline = m_outlineAction && m_outlineAction->isChecked();
    session.folderTree = m_folderAction && m_folderAction->isChecked();
    session.folderRoot = m_folderRoot;
    session.folderCompare = m_folderCompareDock && !m_folderCompareDock->isHidden();
    session.compareLeft = m_folderCompare ? m_folderCompare->leftFolder() : m_compareLeft;
    session.compareRight = m_folderCompare ? m_folderCompare->rightFolder() : m_compareRight;
    session.jumpsBack = m_jumps.backEntries();
    session.jumpsForward = m_jumps.forwardEntries();
    if (waitForBackups)
        m_backupPool->waitForDone();
    m_session->save(session);
    m_session->removeBackupsExcept(keep);
}

// ---------------------------------------------------------------- write protection

void MainWindow::styleNoticeBars()
{
    if (!m_externalBar || !m_readOnlyBar)
        return;
    // Style sheets, not the palette: the Windows style ignores a palette's background, which
    // left dark text on a dark background in dark mode (bug 2026-11-12).
    const bool dark = palette().color(QPalette::Window).lightnessF() < 0.5;
    const auto sheet = [](const QString &name, const char *background, const char *border, const char *text) {
        return QStringLiteral("QFrame#%1 { background: %2; border: 1px solid %3; border-radius: 4px; }"
                              "QFrame#%1 QLabel { color: %4; background: transparent; border: none; }")
            .arg(name, QLatin1String(background), QLatin1String(border), QLatin1String(text));
    };
    m_externalBar->setStyleSheet(dark ? sheet(QStringLiteral("externalChangeBar"), "#4A3A0A", "#B58B12", "#FFE8A3")
                                      : sheet(QStringLiteral("externalChangeBar"), "#FFF2C2", "#E0A800", "#3A2C00"));
    m_readOnlyBar->setStyleSheet(dark ? sheet(QStringLiteral("readOnlyBar"), "#1D3550", "#3E6A9E", "#D8E7F8")
                                      : sheet(QStringLiteral("readOnlyBar"), "#E8F1FB", "#9DBEE8", "#1D2B3A"));
    if (m_schemaHostBar)
        m_schemaHostBar->setStyleSheet(dark ? sheet(QStringLiteral("schemaHostBar"), "#4A3A0A", "#B58B12", "#FFE8A3")
                                            : sheet(QStringLiteral("schemaHostBar"), "#FFF2C2", "#E0A800", "#3A2C00"));
}

void MainWindow::createReadOnlyBar()
{
    m_readOnlyBar = new QFrame(this);
    m_readOnlyBar->setObjectName(QStringLiteral("readOnlyBar"));
    auto *icon = new QLabel(m_readOnlyBar);
    icon->setObjectName(QStringLiteral("noticeIcon"));
    icon->setPixmap(style()->standardIcon(QStyle::SP_MessageBoxInformation).pixmap(24, 24));
    m_readOnlyLabel = new QLabel(m_readOnlyBar);
    m_readOnlyLabel->setObjectName(QStringLiteral("readOnlyLabel"));
    m_readOnlyLabel->setWordWrap(true);
    auto *allow = new QPushButton(tr("Allow Editing"), m_readOnlyBar);
    allow->setObjectName(QStringLiteral("allowEditingButton"));
    connect(allow, &QPushButton::clicked, this, [this] { setWriteProtected(currentView(), false); });
    auto *layout = new QHBoxLayout(m_readOnlyBar);
    layout->setContentsMargins(8, 5, 8, 5);
    layout->setSpacing(8);
    layout->addWidget(icon);
    layout->addWidget(m_readOnlyLabel, 1);
    layout->addWidget(allow);
    m_readOnlyBar->hide();
}

void MainWindow::protectIfLarge(EditorView *view)
{
    const AppSettingsValues &values = m_settings->values();
    Document *document = view->document();
    if (!values.readOnlyLargeFiles || document->size() <= qint64(values.readOnlyLimitMb) * 1024 * 1024)
        return;
    view->setProperty("wplusLargeFile", true); // explains the protection in the bar
    document->setWriteProtected(true);
    updateActions();
    updateReadOnlyUi();
}

void MainWindow::setWriteProtected(EditorView *view, bool on)
{
    if (!view)
        return;
    view->document()->setWriteProtected(on);
    if (!on)
        view->setProperty("wplusLargeFile", false);
    updateActions();
    updateReadOnlyUi();
    view->setFocus();
}

void MainWindow::updateReadOnlyUi()
{
    const EditorView *view = currentView();
    const Document *document = view ? view->document() : nullptr;
    const bool protectedNow = document && document->isWriteProtected();
    m_readOnlyButton->setVisible(protectedNow && !isFollowing(view)); // following shows its own button
    if (!protectedNow || !view->property("wplusLargeFile").toBool()) {
        m_readOnlyBar->hide();
        return;
    }
    // Saving rewrites the whole file next to the old one, so it needs that much space.
    const qint64 size = QFileInfo(document->filePath()).size();
    const QStorageInfo storage(QFileInfo(document->filePath()).absolutePath());
    const qint64 available = storage.isValid() ? storage.bytesAvailable() : -1;
    const QLocale locale;
    QString text = tr("%1 is large (%2), so it was opened read-only. Saving changes rewrites the whole file and needs "
                      "%2 of free space on the drive (%3 free).")
                       .arg(document->displayName(), locale.formattedDataSize(size),
                            available >= 0 ? locale.formattedDataSize(available) : tr("unknown"));
    if (available >= 0 && available < size)
        text += QLatin1Char(' ') + tr("There is not enough free space to save changes.");
    m_readOnlyLabel->setText(text);
    m_readOnlyBar->show();
}

// ---------------------------------------------------------------- changes by other programs

void MainWindow::createExternalChangeBar()
{
    m_externalBar = new QFrame(this);
    m_externalBar->setObjectName(QStringLiteral("externalChangeBar"));

    auto *icon = new QLabel(m_externalBar);
    icon->setObjectName(QStringLiteral("noticeIcon"));
    icon->setPixmap(style()->standardIcon(QStyle::SP_MessageBoxWarning).pixmap(24, 24));
    m_externalLabel = new QLabel(m_externalBar);
    m_externalLabel->setObjectName(QStringLiteral("externalChangeLabel"));
    m_externalLabel->setWordWrap(true);
    QFont bold = m_externalLabel->font();
    bold.setBold(true);
    m_externalLabel->setFont(bold);
    m_reloadButton = new QPushButton(m_externalBar);
    m_reloadButton->setObjectName(QStringLiteral("reloadButton"));
    m_keepButton = new QPushButton(m_externalBar);
    m_keepButton->setObjectName(QStringLiteral("keepButton"));
    m_closeTabButton = new QPushButton(tr("Close Tab"), m_externalBar);
    m_closeTabButton->setObjectName(QStringLiteral("closeTabButton"));
    m_reloadAllButton = new QPushButton(m_externalBar);
    m_reloadAllButton->setObjectName(QStringLiteral("reloadAllButton"));
    m_compareButton = new QPushButton(tr("Compare"), m_externalBar);
    m_compareButton->setObjectName(QStringLiteral("compareButton"));
    m_compareButton->setToolTip(tr("Shows your version and the one on disk side by side; the disk side follows further changes"));

    auto *layout = new QHBoxLayout(m_externalBar);
    layout->setContentsMargins(8, 5, 8, 5);
    layout->setSpacing(8);
    layout->addWidget(icon);
    layout->addWidget(m_externalLabel, 1);
    for (QPushButton *button : {m_compareButton, m_reloadButton, m_keepButton, m_closeTabButton, m_reloadAllButton})
        layout->addWidget(button);
    connect(m_compareButton, &QPushButton::clicked, this, [this] { compareWithDisk(currentView(), true); });
    // ✕: hides the bar until the file changes again (the tab keeps its orange line).
    auto *hide = new QToolButton(m_externalBar);
    hide->setObjectName(QStringLiteral("hideNoticeButton"));
    hide->setText(QStringLiteral("\u2715"));
    hide->setAutoRaise(true);
    hide->setToolTip(tr("Hide this notice (it comes back when the file changes again)"));
    layout->addWidget(hide);
    connect(hide, &QToolButton::clicked, this, [this] {
        if (EditorView *view = currentView()) {
            m_externalHidden.insert(view, QFileInfo(view->document()->filePath()).lastModified());
            updateExternalChangeUi();
        }
    });

    connect(m_reloadButton, &QPushButton::clicked, this, [this] { reloadFromDisk(currentView()); });
    connect(m_keepButton, &QPushButton::clicked, this, [this] { keepDespiteExternalChange(currentView()); });
    connect(m_closeTabButton, &QPushButton::clicked, this, [this] { closeTab(m_tabs->currentIndex()); });
    connect(m_reloadAllButton, &QPushButton::clicked, this, &MainWindow::reloadAllUnmodified);
    m_externalBar->hide();
}

namespace {

// The local files (not folders) in dragged data.
QStringList droppedFiles(const QMimeData *data)
{
    QStringList files;
    if (!data || !data->hasUrls())
        return files;
    for (const QUrl &url : data->urls()) {
        if (url.isLocalFile() && QFileInfo(url.toLocalFile()).isFile())
            files << url.toLocalFile();
    }
    return files;
}

} // namespace

void MainWindow::dragEnterEvent(QDragEnterEvent *event)
{
    if (!droppedFiles(event->mimeData()).isEmpty() || !FolderComparePanel::droppedFolders(event->mimeData()).isEmpty())
        event->acceptProposedAction();
}

void MainWindow::dragMoveEvent(QDragMoveEvent *event)
{
    if (!droppedFiles(event->mimeData()).isEmpty() || !FolderComparePanel::droppedFolders(event->mimeData()).isEmpty())
        event->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent *event)
{
    const QStringList files = droppedFiles(event->mimeData());
    // Only folders: they are compared, two at once or one after the other. Folders
    // dropped together with files are passed over, as before.
    const QStringList folders = files.isEmpty() ? FolderComparePanel::droppedFolders(event->mimeData()) : QStringList();
    if (files.isEmpty() && folders.isEmpty())
        return;
    event->acceptProposedAction();
    activateWindow();
    if (!folders.isEmpty()) {
        showFolderCompare(true);
        m_folderCompare->dropFolders(folders);
    }
    if (!files.isEmpty())
        openFiles(files);
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::MouseButtonPress && m_backAction) {
        const Qt::MouseButton button = static_cast<QMouseEvent *>(event)->button();
        if ((button == Qt::BackButton || button == Qt::ForwardButton) && QApplication::activeWindow() == this) {
            QAction *action = button == Qt::BackButton ? m_backAction : m_forwardAction;
            if (action->isEnabled())
                action->trigger();
            return true;
        }
    }
    if (watched == m_formatLabel && event->type() == QEvent::MouseButtonPress && currentView()) {
        m_languageMenu->popup(m_formatLabel->mapToGlobal(QPoint(0, 0)) - QPoint(0, m_languageMenu->sizeHint().height()));
        return true;
    }
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::changeEvent(QEvent *event)
{
    QMainWindow::changeEvent(event);
    // Light/dark mode changed: single-colored icons follow the text color.
    if (event->type() == QEvent::PaletteChange) {
        for (const auto &[action, iconName] : m_themedActions)
            action->setIcon(themedIcon(iconName, palette()));
        styleNoticeBars();
    }
    // Notifications are unreliable on network drives: check again when w+ gets the focus back.
    if (event->type() == QEvent::ActivationChange)
        diagnostics::log(QStringLiteral("window %1").arg(isActiveWindow() ? QStringLiteral("activated") : QStringLiteral("deactivated")));
    if (event->type() == QEvent::ActivationChange && isActiveWindow() && m_externalTimer)
        m_externalTimer->start();
}

void MainWindow::watchFiles()
{
    QStringList wanted;
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (const EditorView *view = viewAt(i); view && QFileInfo::exists(view->document()->filePath()))
            wanted << view->document()->filePath();
    }
    const QStringList watched = m_watcher->files();
    QStringList obsolete;
    for (const QString &path : watched) {
        if (!wanted.contains(path))
            obsolete << path;
    }
    if (!obsolete.isEmpty())
        m_watcher->removePaths(obsolete);
    QStringList added;
    for (const QString &path : std::as_const(wanted)) {
        if (!watched.contains(path) && !added.contains(path))
            added << path;
    }
    if (!added.isEmpty())
        m_watcher->addPaths(added); // may fail (e.g. inotify limit); the focus check still works
    if (diagnostics::enabled() && (!added.isEmpty() || !obsolete.isEmpty()))
        diagnostics::log(QStringLiteral("file watcher watches: %1").arg(m_watcher->files().join(QStringLiteral(", "))));
}

void MainWindow::checkExternalChanges()
{
    diagnostics::log(QStringLiteral("checking for changes by other programs"));
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (EditorView *view = viewAt(i))
            checkExternalChange(view);
    }
    watchFiles(); // a file replaced by a new one (safe save) must be watched again
    updateExternalChangeUi();
}

void MainWindow::checkExternalChange(EditorView *view)
{
    Document *document = view->document();
    if (document->filePath().isEmpty())
        return;
    if (isFollowing(view)) { // follow mode: no question, the new data is loaded
        m_external.remove(view);
        followStep(view);
        return;
    }
    if (document->isIndexing()) { // checked again when the index is complete
        if (!view->property("wplusCheckAfterIndexing").toBool()) {
            view->setProperty("wplusCheckAfterIndexing", true);
            connect(
                document, &Document::indexingFinished, this,
                [this, view] {
                    view->setProperty("wplusCheckAfterIndexing", false);
                    checkExternalChange(view);
                    updateExternalChangeUi();
                },
                Qt::SingleShotConnection);
        }
        return;
    }
    const Document::DiskChange change = document->diskChange();
    if (diagnostics::enabled())
        diagnostics::log(QStringLiteral("  %1: %2").arg(document->filePath()).arg(int(change)));
    if (change == Document::DiskChange::None) {
        m_external.remove(view);
        return;
    }
    if (change != Document::DiskChange::Removed && !document->isModified() && m_settings->values().autoReload) {
        reloadFromDisk(view);
        statusBar()->showMessage(tr("%1 was reloaded because another program changed it.").arg(document->displayName()),
                                 10000);
        return;
    }
    m_external.insert(view, change); // shown in the bar; never asked twice for the same change
}

void MainWindow::reloadFromDisk(EditorView *view)
{
    if (!view)
        return;
    Document *document = view->document();
    const qint64 anchor = view->selectionStart() == view->caretPosition() ? view->selectionEnd() : view->selectionStart();
    const qint64 caret = view->caretPosition();
    const qint64 firstLine = view->firstVisibleLine();
    const qint64 oldSize = document->size();
    const bool append = !document->isModified() && document->diskChange() == Document::DiskChange::Appended;

    QString error;
    if (!(append ? document->appendFromDisk(&error) : document->reload(&error))) {
        QMessageBox::warning(this, tr("Reload"), tr("Cannot reload %1:\n%2").arg(document->displayName(), error));
        return;
    }
    m_external.remove(view);
    if (append) {
        if (caret == oldSize && anchor == oldSize) // following the end, as in a log viewer
            view->setSelection(document->size(), document->size());
    } else {
        const auto restore = [view, document, anchor, caret, firstLine] {
            view->setSelection(std::min(anchor, document->size()), std::min(caret, document->size()));
            view->scrollToLine(firstLine);
        };
        if (document->isIndexing())
            connect(document, &Document::indexingFinished, view, restore, Qt::SingleShotConnection);
        else
            restore();
        showLoadWarning(document);
    }
    watchFiles();
    updateExternalChangeUi();
}

void MainWindow::keepDespiteExternalChange(EditorView *view)
{
    if (!view)
        return;
    view->document()->keepDespiteDiskChange(); // counts as unsaved from now on
    m_external.remove(view);
    m_externalHidden.remove(view);
    updateExternalChangeUi();
}

void MainWindow::reloadAllUnmodified()
{
    const QList<EditorView *> views = m_external.keys();
    for (EditorView *view : views) {
        if (m_external.value(view) != Document::DiskChange::Removed && !view->document()->isModified())
            reloadFromDisk(view);
    }
}

void MainWindow::updateExternalChangeUi()
{
    if (diagnostics::enabled())
        diagnostics::log(QStringLiteral("external changes pending: %1").arg(m_external.size()));
    if (!m_externalBar)
        return;
    int reloadable = 0;
    for (int i = 0; i < m_tabs->count(); ++i) {
        EditorView *view = viewAt(i);
        const auto it = view ? m_external.constFind(view) : m_external.constEnd();
        const bool pending = it != m_external.constEnd();
        m_tabs->setChangedOutside(i, pending);
        if (pending && *it != Document::DiskChange::Removed && !view->document()->isModified())
            ++reloadable;
    }

    EditorView *view = currentView();
    const auto it = view ? m_external.constFind(view) : m_external.constEnd();
    if (it == m_external.constEnd()) {
        m_externalBar->hide();
        return;
    }
    if (const auto hidden = m_externalHidden.constFind(view); hidden != m_externalHidden.cend()) {
        if (*hidden == QFileInfo(view->document()->filePath()).lastModified()) {
            m_externalBar->hide(); // hidden by the user, and no newer change since
            return;
        }
        m_externalHidden.remove(view);
    }
    const Document *document = view->document();
    const QString name = document->displayName();
    const bool removed = *it == Document::DiskChange::Removed;
    if (removed) {
        m_externalLabel->setText(tr("%1 was deleted or renamed by another program.").arg(name));
        m_keepButton->setText(tr("Keep Content"));
        m_keepButton->setToolTip(tr("Keeps the text as an unsaved document; saving creates the file again."));
    } else if (document->isModified()) {
        m_externalLabel->setText(tr("%1 was changed by another program, and you have unsaved changes too.").arg(name));
        m_reloadButton->setText(tr("Reload (discard my changes)"));
        m_keepButton->setText(tr("Keep My Version"));
        m_keepButton->setToolTip(tr("Saving it overwrites the changes of the other program."));
    } else {
        m_externalLabel->setText(*it == Document::DiskChange::Appended
                                     ? tr("Another program appended to %1.").arg(name)
                                     : tr("%1 was changed by another program.").arg(name));
        m_reloadButton->setText(tr("Reload"));
        m_keepButton->setText(tr("Keep This Version"));
        m_keepButton->setToolTip(tr("Saving it overwrites the changes of the other program."));
    }
    m_reloadButton->setVisible(!removed);
    m_compareButton->setVisible(!removed);
    m_closeTabButton->setVisible(removed);
    m_reloadAllButton->setText(tr("Reload All Unchanged (%1)").arg(reloadable));
    m_reloadAllButton->setVisible(reloadable > 1);
    m_externalBar->show();
}

// ---------------------------------------------------------------- updates

void MainWindow::updateTabTitle(EditorView *view)
{
    const int index = indexOfView(view);
    if (index < 0)
        return;
    const Document *document = view->document();
    // The tab's icon shows unsaved changes (red), so the title has no "*".
    m_tabs->setTitle(index, document->displayName(), shownPath(document));
    m_tabs->setModified(index, document->isModified());
    m_tabs->setReadOnly(index, document->isWriteProtected());
}

void MainWindow::updateWindowTitle()
{
    const EditorView *view = currentView();
    const QString name = view ? (view->document()->filePath().isEmpty() ? view->document()->displayName() : shownPath(view->document()))
                              : QString();
    const bool modified = view && view->document()->isModified();
    setWindowTitle(name.isEmpty() ? QStringLiteral("w+")
                                  : name + (modified ? QStringLiteral(" *") : QString()) + QStringLiteral(" - w+"));
}

void MainWindow::updateActions()
{
    const EditorView *view = currentView();
    const Document *document = view ? view->document() : nullptr;
    const bool editable = document && !document->isReadOnly();
    m_saveAction->setEnabled(document != nullptr);
    m_saveAsAction->setEnabled(document != nullptr);
    for (QAction *action : {m_printAction, m_printPreviewAction, m_exportPdfAction, m_exportHtmlAction, m_exportBinaryTextAction})
        action->setEnabled(document != nullptr);
    m_closeAction->setEnabled(document != nullptr);
    m_undoAction->setEnabled(document && document->canUndo());
    m_redoAction->setEnabled(document && document->canRedo());
    m_cutAction->setEnabled(editable && view->hasSelection());
    m_copyAction->setEnabled(view && view->hasSelection());
    m_pasteAction->setEnabled(editable);
    m_selectAllAction->setEnabled(view != nullptr);
    if (m_deleteAction) { // after createMenus()
        m_deleteAction->setEnabled(editable && view->hasSelection());
        m_beginEndSelectAction->setEnabled(view != nullptr);
        m_beginEndSelectAction->setChecked(view && view->isMarkingSelection() && !view->isMarkingColumn());
        m_beginEndColumnAction->setEnabled(view != nullptr);
        for (QMenu *menu : {m_lineMenu, m_blankMenu, m_lineEndingMenu}) {
            for (QAction *action : menu->actions())
                action->setEnabled(editable);
        }
        for (QAction *action : m_lineEndingMenu->actions())
            action->setChecked(document && action->data().toInt() == int(document->lineEnding()));
        m_beginEndColumnAction->setChecked(view && view->isMarkingColumn());
        m_upperCaseAction->setEnabled(editable && view->hasSelection());
        m_lowerCaseAction->setEnabled(editable && view->hasSelection());
        m_titleCaseAction->setEnabled(editable && view->hasSelection());
        m_invertCaseAction->setEnabled(editable && view->hasSelection());
        const bool comments = editable && view->commentSyntax();
        for (QAction *action : m_commentMenu->actions())
            action->setEnabled(comments);
        m_commentMenu->setEnabled(comments);
        m_searchInternetAction->setEnabled(view != nullptr);
    }
    m_readOnlyAction->setEnabled(document != nullptr && !isFollowing(view));
    m_readOnlyAction->setChecked(document && document->isWriteProtected());
    // Following needs a file and no unsaved changes (they would be lost by a rotated log's reload).
    const bool following = isFollowing(view);
    m_followAction->setEnabled(following || (document && !document->filePath().isEmpty() && !document->isModified()));
    m_followAction->setChecked(following);
    m_followButton->setVisible(following);
    const DocumentPage *page = view ? DocumentPage::of(view) : nullptr;
    m_logFilterAction->setEnabled(page && !page->hasParts());
    m_logFilterAction->setChecked(logFilter() != nullptr);
    m_logStatisticsAction->setEnabled(page && !page->hasParts());
    m_logStatisticsAction->setChecked(logStatistics() != nullptr);
    if (m_csvHeaderAction)
        m_csvHeaderAction->setChecked(view && view->csvHeaderShown());
    if (m_csvTableAction)
        m_csvTableAction->setChecked(csvTable() != nullptr);
}

// ---------------------------------------------------------------- log filter

// The tabs below the current page's editor (filter, statistics); made when `create`.
LogPanels *MainWindow::logPanels(bool create)
{
    EditorView *current = currentView();
    DocumentPage *page = current ? DocumentPage::of(current) : nullptr;
    if (!page || page->hasParts())
        return nullptr;
    if (auto *panels = qobject_cast<LogPanels *>(page->bottomPanel()); panels || !create)
        return panels;
    EditorView *view = page->editor();
    auto *panels = new LogPanels(view, m_filters);
    panels->setRules(m_settings->values().logEntryRules, m_settings->values().logVariableParts);
    connect(panels, &LogPanels::jumpRequested, this, [this, view](qint64 offset) {
        trackJump();
        view->setSelection(offset, offset);
        trackJump();
    });
    connect(panels, &LogPanels::changed, this, [this] {
        updateActions();
        scheduleSessionSave();
    });
    connect(panels, &LogPanels::emptied, this, [this, page] {
        page->setBottomPanel(nullptr); // deletes the tabs
        page->setFocusToView();
        updateActions();
        scheduleSessionSave();
    }, Qt::QueuedConnection); // not while the tabs are in their own signal
    page->setBottomPanel(panels);
    return panels;
}

LogFilterPanel *MainWindow::logFilter() const
{
    const EditorView *view = currentView();
    const DocumentPage *page = view ? DocumentPage::of(view) : nullptr;
    const auto *panels = page ? qobject_cast<LogPanels *>(page->bottomPanel()) : nullptr;
    return panels ? panels->filter() : nullptr;
}

LogStatsPanel *MainWindow::logStatistics() const
{
    const EditorView *view = currentView();
    const DocumentPage *page = view ? DocumentPage::of(view) : nullptr;
    const auto *panels = page ? qobject_cast<LogPanels *>(page->bottomPanel()) : nullptr;
    return panels ? panels->statistics() : nullptr;
}

void MainWindow::setLogFilterShown(bool on)
{
    if (LogPanels *panels = logPanels(on)) {
        if (on)
            panels->ensureFilter();
        else
            panels->closeFilter();
    }
    updateActions();
}

void MainWindow::setLogStatisticsShown(bool on)
{
    if (LogPanels *panels = logPanels(on)) {
        if (on)
            panels->ensureStatistics();
        else
            panels->closeStatistics();
    }
    updateActions();
}

// ---------------------------------------------------------------- follow mode

bool MainWindow::isFollowing(const EditorView *view) const
{
    return view && view->document()->property(kFollowProperty).toBool();
}

void MainWindow::setFollowing(EditorView *view, bool on)
{
    if (!view || isFollowing(view) == on)
        return;
    Document *document = view->document();
    if (on && (document->filePath().isEmpty() || document->isModified()))
        return;
    if (on) {
        document->setProperty(kFollowProperty, true);
        document->setProperty(kFollowWasProtected, document->isWriteProtected());
        document->setWriteProtected(true);
        m_external.remove(view);
        followStep(view);
        const auto toEnd = [view] { view->setSelection(view->document()->size(), view->document()->size()); };
        if (document->isIndexing())
            connect(document, &Document::indexingFinished, view, toEnd, Qt::SingleShotConnection);
        else
            toEnd();
        m_followTimer->start();
    } else {
        document->setProperty(kFollowProperty, false);
        document->setWriteProtected(document->property(kFollowWasProtected).toBool());
    }
    updateFollowUi();
    updateReadOnlyUi();
    updateExternalChangeUi();
    scheduleSessionSave();
}

// One look at the file of a followed document: loads what was appended (at most a part, so
// the window never waits long), or the whole file if it was replaced (log rotation).
bool MainWindow::followStep(EditorView *view)
{
    Document *document = view->document();
    if (document->isIndexing())
        return false;
    const Document::DiskChange change = document->diskChange(true);
    if (change == Document::DiskChange::None || change == Document::DiskChange::Removed)
        return false; // a rotated log comes back under its name: reloaded then
    const qint64 oldSize = document->size();
    const qint64 caret = view->caretPosition();
    const bool atEnd = caret == oldSize && view->selectionStart() == view->selectionEnd();
    if (change == Document::DiskChange::Appended && document->appendFromDisk(nullptr, kFollowChunk)) {
        if (atEnd)
            view->setSelection(document->size(), document->size());
        return document->size() - oldSize >= kFollowChunk;
    }
    QString error;
    if (!document->reload(&error)) {
        statusBar()->showMessage(tr("Cannot reload %1: %2").arg(document->displayName(), error), 10000);
        return false;
    }
    statusBar()->showMessage(tr("%1 was replaced by a new file and loaded again.").arg(document->displayName()), 10000);
    const auto toEnd = [view] { view->setSelection(view->document()->size(), view->document()->size()); };
    if (document->isIndexing())
        connect(document, &Document::indexingFinished, view, toEnd, Qt::SingleShotConnection);
    else
        toEnd();
    showLoadWarning(document);
    return false;
}

void MainWindow::followTick()
{
    bool any = false;
    bool more = false;
    for (int i = 0; i < m_tabs->count(); ++i) {
        EditorView *view = viewAt(i);
        if (!isFollowing(view))
            continue;
        any = true;
        more = followStep(view) || more;
    }
    if (!any)
        m_followTimer->stop();
    else
        m_followTimer->setInterval(more ? 0 : kFollowIntervalMs); // a large backlog: the next part right away
}

void MainWindow::updateFollowUi()
{
    updateActions();
}

void MainWindow::updateStatusBar()
{
    updateApiEnvironmentLabel();
    const EditorView *view = currentView();
    if (!view) {
        for (QLabel *label : {m_positionLabel, m_selectionLabel, m_indexingLabel, m_formatLabel})
            label->clear();
        m_lineEndingButton->setText(QString());
        m_indentButton->setText(QString());
        m_pathButton->setText(QString());
        m_pathButton->hide();
        m_encodingButton->setText(QString());
        return;
    }
    const Document *document = view->document();

    if (document->isIndexing())
        m_indexingLabel->setText(tr("Indexing... %1 lines so far (read-only until finished)")
                                     .arg(QLocale().toString(document->lineCount())));
    else if (m_counted.document == document && !m_counted.text.isEmpty())
        m_indexingLabel->setText(tr("%1 lines").arg(QLocale().toString(document->lineCount())) + QStringLiteral(" | ")
                                 + m_counted.text);
    else
        m_indexingLabel->setText(tr("%1 lines").arg(QLocale().toString(document->lineCount())));
    if (m_counted.document != document)
        m_countTimer->start(); // another document: count its words

    m_positionLabel->setText(tr("Ln %1, Col %2")
                                 .arg(view->caretLine() >= 0 ? QLocale().toString(view->caretLine() + 1)
                                                             : QStringLiteral("…"), // not indexed yet
                                      QLocale().toString(view->caretColumn())));

    if (view->cursorCount() > 1) { // several cursors: their count
        m_selectionLabel->setText(tr("%n cursor(s)", nullptr, view->cursorCount()));
    } else if (view->hasSelection()) {
        const qint64 start = view->selectionStart();
        const qint64 end = view->selectionEnd();
        const qint64 firstSelected = document->lineOfOffset(start);
        const qint64 lastSelected = document->lineOfOffset(end);
        const qint64 lines = firstSelected >= 0 && lastSelected >= 0 ? lastSelected - firstSelected + 1 : -1;
        const QString amount = end - start <= kMaxCountedSelection
                                   ? tr("%1 chars").arg(QLocale().toString(
                                         decodeToString(document->read(start, end - start), document->textEncoding())
                                             .toUcs4()
                                             .size()))
                                   : tr("%1 bytes").arg(QLocale().toString(end - start));
        QString text = tr("Sel %1 | %2 lines").arg(amount, lines >= 0 ? QLocale().toString(lines) : QStringLiteral("…"));
        // How often the selected text occurs in the document, once it is counted.
        const OccurrenceCounter::Result &found = view->occurrences()->result();
        if (!view->occurrences()->needle().isEmpty() && found.count >= 0)
            text += QStringLiteral(" | ")
                    + (found.capped ? tr("%1+ matches").arg(QLocale().toString(OccurrenceCounter::kLimit))
                                    : tr("%n match(es)", nullptr, found.count));
        m_selectionLabel->setText(text);
    } else {
        m_selectionLabel->clear();
    }
    // The hex view counts offsets and bytes instead of lines and characters.
    const HexView *shownHex = currentCompare() ? currentCompare()->activeHex() // a byte comparison
                              : currentPage() && currentPage()->hexActive() ? currentPage()->hex()
                                                                            : nullptr;
    if (const HexView *hex = shownHex) {
        m_positionLabel->setText(tr("Offset 0x%1 (%2)")
                                     .arg(QString::number(hex->caretPosition(), 16).toUpper(),
                                          QLocale().toString(hex->caretPosition())));
        m_selectionLabel->setText(hex->hasSelection()
                                      ? tr("Sel %1 bytes").arg(QLocale().toString(hex->selectionEnd() - hex->selectionStart()))
                                      : QString());
        m_editModeLabel->setText(hex->overwriteMode() ? tr("OVR") : tr("INS"));
        m_editModeLabel->setToolTip(hex->overwriteMode() ? tr("Overwrite mode (Insert switches)")
                                                         : tr("Insert mode (Insert switches)"));
        m_editModeLabel->show();
    } else if (!document->isReadOnly()) {
        m_editModeLabel->setText(view->overwriteMode() ? tr("OVR") : tr("INS"));
        m_editModeLabel->setToolTip(view->overwriteMode() ? tr("Overwrite mode (Insert switches)")
                                                          : tr("Insert mode (Insert switches)"));
        m_editModeLabel->show();
    } else {
        m_editModeLabel->hide();
    }

    updateIndentButton(view);
    {
        const Document::LineEnding ending = document->lineEnding();
        const QString name = ending == Document::LineEnding::CRLF ? tr("Windows (CR LF)")
                             : ending == Document::LineEnding::CR ? tr("Macintosh (CR)")
                                                                  : tr("Unix (LF)");
        // Both CR LF and LF in the text: shown, the menu makes them uniform.
        m_lineEndingButton->setText(document->hasMixedLineEndings() ? tr("Mixed (%1)").arg(name) : name);
        m_lineEndingButton->setToolTip(document->hasMixedLineEndings()
                                           ? tr("The text has CR LF and LF line breaks; new lines get %1. Click to convert all "
                                                "line breaks to one kind.")
                                                 .arg(name)
                                           : tr("Line endings: click to convert"));
    }
    m_encodingButton->setText(encodingName(document->encoding()));
    if (m_characterPanel)
        m_characterPanel->setEncoding(document->encoding().encoding);

    // File type and the structure path at the caret, e.g. "$.users[3].name  (Index 3 of 15)".
    const DocumentStructure *structure = view->structure();
    m_formatLabel->setText(structure->format() ? structure->format()->formatName() : tr("Plain text"));
    if (const auto schema = structure->schema()) // the JSON Schema in use
        m_formatLabel->setText(tr("%1 · Schema: %2").arg(m_formatLabel->text(), schema->name));
    else if (const auto xmlSchema = structure->xmlSchema()) // or the XML Schema
        m_formatLabel->setText(tr("%1 · Schema: %2").arg(m_formatLabel->text(), xmlSchema->name));
    // A binary format: its name, and the section and field at the caret.
    if (const DocumentPage *page = currentPage(); page && page->binary() && page->binary()->format()) {
        const BinaryAnalysis *binary = page->binary();
        m_formatLabel->setText(binary->format()->formatName());
        const qint64 caret = page->hexActive() && page->hex() ? page->hex()->caretPosition() : view->caretPosition();
        const QString where = binary->describe(caret);
        m_pathButton->setText(where);
        m_pathButton->setVisible(!where.isEmpty());
        return;
    }
    QString path = structure->pathAt(view->caretPosition());
    if (const int node = structure->nodeAt(view->caretPosition()); node >= 0) {
        const auto &nodes = structure->tree()->nodes;
        const StructureNode &current = nodes[size_t(node)];
        if (current.parent >= 0 && nodes[size_t(current.parent)].kind == StructureNode::Kind::Array)
            path += QStringLiteral("  ") + tr("(Index %1 of %2)").arg(current.index).arg(nodes[size_t(current.parent)].childCount);
    }
    m_pathButton->setText(path);
    m_pathButton->setVisible(!path.isEmpty());
}

void MainWindow::trackIndexing(Document *document)
{
    if (!document->isIndexing())
        return;
    QPointer<ProgressTask> task = m_progress->begin(tr("Indexing %1").arg(document->displayName()));
    task->setRange(100);
    const auto connection = std::make_shared<QMetaObject::Connection>();
    *connection = connect(document, &Document::indexingProgress, task, [task](int percent) {
        if (task)
            task->setValue(percent);
    });
    connect(document, &Document::indexingFinished, task, &ProgressTask::finish, Qt::SingleShotConnection);
    connect(document, &QObject::destroyed, task, &ProgressTask::finish); // closed while indexing
}

bool MainWindow::saveDocument(Document *document, const QString &path, QString *error)
{
    applySaveRules(document, path);
    constexpr qint64 kShowProgressFrom = 16 * 1024 * 1024;
    if (document->size() < kShowProgressFrom) {
        const bool saved = document->saveAs(path, error);
        if (saved)
            addRecentFile(path);
        return saved;
    }
    ProgressTask *task = m_progress->begin(tr("Saving %1").arg(QFileInfo(path).fileName()));
    QElapsedTimer sinceRepaint;
    sinceRepaint.start();
    const bool saved = document->saveAs(path, error, [task, &sinceRepaint](qint64 written, qint64 total) {
        task->setRange(total / 1024);
        task->setValue(written / 1024);
        // Saving runs on this thread: let the bar repaint, but take no input meanwhile.
        if (sinceRepaint.elapsed() >= 50) {
            QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
            sinceRepaint.restart();
        }
    });
    if (saved)
        task->finish();
    else
        task->fail(*error);
    if (saved)
        addRecentFile(path);
    return saved;
}

void MainWindow::applyFormat(EditorView *view)
{
    // A split editor's halves share the format: chosen in either, decided for the first.
    DocumentPage *owner = DocumentPage::of(view);
    if (owner && view == owner->secondEditor()) {
        owner->editor()->setProperty(kFormatProperty, view->property(kFormatProperty));
        view = owner->editor();
    }
    const Document *document = view->document();
    const QByteArray head = document->read(0, 64 * 1024);
    // A format chosen in the Language menu wins; one that is gone (plugin off) falls back to detection.
    const QString chosen = view->property(kFormatProperty).toString();
    FormatPlugin *format = nullptr;
    bool decided = chosen == QLatin1String(kPlainTextFormat);
    for (FormatPlugin *candidate : m_formats->formats()) {
        if (!decided && !chosen.isEmpty() && candidate->formatId() == chosen) {
            format = candidate;
            decided = true;
        }
    }
    view->setFormat(decided ? format : m_formats->formatFor(document->filePath(), head));
    if (owner && owner->secondEditor()) {
        owner->secondEditor()->setProperty(kFormatProperty, view->property(kFormatProperty));
        owner->secondEditor()->setFormat(view->format());
    }
    // Another format can mean other settings.
    if (owner && view == owner->editor())
        applyViewSettings(view);
    // A known binary format colors the sections of both views.
    if (DocumentPage *page = DocumentPage::of(view))
        page->setBinaryFormat(looksBinary(head) || !view->format() ? m_formats->binaryFormatFor(document->filePath(), head)
                                                                   : nullptr);
    // An 010 template for this kind of file, once the tab is set up.
    if (DocumentPage *page = DocumentPage::of(view); page && view == page->editor() && !page->structuresDecided())
        QTimer::singleShot(0, this, [this, guard = QPointer<DocumentPage>(page)] {
            if (guard)
                applyAutomaticTemplate(guard);
        });
    updateSchema(view);
    if (view == currentView()) {
        m_formatBar->setView(view); // e.g. "Save As" with another extension
        syncViewToggles();
    }
}

SchemaLibrary *MainWindow::schemaLibrary()
{
    if (!m_schemas) {
        m_schemas = new SchemaLibrary(m_settings->dataDirectory(), this);
        const AppSettingsValues &values = m_settings->values();
        m_schemas->setOptions({values.schemaEnabled, values.schemaCatalog, values.schemaMappings, values.offline, values.schemaHosts});
        connect(m_schemas, &SchemaLibrary::bundleChanged, this, [this](const QString &root) {
            for (EditorView *view : findChildren<EditorView *>()) {
                const auto schema = view->structure()->schema();
                const auto xmlSchema = view->structure()->xmlSchema();
                if (root.isEmpty() || (!schema && !xmlSchema) || (schema && schema->root == root) || (xmlSchema && xmlSchema->root == root))
                    updateSchema(view);
            }
        });
        connect(m_schemas, &SchemaLibrary::message, this, [this](const QString &text) { statusBar()->showMessage(text, 10000); });
        connect(m_schemas, &SchemaLibrary::hostPermissionNeeded, this, &MainWindow::askSchemaHost);
    }
    return m_schemas;
}

// A document names a schema on a server w+ does not know: a bar above the editor asks.
// One server at a time; the others wait for their turn.
void MainWindow::askSchemaHost(const QString &host)
{
    if (!m_schemaHostBar) {
        m_schemaHostBar = new QFrame(this);
        m_schemaHostBar->setObjectName(QStringLiteral("schemaHostBar"));
        auto *icon = new QLabel(m_schemaHostBar);
        icon->setObjectName(QStringLiteral("noticeIcon"));
        icon->setPixmap(style()->standardIcon(QStyle::SP_MessageBoxQuestion).pixmap(24, 24));
        m_schemaHostLabel = new QLabel(m_schemaHostBar);
        m_schemaHostLabel->setObjectName(QStringLiteral("schemaHostLabel"));
        m_schemaHostLabel->setWordWrap(true);
        const auto button = [this](const char *name, const QString &text, auto answer) {
            auto *b = new QPushButton(text, m_schemaHostBar);
            b->setObjectName(QString::fromLatin1(name));
            connect(b, &QPushButton::clicked, this, [this, answer] {
                const QString host = m_schemaHosts.isEmpty() ? QString() : m_schemaHosts.takeFirst();
                if (!host.isEmpty())
                    answer(host);
                if (m_schemaHosts.isEmpty())
                    m_schemaHostBar->hide();
                else
                    askSchemaHost({});
            });
            return b;
        };
        auto *once = button("schemaHostLoad", tr("Load"), [this](const QString &host) { m_schemas->allowHost(host); });
        auto *always = button("schemaHostAlways", tr("Always From This Server"), [this](const QString &host) {
            AppSettingsValues values = m_settings->values();
            if (!values.schemaHosts.contains(host))
                values.schemaHosts << host;
            m_settings->setValues(values);
            m_schemas->allowHost(host);
        });
        auto *no = button("schemaHostDeny", tr("Do Not Load"), [this](const QString &host) { m_schemas->denyHost(host); });
        auto *layout = new QHBoxLayout(m_schemaHostBar);
        layout->setContentsMargins(8, 5, 8, 5);
        layout->setSpacing(8);
        layout->addWidget(icon);
        layout->addWidget(m_schemaHostLabel, 1);
        layout->addWidget(once);
        layout->addWidget(always);
        layout->addWidget(no);
        if (auto *central = qobject_cast<QVBoxLayout *>(centralWidget()->layout()))
            central->insertWidget(central->indexOf(m_readOnlyBar) + 1, m_schemaHostBar);
        styleNoticeBars();
    }
    if (!host.isEmpty() && !m_schemaHosts.contains(host))
        m_schemaHosts << host;
    if (m_schemaHosts.isEmpty())
        return;
    m_schemaHostLabel->setText(tr("A document names a schema on %1. Loading it tells that server that the file was opened.")
                                   .arg(m_schemaHosts.first()));
    m_schemaHostBar->show();
}

void MainWindow::updateSchema(EditorView *view)
{
    DocumentStructure *structure = view->structure();
    const QString id = structure->format() ? structure->format()->formatId() : QString();
    if (id == QLatin1String("xml") && m_settings->values().schemaEnabled) {
        structure->setSchema(nullptr);
        // XML Schema: xsi:noNamespaceSchemaLocation or xsi:schemaLocation ("namespace URL ...") at the root.
        const Document *document = view->document();
        QString declared;
        QString rootNamespace; // xmlns of the root element (FHIR)
        if (const auto tree = structure->tree()) {
            int root = -1;
            for (size_t i = 0; i < tree->nodes.size() && root < 0; ++i)
                if (tree->nodes[i].parent < 0 && tree->nodes[i].kind == StructureNode::Kind::Element)
                    root = int(i);
            for (size_t i = size_t(root + 1); root >= 0 && i < tree->nodes.size() && tree->nodes[i].parent == root
                                              && tree->nodes[i].kind == StructureNode::Kind::Scalar; ++i) {
                const StructureNode &attribute = tree->nodes[i];
                const QString raw = QString::fromUtf8(document->read(attribute.nameStart, attribute.nameLength));
                const QString name = raw.section(QLatin1Char(':'), -1);
                const QByteArray head = document->read(0, attribute.end);
                if (raw == QLatin1String("xmlns")) {
                    rootNamespace = StructureValues::scalarValue(attribute, head, false).text;
                    continue;
                }
                if (name != QLatin1String("noNamespaceSchemaLocation") && name != QLatin1String("schemaLocation"))
                    continue;
                const QStringList parts = StructureValues::scalarValue(attribute, head, false).text.split(QLatin1Char(' '), Qt::SkipEmptyParts);
                if (!parts.isEmpty() && declared.isEmpty())
                    declared = name == QLatin1String("schemaLocation") && parts.size() >= 2 ? parts[1] : parts.front();
            }
        }
        const QString root = schemaLibrary()->xmlSchemaFor(document->filePath(), declared, rootNamespace);
        structure->setXmlSchema(root.isEmpty() ? nullptr : schemaLibrary()->xmlBundle(root));
        return;
    }
    structure->setXmlSchema(nullptr);
    if ((id != QLatin1String("json") && id != QLatin1String("yaml")) || !m_settings->values().schemaEnabled) {
        structure->setSchema(nullptr);
        return;
    }
    // The schema the document names itself: "$schema" at the top, or YAML's modeline comment.
    const Document *document = view->document();
    QString declared;
    QStringList rootKeys; // the keys at the top (a schema found by its content, e.g. FHIR)
    if (const auto tree = structure->tree(); tree && !tree->nodes.empty()) {
        for (size_t i = 1; i < std::min<size_t>(tree->nodes.size(), 4096); ++i) { // "$schema" comes early
            const StructureNode &node = tree->nodes[i];
            if (node.parent != 0 || node.nameStart < 0)
                continue;
            const QByteArray key = document->read(node.nameStart, node.nameLength);
            rootKeys << QString::fromUtf8(key);
            if (key != "$schema" || !declared.isEmpty())
                continue;
            const QByteArray head = document->read(0, node.end);
            const ValuePath::Literal value = StructureValues::scalarValue(node, head, id == QLatin1String("yaml"));
            if (value.type == ValuePath::Literal::Type::String)
                declared = value.text;
        }
    }
    if (declared.isEmpty() && id == QLatin1String("yaml"))
        declared = SchemaLibrary::yamlModeline(document->read(0, 4096));
    const QString root = schemaLibrary()->schemaFor(document->filePath(), declared, rootKeys);
    structure->setSchema(root.isEmpty() ? nullptr : schemaLibrary()->bundle(root));
}

// ---------------------------------------------------------------- document types

QString MainWindow::formatIdOf(const EditorView *view) const
{
    return view && view->format() ? view->format()->formatId() : QString::fromLatin1(kPlainTextFormat);
}

EditorSettings MainWindow::settingsFor(const EditorView *view) const
{
    return AppSettings::editorSettingsFor(m_settings->values(), formatIdOf(view));
}

void MainWindow::applyViewSettings(EditorView *view)
{
    DocumentPage *page = DocumentPage::of(view);
    const EditorSettings settings = settingsFor(view);
    view->setSettings(settings);
    if (page && view == page->editor())
        page->setSettings(settings, m_settings->values().zoomPercent); // hex view, split editor, parts
}

void MainWindow::syncViewToggles()
{
    // Without signals: setting the check marks must not change any setting.
    const EditorSettings e = currentView() && currentPage() ? settingsFor(currentView()) : m_settings->values().editor;
    for (const auto &[action, member] : m_toggles) {
        const QSignalBlocker blocker(action);
        action->setChecked(e.*member);
    }
    {
        const QSignalBlocker blocker(m_showAllCharactersAction);
        m_showAllCharactersAction->setChecked(e.showWhitespace && e.showLineEndings && e.showControlCharacters);
    }
    for (QAction *action : m_wrapGroup->actions())
        action->setChecked(WrapMode(action->data().toInt()) == e.wrapMode);
}

void MainWindow::changeEditorSetting(const QString &typeKey, const std::function<void(EditorSettings &)> &general,
                                     const QVariant &typeValue)
{
    AppSettingsValues values = m_settings->values();
    const QString id = currentPage() ? formatIdOf(currentView()) : QString();
    auto type = values.documentTypes.find(id);
    if (!typeKey.isEmpty() && type != values.documentTypes.end() && type->contains(typeKey))
        type->insert(typeKey, typeValue); // the document's type has its own value: that one changes
    else
        general(values.editor);
    m_settings->setValues(values);
}

void MainWindow::insertIntoEditor(const QString &text)
{
    EditorView *view = currentView();
    if (!view || text.isEmpty())
        return;
    const Document *document = view->document();
    if (document->isReadOnly()) {
        statusBar()->showMessage(tr("The document is read-only."), 4000);
        return;
    }
    int unrepresentable = 0;
    document->encodeText(text, &unrepresentable);
    if (unrepresentable > 0)
        statusBar()->showMessage(tr("%n character(s) cannot be written in %1 and became \"?\".", nullptr, unrepresentable)
                                     .arg(encodingName(document->encoding())),
                                 6000);
    view->pasteText(text);
    if (DocumentPage *page = currentPage())
        page->setFocusToView();
}

void MainWindow::showFolderCompare(bool show)
{
    if (!m_folderCompareDock) {
        if (!show)
            return;
        m_folderCompare = new FolderComparePanel;
        m_folderCompare->setSkipFolders(SearchJob::splitList(m_settings->values().searchSkipFolders));
        m_folderCompare->setProgressCenter(m_progress);
        connect(m_folderCompare, &FolderComparePanel::openRequested, this, &MainWindow::openFiles);
        connect(m_folderCompare, &FolderComparePanel::compareRequested, this, &MainWindow::compareFiles);
        // Copied over an open document: its tab learns of it at once.
        connect(m_folderCompare, &FolderComparePanel::filesWritten, this, &MainWindow::checkExternalChanges);
        m_folderCompareDock = new QDockWidget(tr("Folder Comparison"), this);
        m_folderCompareDock->setObjectName(QStringLiteral("folderCompareDock"));
        m_folderCompareDock->setWidget(m_folderCompare);
        addDockWidget(Qt::BottomDockWidgetArea, m_folderCompareDock);
        if (m_searchResults && !m_searchResults->isHidden())
            tabifyDockWidget(m_searchResults, m_folderCompareDock);
        connect(m_folderCompareDock, &QDockWidget::visibilityChanged, this, [this](bool visible) {
            if (!m_folderCompareDock->isHidden() || !visible)
                m_folderCompareAction->setChecked(!m_folderCompareDock->isHidden());
        });
        // The folders of the last session, else the current document's folder as the left side.
        if (!m_compareLeft.isEmpty() || !m_compareRight.isEmpty())
            m_folderCompare->setFolders(m_compareLeft, m_compareRight);
        else if (const EditorView *view = currentView(); view && !view->document()->filePath().isEmpty())
            m_folderCompare->setFolders(QFileInfo(view->document()->filePath()).absolutePath(), QString());
    }
    m_folderCompareAction->setChecked(show);
    m_folderCompareDock->setVisible(show);
    if (show)
        m_folderCompareDock->raise();
}

void MainWindow::compareFolders(const QString &left, const QString &right)
{
    showFolderCompare(true);
    m_folderCompare->setFolders(left, right);
    m_folderCompare->compare();
}

void MainWindow::compareFiles(const QString &left, const QString &right)
{
    // A file that is open already is compared as it is in its tab (with unsaved changes).
    const auto documentOf = [this](const QString &path, bool *owned) -> Document * {
        for (int i = 0; i < m_tabs->count(); ++i) {
            if (!tabFilePath(i).isEmpty() && QFileInfo(tabFilePath(i)) == QFileInfo(path)) {
                if (EditorView *view = tabEditor(i)) {
                    *owned = false;
                    return view->document();
                }
            }
        }
        auto *document = new Document;
        QString error;
        if (!document->load(path, &error)) {
            delete document;
            QMessageBox::warning(this, tr("Compare"), tr("%1 could not be read: %2").arg(QDir::toNativeSeparators(path), error));
            return nullptr;
        }
        *owned = true;
        return document;
    };
    bool leftOwned = false;
    bool rightOwned = false;
    Document *a = documentOf(left, &leftOwned);
    if (!a)
        return;
    Document *b = documentOf(right, &rightOwned);
    if (!b) {
        if (leftOwned)
            delete a;
        return;
    }
    openCompare(a, leftOwned, a->displayName(), b, rightOwned, b->displayName());
}

void MainWindow::showIssuesPanel(int kind, bool show)
{
    QDockWidget *&dock = m_issuesDocks[kind];
    IssuesPanel *&panel = m_issuesPanels[kind];
    if (!dock) {
        if (!show)
            return;
        panel = new IssuesPanel(IssuesPanel::Kind(kind));
        dock = new QDockWidget(kind == int(IssuesPanel::Kind::Spelling) ? tr("Spelling and Grammar") : tr("Syntax Errors"), this);
        dock->setObjectName(kind == int(IssuesPanel::Kind::Spelling) ? QStringLiteral("spellingIssuesDock")
                                                                     : QStringLiteral("syntaxIssuesDock"));
        dock->setWidget(panel);
        // Where the data inspector is: on the right, as tabs with what is there already.
        QDockWidget *neighbour = nullptr;
        for (QDockWidget *other : findChildren<QDockWidget *>()) {
            if (other != dock && !other->isHidden() && dockWidgetArea(other) == Qt::RightDockWidgetArea)
                neighbour = other;
        }
        addDockWidget(Qt::RightDockWidgetArea, dock);
        if (neighbour)
            tabifyDockWidget(neighbour, dock);
        connect(dock, &QDockWidget::visibilityChanged, this, [this, kind](bool visible) {
            QDockWidget *self = m_issuesDocks[kind];
            if (!self->isHidden() || !visible)
                m_issuesActions[kind]->setChecked(!self->isHidden());
        });
    }
    panel->setView(show ? currentView() : nullptr); // a hidden panel does no work
    dock->setVisible(show);
    if (show)
        dock->raise();
    scheduleSessionSave();
}

void MainWindow::followCurrentViewInPanels()
{
    // The action, not isVisible(): a dock behind another dock's tab (or in a window not shown
    // yet) is not visible but must still follow the tabs.
    if (m_outlinePanel && m_outlineAction->isChecked())
        m_outlinePanel->setView(currentView());
    for (int kind = 0; kind < 2; ++kind) {
        if (m_issuesPanels[kind] && m_issuesActions[kind]->isChecked())
            m_issuesPanels[kind]->setView(currentView());
    }
    const DocumentPage *page = currentPage();
    if (m_stringsPanel && m_stringsAction->isChecked())
        m_stringsPanel->setView(page ? page->editor() : nullptr);
    if (m_disassemblyPanel && m_disassemblyAction->isChecked())
        syncDisassemblyPanel();
    if (m_patchPanel && m_patchAction->isChecked())
        m_patchPanel->setView(page ? page->editor() : nullptr);
    if (m_histogramPanel && m_histogramAction->isChecked())
        m_histogramPanel->setView(page ? page->editor() : nullptr);
    if (m_valueSearchPanel && !m_valueSearchDock->isHidden())
        m_valueSearchPanel->setView(page ? page->editor() : nullptr);
    if (m_yaraPanel && !m_yaraDock->isHidden())
        updateYaraPanel();
}

QDockWidget *MainWindow::addRightDock(const QString &title, const char *name, QWidget *widget, QAction *action)
{
    auto *dock = new QDockWidget(title, this);
    dock->setObjectName(QLatin1String(name));
    dock->setWidget(widget);
    // On the right, as a tab with what is there already (the data inspector).
    QDockWidget *neighbour = nullptr;
    for (QDockWidget *other : findChildren<QDockWidget *>()) {
        if (other != dock && !other->isHidden() && dockWidgetArea(other) == Qt::RightDockWidgetArea)
            neighbour = other;
    }
    addDockWidget(Qt::RightDockWidgetArea, dock);
    if (neighbour)
        tabifyDockWidget(neighbour, dock);
    connect(dock, &QDockWidget::visibilityChanged, this, [dock, action](bool visible) {
        if (!dock->isHidden() || !visible)
            action->setChecked(!dock->isHidden());
    });
    return dock;
}

// Selects bytes chosen in a panel (strings, patches), if `view` is still the current document.
static void selectBytesInPage(DocumentPage *page, const EditorView *view, qint64 offset, qint64 length)
{
    if (!page || page->editor() != view)
        return;
    const qint64 size = page->editor()->document()->size();
    const qint64 start = std::clamp<qint64>(offset, 0, size);
    page->editor()->setSelection(start, std::min(size, start + length)); // the hex view follows
    page->setFocusToView();
}

void MainWindow::showStringsPanel(bool show)
{
    if (!m_stringsDock) {
        if (!show)
            return;
        m_stringsPanel = new StringsPanel;
        m_stringsDock = addRightDock(tr("Strings"), "stringsDock", m_stringsPanel, m_stringsAction);
        connect(m_stringsPanel, &StringsPanel::jumpRequested, this, [this](qint64 offset, qint64 length) {
            selectBytesInPage(currentPage(), m_stringsPanel->view(), offset, length);
        });
    }
    const DocumentPage *page = currentPage();
    m_stringsPanel->setView(show && page ? page->editor() : nullptr); // a hidden panel does no work
    m_stringsDock->setVisible(show);
    if (show)
        m_stringsDock->raise();
}

void MainWindow::showDisassemblyPanel(bool show, qint64 at)
{
    if (!m_disassemblyDock) {
        if (!show)
            return;
        m_disassemblyPanel = new DisassemblyPanel;
        m_disassemblyDock = addRightDock(tr("Disassembly"), "disassemblyDock", m_disassemblyPanel, m_disassemblyAction);
        connect(m_disassemblyPanel, &DisassemblyPanel::selectRequested, this, [this](qint64 offset, qint64 length, bool focus) {
            DocumentPage *page = currentPage();
            if (!page || page->editor() != m_disassemblyPanel->view())
                return;
            if (focus) {
                selectBytesInPage(page, m_disassemblyPanel->view(), offset, length);
                return;
            }
            const qint64 size = page->editor()->document()->size();
            const qint64 start = std::clamp<qint64>(offset, 0, size);
            page->editor()->setSelection(start, std::min(size, start + length)); // the hex view follows
        });
    }
    if (show && !m_disassemblyAction->isChecked()) {
        const QSignalBlocker blocker(m_disassemblyAction);
        m_disassemblyAction->setChecked(true);
    }
    m_disassemblyDock->setVisible(show);
    if (show) {
        m_disassemblyDock->raise();
        syncDisassemblyPanel();
        if (at >= 0)
            m_disassemblyPanel->disassembleAt(at);
    } else {
        m_disassemblyPanel->setView(nullptr); // a hidden panel does no work
    }
}

// The current document and its loaded labels in the disassembly.
void MainWindow::syncDisassemblyPanel()
{
    if (!m_disassemblyPanel || m_disassemblyDock->isHidden())
        return;
    const DocumentPage *page = currentPage();
    EditorView *view = page ? page->editor() : nullptr;
    if (view != m_disassemblyPanel->view())
        m_disassemblyPanel->setView(view);
    m_disassemblyPanel->setLabels(page ? page->labels() : std::vector<HexView::Label>());
}

HexView *MainWindow::activeHexView() const
{
    if (const ComparePage *compare = currentCompare())
        return compare->activeHex();
    const DocumentPage *page = currentPage();
    return page && page->hexShown() && page->hex() ? page->hex() : nullptr;
}

void MainWindow::showByteOperations()
{
    HexView *hex = activeHexView();
    if (!hex) {
        statusBar()->showMessage(tr("Byte operations work in the hex view."), 5000);
        return;
    }
    Document *document = hex->document();
    if (document->isReadOnly()) {
        statusBar()->showMessage(tr("The document is read-only."), 5000);
        return;
    }
    const bool whole = !hex->hasSelection();
    const qint64 from = whole ? 0 : hex->selectionStart();
    const qint64 to = whole ? document->size() : hex->selectionEnd();
    ByteOperationsDialog dialog(to - from, whole, this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    if (dialog.inserts()) {
        const QByteArray bytes = dialog.insertBytes();
        const qint64 caret = hex->caretPosition();
        document->breakUndoGroup();
        document->insert(caret, bytes);
        document->breakUndoGroup();
        hex->setSelection(caret, caret + bytes.size());
        return;
    }
    constexpr qint64 kMaxBytes = qint64(256) << 20;
    if (to - from > kMaxBytes) {
        QMessageBox::warning(this, tr("Byte Operations"), tr("More than %L1 MB cannot be changed at once; select a part.").arg(kMaxBytes >> 20));
        return;
    }
    QString error;
    const std::optional<QByteArray> changed = ByteOps::apply(document->read(from, to - from), dialog.options(), &error);
    if (!changed) {
        QMessageBox::warning(this, tr("Byte Operations"), error);
        return;
    }
    document->breakUndoGroup();
    document->replace(from, to - from, *changed);
    document->breakUndoGroup();
    hex->setSelection(from, to);
}

void MainWindow::showValueSearch()
{
    if (!m_valueSearchDock) {
        m_valueSearchPanel = new ValueSearchPanel;
        m_valueSearchToggle = new QAction(this); // keeps the dock's state, not in a menu
        m_valueSearchToggle->setCheckable(true);
        m_valueSearchDock = addRightDock(tr("Find Values"), "valueSearchDock", m_valueSearchPanel, m_valueSearchToggle);
        connect(m_valueSearchPanel, &ValueSearchPanel::jumpRequested, this, [this](qint64 offset, qint64 length) {
            selectBytesInPage(currentPage(), m_valueSearchPanel->view(), offset, length);
        });
        connect(m_valueSearchDock, &QDockWidget::visibilityChanged, this, [this](bool visible) {
            if (visible) {
                const DocumentPage *page = currentPage();
                m_valueSearchPanel->setView(page ? page->editor() : nullptr);
            }
        });
    }
    const DocumentPage *page = currentPage();
    m_valueSearchPanel->setView(page ? page->editor() : nullptr);
    m_valueSearchDock->show();
    m_valueSearchDock->raise();
    m_valueSearchPanel->valueEdit()->setFocus();
}

// Whether a view shows YARA rules: by its format, or by the extension while a restored tab is not loaded.
static bool showsYaraRules(const EditorView *view)
{
    if (!view)
        return false;
    if (const FormatPlugin *format = view->format())
        return format->formatId() == QLatin1String("yara");
    const QString suffix = QFileInfo(view->document()->filePath()).suffix().toLower();
    return suffix == QLatin1String("yar") || suffix == QLatin1String("yara");
}

void MainWindow::updateYaraPanel()
{
    QList<EditorView *> rules;
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (const DocumentPage *page = pageAt(i); page && showsYaraRules(page->editor()))
            rules << page->editor();
    }
    m_yaraPanel->setRuleViews(rules);
    // A rules tab is what runs, not what is scanned: the document scanned stays.
    DocumentPage *page = currentPage();
    if (page && showsYaraRules(page->editor()))
        m_yaraPanel->selectRules(page->editor());
    else
        m_yaraPanel->setView(page ? page->editor() : nullptr);
}

void MainWindow::showYaraPanel()
{
    if (!m_yaraDock) {
        m_yaraPanel = new YaraPanel(m_settings->dataDirectory() + QStringLiteral("/yara"));
        m_yaraPanel->setRecentFiles(m_settings->storage().value(QStringLiteral("yara/recentFiles")).toStringList());
        m_yaraToggle = new QAction(this); // keeps the dock's state, not in a menu
        m_yaraToggle->setCheckable(true);
        m_yaraDock = addRightDock(tr("YARA Rules"), "yaraDock", m_yaraPanel, m_yaraToggle);
        connect(m_yaraPanel, &YaraPanel::jumpRequested, this, [this](qint64 offset, qint64 length) {
            EditorView *view = m_yaraPanel->view();
            const int index = view ? indexOfView(view) : -1;
            if (index < 0)
                return;
            m_tabs->setCurrentIndex(index);
            selectBytesInPage(currentPage(), view, offset, length);
        });
        connect(m_yaraPanel, &YaraPanel::ruleLocationRequested, this, [this](EditorView *view, const QString &path, qint64 offset) {
            if (view && indexOfView(view) >= 0)
                m_tabs->setCurrentIndex(indexOfView(view));
            else if (!path.isEmpty())
                openFiles({path});
            else
                return;
            DocumentPage *page = currentPage();
            if (!page)
                return;
            const qint64 at = std::clamp<qint64>(offset, 0, page->editor()->document()->size());
            page->editor()->setSelection(at, at);
            page->setFocusToView();
        });
        connect(m_yaraPanel, &YaraPanel::highlightRequested, this, [this](const std::vector<std::pair<qint64, qint64>> &ranges) {
            if (EditorView *view = m_yaraPanel->view()) {
                view->document()->marks()->addHighlights(ranges, 4);
                statusBar()->showMessage(tr("%L1 matches highlighted.").arg(ranges.size()), 5000);
            }
        });
        connect(m_yaraPanel, &YaraPanel::recentFilesChanged, this, [this](const QStringList &files) {
            m_settings->storage().setValue(QStringLiteral("yara/recentFiles"), files);
        });
        connect(m_yaraDock, &QDockWidget::visibilityChanged, this, [this](bool visible) {
            if (visible)
                updateYaraPanel();
        });
    }
    updateYaraPanel();
    m_yaraDock->show();
    m_yaraDock->raise();
}

void MainWindow::showCalculator(bool show)
{
    if (!m_calculatorDock) {
        if (!show)
            return;
        m_calculatorPanel = new CalculatorPanel;
        m_calculatorPanel->setContextProvider([this] { return calculatorContext(); });
        m_calculatorDock = addRightDock(tr("Calculator"), "calculatorDock", m_calculatorPanel, m_calculatorAction);
        connect(m_calculatorPanel, &CalculatorPanel::goToRequested, this, [this](qint64 offset) {
            DocumentPage *page = currentPage();
            if (!page)
                return;
            if (offset < 0 || offset >= page->editor()->document()->size()) {
                statusBar()->showMessage(tr("0x%1 is beyond the end of the document.").arg(QString::number(offset, 16).toUpper()), 5000);
                return;
            }
            selectBytesInPage(page, page->editor(), offset, 1);
        });
        connect(m_calculatorPanel, &CalculatorPanel::insertRequested, this, [this](const QString &text, quint64 bits, int width) {
            if (HexView *hex = activeHexView()) {
                Document *document = hex->document();
                if (document->isReadOnly())
                    return;
                const QByteArray bytes = Calculator::bytes(bits, width, calculatorContext().bigEndian);
                const qint64 at = hex->hasSelection() ? hex->selectionStart() : hex->caretPosition();
                document->breakUndoGroup();
                document->replace(at, hex->hasSelection() ? hex->selectionEnd() - at : 0, bytes);
                document->breakUndoGroup();
                hex->setSelection(at, at + bytes.size());
            } else if (EditorView *view = currentView(); view && !view->document()->isReadOnly()) {
                view->pasteText(text);
                view->setFocus();
            }
        });
    }
    m_calculatorDock->setVisible(show);
    if (show) {
        m_calculatorDock->raise();
        m_calculatorPanel->input()->setFocus();
    }
}

Calculator::Context MainWindow::calculatorContext() const
{
    Calculator::Context context;
    const HexView *hex = activeHexView();
    const EditorView *view = currentView();
    const Document *document = hex ? hex->document() : view ? view->document() : nullptr;
    if (!document)
        return context;
    const int order = m_settings->values().inspectorByteOrder;
    const DocumentPage *page = currentPage();
    const auto structure = page && page->binary() ? page->binary()->structure() : nullptr;
    context.bigEndian = order == 2 || (order == 0 && structure && structure->byteOrder == BinaryStructure::ByteOrder::Big);
    context.size = document->size();
    context.read = [snapshot = document->snapshot()](qint64 offset, qint64 length) { return snapshot.read(offset, length); };
    const qint64 caret = hex ? hex->caretPosition() : view->caretPosition();
    const qint64 start = hex ? hex->selectionStart() : view->selectionStart();
    const qint64 end = hex ? hex->selectionEnd() : view->selectionEnd();
    const auto integer = [](qint64 v) {
        TemplateValue value;
        value.kind = TemplateValue::Kind::Int;
        value.i = v;
        return value;
    };
    context.variables.insert(QStringLiteral("cur"), integer(caret));
    context.variables.insert(QStringLiteral("selStart"), integer(start));
    context.variables.insert(QStringLiteral("selEnd"), integer(end));
    context.variables.insert(QStringLiteral("selSize"), integer(end - start));
    context.variables.insert(QStringLiteral("size"), integer(document->size()));
    // The selected bytes as one number (up to 8, in the inspector's byte order); else 0.
    quint64 sel = 0;
    if (end > start && end - start <= 8) {
        const QByteArray bytes = document->read(start, end - start);
        for (qsizetype i = 0; i < bytes.size(); ++i) {
            const quint8 b = quint8(bytes[context.bigEndian ? i : bytes.size() - 1 - i]);
            sel = sel << 8 | b;
        }
    }
    TemplateValue selValue = integer(qint64(sel));
    selValue.isUnsigned = true;
    context.variables.insert(QStringLiteral("sel"), selValue);
    return context;
}

void MainWindow::selectionToCalculator()
{
    HexView *hex = activeHexView();
    EditorView *view = currentView();
    QString text;
    int width = 0;
    if (hex) {
        const qint64 length = hex->selectionEnd() - hex->selectionStart();
        if (length > 0 && length <= 8) {
            text = QStringLiteral("0x") + QString::number(quint64(calculatorContext().variables.value(QStringLiteral("sel")).i), 16).toUpper();
            width = length <= 1 ? 8 : length <= 2 ? 16 : length <= 4 ? 32 : 64;
        } else {
            text = QStringLiteral("0x") + QString::number(length > 0 ? hex->selectionStart() : hex->caretPosition(), 16).toUpper();
        }
    } else if (view && view->hasSelection()) {
        const Document *document = view->document();
        const qint64 length = std::min<qint64>(view->selectionEnd() - view->selectionStart(), 4096);
        text = decodeToString(document->read(view->selectionStart(), length), document->textEncoding());
        text = text.section(QLatin1Char('\n'), 0, 0).trimmed().left(1000);
    }
    if (!m_calculatorAction->isChecked())
        m_calculatorAction->setChecked(true); // makes and shows the dock
    else
        showCalculator(true);
    if (width)
        m_calculatorPanel->setWidth(width);
    if (hex)
        m_calculatorPanel->insertInput(text); // a value joins what is typed: "0x400 + " F8
    else if (!text.isEmpty())
        m_calculatorPanel->setInput(text); // an expression from the text replaces it
}

void MainWindow::calculateSelection()
{
    EditorView *view = currentView();
    if (activeHexView() || !view || !view->hasSelection()) {
        statusBar()->showMessage(tr("Select an expression in the text, e.g. 0x400 * 3."), 5000);
        return;
    }
    if (view->document()->isReadOnly()) {
        statusBar()->showMessage(tr("The document is read-only."), 5000);
        return;
    }
    const Document *document = view->document();
    const QString text = decodeToString(document->read(view->selectionStart(), std::min<qint64>(view->selectionEnd() - view->selectionStart(), 4096)),
                                        document->textEncoding())
                             .trimmed();
    const Calculator::Result result = m_calculatorPanel ? m_calculatorPanel->evaluateText(text) : Calculator::evaluate(text, calculatorContext());
    if (!result.error.isEmpty() || result.value.kind == TemplateValue::Kind::None) {
        statusBar()->showMessage(tr("%1: %2").arg(text.left(60), result.error), 6000);
        return;
    }
    const QString answer = Calculator::plainText(result.value, text.contains(QLatin1String("0x"), Qt::CaseInsensitive));
    view->pasteText(answer);
    statusBar()->showMessage(tr("%1 = %2").arg(text.left(60), answer), 5000);
}

void MainWindow::showHistogramPanel(bool show)
{
    if (!m_histogramDock) {
        if (!show)
            return;
        m_histogramPanel = new HistogramPanel;
        m_histogramDock = addRightDock(tr("Histogram"), "histogramDock", m_histogramPanel, m_histogramAction);
        connect(m_histogramPanel, &HistogramPanel::jumpRequested, this, [this](qint64 offset, qint64 length) {
            selectBytesInPage(currentPage(), m_histogramPanel->view(), offset, length);
        });
    }
    const DocumentPage *page = currentPage();
    m_histogramPanel->setView(show && page ? page->editor() : nullptr); // a hidden panel does no work
    m_histogramDock->setVisible(show);
    if (show)
        m_histogramDock->raise();
}

void MainWindow::showStructureDialog(DocumentPage *page, qint64 offset)
{
    AppliedStructure preset = m_lastStructure;
    preset.offset = offset;
    StructureDialog dialog(StructureDialog::folder(m_settings->dataDirectory()), preset, this);
    if (dialog.exec() != QDialog::Accepted || !page)
        return;
    const AppliedStructure structure = dialog.structure();
    m_lastStructure = structure;
    QString message;
    if (!applyStructure(page, structure, &message))
        QMessageBox::warning(this, tr("Apply Structure"), message);
    else if (page->mode() == DocumentPage::Mode::Text)
        page->setMode(DocumentPage::Mode::Hex);
}

bool MainWindow::applyStructure(DocumentPage *page, const AppliedStructure &structure, QString *message)
{
    const std::optional<BinaryAnalysis::Overlay> overlay =
        StructureDialog::overlayFor(structure, StructureDialog::folder(m_settings->dataDirectory()), message);
    if (!overlay)
        return false;
    std::vector<AppliedStructure> structures = page->structures();
    std::vector<BinaryAnalysis::Overlay> overlays = page->binary() ? page->binary()->overlays() : std::vector<BinaryAnalysis::Overlay>();
    structures.push_back(structure);
    overlays.push_back(*overlay);
    page->setStructures(std::move(structures), std::move(overlays));
    // How it ran, once the analysis is done.
    BinaryAnalysis *analysis = page->binary();
    auto connection = std::make_shared<QMetaObject::Connection>();
    *connection = connect(analysis, &BinaryAnalysis::changed, this, [this, analysis, connection, count = page->structures().size()] {
        if (analysis->overlayStatus().size() != count)
            return;
        disconnect(*connection);
        const BinaryAnalysis::OverlayStatus &status = analysis->overlayStatus().back();
        if (!status.error.isEmpty())
            statusBar()->showMessage(status.errorLine > 0 ? tr("%1: line %2: %3").arg(status.label).arg(status.errorLine).arg(status.error)
                                                          : tr("%1: %2").arg(status.label, status.error),
                                     20000);
        else
            statusBar()->showMessage(tr("%1: %n part(s)", nullptr, int(status.parts)).arg(status.label), 8000);
    });
    return true;
}

void MainWindow::applyAutomaticTemplate(DocumentPage *page)
{
    if (!m_settings->values().autoTemplates || page->structuresDecided())
        return;
    const Document *document = page->editor()->document();
    if (document->filePath().isEmpty())
        return;
    const QByteArray head = document->read(0, 8192);
    if (!looksBinary(head) && page->mode() == DocumentPage::Mode::Text)
        return; // text files keep their text view
    const std::optional<AppliedStructure> structure =
        StructureDialog::automaticFor(StructureDialog::folder(m_settings->dataDirectory()), document->filePath(), head);
    if (!structure)
        return;
    QString message;
    if (!applyStructure(page, *structure, &message))
        statusBar()->showMessage(message, 10000);
}

void MainWindow::removeStructures(DocumentPage *page)
{
    page->setStructures({}, {});
}

bool MainWindow::loadLabels(const QString &path, QString *message)
{
    DocumentPage *page = currentPage();
    if (!page)
        return false;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *message = tr("The file cannot be read: %1").arg(file.errorString());
        return false;
    }
    const Document *document = page->editor()->document();
    const std::optional<ExecutableMap> map = executableMapOf(document);
    const std::optional<SymbolFile> symbols = readSymbolFile(file.read(64 * 1024 * 1024), map ? &*map : nullptr);
    if (!symbols) {
        *message = tr("No names found. Supported: .map files of IDA and the Microsoft linker, IDA .lst listings, "
                      "Ghidra's symbol table as CSV, and lines of \"address name\".");
        return false;
    }
    // Addresses become file offsets through the program's sections; without a program
    // (a memory dump, firmware) the addresses are the offsets.
    std::vector<HexView::Label> labels;
    for (const ProgramSymbol &symbol : symbols->symbols) {
        const std::optional<qint64> offset = map ? map->locate(symbol.address).fileOffset
                                                 : (symbol.address < quint64(document->size()) ? std::optional<qint64>(qint64(symbol.address))
                                                                                               : std::nullopt);
        if (offset)
            labels.push_back({*offset, symbol.name});
    }
    std::stable_sort(labels.begin(), labels.end(), [](const HexView::Label &a, const HexView::Label &b) { return a.offset < b.offset; });
    const qsizetype outside = qsizetype(symbols->symbols.size() - labels.size());
    if (labels.empty()) {
        *message = tr("None of the %n name(s) lies in this file: is it the program the export belongs to?", nullptr,
                      int(symbols->symbols.size()));
        return false;
    }
    page->setLabels(std::move(labels));
    syncDisassemblyPanel();
    if (!page->hexShown())
        page->setMode(DocumentPage::Mode::Hex);
    *message = tr("%n label(s) loaded", nullptr, int(page->labels().size()));
    if (outside > 0)
        *message += QLatin1Char(' ') + tr("(%n outside the file)", nullptr, int(outside));
    return true;
}

bool MainWindow::goToProgramAddress(quint64 address, const QString &fromPath)
{
    // "game.exe.c", "game.c" or "game.exe_decompiled.c" belong to "game.exe".
    const QString from = QFileInfo(fromPath).fileName().toLower();
    struct Candidate
    {
        int tab;
        qint64 offset;
        bool named;
    };
    std::optional<Candidate> best;
    for (int i = 0; i < m_tabs->count(); ++i) {
        const DocumentPage *page = pageAt(i);
        if (!page)
            continue; // a restored tab not loaded yet, a compare tab
        const Document *document = page->editor()->document();
        if (!fromPath.isEmpty() && document->filePath() == fromPath)
            continue;
        const auto map = executableMapOf(document);
        if (!map)
            continue;
        const ExecutableMap::Place place = map->locate(address);
        if (!place.fileOffset)
            continue;
        const QString stem = QFileInfo(document->filePath()).completeBaseName().toLower();
        const bool named = !stem.isEmpty() && from.startsWith(stem);
        if (!best || (named && !best->named))
            best = Candidate{i, *place.fileOffset, named};
    }
    if (!best) {
        statusBar()->showMessage(tr("No open program contains the address 0x%1. Open the program (EXE, DLL, ELF) as well.")
                                     .arg(QString::number(address, 16).toUpper()),
                                 8000);
        return false;
    }
    m_tabs->setCurrentIndex(best->tab);
    DocumentPage *page = pageAt(best->tab);
    if (!page->hexShown())
        page->setMode(DocumentPage::Mode::Hex);
    selectBytesInPage(page, page->editor(), best->offset, 1);
    return true;
}

void MainWindow::showPatchesPanel(bool show)
{
    if (!m_patchDock) {
        if (!show)
            return;
        m_patchPanel = new PatchPanel;
        m_patchDock = addRightDock(tr("Patches"), "patchesDock", m_patchPanel, m_patchAction);
        connect(m_patchPanel, &PatchPanel::jumpRequested, this, [this](qint64 offset, qint64 length) {
            selectBytesInPage(currentPage(), m_patchPanel->view(), offset, length);
        });
    }
    const DocumentPage *page = currentPage();
    m_patchPanel->setView(show && page ? page->editor() : nullptr);
    m_patchDock->setVisible(show);
    if (show)
        m_patchDock->raise();
}

void MainWindow::checkSelectionSpelling()
{
    EditorView *view = currentView();
    if (!view)
        return;
    if (!view->hasSelection()) {
        statusBar()->showMessage(tr("Select the text to check first."), 5000);
        return;
    }
    const QStringList installed = SpellDictionaries::installed(m_settings->dataDirectory());
    if (!m_spell || installed.isEmpty()) {
        statusBar()->showMessage(m_spell ? tr("No dictionary is installed (Preferences > Spelling).")
                                         : tr("Spelling is still loading."),
                                 5000);
        return;
    }
    // The first chosen language that is installed, else the first installed one.
    QString language = installed.first();
    for (const QString &chosen : m_settings->values().spellLanguages) {
        if (installed.contains(chosen)) {
            language = chosen;
            break;
        }
    }
    view->checkSpellingIn(view->selectionStart(), view->selectionEnd(), language);
    statusBar()->showMessage(tr("The selection is checked in %1.").arg(SpellDictionaries::displayName(language)), 4000);
}

void MainWindow::showFolderPanel(bool show)
{
    if (!m_folderDock) {
        if (!show)
            return;
        m_folderPanel = new FolderPanel;
        m_folderPanel->setProjectFinder([this](const QString &path) { return projectFolderOf(path); });
        m_folderPanel->setCurrentFile([this] {
            const EditorView *view = currentView();
            return view ? view->document()->filePath() : QString();
        });
        m_folderPanel->setHiddenFolders(SearchJob::splitList(m_settings->values().searchSkipFolders));
        connect(m_folderPanel, &FolderPanel::openRequested, this, &MainWindow::openFiles);
        connect(m_folderPanel, &FolderPanel::findInFilesRequested, this,
                [this](const QString &folder) { m_search->showFindInFiles(folder); });
        connect(m_folderPanel, &FolderPanel::rootChanged, this, [this](const QString &folder) {
            m_folderRoot = folder;
            scheduleSessionSave();
        });
        m_folderDock = new QDockWidget(tr("Folder"), this);
        m_folderDock->setObjectName(QStringLiteral("folderDock"));
        m_folderDock->setWidget(m_folderPanel);
        addDockWidget(Qt::LeftDockWidgetArea, m_folderDock);
        connect(m_folderDock, &QDockWidget::visibilityChanged, this, [this](bool visible) {
            if (!m_folderDock->isHidden() || !visible)
                m_folderAction->setChecked(!m_folderDock->isHidden());
        });
        // The last folder, else the current document's project, else its folder.
        QString root = m_folderRoot;
        if (root.isEmpty() || !QFileInfo(root).isDir()) {
            const EditorView *view = currentView();
            const QString file = view ? view->document()->filePath() : QString();
            root = file.isEmpty() ? QString() : projectFolderOf(file);
            if (root.isEmpty() && !file.isEmpty())
                root = QFileInfo(file).absolutePath();
        }
        m_folderPanel->setRoot(root);
    }
    m_folderDock->setVisible(show);
    scheduleSessionSave();
}

void MainWindow::showOutlinePanel(bool show)
{
    if (!m_outlineDock) {
        if (!show)
            return;
        m_outlinePanel = new OutlinePanel;
        m_outlineDock = new QDockWidget(tr("Outline"), this);
        m_outlineDock->setObjectName(QStringLiteral("outlineDock"));
        m_outlineDock->setWidget(m_outlinePanel);
        addDockWidget(Qt::LeftDockWidgetArea, m_outlineDock);
        connect(m_outlineDock, &QDockWidget::visibilityChanged, this, [this](bool visible) {
            if (!m_outlineDock->isHidden() || !visible)
                m_outlineAction->setChecked(!m_outlineDock->isHidden());
        });
    }
    m_outlinePanel->setView(show ? currentView() : nullptr); // a hidden panel follows nothing
    m_outlineDock->setVisible(show);
    scheduleSessionSave();
}

void MainWindow::showCharacterPanel(bool show)
{
    if (!m_characterDock) {
        if (!show)
            return;
        m_characterPanel = new CharacterPanel;
        connect(m_characterPanel, &CharacterPanel::insertRequested, this, &MainWindow::insertIntoEditor);
        m_characterDock = new QDockWidget(tr("Character Table"), this);
        m_characterDock->setObjectName(QStringLiteral("characterDock"));
        m_characterDock->setWidget(m_characterPanel);
        addDockWidget(Qt::RightDockWidgetArea, m_characterDock);
        connect(m_characterDock, &QDockWidget::visibilityChanged, this, [this](bool visible) {
            if (!m_characterDock->isHidden() || !visible)
                m_characterAction->setChecked(!m_characterDock->isHidden());
        });
        if (EditorView *view = currentView())
            m_characterPanel->setEncoding(view->document()->encoding().encoding);
    }
    m_characterDock->setVisible(show);
}

void MainWindow::showClipboardPanel(bool show)
{
    if (!m_clipboardDock) {
        if (!show)
            return;
        auto *panel = new ClipboardPanel(m_clipboardHistory);
        connect(panel, &ClipboardPanel::insertRequested, this, &MainWindow::insertIntoEditor);
        m_clipboardDock = new QDockWidget(tr("Clipboard History"), this);
        m_clipboardDock->setObjectName(QStringLiteral("clipboardDock"));
        m_clipboardDock->setWidget(panel);
        addDockWidget(Qt::RightDockWidgetArea, m_clipboardDock);
        connect(m_clipboardDock, &QDockWidget::visibilityChanged, this, [this](bool visible) {
            if (!m_clipboardDock->isHidden() || !visible)
                m_clipboardAction->setChecked(!m_clipboardDock->isHidden());
        });
    }
    m_clipboardDock->setVisible(show);
}

void MainWindow::showPasteHistoryMenu()
{
    EditorView *view = currentView();
    if (!view)
        return;
    QMenu menu(this);
    menu.setObjectName(QStringLiteral("pasteHistoryMenu"));
    const QStringList &entries = m_clipboardHistory->entries();
    if (entries.isEmpty())
        menu.addAction(tr("The clipboard history is empty."))->setEnabled(false);
    for (int i = 0; i < entries.size() && i < 20; ++i) {
        QString line = ClipboardPanel::shortened(entries[i], 60);
        line.replace(QLatin1Char('&'), QStringLiteral("&&"));
        const QString number = i < 9 ? QStringLiteral("&%1  ").arg(i + 1) : (i == 9 ? QStringLiteral("1&0  ") : QStringLiteral("    "));
        QAction *action = menu.addAction(number + line);
        action->setToolTip(entries[i].left(1000));
        connect(action, &QAction::triggered, this, [this, text = entries[i]] { insertIntoEditor(text); });
    }
    menu.addSeparator();
    menu.addAction(m_clipboardAction);
    // At the caret.
    const QRect caret = static_cast<QWidget *>(view)->inputMethodQuery(Qt::ImCursorRectangle).toRect(); // public in QWidget
    menu.exec(view->mapToGlobal(caret.bottomLeft() + QPoint(0, 2)));
}

void MainWindow::setDocumentFormat(EditorView *view, const QString &formatId)
{
    if (!view || view->property(kFormatProperty).toString() == formatId)
        return;
    view->setProperty(kFormatProperty, formatId);
    applyFormat(view);
    if (view == currentView())
        updateStatusBar();
    scheduleSessionSave();
}

void MainWindow::fillLanguageMenu()
{
    // clear() keeps submenus and action groups (they are children, not actions): delete them.
    for (QMenu *sub : m_languageMenu->findChildren<QMenu *>(Qt::FindDirectChildrenOnly))
        delete sub;
    qDeleteAll(m_languageMenu->findChildren<QActionGroup *>(Qt::FindDirectChildrenOnly));
    m_languageMenu->clear();
    EditorView *view = currentView();
    const QString chosen = view ? view->property(kFormatProperty).toString() : QString();
    const FormatPlugin *active = view ? view->format() : nullptr;
    auto *group = new QActionGroup(m_languageMenu);
    const auto add = [&](QMenu *menu, const QString &text, const QString &id, bool checked) {
        QAction *action = menu->addAction(text);
        action->setObjectName(QStringLiteral("format:") + id);
        action->setCheckable(true);
        action->setChecked(checked);
        action->setEnabled(view != nullptr);
        connect(action, &QAction::triggered, this, [this, id] { setDocumentFormat(currentView(), id); });
        return action;
    };
    QAction *detect = add(m_languageMenu, tr("&Detect Automatically"), QString(), chosen.isEmpty());
    detect->setObjectName(QStringLiteral("format:auto"));
    m_languageMenu->addSeparator();
    group->addAction(add(m_languageMenu, tr("&Normal Text"), QString::fromLatin1(kPlainTextFormat), view && !active));
    m_languageMenu->addSeparator();
    // All formats, also those of plugins, in submenus by first letter (like Notepad++).
    std::vector<FormatPlugin *> formats = m_formats->formats();
    std::sort(formats.begin(), formats.end(), [](const FormatPlugin *a, const FormatPlugin *b) {
        return QString::compare(a->formatName(), b->formatName(), Qt::CaseInsensitive) < 0;
    });
    QMenu *letterMenu = nullptr;
    QChar letter;
    for (FormatPlugin *format : formats) {
        const QString name = format->formatName();
        const QChar first = name.isEmpty() ? QLatin1Char('?') : name.at(0).toUpper();
        if (!letterMenu || first != letter) {
            letter = first;
            letterMenu = m_languageMenu->addMenu(QStringLiteral("&") + letter);
            letterMenu->setObjectName(QStringLiteral("letter:") + letter);
        }
        QString text = name;
        text.replace(QLatin1Char('&'), QStringLiteral("&&"));
        QAction *action = add(letterMenu, text, format->formatId(), format == active);
        group->addAction(action);
        if (format == active) // the letter of the active format is marked too
            letterMenu->setTitle(QStringLiteral("&%1  ✓").arg(letter));
    }
    // Convert To: every format that writes data, when the document's format reads it.
    m_languageMenu->addSeparator();
    QMenu *convert = m_languageMenu->addMenu(tr("Convert To")); // no &: the letter menus use all letters
    convert->setObjectName(QStringLiteral("convertMenu"));
    const DataConverter *reader = FormatRegistry::dataConverter(const_cast<FormatPlugin *>(active));
    for (FormatPlugin *format : formats) {
        const DataConverter *writer = FormatRegistry::dataConverter(format);
        if (!writer || !writer->canWrite() || format == active)
            continue;
        QAction *action = convert->addAction(format->formatName(), this,
                                             [this, id = format->formatId()] { convertDocument(id); });
        action->setObjectName(QStringLiteral("convertTo:") + format->formatId());
    }
    convert->setEnabled(reader && reader->canRead() && !convert->isEmpty());
    if (!convert->isEnabled())
        convert->setToolTip(tr("Only for documents in a data format such as JSON, YAML, XML or INI."));
}

void MainWindow::convertDocument(const QString &targetFormatId)
{
    EditorView *view = currentView();
    FormatPlugin *source = view ? view->format() : nullptr;
    FormatPlugin *target = m_formats->format(targetFormatId);
    const DataConverter *reader = FormatRegistry::dataConverter(source);
    const DataConverter *writer = FormatRegistry::dataConverter(target);
    if (!reader || !reader->canRead() || !writer || !writer->canWrite())
        return;
    const Document *document = view->document();
    if (document->isIndexing() || document->size() > Reformat::kMaxBytes) {
        statusBar()->showMessage(tr("The document is too large to be converted (at most %1 MB).").arg(Reformat::kMaxBytes / (1024 * 1024)), 8000);
        return;
    }
    // The converters work on UTF-8; the new document is UTF-8.
    const QByteArray text =
        decodeToString(document->read(0, document->size()), internalEncoding(document->textEncoding())).toUtf8();
    DataValue value;
    QStringList notes;
    QString error;
    if (!reader->read(text, value, notes, error)) {
        QMessageBox::warning(this, tr("Convert To"), tr("The %1 text cannot be read: %2").arg(source->formatName(), error));
        return;
    }
    DataWriteOptions options;
    options.indent = target->defaultIndentUnit();
    if (options.indent.isEmpty())
        options.indent = QByteArray(std::max(1, settingsFor(view).tabWidth), ' ');
    options.newline = document->lineEnding() == Document::LineEnding::CRLF ? QByteArray("\r\n") : QByteArray("\n");
    QByteArray output;
    if (!writer->write(value, options, output, notes, error)) {
        QMessageBox::warning(this, tr("Convert To"), tr("The data cannot be written as %1: %2").arg(target->formatName(), error));
        return;
    }
    const QString base = QFileInfo(document->displayName()).completeBaseName();
    openText((base.isEmpty() ? tr("Converted") : base) + QLatin1Char('.') + writer->fileExtension(), output, targetFormatId,
             document->lineEnding() == Document::LineEnding::CRLF);
    notes.removeDuplicates();
    statusBar()->showMessage(notes.isEmpty() ? tr("Converted to %1.").arg(target->formatName())
                                             : tr("Converted to %1. %2").arg(target->formatName(), notes.join(QLatin1Char(' '))),
                             notes.isEmpty() ? 5000 : 20000);
}

EditorView *MainWindow::openText(const QString &name, const QByteArray &text, const QString &formatId, bool crlf)
{
    auto *document = new Document;
    document->setUntitledName(name);
    document->setLineEnding(crlf ? Document::LineEnding::CRLF : Document::LineEnding::LF);
    document->insert(0, text);
    document->breakUndoGroup();
    QString format = formatId;
    if (format.isEmpty()) { // from the name and the text, as for a file
        if (FormatPlugin *detected = m_formats->formatFor(name, QByteArrayView(text).first(std::min<qsizetype>(text.size(), 64 * 1024))))
            format = detected->formatId();
    }
    return addDocument(document, -1, {}, format);
}

void MainWindow::copyStructurePath()
{
    const EditorView *view = currentView();
    if (!view)
        return;
    QString path = view->structure()->pathAt(view->caretPosition());
    if (const DocumentPage *page = currentPage(); page && page->binary() && page->binary()->format())
        path = page->binary()->describe(page->hexActive() && page->hex() ? page->hex()->caretPosition() : view->caretPosition());
    if (path.isEmpty())
        return;
    QGuiApplication::clipboard()->setText(path);
    statusBar()->showMessage(tr("Copied %1").arg(path), 3000);
}

void MainWindow::openSearchResult(const SearchResult &result)
{
    EditorView *target = nullptr;
    if (result.tag) { // an open document
        for (int i = 0; i < m_tabs->count() && !target; ++i) {
            if (viewAt(i) && reinterpret_cast<quintptr>(viewAt(i)->document()) == result.tag)
                target = viewAt(i);
        }
    } else {
        openFiles({result.source}); // opens, selects or loads the tab
        for (int i = 0; i < m_tabs->count() && !target; ++i) {
            if (viewAt(i) && QFileInfo(tabFilePath(i)) == QFileInfo(result.source))
                target = viewAt(i);
        }
    }
    if (!target)
        return;
    m_tabs->setCurrentWidget(target);
    target->setSelection(result.offset, result.offset + result.length);
    target->setFocus();
}

void MainWindow::showLoadWarning(const Document *document)
{
    if (!document->loadWarning().isEmpty())
        QMessageBox::warning(this, tr("Open File"), document->loadWarning());
}

void MainWindow::updateEncodingMenu()
{
    const EditorView *view = currentView();
    const QString current = view ? encodingKey(view->document()->encoding()) : QString();
    for (QAction *action : m_encodingGroup->actions())
        action->setChecked(action->data().toString() == current);
    m_encodingMenu->setEnabled(view != nullptr);
}

void MainWindow::interpretAs(TextEncoding encoding)
{
    EditorView *view = currentView();
    if (!view)
        return;
    Document *document = view->document();
    if (document->reinterpret(encoding) || document->encoding() == encoding) {
        updateEncodingMenu();
        return;
    }
    // Interpreting as or from UTF-16/32 means reading the file again.
    if (document->filePath().isEmpty()) {
        QMessageBox::information(this, tr("Encoding"),
                                 tr("This document has not been saved yet. Use \"Convert To\" to change its encoding."));
        updateEncodingMenu();
        return;
    }
    if (document->isModified()
        && QMessageBox::question(this, tr("Encoding"),
                                 tr("To show %1 as %2 it must be read again from disk. Unsaved changes will be lost. "
                                    "Continue?")
                                     .arg(document->displayName(), encodingName(encoding)))
               != QMessageBox::Yes) {
        updateEncodingMenu();
        return;
    }
    QString error;
    Document::LoadOptions options;
    options.encoding = encoding;
    if (!document->load(document->filePath(), &error, options))
        QMessageBox::warning(this, tr("Encoding"), error);
    else
        showLoadWarning(document);
    updateEncodingMenu();
}

void MainWindow::convertTo(TextEncoding encoding)
{
    EditorView *view = currentView();
    if (!view)
        return;
    Document *document = view->document();
    if (const int lost = document->unrepresentableIn(encoding);
        lost > 0
        && QMessageBox::question(this, tr("Convert"),
                                 tr("%n character(s) cannot be represented in %1 and will be replaced by \"?\". "
                                    "Convert anyway?",
                                    nullptr, lost)
                                     .arg(encodingName(encoding)))
               != QMessageBox::Yes) {
        return;
    }
    QString error;
    if (!document->convertTo(encoding, &error))
        QMessageBox::warning(this, tr("Convert"), error);
    updateEncodingMenu();
}

// ---------------------------------------------------------------- single instance

void MainWindow::openFromOtherStart(const QStringList &files, bool readOnly)
{
    openFileArguments(files, readOnly);
    if (isMinimized())
        showNormal();
    show();
    raise();
    activateWindow();
}

void MainWindow::openFileArguments(const QStringList &files, bool readOnly)
{
    // "path:line[:column]" (an editor's way to point at a place), unless that is the file's name.
    static const QRegularExpression place(QStringLiteral("^(.+?):(\\d+)(?::(\\d+))?$"));
    for (const QString &file : files) {
        QString path = file;
        qint64 line = 0, column = 1;
        if (const QRegularExpressionMatch m = place.match(file); m.hasMatch() && !QFileInfo::exists(file) && QFileInfo::exists(m.captured(1))) {
            path = m.captured(1);
            line = m.captured(2).toLongLong();
            column = m.captured(3).isEmpty() ? 1 : m.captured(3).toLongLong();
        }
        openFiles({path});
        const int index = documentTab(QFileInfo(path).absoluteFilePath());
        EditorView *view = index >= 0 ? tabEditor(index) : nullptr;
        if (!view)
            continue;
        if (readOnly)
            view->document()->setWriteProtected(true);
        if (line > 0) {
            const qint64 offset = offsetOfLineColumn(*view->document(), line, column);
            if (offset >= 0)
                view->setSelection(offset, offset);
        }
    }
}

QString MainWindow::manualFolder()
{
    if (qEnvironmentVariableIsSet("WPLUS_MANUAL_DIR"))
        return qEnvironmentVariable("WPLUS_MANUAL_DIR");
    const QString besideProgram = QCoreApplication::applicationDirPath() + QStringLiteral("/manual");
#ifdef WPLUS_INSTALLED_MANUAL_DIR
    const QString installed =
        QDir::cleanPath(QCoreApplication::applicationDirPath() + QLatin1Char('/') + QStringLiteral(WPLUS_INSTALLED_MANUAL_DIR));
    if (!QFileInfo::exists(besideProgram) && QFileInfo::exists(installed))
        return installed;
#endif
    return besideProgram;
}

bool MainWindow::isManualFile(const QString &path)
{
    if (path.isEmpty())
        return false;
    const QString folder = QFileInfo(manualFolder()).canonicalFilePath();
    const QString file = QFileInfo(path).canonicalFilePath();
    return !folder.isEmpty() && file.startsWith(folder + QLatin1Char('/'));
}

HelpWindow *MainWindow::helpWindow() const
{
    return m_help;
}

void MainWindow::showManual()
{
    const QString start = manualFolder() + QStringLiteral("/README.md");
    if (!QFileInfo::exists(start)) {
        QMessageBox::warning(this, tr("User Manual"),
                             tr("The user manual is missing: %1").arg(QDir::toNativeSeparators(start)));
        return;
    }
    if (!m_help) {
        HelpWindow::Hooks hooks;
        hooks.formatFor = [this](const QString &path, const QByteArray &head) { return m_formats->formatFor(path, head); };
        hooks.prepare = [this](EditorView *view) {
            view->setLanguageFormats(languageFormats()); // code blocks in their language
            view->setDisplayFilters(m_filters);
            EditorSettings settings = m_settings->values().editor;
            settings.showMinimap = false; // the contents on the left do its job
            settings.wrapMode = WrapMode::WindowWidth; // a paragraph is one line in the manual's files
            settings.showWrapMarkers = false;
            view->setSettings(settings);
            view->setZoomPercent(m_settings->values().zoomPercent);
        };
        hooks.openElsewhere = [this](const QUrl &url) {
            if (url.isLocalFile())
                openFiles({url.toLocalFile()});
            else if (mayOpenLink(url))
                openUrl(url);
        };
        // A window of its own (no parent: the main window's views never include it).
        m_help = new HelpWindow(manualFolder(), std::move(hooks));
        m_help->setAttribute(Qt::WA_DeleteOnClose, false);
        m_help->setTheme(m_editorTheme);
        m_help->showPage(start);
    }
    m_help->show();
    m_help->raise();
    m_help->activateWindow();
}

void MainWindow::openAtHeading(const QString &path, const QString &heading)
{
    openFiles({path});
    if (heading.isEmpty())
        return;
    const int index = documentTab(QFileInfo(path).absoluteFilePath());
    if (EditorView *view = index >= 0 ? tabEditor(index) : nullptr)
        view->structure()->whenReady(view, [view, heading] { view->openLink(QLatin1Char('#') + heading); });
}

void MainWindow::openForReading(const QString &path, const QString &heading, bool writeProtect)
{
    openAtHeading(path, heading);
    const int index = documentTab(QFileInfo(path).absoluteFilePath());
    DocumentPage *page = index >= 0 ? pageAt(index) : nullptr;
    if (!page)
        return;
    if (writeProtect) // the manual belongs to the program
        page->editor()->document()->setWriteProtected(true);
    if (page->graphicShown())
        page->setGraphicMode(DocumentPage::Graphic::Off);
    page->setMode(DocumentPage::Mode::Reading);
    updateViewMode();
}

// ---------------------------------------------------------------- command palette

void MainWindow::showCommandPalette()
{
    updateActions(); // enabled and checked as the menus would show them
    if (!m_commandPalette) {
        m_commandPalette = new CommandPalette(this);
        connect(m_commandPalette, &CommandPalette::commandRun, this, [this](const QString &id) {
            constexpr int kRemembered = 20;
            QStringList recent = m_settings->storage().value(QStringLiteral("recent/commands")).toStringList();
            recent.removeAll(id);
            recent.prepend(id);
            m_settings->storage().setValue(QStringLiteral("recent/commands"), recent.mid(0, kRemembered));
        });
    }
    std::vector<CommandPalette::Entry> entries;
    for (const ShortcutMap::Command &command : ShortcutMap::commands(menuBar())) {
        if (!command.action || command.id == QLatin1String("commandPalette") || !command.action->isVisible())
            continue;
        entries.push_back({command.id, command.path,
                           command.action->shortcut().toString(QKeySequence::NativeText), command.action});
    }
    m_commandPalette->setEntries(std::move(entries),
                                 m_settings->storage().value(QStringLiteral("recent/commands")).toStringList());
    m_commandPalette->popup();
}

// ---------------------------------------------------------------- jump history

void MainWindow::trackJump()
{
    const EditorView *view = currentView();
    const QString tab = view ? view->property(kTabIdProperty).toString() : QString();
    if (tab.isEmpty()) { // compare tabs and API parts are not places of the history
        updateJumpActions(); // off in compare tabs: Alt+Left/Right copy there
        return;
    }
    Place now{tab, view->caretPosition(), view->document()->lineOfOffset(view->caretPosition())};
    if (!m_navigating && !m_lastPlace.tab.isEmpty()) {
        // A jump: another tab, or at least kJumpLines lines (4 KB where lines are not known yet).
        constexpr qint64 kJumpLines = 10;
        constexpr qint64 kJumpBytes = 4096;
        const bool jumped = now.tab != m_lastPlace.tab
                         || (now.line >= 0 && m_lastPlace.line >= 0 ? std::abs(now.line - m_lastPlace.line) >= kJumpLines
                                                                    : std::abs(now.offset - m_lastPlace.offset) >= kJumpBytes);
        // A closed tab is no place to return to.
        bool open = false;
        for (int i = 0; i < m_tabs->count() && !open; ++i)
            open = m_tabs->widget(i)->property(kTabIdProperty).toString() == m_lastPlace.tab;
        if (jumped && open) {
            m_jumps.push({m_lastPlace.tab, m_lastPlace.offset});
            scheduleSessionSave();
        }
    }
    m_lastPlace = now;
    updateJumpActions();
}

void MainWindow::navigateJump(bool forward)
{
    const EditorView *view = currentView();
    const QString tab = view ? view->property(kTabIdProperty).toString() : QString();
    if (tab.isEmpty())
        return;
    const JumpPosition current{tab, view->caretPosition()};
    while (true) {
        const std::optional<JumpPosition> target = forward ? m_jumps.forward(current) : m_jumps.back(current);
        if (!target)
            break;
        int index = -1;
        for (int i = 0; i < m_tabs->count() && index < 0; ++i) {
            if (m_tabs->widget(i)->property(kTabIdProperty).toString() == target->tab)
                index = i;
        }
        if (index < 0) { // closed since: forget it, try the next one
            m_jumps.removeTab(target->tab);
            continue;
        }
        m_navigating = true;
        m_tabs->setCurrentIndex(index); // loads a restored tab
        if (DocumentPage *page = pageAt(index)) {
            EditorView *editor = page->editor();
            const qint64 offset = std::clamp<qint64>(target->offset, 0, editor->document()->size());
            editor->setSelection(offset, offset);
            page->setFocusToView();
        }
        m_navigating = false;
        trackJump(); // the new place, without recording a jump
        break;
    }
    updateJumpActions();
}

void MainWindow::updateJumpActions()
{
    if (!m_backAction)
        return;
    const bool document = currentCompare() == nullptr && currentView()
                          && !currentView()->property(kTabIdProperty).toString().isEmpty();
    m_backAction->setEnabled(document && m_jumps.canGoBack());
    m_forwardAction->setEnabled(document && m_jumps.canGoForward());
}

// ---------------------------------------------------------------- indentation

void MainWindow::applyEditorConfig(EditorView *view)
{
    const EditorConfig::Settings config =
        EditorConfig::settingsFrom(EditorConfig::propertiesFor(view->document()->filePath()));
    const bool fromConfig = view->property(kIndentationFrom).toString() == QLatin1String("editorconfig");
    if (config.indentTabs) {
        view->setFixedIndentation(Indentation{*config.indentTabs, *config.indentTabs ? 0 : config.indentSize});
        view->setProperty(kIndentationFrom, QStringLiteral("editorconfig"));
    } else if (fromConfig) { // no longer in the .editorconfig (e.g. after Save As)
        view->setFixedIndentation(std::nullopt);
        view->setProperty(kIndentationFrom, QVariant());
    }
    if (config.tabWidth > 0 || fromConfig)
        view->setTabWidth(config.tabWidth);
    // end_of_line only decides for a document without line breaks yet: existing files keep theirs.
    Document *document = view->document();
    if (!config.endOfLine.isEmpty() && !document->read(0, std::min<qint64>(document->size(), 64 * 1024)).contains('\n'))
        document->setLineEnding(config.endOfLine == QLatin1String("crlf") ? Document::LineEnding::CRLF
                                : config.endOfLine == QLatin1String("cr") ? Document::LineEnding::CR
                                                                          : Document::LineEnding::LF);
}

void MainWindow::applySaveRules(Document *document, const QString &path)
{
    // trim_trailing_whitespace and insert_final_newline of the .editorconfig, as one undo step
    // before the file is written.
    const EditorConfig::Settings config = EditorConfig::settingsFrom(EditorConfig::propertiesFor(path));
    if ((!config.trimTrailingWhitespace && !config.insertFinalNewline) || document->isReadOnly())
        return;
    constexpr qint64 kMaxBytes = 16 * 1024 * 1024;
    const qint64 size = document->size();
    if (size == 0 || size > kMaxBytes)
        return;
    document->breakUndoGroup();
    document->beginCompoundEdit();
    if (config.trimTrailingWhitespace) {
        const QByteArray text = document->read(0, size);
        FormatRequest request;
        request.text = text;
        request.selectionEnd = text.size();
        request.lineEnding = document->lineEndingBytes();
        if (const std::optional<FormatEdit> edit = editLineBlock(request, LineAction::TrimTrailing))
            document->replaceChanged(0, text, edit->replacement);
    }
    if (config.insertFinalNewline && document->size() > 0 && !document->read(document->size() - 1, 1).endsWith('\n'))
        document->insert(document->size(), document->lineEndingBytes());
    document->endCompoundEdit();
    document->breakUndoGroup();
}

void MainWindow::updateIndentButton(const EditorView *view)
{
    EditorView::IndentationSource source = EditorView::IndentationSource::Default;
    const Indentation indentation = view->indentation(&source);
    m_indentButton->setText(indentation.tabs ? tr("Tabs: %1").arg(view->tabWidth())
                                             : tr("Spaces: %1").arg(indentation.size));
    QString from;
    switch (source) {
    case EditorView::IndentationSource::Fixed:
        from = view->property(kIndentationFrom).toString() == QLatin1String("editorconfig")
                   ? tr("Indentation from .editorconfig")
                   : tr("Indentation chosen by you");
        break;
    case EditorView::IndentationSource::Detected:
        from = tr("Indentation detected from the text");
        break;
    case EditorView::IndentationSource::Default:
        from = tr("Indentation from the settings (nothing indented yet)");
        break;
    }
    m_indentButton->setToolTip(tr("%1: click to change or convert").arg(from));
}

void MainWindow::fillIndentMenu(QMenu *menu)
{
    menu->clear();
    qDeleteAll(menu->findChildren<QMenu *>(Qt::FindDirectChildrenOnly)); // clear() keeps sub-menus
    EditorView *view = currentView();
    if (!view)
        return;
    const Indentation current = view->indentation();
    const bool editable = !view->document()->isReadOnly();
    const auto choose = [this, view](Indentation indentation) {
        view->setFixedIndentation(indentation);
        view->setProperty(kIndentationFrom, QStringLiteral("user"));
        if (indentation.tabs)
            view->setTabWidth(indentation.size);
        updateStatusBar();
        scheduleSessionSave(); // kept in the session
    };
    QAction *spaces = menu->addAction(tr("Indent Using &Spaces"), this, [=] { choose({false, current.size}); });
    spaces->setObjectName(QStringLiteral("indentSpaces"));
    spaces->setCheckable(true);
    spaces->setChecked(!current.tabs);
    QAction *tabs = menu->addAction(tr("Indent Using &Tabs"), this, [=] { choose({true, view->tabWidth()}); });
    tabs->setObjectName(QStringLiteral("indentTabs"));
    tabs->setCheckable(true);
    tabs->setChecked(current.tabs);
    QMenu *widths = menu->addMenu(tr("&Width"));
    widths->setObjectName(QStringLiteral("indentWidthMenu"));
    const int width = current.tabs ? view->tabWidth() : current.size;
    for (int value = 1; value <= 8; ++value) {
        QAction *item = widths->addAction(QString::number(value), this, [=] { choose({current.tabs, value}); });
        item->setObjectName(QStringLiteral("indentWidth:%1").arg(value));
        item->setCheckable(true);
        item->setChecked(value == width);
    }
    QAction *detect = menu->addAction(tr("&Detect from Content"), this, [this, view] {
        view->setFixedIndentation(std::nullopt);
        view->setTabWidth(0);
        view->setProperty(kIndentationFrom, QVariant());
        applyEditorConfig(view); // a .editorconfig still decides
        updateStatusBar();
    });
    detect->setObjectName(QStringLiteral("indentDetect"));
    menu->addSeparator();
    // Converting uses the indentation's width: two spaces per level become one tab and back.
    QAction *toSpaces = menu->addAction(tr("Convert Indentation to S&paces"), this, [=] {
        view->convertTabs(TabConversion::LeadingTabsToSpaces, width);
        choose({false, width});
    });
    toSpaces->setObjectName(QStringLiteral("indentToSpaces"));
    toSpaces->setEnabled(editable);
    QAction *toTabs = menu->addAction(tr("Convert Indentation to T&abs"), this, [=] {
        view->convertTabs(TabConversion::LeadingSpacesToTabs, width);
        choose({true, width});
    });
    toTabs->setObjectName(QStringLiteral("indentToTabs"));
    toTabs->setEnabled(editable);
}

void MainWindow::convertLineEndings(Document::LineEnding ending)
{
    EditorView *view = currentView();
    if (!view)
        return;
    QString error;
    if (!view->document()->convertLineEndings(ending, &error))
        statusBar()->showMessage(error, 6000);
    updateActions();
    updateStatusBar();
}

// ---------------------------------------------------------------- context menu

namespace {

std::function<void(const QUrl &)> &urlOpener()
{
    static std::function<void(const QUrl &)> opener = [](const QUrl &url) { QDesktopServices::openUrl(url); };
    return opener;
}

} // namespace

void MainWindow::setUrlOpener(std::function<void(const QUrl &)> opener)
{
    urlOpener() = opener ? std::move(opener) : [](const QUrl &url) { QDesktopServices::openUrl(url); };
}

void MainWindow::openUrl(const QUrl &url)
{
    urlOpener()(url);
}

// Links in documents open web pages and e-mail at once. Any other scheme hands the address
// to whatever program registered it (ms-msdt:, search-ms:, a game launcher ...), which a file
// from elsewhere could misuse: those ask first.
bool MainWindow::mayOpenLink(const QUrl &url)
{
    static const QStringList kPlain{QStringLiteral("http"), QStringLiteral("https"), QStringLiteral("mailto")};
    if (kPlain.contains(url.scheme().toLower()))
        return true;
    QMessageBox box(QMessageBox::Question, tr("Open Link"),
                    tr("The link starts the program registered for \"%1:\" links.").arg(url.scheme().toHtmlEscaped()),
                    QMessageBox::Open | QMessageBox::Cancel, this);
    box.setObjectName(QStringLiteral("unusualLinkQuestion"));
    box.setTextFormat(Qt::PlainText);
    box.setInformativeText(url.toString().left(500));
    box.setDefaultButton(QMessageBox::Cancel);
    return box.exec() == QMessageBox::Open;
}

namespace {

// The name of a downloaded file: the last part of the address, else the host; an extension from
// the content type when it has none, so the right format opens. Only safe characters.
QString webSourceName(const QUrl &url, const QByteArray &contentType)
{
    QString name = QFileInfo(url.path()).fileName();
    if (name.isEmpty())
        name = url.host();
    name.replace(QRegularExpression(QStringLiteral("[^\\w.+-]")), QStringLiteral("_"));
    name = name.left(100);
    while (name.startsWith(QLatin1Char('.')))
        name.remove(0, 1);
    if (name.isEmpty())
        name = QStringLiteral("download");
    if (QFileInfo(name).suffix().isEmpty() || name == url.host()) {
        const QByteArray type = contentType.split(';').first().trimmed().toLower();
        static const std::pair<const char *, const char *> kinds[] = {
            {"text/html", ".html"}, {"application/xhtml+xml", ".html"}, {"application/json", ".json"},
            {"text/xml", ".xml"},   {"application/xml", ".xml"},         {"text/css", ".css"},
            {"text/javascript", ".js"}, {"application/javascript", ".js"}, {"text/markdown", ".md"},
            {"application/yaml", ".yaml"}, {"text/yaml", ".yaml"},       {"text/csv", ".csv"},
            {"text/plain", ".txt"}};
        for (const auto &[kind, suffix] : kinds)
            if (type == kind) {
                name += QLatin1String(suffix);
                break;
            }
    }
    return name;
}

} // namespace

RemoteFiles *MainWindow::remoteFiles()
{
    if (!m_remoteFiles)
        m_remoteFiles = new RemoteFiles(this, m_progress);
    return m_remoteFiles;
}

QString MainWindow::shownPath(const Document *document) const
{
    if (m_remoteFiles) {
        if (const QUrl address = m_remoteFiles->addressOf(document->filePath()); address.isValid())
            return RemoteFiles::displayAddress(address);
    }
    return QDir::toNativeSeparators(document->filePath());
}

void MainWindow::openRemote(const QUrl &url)
{
    // Started by the user, so also in offline mode (like API requests): servers in the local network.
    if (!RemoteFiles::isRemote(url)) {
        QMessageBox::warning(this, tr("Open Address"), tr("The address names no file: %1").arg(RemoteFiles::displayAddress(url)));
        return;
    }
    // Already open: show that tab.
    if (m_remoteFiles) {
        const QUrl wanted = url.adjusted(QUrl::RemovePassword);
        const QHash<QString, QUrl> tracked = m_remoteFiles->tracked();
        for (auto it = tracked.cbegin(); it != tracked.cend(); ++it) {
            if (it.value() == wanted && QFileInfo::exists(it.key())) {
                openFileArguments(QStringList{it.key()});
                return;
            }
        }
    }
    remoteFiles()->download(url, [this, url](const RemoteFiles::Download &result) {
        if (result.localPath.isEmpty()) {
            if (!result.error.isEmpty()) {
                QMessageBox box(QMessageBox::Warning, tr("Open Address"),
                                tr("%1 could not be opened.").arg(RemoteFiles::displayAddress(url).left(300)), QMessageBox::Ok, this);
                box.setObjectName(QStringLiteral("remoteError"));
                box.setTextFormat(Qt::PlainText);
                box.setInformativeText(result.error);
                box.exec();
            }
            return;
        }
        m_remoteFiles->track(result.localPath, url);
        openFileArguments({result.localPath}, !result.writable);
        if (EditorView *view = currentEditor(); view && view->document()->filePath() == QFileInfo(result.localPath).absoluteFilePath())
            updateTabTitle(view);
        statusBar()->showMessage(result.writable ? tr("%1: saving uploads the file again").arg(RemoteFiles::displayAddress(url))
                                                 : tr("%1: the server does not allow writing, opened read-only").arg(RemoteFiles::displayAddress(url)),
                                 8000);
        scheduleSessionSave();
    });
}

void MainWindow::openWebSource(const QUrl &url)
{
    if (!EditorView::isWebLink(url))
        return;
    if (url.scheme() != QLatin1String("http") && url.scheme() != QLatin1String("https")) {
        openRemote(url);
        return;
    }
    if (m_settings->values().offline) {
        QMessageBox::information(this, tr("Show Source"),
                                 tr("w+ is in offline mode and does not download anything (Preferences > Network)."));
        return;
    }
    if (!m_webSource)
        m_webSource = new QNetworkAccessManager(this);
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(30000);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("w+"));
    QNetworkReply *reply = m_webSource->get(request);
    QPointer<ProgressTask> task = m_progress->begin(tr("Downloading %1").arg(url.host()));
    connect(reply, &QNetworkReply::downloadProgress, reply, [reply, task](qint64 received, qint64 total) {
        if (received > kMaxWebSource) {
            reply->abort();
            return;
        }
        if (task && total > 0) {
            task->setRange(total);
            task->setValue(received);
        }
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, url, task] {
        reply->deleteLater();
        const QByteArray content = reply->readAll();
        QString problem;
        if (reply->error() == QNetworkReply::OperationCanceledError)
            problem = tr("The file is larger than %L1 MB.").arg(kMaxWebSource / (1024 * 1024));
        else if (reply->error() != QNetworkReply::NoError)
            problem = reply->errorString();
        // A folder of its own per download: the same name twice never collides. Old downloads
        // (a day) go; only folders w+ made itself, below its own folder in the temporary directory.
        const QString base = QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation)).filePath(QStringLiteral("wplus-web"));
        QString path;
        if (problem.isEmpty()) {
            QDir(base).mkpath(QStringLiteral("."));
            for (const QFileInfo &old : QDir(base).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot))
                if (old.lastModified().secsTo(QDateTime::currentDateTime()) > 24 * 3600 && !old.isSymLink())
                    QDir(old.absoluteFilePath()).removeRecursively();
            QTemporaryDir folder(QDir(base).filePath(QStringLiteral("XXXXXX")));
            folder.setAutoRemove(false);
            path = QDir(folder.path()).filePath(webSourceName(url, reply->header(QNetworkRequest::ContentTypeHeader).toByteArray()));
            QFile file(path);
            if (!folder.isValid() || !file.open(QIODevice::WriteOnly) || file.write(content) != content.size())
                problem = tr("The file could not be saved in the temporary folder.");
        }
        if (!problem.isEmpty()) {
            if (task)
                task->fail(problem);
            QMessageBox box(QMessageBox::Warning, tr("Show Source"), tr("%1 could not be downloaded.").arg(url.toString().left(300)),
                            QMessageBox::Ok, this);
            box.setObjectName(QStringLiteral("webSourceError"));
            box.setTextFormat(Qt::PlainText);
            box.setInformativeText(problem);
            box.exec();
            return;
        }
        if (task)
            task->finish();
        // Relative links of the page go to the address it really came from (after redirects).
        m_webSourceBases.insert(QFileInfo(path).absoluteFilePath(), reply->url().isValid() ? reply->url() : url);
        openFileArguments({path}, true); // read-only: a copy, saving it would only change the copy
        statusBar()->showMessage(tr("Source of %1 (a temporary copy, read-only)").arg(url.toString().left(300)), 8000);
    });
}

void MainWindow::openAddress()
{
    // An address on the clipboard is offered.
    QString suggestion = QGuiApplication::clipboard()->text().trimmed();
    if (!EditorView::isWebLink(QUrl(suggestion)) || suggestion.contains(QLatin1Char('\n')))
        suggestion.clear();
    QInputDialog dialog(this);
    dialog.setObjectName(QStringLiteral("openAddressDialog"));
    dialog.setWindowTitle(tr("Open Address"));
    dialog.setLabelText(tr("Address of a file: http(s) opens the source read-only; ftp, ftps and sftp open the file "
                           "for editing, saving uploads it (sftp://user@server/path/file):"));
    dialog.setTextValue(suggestion);
    dialog.resize(560, dialog.sizeHint().height());
    if (dialog.exec() != QDialog::Accepted)
        return;
    QString text = dialog.textValue().trimmed();
    if (!text.contains(QLatin1String("://")))
        text.prepend(QLatin1String("https://"));
    const QUrl url(text, QUrl::TolerantMode);
    if (!EditorView::isWebLink(url)) {
        QMessageBox::warning(this, tr("Open Address"), tr("Only http, https, ftp, ftps and sftp addresses can be opened."));
        return;
    }
    openWebSource(url);
}

void MainWindow::searchOnTheInternet()
{
    const EditorView *view = currentView();
    if (!view)
        return;
    qint64 start = view->selectionStart();
    qint64 end = view->selectionEnd();
    if (start == end)
        std::tie(start, end) = view->wordRangeAt(view->caretPosition());
    if (start == end || end - start > 2000)
        return;
    const QString text = decodeToString(view->document()->read(start, end - start), view->document()->textEncoding())
                             .simplified();
    if (text.isEmpty())
        return;
    QString address = m_settings->values().internetSearchUrl;
    address.replace(QStringLiteral("%s"), QString::fromLatin1(QUrl::toPercentEncoding(text)));
    openUrl(QUrl(address));
}

void MainWindow::loadSpelling()
{
    // wplus_spelling is a library of its own, loaded on a worker after the start so it
    // never slows the window down; until then (or without it) there are no spelling marks.
    QPointer<MainWindow> self(this);
    QThreadPool::globalInstance()->start([self] {
        QString error;
        QLibrary *library = loadBundledLibrary(QStringLiteral("wplus_spelling"), &error);
        using Factory = SpellService *(*)(QObject *);
        const auto factory = library ? reinterpret_cast<Factory>(library->resolve("wplus_create_spell_service")) : nullptr;
        if (library && !factory)
            error = library->errorString();
        if (library)
            library->moveToThread(QCoreApplication::instance()->thread());
        QMetaObject::invokeMethod(QCoreApplication::instance(), [self, library, factory, error] {
            if (!self || !factory) {
                if (!factory)
                    diagnostics::log(QStringLiteral("spelling not available: ") + error);
                delete library; // never unloads: QLibrary's destructor keeps the library loaded
                return;
            }
            self->m_spellLibrary.reset(library);
            self->m_spell = factory(self);
            self->applySpellSettings();
            for (EditorView *view : self->findChildren<EditorView *>())
                view->setSpellService(self->m_spell);
            diagnostics::log(QStringLiteral("spelling loaded"));
        }, Qt::QueuedConnection);
    });
}

void MainWindow::applySpellSettings()
{
    if (m_spellingAction) { // the toolbar button follows the setting, also before the library is loaded
        const QSignalBlocker block(m_spellingAction);
        m_spellingAction->setChecked(m_settings->values().spellEnabled);
    }
    if (m_spellingHint) {
        const AppSettingsValues &current = m_settings->values();
        m_spellingHint->setVisible(current.spellEnabled
                                   && SpellDictionaries::languagesFor(m_settings->dataDirectory(), current.spellLanguages).empty());
    }
    if (!m_spell) // not loaded yet: loadSpelling() applies the settings when it is
        return;
    m_spell->setUserWords(SpellDictionaries::userWords(m_settings->dataDirectory())); // the page may have changed them
    const AppSettingsValues &values = m_settings->values();
    m_spell->setEnabled(values.spellEnabled);
    m_spell->setGrammarEnabled(values.spellGrammar);
    m_spell->setOptions(values.spellStrings, values.spellComments, values.spellSkipCapitals);
    m_spell->setLanguages(values.spellEnabled ? SpellDictionaries::languagesFor(m_settings->dataDirectory(), values.spellLanguages)
                                              : std::vector<SpellLanguage>());
    // Every installed language, for Check Spelling In (loaded when first used).
    m_spell->setAvailableLanguages(SpellDictionaries::languagesFor(m_settings->dataDirectory(),
                                                                   SpellDictionaries::installed(m_settings->dataDirectory())));
}

// The misspelled word under the click: suggestions, add to the dictionary, ignore.
void MainWindow::addSpellingEntries(QMenu *menu, EditorView *view, qint64 offset)
{
    const auto miss = m_spell ? view->misspellingAt(offset) : std::nullopt;
    if (!miss)
        return;
    QMenu *spelling = menu->addMenu(tr("Spelling: %1").arg(miss->word));
    spelling->setObjectName(QStringLiteral("spellingMenu"));
    const QStringList suggestions = miss->language.isEmpty() ? m_spell->suggest(miss->word)
                                                             : m_spell->suggestIn(miss->word, miss->language);
    const bool editable = !view->document()->isReadOnly();
    for (const QString &suggestion : suggestions) {
        QAction *action = spelling->addAction(suggestion);
        action->setObjectName(QStringLiteral("spellingSuggestion"));
        action->setEnabled(editable);
        connect(action, &QAction::triggered, this, [view = QPointer<EditorView>(view), start = miss->start, end = miss->end, suggestion] {
            if (view)
                view->replaceRange(start, end, suggestion);
        });
    }
    if (suggestions.isEmpty())
        spelling->addAction(tr("(no suggestions)"))->setEnabled(false);
    spelling->addSeparator();
    QAction *add = spelling->addAction(tr("&Add to Dictionary"), this, [this, word = miss->word] {
        SpellDictionaries::addUserWord(m_settings->dataDirectory(), word);
        m_spell->addUserWord(word);
    });
    add->setObjectName(QStringLiteral("spellingAdd"));
    QAction *ignore = spelling->addAction(tr("&Ignore"), this, [this, word = miss->word] { m_spell->ignore(word); });
    ignore->setObjectName(QStringLiteral("spellingIgnore"));
    ignore->setToolTip(tr("Until w+ is closed"));
    menu->addSeparator();
}

// The grammar mistake under the click: its correction.
void MainWindow::addGrammarEntries(QMenu *menu, EditorView *view, qint64 offset)
{
    const auto issue = m_spell ? view->grammarAt(offset) : std::nullopt;
    if (!issue)
        return;
    QMenu *grammar = menu->addMenu(tr("Grammar: %1").arg(issue->message));
    grammar->setObjectName(QStringLiteral("grammarMenu"));
    QAction *fix = grammar->addAction(issue->fix, this,
                                      [view = QPointer<EditorView>(view), start = issue->start, end = issue->start + issue->length,
                                       replacement = issue->replacement] {
        if (view)
            view->replaceRange(start, end, replacement);
    });
    fix->setObjectName(QStringLiteral("grammarFix"));
    fix->setEnabled(!view->document()->isReadOnly());
    menu->addSeparator();
}

// Check the selection in a language of choice, as text and with all its words.
void MainWindow::addCheckSelectionEntries(QMenu *menu, EditorView *view)
{
    if (!m_spell)
        return;
    const QStringList installed = SpellDictionaries::installed(m_settings->dataDirectory());
    if (view->hasSelection() && !installed.isEmpty()) {
        QMenu *check = menu->addMenu(tr("Check Spelling &In"));
        check->setObjectName(QStringLiteral("spellCheckSelection"));
        check->setToolTip(tr("Checks the selection as text in this language, also words the format normally skips"));
        for (const QString &id : installed) {
            QAction *action = check->addAction(SpellDictionaries::displayName(id), this,
                                               [view = QPointer<EditorView>(view), id] {
                if (view)
                    view->checkSpellingIn(view->selectionStart(), view->selectionEnd(), id);
            });
            action->setObjectName(QStringLiteral("spellCheckIn:") + id);
        }
    }
    if (view->hasSpellingRanges()) {
        QAction *clear = menu->addAction(tr("Stop Checking the Selections"), this,
                                         [view = QPointer<EditorView>(view)] {
            if (view)
                view->clearSpellingRanges();
        });
        clear->setObjectName(QStringLiteral("spellClearRanges"));
    }
}

// ---------------------------------------------------------------- themes

void MainWindow::applyTheme(bool force)
{
    if (m_applyingTheme)
        return;
    const QString id = m_settings->values().theme;
    if (!force && id == m_appliedTheme && id != QLatin1String("system"))
        return;
    m_applyingTheme = true;
    QStyleHints *hints = QGuiApplication::styleHints();
    // "system": let Qt follow the system again, then read whether it is dark.
    if (m_ownPalette) { // the platform's palette back before deciding again
        QApplication::setPalette(QPalette());
        m_ownPalette = false;
    }
    hints->unsetColorScheme();
    Qt::ColorScheme systemScheme = hints->colorScheme();
    if (systemScheme == Qt::ColorScheme::Unknown && id == QLatin1String("system"))
        systemScheme = SystemColorScheme::portalScheme(); // Linux desktops Qt does not know (COSMIC)
    const bool systemDark = systemScheme == Qt::ColorScheme::Dark;
    const Themes::Theme theme = Themes::load(m_settings->dataDirectory(), id, systemDark);
    if (id != QLatin1String("system"))
        hints->setColorScheme(theme.dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
#if !defined(Q_OS_WIN) && !defined(Q_OS_MACOS)
    // Many Linux platform themes (COSMIC, the generic one, offscreen) ignore the requested scheme
    // and have no dark palette, also when the system reports dark: then w+ sets the window's
    // palette itself. Windows and macOS switch their palettes themselves.
    const bool paletteDark = QApplication::palette().color(QPalette::Window).lightnessF() < 0.5;
    if (paletteDark != theme.dark) {
        QApplication::setPalette(Themes::windowPalette(theme.dark));
        m_ownPalette = true;
    }
#endif
    m_editorTheme = theme.colors;
    m_appliedTheme = id;
    if (m_help)
        m_help->setTheme(m_editorTheme);
    for (EditorView *view : findChildren<EditorView *>())
        view->setTheme(m_editorTheme);
    for (HexView *hex : findChildren<HexView *>())
        hex->setTheme(m_editorTheme);
    m_applyingTheme = false;
}

void MainWindow::installContextMenu(EditorView *view)
{
    view->setTheme(m_editorTheme);
    view->setSpellService(m_spell); // nullptr until wplus_spelling is loaded
    view->setContextMenuBuilder([this, guard = QPointer<EditorView>(view)](QMenu *menu, qint64 offset) {
        if (guard)
            fillContextMenu(menu, guard, offset);
    });
}

void MainWindow::fillContextMenu(QMenu *menu, EditorView *view, qint64 offset)
{
    updateActions(); // the enabled states for this view and selection
    addSpellingEntries(menu, view, offset);
    addGrammarEntries(menu, view, offset);
    menu->addActions({m_cutAction, m_copyAction, m_pasteAction, m_deleteAction});
    menu->addSeparator();
    menu->addActions({m_selectAllAction, m_beginEndSelectAction, m_beginEndColumnAction});
    menu->addSeparator();
    // Highlighting: all occurrences, this one, remove (the sub-menus of Edit > Highlight).
    for (QAction *entry : m_markActions->highlightMenu()->actions()) {
        if (entry->menu())
            menu->addAction(entry);
    }
    // Notes: add, and edit/delete where there is one.
    m_noteActions->updateActions();
    menu->addAction(m_noteActions->addAction());
    for (const char *name : {"editNote", "deleteNote"})
        if (QAction *action = findChild<QAction *>(QLatin1String(name)); action && action->isEnabled())
            menu->addAction(action);
    // Markers: mark the selection, remove where there are some.
    m_markerActions->updateActions();
    if (currentView() && currentView()->hasSelection())
        menu->addAction(m_markerActions->markAction());
    if (QAction *remove = findChild<QAction *>(QStringLiteral("removeMarkers")); remove && remove->isEnabled())
        menu->addAction(remove);

    // Compare tabs: take a difference over.
    if (currentCompare()) {
        menu->addSeparator();
        for (const ShortcutMap::Command &command : ShortcutMap::commands(menuBar())) {
            if (command.id == QLatin1String("copyToLeft") || command.id == QLatin1String("copyToRight"))
                menu->addAction(command.action);
        }
    }

    // Git: the blame column, while the Git menu is there.
    if (m_git && m_git->menu()->menuAction()->isVisible() && m_git->annotateAction()->isEnabled()) {
        menu->addSeparator();
        menu->addAction(m_git->annotateAction());
    }

    // The format's commands (Markdown: bold, lists ...) and the plugins' entries.
    menu->addSeparator();
    if (!m_formatMenu->actions().isEmpty() && view->format()) {
        QMenu *format = menu->addMenu(view->format()->formatName());
        format->addActions(m_formatMenu->actions());
    }
    {
        ContextMenuRequest request;
        request.offset = offset;
        request.selectionStart = view->selectionStart();
        request.selectionEnd = view->selectionEnd();
        request.formatId = view->format() ? view->format()->formatId() : QString();
        addPluginEntries(menu, request);
    }

    menu->addSeparator();
    menu->addActions({m_upperCaseAction, m_lowerCaseAction, m_titleCaseAction, m_invertCaseAction});
    menu->addSeparator();
    addCheckSelectionEntries(menu, view);
    menu->addAction(m_searchInternetAction);
    if (view->commentSyntax()) {
        for (QAction *action : m_commentMenu->actions()) {
            if (!action->isSeparator())
                menu->addAction(action);
        }
    }
    removeExtraSeparators(menu);
}

void MainWindow::fillHexContextMenu(QMenu *menu, DocumentPage *page, qint64 offset)
{
    updateActions(); // the enabled states for this document and selection
    EditorView *view = page->editor(); // its selection follows the hex view's
    // Highlighting (Edit > Highlight) and bookmarks (Search > Bookmarks), as in the text.
    menu->addSeparator();
    for (QAction *entry : m_markActions->highlightMenu()->actions()) {
        if (entry->menu())
            menu->addAction(entry);
    }
    for (const char *name : {"toggleBookmark", "nextBookmark", "previousBookmark"})
        if (QAction *action = findChild<QAction *>(QLatin1String(name)))
            menu->addAction(action);
    m_noteActions->updateActions();
    menu->addAction(m_noteActions->addAction());
    for (const char *name : {"editNote", "deleteNote"})
        if (QAction *action = findChild<QAction *>(QLatin1String(name)); action && action->isEnabled())
            menu->addAction(action);
    // Markers: mark the selection, remove where there are some.
    m_markerActions->updateActions();
    if (currentView() && currentView()->hasSelection())
        menu->addAction(m_markerActions->markAction());
    if (QAction *remove = findChild<QAction *>(QStringLiteral("removeMarkers")); remove && remove->isEnabled())
        menu->addAction(remove);
    menu->addSeparator();
    if (m_inspectorAction)
        menu->addAction(m_inspectorAction);
    // The text column's characters: ASCII, ANSI, DOS or EBCDIC.
    QMenu *charsets = menu->addMenu(tr("Text Column Characters"));
    charsets->setObjectName(QStringLiteral("hexTextCharsetMenu"));
    const QString currentCharset = m_settings->values().editor.hex.textCharset;
    for (const QString &key : HexView::textCharsets()) {
        QAction *choice = charsets->addAction(HexView::textCharsetName(key));
        choice->setCheckable(true);
        choice->setChecked(key == currentCharset);
        connect(choice, &QAction::triggered, this, [this, key] {
            AppSettingsValues values = m_settings->values();
            values.editor.hex.textCharset = key;
            m_settings->setValues(values);
        });
    }
    if (m_byteOperationsAction)
        menu->addAction(m_byteOperationsAction);
    if (m_valueSearchAction)
        menu->addAction(m_valueSearchAction);
    QAction *disassemble = menu->addAction(tr("Disassemble &Here"));
    disassemble->setObjectName(QStringLiteral("disassembleHere"));
    connect(disassemble, &QAction::triggered, this, [this, guard = QPointer<DocumentPage>(page), offset] {
        if (guard && guard == currentPage())
            showDisassemblyPanel(true, offset);
    });
    QAction *apply = menu->addAction(tr("Apply Structure Here..."));
    connect(apply, &QAction::triggered, this, [this, guard = QPointer<DocumentPage>(page), offset] {
        if (guard)
            showStructureDialog(guard, offset);
    });
    if (!page->structures().empty()) {
        QAction *remove = menu->addAction(tr("Remove Structures"));
        connect(remove, &QAction::triggered, this, [this, guard = QPointer<DocumentPage>(page)] {
            if (guard)
                removeStructures(guard);
        });
    }
    // The plugins' entries (e.g. Text Tools on the selected bytes).
    ContextMenuRequest request;
    request.offset = offset;
    request.selectionStart = view->selectionStart();
    request.selectionEnd = view->selectionEnd();
    request.formatId = view->format() ? view->format()->formatId() : QString();
    menu->addSeparator();
    addPluginEntries(menu, request);
    removeExtraSeparators(menu);
}

void MainWindow::addPluginEntries(QMenu *menu, const ContextMenuRequest &request)
{
    if (m_plugins) {
        for (ContextMenuProvider *provider : m_plugins->contextMenuProviders()) {
            std::vector<ContextMenuEntry> entries;
            provider->entries(request, entries);
            for (const ContextMenuEntry &entry : entries) {
                QMenu *parent = menu;
                for (const QString &title : entry.path) {
                    QMenu *sub = nullptr;
                    for (QAction *existing : parent->actions()) {
                        if (existing->menu() && existing->menu()->title() == title)
                            sub = existing->menu();
                    }
                    parent = sub ? sub : parent->addMenu(title);
                }
                QAction *action = parent->addAction(entry.text);
                action->setEnabled(entry.enabled);
                action->setCheckable(entry.checkable);
                action->setChecked(entry.checked);
                action->setData(entry.id);
                connect(action, &QAction::triggered, this, [provider, request, id = entry.id] { provider->run(request, id); });
            }
        }
    }
}

void MainWindow::removeExtraSeparators(QMenu *menu)
{
    // No two separators in a row, none at the ends.
    QAction *previous = nullptr;
    for (QAction *action : menu->actions()) {
        if (action->isSeparator() && (!previous || previous->isSeparator()))
            menu->removeAction(action);
        else
            previous = action;
    }
    if (!menu->actions().isEmpty() && menu->actions().constLast()->isSeparator())
        menu->removeAction(menu->actions().constLast());
}

void MainWindow::showAbout()
{
    QMessageBox::about(
        this, tr("About w+"),
        tr("<h3>w+ %1</h3>"
           "<p>A fast, clear editor for structured plain-text files.</p>"
           "<p>&copy; 2026 Patrick Baumgartner</p>"
           "<p>Built with Qt %2, used under the GNU LGPL v3.</p>"
           "<p>Plugin API %3 (loads plugins built for %4 to %3).</p>"
           "<p>Icons: <a href=\"https://github.com/nodiscc/fugue-icons\">Fugue Icons</a> "
           "&copy; Yusuke Kamiyamane, licensed under "
           "<a href=\"https://creativecommons.org/licenses/by/3.0/\">CC BY 3.0</a>; "
           "<a href=\"http://tango.freedesktop.org/\">Tango Icon Theme</a> (Public Domain).</p>"
           "<p>Encryption: <a href=\"https://monocypher.org/\">Monocypher</a> 4.0.2 "
           "&copy; Loup Vaillant, Michael Savage, Fabio Scotoni, licensed under the "
           "<a href=\"https://opensource.org/license/bsd-2-clause\">BSD 2-Clause License</a> (or CC0).</p>"
           "<p>Dictionaries (separate files in the dictionaries folder, under their own licenses): German from "
           "<a href=\"https://www.j3e.de/ispell/igerman98/\">igerman98</a> &copy; Bj&ouml;rn Jacke, GNU GPL v2 or v3; "
           "English from <a href=\"http://wordlist.aspell.net/\">SCOWL</a> &copy; Kevin Atkinson and others, "
           "MIT/BSD-style licenses.</p>")
            .arg(QStringLiteral(WPLUS_VERSION_FULL), QString::fromLatin1(qVersion()),
                 QStringLiteral("%1.%2").arg(WPLUS_PLUGIN_API_MAJOR).arg(WPLUS_PLUGIN_API_MINOR),
                 QStringLiteral("%1.%2").arg(WPLUS_PLUGIN_API_MAJOR).arg(PluginManager::kMinimumMinor))
            + tr("<p>Also from other projects: emoji shortcodes from "
                 "<a href=\"https://github.com/github/gemoji\">gemoji</a> &copy; GitHub, Inc. (MIT License); "
                 "the TLSH and ssdeep hashes follow <a href=\"https://github.com/trendmicro/tlsh\">TLSH</a> "
                 "&copy; Trend Micro and <a href=\"https://github.com/elceef/ppdeep\">ppdeep</a> &copy; Marcin "
                 "Ulikowski (both Apache License 2.0); imphash and the Rich header hash as in "
                 "<a href=\"https://github.com/erocarrera/pefile\">pefile</a> &copy; Ero Carrera (MIT License); "
                 "JSON and XML schemas from SchemaStore, the W3C and others (licenses in the schemas folder).</p>"
                 "<p>w+ is licensed under the "
                 "<a href=\"https://www.apache.org/licenses/LICENSE-2.0\">Apache License 2.0</a>. "
                 "All licenses: THIRD-PARTY-NOTICES.md and the licenses folder next to the program "
                 "(Linux: share/doc/wplus).</p>"));
}


// ---------------------------------------------------------------------------------------
// Macros

QString MainWindow::projectFolderOf(const QString &path) const
{
    const AppSettingsValues &values = m_settings->values();
    return findProjectRoot(path, ProjectMarkers::fromText(values.projectMarkersStrong, values.projectMarkersWeak)).folder;
}

bool MainWindow::saveAll()
{
    for (int i = 0; i < m_tabs->count(); ++i) {
        EditorView *view = viewAt(i);
        if (!view || !view->document()->isModified() || view->document()->filePath().isEmpty())
            continue;
        if (!save(view))
            return false;
    }
    return true;
}

void MainWindow::createMacroMenu()
{
    m_macroStore = std::make_unique<MacroStore>(m_settings->dataDirectory() + QStringLiteral("/macros"));
    MacroController::Host host;
    host.currentView = [this] { return currentView(); };
    host.currentFile = [this] {
        const EditorView *view = currentView();
        return view ? view->document()->filePath() : QString();
    };
    host.projectFolder = [this](const QString &path) { return projectFolderOf(path); };
    host.saveAll = [this] { return saveAll(); };
    host.action = [this](const QString &id) -> QAction * {
        for (const ShortcutMap::Command &command : ShortcutMap::commands(menuBar()))
            if (command.id == id)
                return command.action;
        return findChild<QAction *>(id);
    };
    host.commands = [this] {
        std::vector<QAction *> actions;
        for (const ShortcutMap::Command &command : ShortcutMap::commands(menuBar()))
            actions.push_back(command.action);
        return actions;
    };
    host.showOutput = [this] { return showOutputPanel(); };
    host.search = m_search;
    m_macros = new MacroController(std::move(host), this);
    connect(m_macros, &MacroController::message, this, [this](const QString &text, bool) { statusBar()->showMessage(text, 10000); });
    connect(m_macros, &MacroController::recordingChanged, this, [this](bool recording) {
        {
            const QSignalBlocker blocker(m_macroRecordAction);
            m_macroRecordAction->setChecked(recording);
        }
        m_macroRecordAction->setText(recording ? tr("Stop &Recording") : tr("Start &Recording"));
        if (!m_recordingLabel) {
            m_recordingLabel = new QLabel(tr("● Recording macro"), this);
            m_recordingLabel->setObjectName(QStringLiteral("macroRecordingLabel"));
            m_recordingLabel->setStyleSheet(QStringLiteral("color: #d03030; font-weight: bold;"));
            statusBar()->addWidget(m_recordingLabel);
        }
        m_recordingLabel->setVisible(recording);
        if (!recording && !m_macros->recorded().empty())
            statusBar()->showMessage(tr("Macro recorded: %n step(s). Macro > Play Back runs it, Save Recorded Macro keeps it.",
                                        nullptr, int(m_macros->recorded().size())),
                                     8000);
        updateMacroActions();
    });
    connect(m_macros, &MacroController::playingChanged, this, [this] { updateMacroActions(); });

    m_macroMenu = menuBar()->addMenu(tr("&Macro"));
    m_macroMenu->setObjectName(QStringLiteral("macroMenu"));
    m_macroRecordAction = m_macroMenu->addAction(tr("Start &Recording"));
    m_macroRecordAction->setObjectName(QStringLiteral("macroRecord"));
    m_macroRecordAction->setCheckable(true);
    m_macroRecordAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_R));
    m_macroRecordAction->setToolTip(tr("Records keys, typed text, commands and searches in the editor until you stop"));
    connect(m_macroRecordAction, &QAction::toggled, this, [this](bool on) {
        if (on)
            m_macros->startRecording();
        else
            m_macros->stopRecording();
    });
    m_macroPlayAction = m_macroMenu->addAction(tr("&Play Back"));
    m_macroPlayAction->setObjectName(QStringLiteral("macroPlay"));
    m_macroPlayAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_E));
    m_macroPlayAction->setToolTip(tr("Plays the macro recorded last"));
    connect(m_macroPlayAction, &QAction::triggered, this, [this] {
        Macro macro;
        macro.name = tr("Recorded macro");
        macro.steps = m_macros->recorded();
        playMacro(macro);
    });
    m_macroSaveAction = m_macroMenu->addAction(tr("&Save Recorded Macro..."), this, [this] { saveRecordedMacro(); });
    m_macroSaveAction->setObjectName(QStringLiteral("macroSave"));
    QAction *runMultiple = m_macroMenu->addAction(tr("Run a Macro &Multiple Times..."), this, [this] { runMacroMultipleTimes(); });
    runMultiple->setObjectName(QStringLiteral("macroRunMultiple"));
    m_macroMenu->addSeparator();
    QAction *program = m_macroMenu->addAction(tr("New P&rogram Macro..."), this, [this] { newProgramMacro(); });
    program->setObjectName(QStringLiteral("macroNewProgram"));
    program->setToolTip(tr("A macro that runs a program, e.g. a build, with its output in Macro > Output"));
    QAction *manage = m_macroMenu->addAction(tr("Ma&nage Macros..."), this, [this] { showManageMacros(); });
    manage->setObjectName(QStringLiteral("macroManage"));
    QAction *output = m_macroMenu->addAction(tr("&Output"), this, [this] { showOutputPanel(); });
    output->setObjectName(QStringLiteral("macroOutput"));
    output->setToolTip(tr("Shows what the programs of macros wrote"));
    m_macroEntriesStart = m_macroMenu->addSeparator();
    connect(m_macroMenu, &QMenu::aboutToShow, this, &MainWindow::rebuildMacroMenu);
    updateMacroActions();
}

void MainWindow::updateMacroActions()
{
    if (!m_macros)
        return;
    const bool busy = m_macros->isPlaying();
    m_macroRecordAction->setEnabled(!busy);
    m_macroPlayAction->setEnabled(!busy && !m_macros->isRecording() && !m_macros->recorded().empty());
    m_macroSaveAction->setEnabled(!m_macros->isRecording() && !m_macros->recorded().empty());
    for (QAction *action : m_macroEntries)
        if (!action->isSeparator())
            action->setEnabled(!busy && !m_macros->isRecording());
}

void MainWindow::rebuildMacroMenu()
{
    if (!m_macroMenu)
        return;
    for (QAction *action : m_macroEntries) {
        m_macroMenu->removeAction(action);
        action->setObjectName(QString()); // gone at once for lookups by id, deleted later
        action->deleteLater();
    }
    m_macroEntries.clear();
    const EditorView *view = currentView();
    const QString file = view ? view->document()->filePath() : QString();
    const std::vector<Macro> macros = m_macroStore->availableFor(file);
    QString lastGroup;
    for (const Macro &macro : macros) {
        QString group;
        switch (macro.scope) {
        case MacroScope::Global: group = tr("Global"); break;
        case MacroScope::Project: group = tr("Project %1").arg(QFileInfo(macro.path).fileName()); break;
        case MacroScope::Folder: group = tr("Folder %1").arg(QFileInfo(macro.path).fileName()); break;
        case MacroScope::File: group = tr("This file"); break;
        }
        if (group != lastGroup) {
            QAction *section = m_macroMenu->addSection(group);
            m_macroEntries.push_back(section);
            lastGroup = group;
        }
        QString text = macro.name;
        text.replace(QLatin1Char('&'), QStringLiteral("&&"));
        QAction *action = m_macroMenu->addAction(text);
        action->setObjectName(macro.commandId());
        action->setToolTip(macro.path.isEmpty() ? tr("Global macro") : QDir::toNativeSeparators(macro.path));
        connect(action, &QAction::triggered, this, [this, macro] { playMacro(macro); });
        m_macroEntries.push_back(action);
    }
    if (m_shortcuts)
        m_shortcuts->apply(); // the user's shortcuts of the macros
    updateMacroActions();
}

void MainWindow::playMacro(const Macro &macro, int times, bool untilEnd)
{
    if (!m_macros || m_macros->isPlaying())
        return;
    if (!m_macros->play(macro, times, untilEnd))
        statusBar()->showMessage(tr("The macro could not be started."), 5000);
}

void MainWindow::editMacro(const Macro &macro)
{
    const EditorView *view = currentView();
    MacroDialog::Context context;
    context.file = view ? view->document()->filePath() : QString();
    context.projectFolder = context.file.isEmpty() ? QString() : projectFolderOf(context.file);
    context.commandName = [this](const QString &id) {
        for (const ShortcutMap::Command &command : ShortcutMap::commands(menuBar()))
            if (command.id == id)
                return command.path;
        return QString();
    };
    const bool existing = !macro.name.isEmpty();
    const QString oldId = existing ? macro.commandId() : QString();
    AppSettingsValues values = m_settings->values();
    const QKeySequence shortcut = existing ? QKeySequence::fromString(values.shortcuts.value(oldId), QKeySequence::PortableText)
                                           : QKeySequence();
    MacroDialog dialog(macro, shortcut, context, this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    const Macro result = dialog.macro();
    QString error;
    if (!m_macroStore->save(result, &error, existing ? &macro : nullptr)) {
        QMessageBox::warning(this, tr("Save Macro"), error);
        return;
    }
    rebuildMacroMenu();
    // The shortcut belongs to the macro's id (it changes with its name or place).
    if (!oldId.isEmpty())
        values.shortcuts.remove(oldId);
    const QString key = dialog.shortcut().toString(QKeySequence::PortableText);
    if (!key.isEmpty())
        values.shortcuts.insert(result.commandId(), key);
    if (values.shortcuts != m_settings->values().shortcuts)
        m_settings->setValues(values);
    statusBar()->showMessage(tr("Macro \"%1\" saved.").arg(result.name), 5000);
}

bool MainWindow::saveRecordedMacro()
{
    if (!m_macros || m_macros->recorded().empty())
        return false;
    Macro macro;
    macro.steps = m_macros->recorded();
    const EditorView *view = currentView();
    const QString file = view ? view->document()->filePath() : QString();
    if (!file.isEmpty()) {
        macro.scope = MacroScope::Project;
        macro.path = projectFolderOf(file);
        if (macro.path.isEmpty()) {
            macro.scope = MacroScope::Global;
        }
    }
    // A new macro has no name yet: the dialog asks for it (an empty name marks it as new).
    editMacro(macro);
    return true;
}

void MainWindow::newProgramMacro()
{
    MacroStep step;
    step.kind = MacroStep::Kind::Run;
    RunStepDialog stepDialog(step, this);
    if (stepDialog.exec() != QDialog::Accepted)
        return;
    Macro macro;
    macro.steps = {stepDialog.step()};
    const EditorView *view = currentView();
    const QString file = view ? view->document()->filePath() : QString();
    macro.scope = file.isEmpty() || projectFolderOf(file).isEmpty() ? MacroScope::Global : MacroScope::Project;
    macro.path = macro.scope == MacroScope::Project ? projectFolderOf(file) : QString();
    editMacro(macro);
}

void MainWindow::showManageMacros()
{
    ManageMacrosDialog dialog(m_macroStore.get(), this);
    connect(&dialog, &ManageMacrosDialog::editRequested, this, [this, &dialog](const Macro &macro) {
        editMacro(macro);
        dialog.reload();
    });
    connect(&dialog, &ManageMacrosDialog::runRequested, this, [this](const Macro &macro) { playMacro(macro); });
    connect(&dialog, &ManageMacrosDialog::changed, this, &MainWindow::rebuildMacroMenu);
    dialog.exec();
}

void MainWindow::runMacroMultipleTimes()
{
    std::vector<Macro> macros;
    if (!m_macros->recorded().empty()) {
        Macro recorded;
        recorded.name = tr("Recorded macro");
        recorded.steps = m_macros->recorded();
        macros.push_back(std::move(recorded));
    }
    const EditorView *view = currentView();
    for (Macro &macro : m_macroStore->availableFor(view ? view->document()->filePath() : QString()))
        macros.push_back(std::move(macro));
    if (macros.empty()) {
        QMessageBox::information(this, tr("Run Macro Multiple Times"), tr("There is no macro yet: record one first."));
        return;
    }
    RunMultipleDialog dialog(macros, this);
    if (dialog.exec() != QDialog::Accepted || dialog.macroIndex() < 0)
        return;
    playMacro(macros[size_t(dialog.macroIndex())], dialog.times(), dialog.untilEnd());
}

OutputPanel *MainWindow::showOutputPanel()
{
    if (!m_outputDock) {
        m_output = new OutputPanel;
        connect(m_output, &OutputPanel::stopRequested, m_macros, &MacroController::stop);
        connect(m_output, &OutputPanel::openRequested, this, &MainWindow::openOutputLocation);
        m_outputDock = new QDockWidget(tr("Output"), this);
        m_outputDock->setObjectName(QStringLiteral("outputDock"));
        m_outputDock->setWidget(m_output);
        addDockWidget(Qt::BottomDockWidgetArea, m_outputDock);
        if (m_searchResults && !m_searchResults->isHidden())
            tabifyDockWidget(m_searchResults, m_outputDock);
    }
    m_outputDock->show();
    m_outputDock->raise();
    return m_output;
}

void MainWindow::openOutputLocation(const QString &file, int line, int column)
{
    openFiles({file});
    EditorView *target = nullptr;
    for (int i = 0; i < m_tabs->count() && !target; ++i) {
        if (viewAt(i) && QFileInfo(tabFilePath(i)) == QFileInfo(file)) {
            target = viewAt(i);
            m_tabs->setCurrentIndex(i);
        }
    }
    if (!target)
        return;
    const qint64 start = target->document()->lineStart(line - 1);
    if (start >= 0) {
        const qint64 offset = std::min(target->document()->size(), start + std::max(0, column - 1));
        target->setSelection(offset, offset);
    }
    target->setFocus();
}

} // namespace wplus
