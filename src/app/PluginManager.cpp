#include "PluginManager.h"

#include "AppSettings.h"
#include "Translations.h"

#include "Diagnostics.h"
#include "ProgressCenter.h"
#include "ShortcutMap.h"

#include "core/Document.h"
#include "core/LineDecoder.h"
#include "editor/ColorPicker.h"

#include <QApplication>
#include "editor/DisplayFilterSet.h"
#include "editor/EditorView.h"
#include "editor/FormatRegistry.h"
#include "editor/InlineSuggestionProviders.h"

#include <QTranslator>
#include <QAction>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonObject>
#include <QLibrary>
#include <QMenu>
#include <QPluginLoader>
#include <QPointer>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QThreadPool>
#include <QTimer>
#include <QStatusBar>
#include <QToolBar>

#include <atomic>

#ifdef Q_OS_WIN
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#endif

#include <algorithm>
#include <cstdio>

namespace wplus {

namespace {

constexpr qint64 kMaxPluginSelection = 64 * 1024 * 1024;

// Lets a virus scanner check a library before it is loaded. Scanners check a new
// DLL (after installing or updating w+) when its image section is created, which LoadLibrary
// does while holding the loader lock: every other thread that loads a DLL (the GUI thread
// loads Qt plugins, fonts, ...) waits meanwhile. Creating the section here first does that
// part of the check without the lock. Measured 2026-11-13: the section took about 0.5 s per
// new DLL without blocking other threads; LoadLibrary afterwards still took 0.7 to 8 s (the
// scanner checks again when the image is mapped), so this shortens the wait, not removes it.
void prescanLibrary(const QString &path)
{
#ifdef Q_OS_WIN
    const std::wstring file = QDir::toNativeSeparators(path).toStdWString();
    HANDLE handle = CreateFileW(file.c_str(), GENERIC_READ | GENERIC_EXECUTE, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return;
    if (HANDLE section = CreateFileMappingW(handle, nullptr, PAGE_READONLY | SEC_IMAGE, 0, 0, nullptr))
        CloseHandle(section);
    CloseHandle(handle);
#else
    Q_UNUSED(path)
#endif
}

// External plugins load on a worker thread too: their own DLLs (whisper.dll next to
// the speech plugin) are found through the plugin's folder, but SetDllDirectory
// (DependencySearchPath) is for the whole process and cannot be shared between threads. So the
// worker loads the plugin once with its folder searched for this call only
// (LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR); its dependencies are then mapped, and QPluginLoader finds
// the library loaded already. The DLLs of its folder are prescanned first (the virus scanner).
// Returns the handle to release after QPluginLoader::load(); nullptr on Linux (RPATH $ORIGIN).
void *preloadExternal(const QString &path)
{
#ifdef Q_OS_WIN
    const QDir dir = QFileInfo(path).absoluteDir();
    for (const QString &name : dir.entryList({QStringLiteral("*.dll")}, QDir::Files))
        prescanLibrary(dir.filePath(name));
    const std::wstring file = QDir::toNativeSeparators(QFileInfo(path).absoluteFilePath()).toStdWString();
    return LoadLibraryExW(file.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
#else
    Q_UNUSED(path)
    return nullptr;
#endif
}

void releasePreload(void *handle)
{
#ifdef Q_OS_WIN
    if (handle)
        FreeLibrary(static_cast<HMODULE>(handle));
#else
    Q_UNUSED(handle)
#endif
}

// How long loading or starting a plugin took: on stderr with WPLUS_STARTUP_TIMING, in the
// diagnostics log with WPLUS_DIAGNOSTICS (thread-safe).
void reportTiming(const QString &what, qint64 ms)
{
    static const bool timing = qEnvironmentVariableIsSet("WPLUS_STARTUP_TIMING");
    if (timing)
        std::fprintf(stderr, "         %s: %lld ms\n", qPrintable(what), static_cast<long long>(ms));
    diagnostics::log(QStringLiteral("%1: %2 ms").arg(what).arg(ms));
}

// The focused editor as seen by plugins.
class ViewAccess : public EditorAccess
{
public:
    EditorView *view = nullptr;

    bool hasSelection() const override { return view->hasSelection(); }
    QByteArray selectedBytes() const override { return view->selectedBytes(kMaxPluginSelection); }
    bool replaceSelection(const QByteArray &bytes) override { return view->replaceSelectionAndSelect(bytes); }
    QByteArray encodeText(const QString &text) const override { return view->document()->encodeText(text); }
    QString filePath() const override { return view->document()->filePath(); }
    QString displayName() const override { return view->document()->displayName(); }
    qint64 size() const override { return view->document()->size(); }
    std::function<QByteArray(qint64, qint64)> textReader() const override
    {
        return [text = view->document()->snapshot()](qint64 offset, qint64 length) { return text.read(offset, length); };
    }
    qint64 selectionStart() const override { return view->selectionStart(); } // 1.31
    qint64 selectionEnd() const override { return view->selectionEnd(); }
    qint64 caretPosition() const override { return view->caretPosition(); }
    void setSelection(qint64 start, qint64 end) override { view->setSelection(start, end); }
    QString decodeText(const QByteArray &bytes) const override { return decodeToString(bytes, view->document()->textEncoding()); }
    QByteArray lineEnding() const override
    {
        return view->document()->lineEnding() == Document::LineEnding::CRLF ? QByteArrayLiteral("\r\n") : QByteArrayLiteral("\n");
    }
    QString formatId() const override // 1.40
    {
        const FormatPlugin *format = view->formatAt(view->caretPosition());
        return format ? format->formatId() : QString();
    }
};

// While loading a plugin, Windows also searches the plugin's own directory for
// the DLLs it depends on (by default it only searches next to the executable,
// the system directories and PATH). On Linux plugins use an RPATH of $ORIGIN.
class DependencySearchPath
{
public:
    explicit DependencySearchPath(const QString &directory)
    {
#ifdef Q_OS_WIN
        SetDllDirectoryW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(directory).utf16()));
#else
        Q_UNUSED(directory);
#endif
    }
    ~DependencySearchPath()
    {
#ifdef Q_OS_WIN
        SetDllDirectoryW(L""); // not nullptr: that would search the current folder again (main())
#endif
    }
    DependencySearchPath(const DependencySearchPath &) = delete;
    DependencySearchPath &operator=(const DependencySearchPath &) = delete;
};

} // namespace

// What one plugin sees of w+. It remembers what the plugin added, so it can
// be removed when the plugin is switched off.
class PluginManager::Context : public PluginHost
{
public:
    Context(PluginManager *manager, const QString &id)
        : m_manager(manager)
        , m_id(id)
        , m_prefix(QStringLiteral("plugins/%1/").arg(id))
    {
    }

    QAction *addMenuAction(const QStringList &path, const QString &text, const QString &id) override
    {
        QAction *action = m_manager->addMenuAction(m_manager->m_menu, m_manager->m_menuAnchor, path, text);
        name(action, id);
        m_actions.emplace_back(action);
        return action;
    }
    QAction *addToolAction(const QStringList &path, const QString &text, const QString &id) override
    {
        if (!m_manager->m_toolsMenu)
            return addMenuAction(path, text, id);
        QAction *action = m_manager->addMenuAction(m_manager->m_toolsMenu, nullptr, path, text);
        name(action, id);
        m_actions.emplace_back(action);
        m_manager->updateToolsMenu();
        return action;
    }
    void addCliCommand(const CliCommand &command) override // 1.52
    {
        static const QRegularExpression valid(QStringLiteral("^[A-Za-z0-9._-]{1,64}$"));
        if (!command.run || !valid.match(command.name).hasMatch())
            return;
        for (const PluginManager::PluginCliCommand &other : m_manager->cliCommands())
            if (other.command.name == command.name)
                return; // first come, first served
        m_cliCommands.push_back(command);
    }
    const std::vector<CliCommand> &cliCommands() const { return m_cliCommands; }
    QAction *addViewAction(const QStringList &path, const QString &text, const QString &id) override
    {
        if (!m_manager->m_viewMenu)
            return addToolAction(path, text, id);
        QAction *action = m_manager->addMenuAction(m_manager->m_viewMenu, m_manager->m_viewAnchor, path, text);
        name(action, id);
        m_actions.emplace_back(action);
        return action;
    }
    void addDisplayFilter(DisplayFilter *filter) override
    {
        m_filters.push_back(filter);
        m_manager->m_filters->add(filter);
    }
    void removeDisplayFilter(DisplayFilter *filter) override
    {
        m_filters.erase(std::remove(m_filters.begin(), m_filters.end(), filter), m_filters.end());
        m_manager->m_filters->remove(filter);
    }
    void refreshDisplay() override { m_manager->m_filters->refresh(); }
    void addFormat(FormatPlugin *format) override
    {
        m_formats.push_back(format);
        m_manager->m_formats->add(format);
    }
    void removeFormat(FormatPlugin *format) override
    {
        m_formats.erase(std::remove(m_formats.begin(), m_formats.end(), format), m_formats.end());
        m_manager->m_formats->remove(format);
    }
    void addBinaryFormat(BinaryFormat *format) override
    {
        m_binaryFormats.push_back(format);
        m_manager->m_formats->addBinary(format);
    }
    void removeBinaryFormat(BinaryFormat *format) override
    {
        m_binaryFormats.erase(std::remove(m_binaryFormats.begin(), m_binaryFormats.end(), format), m_binaryFormats.end());
        m_manager->m_formats->removeBinary(format);
    }
    void setDisplayFiltersSuspended(bool suspended) override
    {
        m_suspended = suspended;
        m_manager->m_filters->setSuspended(suspended);
    }
    void addInlineSuggestionProvider(InlineSuggestionProvider *provider) override
    {
        m_inlineProviders.push_back(provider);
        if (m_manager->m_inline)
            m_manager->m_inline->add(provider, m_id);
    }
    void removeInlineSuggestionProvider(InlineSuggestionProvider *provider) override
    {
        std::erase(m_inlineProviders, provider);
        if (m_manager->m_inline)
            m_manager->m_inline->remove(provider);
    }
    void addLanguageDescriptions(const QString &folder) override // 1.39
    {
        if (folder.isEmpty() || m_languagePacks.contains(folder))
            return;
        m_languagePacks << folder;
        m_manager->updateLanguagePacks();
    }
    LanguageEngine *languageEngine() override { return m_manager->languageEngine(); }
    QAction *addToolBarAction(const QString &text, const QIcon &icon, const QString &id) override // 1.40
    {
        QAction *action = m_manager->addToolBarAction(text, icon);
        name(action, id);
        m_actions.emplace_back(action);
        return action;
    }
    std::vector<HostCommand> commands() override
    {
        return m_manager->m_services.commands ? m_manager->m_services.commands() : std::vector<HostCommand>{};
    }
    bool runCommand(const QString &id) override
    {
        return m_manager->m_services.runCommand && m_manager->m_services.runCommand(id);
    }
    void findText(const QString &text, bool matchCase, bool wholeWord) override
    {
        if (m_manager->m_services.findText)
            m_manager->m_services.findText(text, matchCase, wholeWord);
    }
    void countText(const QString &text, bool matchCase, bool wholeWord) override
    {
        if (m_manager->m_services.countText)
            m_manager->m_services.countText(text, matchCase, wholeWord);
    }
    bool isOffline() const override { return m_manager->m_services.offline && m_manager->m_services.offline(); }
    void showStatusMessage(const QString &text, int milliseconds) override
    {
        if (m_manager->m_services.statusMessage)
            m_manager->m_services.statusMessage(text, milliseconds);
    }
    void addStatusBarWidget(QWidget *widget) override // 1.41
    {
        if (!widget)
            return;
        if (QStatusBar *bar = m_manager->m_services.statusBar)
            bar->addPermanentWidget(widget);
        m_statusWidgets.emplace_back(widget);
    }
    std::optional<QString> secret(const QString &name) override // 1.42
    {
        if (name.isEmpty() || !m_manager->m_services.readSecret)
            return std::nullopt;
        return m_manager->m_services.readSecret(m_prefix + name);
    }
    bool setSecret(const QString &name, const QString &value) override
    {
        return !name.isEmpty() && m_manager->m_services.writeSecret && m_manager->m_services.writeSecret(m_prefix + name, value);
    }
    bool proposeChange(const ProposedChange &change) override // 1.43
    {
        return m_manager->m_services.proposeChange
               && m_manager->m_services.proposeChange(change.title, change.text, change.start, change.end);
    }
    std::vector<OpenDocument> openDocuments() override // 1.44
    {
        return m_manager->m_services.openDocuments ? m_manager->m_services.openDocuments() : std::vector<OpenDocument>{};
    }
    std::optional<QString> documentText(const QString &document) override
    {
        return m_manager->m_services.documentText ? m_manager->m_services.documentText(document) : std::nullopt;
    }
    bool proposeDocumentChange(const QString &document, const ProposedChange &change) override
    {
        return m_manager->m_services.proposeDocumentChange
               && m_manager->m_services.proposeDocumentChange(document, change.title, change.text, change.start, change.end);
    }
    std::optional<QString> proposalText(const QString &document) override
    {
        return m_manager->m_services.proposalText ? m_manager->m_services.proposalText(document) : std::nullopt;
    }
    void documentOutline(const QString &document, int maxEntries, std::function<void(const StructureAnswer &)> done) override // 1.45
    {
        structure(document, {}, maxEntries, std::move(done));
    }
    void queryDocument(const QString &document, const QString &path, int maxEntries, std::function<void(const StructureAnswer &)> done) override
    {
        if (path.trimmed().isEmpty()) {
            StructureAnswer answer;
            answer.error = QStringLiteral("The path is empty.");
            done(answer);
            return;
        }
        structure(document, path, maxEntries, std::move(done));
    }
    std::vector<ApiRequestInfo> apiRequests() override // 1.46
    {
        return m_manager->m_services.apiRequests ? m_manager->m_services.apiRequests() : std::vector<ApiRequestInfo>{};
    }
    QString apiEnvironment() override
    {
        return m_manager->m_services.apiEnvironment ? m_manager->m_services.apiEnvironment() : QString();
    }
    void sendApiRequest(const ApiSendRequest &request, std::function<void(const ApiSendAnswer &)> done) override
    {
        if (!m_manager->m_services.sendApiRequest) {
            ApiSendAnswer answer;
            answer.error = QStringLiteral("There is no API menu here.");
            done(answer);
            return;
        }
        // Never into a plugin that was switched off meanwhile.
        m_manager->m_services.sendApiRequest(request, [alive = std::weak_ptr<bool>(m_alive), done = std::move(done)](const ApiSendAnswer &answer) {
            if (alive.lock())
                done(answer);
        });
    }
    std::vector<void *> pluginExtensions(QByteArrayView name) override; // 1.47, after Entry
    void setActiveDocumentListener(std::function<void()> changed) override // 1.50
    {
        m_documentListener = std::move(changed);
    }
    bool openFile(const QString &path, bool readOnly) override
    {
        return !path.isEmpty() && m_manager->m_services.openFile && m_manager->m_services.openFile(path, readOnly);
    }
    void notifyActiveDocument()
    {
        if (m_documentListener) {
            const std::function<void()> listener = m_documentListener; // it may remove itself
            listener();
        }
    }
    const QStringList &languagePacks() const { return m_languagePacks; }
    void addInlineSuggestionFilter(InlineSuggestionFilter *filter) override // 1.36
    {
        if (!filter || std::find(m_inlineFilters.begin(), m_inlineFilters.end(), filter) != m_inlineFilters.end())
            return;
        m_inlineFilters.push_back(filter);
        if (m_manager->m_inline)
            m_manager->m_inline->addFilter(filter);
    }
    void removeInlineSuggestionFilter(InlineSuggestionFilter *filter) override
    {
        std::erase(m_inlineFilters, filter);
        if (m_manager->m_inline)
            m_manager->m_inline->removeFilter(filter);
    }
    void addContextMenuProvider(ContextMenuProvider *provider) override
    {
        if (!provider || std::find(m_menuProviders.begin(), m_menuProviders.end(), provider) != m_menuProviders.end())
            return;
        m_menuProviders.push_back(provider);
        m_manager->m_contextMenuProviders.push_back(provider);
    }
    void removeContextMenuProvider(ContextMenuProvider *provider) override
    {
        std::erase(m_menuProviders, provider);
        std::erase(m_manager->m_contextMenuProviders, provider);
    }
    QString dataDirectory() const override // 1.25
    {
        return AppSettings::dataDirectoryFor(m_manager->m_storage);
    }
    QString uiLanguage() const override // 1.26
    {
        return currentLanguage();
    }
    QWidget *createShortcutEdit(QAction *action, QWidget *parent) override // 1.27
    {
        return new ShortcutEdit(action, parent);
    }
    void openText(const QString &name, const QByteArray &text, const QString &formatId) override // 1.31
    {
        if (m_manager->m_openText)
            m_manager->m_openText(name, text, formatId);
    }
    std::optional<QColor> pickColor(const QColor &initial, const QString &title, bool allowAlpha) override // 1.32
    {
        // The palette of the document the plugin works on.
        const EditorView *view = m_manager->m_currentView ? m_manager->m_currentView() : nullptr;
        return ColorDialog::getColor(initial, QApplication::activeWindow() ? QApplication::activeWindow() : m_manager->m_window,
                                     title, allowAlpha, view ? view->documentColors() : ColorPicker::CountedColors());
    }
    QWidget *createColorButton(const QColor &color, bool allowAlpha, QWidget *parent) override
    {
        return new ColorButton(color, allowAlpha, parent);
    }
    ProgressReporter *beginProgress(const QString &text) override
    {
        if (!m_manager->m_progress)
            return &m_noProgress;
        ProgressTask *task = m_manager->m_progress->begin(text);
        m_progress.emplace_back(task);
        return task;
    }
    EditorAccess *activeEditor() override
    {
        m_access.view = m_manager->m_currentView();
        return m_access.view ? &m_access : nullptr;
    }
    QWidget *window() override { return m_manager->m_window; }
    QVariant value(const QString &key, const QVariant &defaultValue) const override
    {
        return m_manager->m_storage.value(m_prefix + key, defaultValue);
    }
    void setValue(const QString &key, const QVariant &value) override
    {
        m_manager->m_storage.setValue(m_prefix + key, value);
    }

    // Removes what the plugin did not remove itself in shutdown().
    void cleanUp()
    {
        m_alive = std::make_shared<bool>(true); // answers still on their way are dropped
        m_documentListener = nullptr;
        m_cliCommands.clear();
        for (const QPointer<QAction> &action : m_actions) {
            if (action)
                m_manager->removeMenuAction(action);
        }
        m_actions.clear();
        for (const QPointer<QWidget> &widget : m_statusWidgets)
            delete widget.data();
        m_statusWidgets.clear();
        for (DisplayFilter *filter : m_filters)
            m_manager->m_filters->remove(filter);
        m_filters.clear();
        for (FormatPlugin *format : m_formats)
            m_manager->m_formats->remove(format);
        m_formats.clear();
        for (BinaryFormat *format : m_binaryFormats)
            m_manager->m_formats->removeBinary(format);
        m_binaryFormats.clear();
        for (InlineSuggestionProvider *provider : m_inlineProviders) {
            if (m_manager->m_inline)
                m_manager->m_inline->remove(provider);
        }
        m_inlineProviders.clear();
        for (InlineSuggestionFilter *filter : m_inlineFilters) {
            if (m_manager->m_inline)
                m_manager->m_inline->removeFilter(filter);
        }
        m_inlineFilters.clear();
        for (ContextMenuProvider *provider : m_menuProviders)
            std::erase(m_manager->m_contextMenuProviders, provider);
        m_menuProviders.clear();
        for (const QPointer<ProgressTask> &task : m_progress) {
            if (task)
                task->finish();
        }
        m_progress.clear();
        if (m_suspended)
            setDisplayFiltersSuspended(false);
        if (!m_languagePacks.isEmpty()) {
            m_languagePacks.clear();
            m_manager->updateLanguagePacks();
        }
    }

    QAction *addShortcut(const QString &id, const QString &text, const QKeySequence &key) override
    {
        // Listed on the Keyboard Shortcuts page under the Plugins menu's title and the plugin's name.
        QWidget *window = m_manager->m_window;
        auto *action = new QAction(text, window ? static_cast<QObject *>(window) : m_manager->m_menu);
        action->setShortcut(key);
        action->setShortcutContext(Qt::WindowShortcut);
        action->setProperty("wplusShortcutPath", QStringList{m_manager->m_menu->title(), m_name, text});
        if (window)
            window->addAction(action);
        name(action, id);
        m_actions.emplace_back(action);
        return action;
    }

    void setName(const QString &name) { m_name = name; }

private:
    void structure(const QString &document, const QString &path, int maxEntries, std::function<void(const StructureAnswer &)> done)
    {
        if (!m_manager->m_services.documentStructure) {
            StructureAnswer answer;
            answer.error = QStringLiteral("No documents here.");
            done(answer);
            return;
        }
        // Never into a plugin that was switched off meanwhile.
        m_manager->m_services.documentStructure(document, path, maxEntries,
                                                [alive = std::weak_ptr<bool>(m_alive), done = std::move(done)](const StructureAnswer &answer) {
                                                    if (alive.lock())
                                                        done(answer);
                                                });
    }

    // The id of a command for keyboard shortcuts: "plugin:<plugin id>:<command id>",
    // or the number of commands the plugin added before.
    void name(QAction *action, const QString &id) const
    {
        action->setObjectName(QStringLiteral("plugin:%1:%2").arg(m_id, id.isEmpty() ? QString::number(m_actions.size()) : id));
    }

    PluginManager *m_manager;
    QString m_id;
    QString m_name;
    QString m_prefix;
    ViewAccess m_access;
    std::vector<QPointer<QAction>> m_actions;
    std::vector<QPointer<QWidget>> m_statusWidgets; // 1.41
    std::vector<DisplayFilter *> m_filters;
    std::vector<FormatPlugin *> m_formats;
    std::vector<BinaryFormat *> m_binaryFormats;
    std::vector<QPointer<ProgressTask>> m_progress;
    std::vector<InlineSuggestionProvider *> m_inlineProviders;
    std::vector<InlineSuggestionFilter *> m_inlineFilters;
    std::vector<ContextMenuProvider *> m_menuProviders; // 1.22
    QStringList m_languagePacks;                        // 1.39
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true); // 1.45: answers to come
    std::function<void()> m_documentListener;                     // 1.50
    std::vector<CliCommand> m_cliCommands;                        // 1.52
    // Used when there is no status bar (tests without a window): does nothing.
    struct NoProgress : ProgressReporter
    {
        void setText(const QString &) override {}
        void setRange(qint64) override {}
        void setValue(qint64) override {}
        void setFormat(Format) override {}
        void finish() override {}
        void fail(const QString &) override {}
    } m_noProgress;
    bool m_suspended = false;
};

struct PluginManager::Entry
{
    Info info;
    int order = 1000;                      // "order" in the metadata: start order within a directory
    std::unique_ptr<QPluginLoader> loader; // metadata read, maybe not loaded
    Plugin *plugin = nullptr;              // the instance once created
    std::unique_ptr<Context> context;      // lives as long as the entry, so plugins may keep it
    QString iid;                           // from the metadata, e.g. "org.wplus.Plugin/1.21"
    std::unique_ptr<QTranslator> translator; // the plugin's own translation while it is on
    // Set by the worker when its load() returned, whether it worked or not: a library that
    // cannot be loaded must not hold up the plugins after it.
    std::atomic<bool> loadFinished{false};
};

std::vector<void *> PluginManager::Context::pluginExtensions(QByteArrayView name)
{
    std::vector<void *> found;
    for (const auto &entry : m_manager->m_entries) {
        if (!entry->info.active || !entry->plugin || entry->context.get() == this)
            continue;
        if (void *extension = entry->plugin->extension(name))
            found.push_back(extension);
    }
    return found;
}

void PluginManager::activeDocumentChanged()
{
    // A tab switch also loads, reloads ...: the listeners run once for all of it.
    if (m_documentNoticePending)
        return;
    m_documentNoticePending = true;
    QTimer::singleShot(0, this, [this] {
        m_documentNoticePending = false;
        for (const auto &entry : m_entries)
            if (entry->info.active && entry->plugin && entry->context)
                entry->context->notifyActiveDocument();
    });
}

PluginManager::PluginManager(QSettings &storage, DisplayFilterSet *filters, FormatRegistry *formats, QMenu *menu,
                             QAction *menuAnchor, std::function<EditorView *()> currentView, QWidget *window,
                             QObject *parent)
    : QObject(parent)
    , m_storage(storage)
    , m_filters(filters)
    , m_formats(formats)
    , m_menu(menu)
    , m_menuAnchor(menuAnchor)
    , m_currentView(std::move(currentView))
    , m_window(window)
{
}

PluginManager::~PluginManager()
{
    if (m_loadPool)
        m_loadPool->waitForDone(); // the loaders belong to the entries
    for (auto it = m_entries.rbegin(); it != m_entries.rend(); ++it) {
        if ((*it)->info.active)
            deactivate(**it);
    }
    // Plugin libraries stay loaded until the process ends, which is the safe choice.
}

QString PluginManager::bundledDirectory()
{
    const QString besideProgram = QCoreApplication::applicationDirPath() + QStringLiteral("/plugins");
#ifdef WPLUS_INSTALLED_PLUGIN_DIR
    const QString installed =
        QDir::cleanPath(QCoreApplication::applicationDirPath() + QLatin1Char('/') + QStringLiteral(WPLUS_INSTALLED_PLUGIN_DIR));
    if (!QFileInfo::exists(besideProgram) && QFileInfo::exists(installed))
        return installed;
#endif
    return besideProgram;
}

QStringList PluginManager::defaultDirectories(const QString &dataDirectory)
{
    return {bundledDirectory(), userDirectory(dataDirectory)};
}

QString PluginManager::userDirectory(const QString &dataDirectory)
{
    return dataDirectory + QStringLiteral("/plugins");
}

namespace {

const QString kRemoveAtStart = QStringLiteral("plugins/removeAtStart");

// `path` inside `folder` (both existing, links resolved).
bool isInside(const QString &path, const QString &folder)
{
    const QString base = QDir(folder).canonicalPath();
    const QString file = QFileInfo(path).canonicalFilePath();
    return !base.isEmpty() && !file.isEmpty() && file.startsWith(base + QLatin1Char('/'));
}

// Deletes a file or a folder with everything in it; true if nothing is left.
bool deletePath(const QString &path)
{
    const QFileInfo info(path);
    if (!info.exists() && !info.isSymLink())
        return true;
    if (info.isDir() && !info.isSymLink())
        QDir(path).removeRecursively();
    else
        QFile::remove(path);
    return !QFileInfo::exists(path);
}

} // namespace

PluginManager::Package PluginManager::inspect(const QString &file)
{
    Package package;
    package.file = QFileInfo(file).absoluteFilePath();
    if (!QFileInfo(file).isFile() || !QLibrary::isLibrary(file)) {
        package.error = tr("This is not a plugin library (%1).").arg(QFileInfo(file).fileName());
        return package;
    }
    QPluginLoader loader(file); // metaData() reads the file without loading it
    const QJsonObject meta = loader.metaData();
    const QString iid = meta.value(QStringLiteral("IID")).toString();
    const auto [major, minor] = apiVersionOf(iid);
    if (major < 0) {
        package.error = tr("This is not a w+ plugin.");
        return package;
    }
    const QJsonObject data = meta.value(QStringLiteral("MetaData")).toObject();
    package.id = data.value(QStringLiteral("id")).toString();
    package.name = data.value(QStringLiteral("name")).toString(QFileInfo(file).baseName());
    package.apiVersion = QStringLiteral("%1.%2").arg(major).arg(minor);
    static const QRegularExpression safeId(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._-]{0,99}$"));
    if (!isCompatible(iid))
        package.error = tr("Built for plugin API %1; this version of w+ loads plugins for %2.%3 to %2.%4.")
                            .arg(package.apiVersion)
                            .arg(WPLUS_PLUGIN_API_MAJOR)
                            .arg(kMinimumMinor)
                            .arg(WPLUS_PLUGIN_API_MINOR);
    else if (!safeId.match(package.id).hasMatch())
        package.error = tr("The plugin has no id.");
    if (!package.error.isEmpty())
        return package;
    // Its own libraries (e.g. whisper.dll beside the speech plugin): the other libraries in its
    // folder that are not w+ plugins themselves.
    const QDir folder = QFileInfo(file).absoluteDir();
    for (const QString &name : folder.entryList(QDir::Files, QDir::Name)) {
        const QString path = folder.filePath(name);
        if (path == package.file || !QLibrary::isLibrary(path))
            continue;
        if (apiVersionOf(QPluginLoader(path).metaData().value(QStringLiteral("IID")).toString()).first < 0)
            package.companions << name;
    }
    return package;
}

bool PluginManager::install(const Package &package, bool withCompanions, const QString &userDirectory, QString *error)
{
    const auto fail = [error](const QString &message) {
        if (error)
            *error = message;
        return false;
    };
    if (!package.error.isEmpty())
        return fail(package.error);
    for (const auto &entry : m_entries) {
        if (entry->info.id != package.id)
            continue;
        if (entry->info.bundled)
            return fail(tr("A plugin with this id comes with w+ (%1).").arg(entry->info.name));
        return fail(tr("%1 is already installed: remove it first.").arg(entry->info.name));
    }
    // A folder of its own; a removed version's folder may still wait for the next start.
    QDir base(userDirectory);
    if (!base.mkpath(QStringLiteral(".")))
        return fail(tr("The folder %1 could not be created.").arg(QDir::toNativeSeparators(userDirectory)));
    QString folderName = package.id;
    for (int n = 2; base.exists(folderName); ++n)
        folderName = QStringLiteral("%1-%2").arg(package.id).arg(n);
    if (!base.mkdir(folderName))
        return fail(tr("The folder %1 could not be created.").arg(QDir::toNativeSeparators(base.filePath(folderName))));
    const QDir target(base.filePath(folderName));
    const QDir source = QFileInfo(package.file).absoluteDir();
    QStringList files{QFileInfo(package.file).fileName()};
    if (withCompanions)
        files += package.companions;
    for (const QString &name : files) {
        if (!QFile::copy(source.filePath(name), target.filePath(name))) {
            QDir(target).removeRecursively();
            return fail(tr("%1 could not be copied.").arg(name));
        }
    }
    const QString installed = target.filePath(QFileInfo(package.file).fileName());
    const size_t before = m_entries.size();
    addExternal(installed, false);
    if (m_entries.size() == before) { // changed on the way
        QDir(target).removeRecursively();
        return fail(tr("This is not a w+ plugin."));
    }
    Entry &entry = *m_entries.back();
    if (!entry.info.error.isEmpty() || !activate(entry)) {
        const QString message = entry.info.error;
        m_entries.pop_back();
        if (!deletePath(target.path()))
            m_storage.setValue(kRemoveAtStart, m_storage.value(kRemoveAtStart).toStringList() << target.path());
        return fail(message.isEmpty() ? tr("The plugin could not be started.") : message);
    }
    emit pluginsChanged();
    return true;
}

bool PluginManager::isRemovable(const QString &id, const QString &userDirectory) const
{
    return std::any_of(m_entries.begin(), m_entries.end(), [&](const auto &entry) {
        return entry->info.id == id && !entry->info.bundled && isInside(entry->info.file, userDirectory);
    });
}

bool PluginManager::remove(const QString &id, const QString &userDirectory, QString *error)
{
    const auto it = std::find_if(m_entries.begin(), m_entries.end(), [&](const auto &entry) {
        return entry->info.id == id && !entry->info.bundled && isInside(entry->info.file, userDirectory);
    });
    if (it == m_entries.end()) {
        if (error)
            *error = tr("Only plugins in your own plugin folder can be removed.");
        return false;
    }
    Entry &entry = **it;
    if (std::find(m_pending.begin(), m_pending.end(), &entry) != m_pending.end()) {
        if (error)
            *error = tr("The plugin is still being loaded: try again in a moment.");
        return false;
    }
    if (entry.info.active)
        deactivate(entry);
    // Its own folder, or only the file when it lies directly in the user's folder.
    const QFileInfo file(entry.info.file);
    const QString folder = file.absolutePath();
    const QString path = QDir(folder).canonicalPath() == QDir(userDirectory).canonicalPath() ? file.absoluteFilePath() : folder;
    m_entries.erase(it); // the library itself stays loaded until w+ ends
    if (!deletePath(path)) {
        QStringList later = m_storage.value(kRemoveAtStart).toStringList();
        if (!later.contains(path))
            later << path;
        m_storage.setValue(kRemoveAtStart, later);
        m_removed << path;
    }
    emit pluginsChanged();
    return true;
}

void PluginManager::removeLeftovers()
{
    const QStringList paths = m_storage.value(kRemoveAtStart).toStringList();
    if (paths.isEmpty())
        return;
    QStringList left;
    for (const QString &path : paths) {
        if (!deletePath(path))
            left << path;
    }
    m_removed = left;
    if (left.isEmpty())
        m_storage.remove(kRemoveAtStart);
    else
        m_storage.setValue(kRemoveAtStart, left);
}

void PluginManager::loadAll(const QStringList &disabledIds, const QStringList &directories, Loading loading)
{
    removeLeftovers();
    const QString bundled = QDir(bundledDirectory()).canonicalPath();
    for (const QString &directory : directories) {
        const QDir dir(directory);
        const bool isBundled = !bundled.isEmpty() && dir.canonicalPath() == bundled;
        const size_t first = m_entries.size();
        for (const QString &fileName : dir.entryList(QDir::Files, QDir::Name))
            addExternal(dir.filePath(fileName), isBundled);
        // One directory per plugin, possibly with the plugin's own DLLs.
        for (const QString &subdirectory : dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
            const QDir sub(dir.filePath(subdirectory));
            for (const QString &fileName : sub.entryList(QDir::Files, QDir::Name))
                addExternal(sub.filePath(fileName), isBundled);
        }
        // Start them in the order their metadata asks for (e.g. formats that others build on first).
        std::stable_sort(m_entries.begin() + static_cast<std::ptrdiff_t>(first), m_entries.end(),
                         [](const auto &a, const auto &b) { return a->order < b->order; });
    }

    if (loading == Loading::InBackground) {
        // The bundled ones first, then the external ones: a new external plugin can take long
        // (the virus scanner checks its DLLs) and must not hold up the others, which start in
        // the order of this list.
        for (const bool bundledOnes : {true, false}) {
            for (const auto &entry : m_entries) {
                if (entry->info.bundled == bundledOnes && entry->loader && entry->info.error.isEmpty()
                    && !disabledIds.contains(entry->info.id)) {
                    entry->info.enabled = true;
                    m_pending.push_back(entry.get());
                }
            }
        }
    }
    if (!m_pending.empty()) {
        m_loadPool = new QThreadPool(this);
        m_loadPool->setMaxThreadCount(std::min<int>(8, static_cast<int>(m_pending.size())));
        for (Entry *entry : m_pending) {
            QPluginLoader *loader = entry->loader.get();
            m_loadPool->start([this, entry, loader, path = entry->info.file, external = !entry->info.bundled] {
                QElapsedTimer clock;
                clock.start();
                void *preloaded = external ? preloadExternal(path) : nullptr;
                if (!external)
                    prescanLibrary(path);
                loader->load(); // errors are reported by instance() in activate()
                releasePreload(preloaded);
                entry->loadFinished = true;
                reportTiming(QStringLiteral("loaded %1").arg(QFileInfo(path).fileName()), clock.elapsed());
                QMetaObject::invokeMethod(this, &PluginManager::startLoaded, Qt::QueuedConnection);
            });
        }
        // The others (external plugins, switched off ones) as usual.
        QStringList later = disabledIds;
        for (const Entry *entry : m_pending)
            later << entry->info.id;
        applyEnabled(later);
        for (Entry *entry : m_pending)
            entry->info.enabled = true; // applyEnabled() saw them as switched off
        return;
    }
    applyEnabled(disabledIds);
}

void PluginManager::startLoaded()
{
    if (m_pending.empty())
        return; // a library that was switched off meanwhile finished loading
    bool changed = false;
    while (!m_pending.empty()) {
        Entry *entry = m_pending.front();
        // Switched off meanwhile, or started by applyEnabled() (which loads it on this thread).
        if (entry->info.enabled && !entry->info.active) {
            if (!entry->loadFinished)
                break; // keeps the order: wait for its own notification
            // A library that failed to load gets its error here (instance() in activate()).
            changed |= activate(*entry) || !entry->info.error.isEmpty();
        }
        m_pending.pop_front();
    }
    if (changed)
        emit pluginsChanged();
    if (m_pending.empty()) {
        diagnostics::log(QStringLiteral("plugins loaded in the background"));
        emit loadingFinished();
    }
}

std::pair<int, int> PluginManager::apiVersionOf(const QString &iid)
{
    static const QString prefix = QStringLiteral("org.wplus.Plugin/");
    if (!iid.startsWith(prefix))
        return {-1, -1};
    const QStringList parts = iid.mid(prefix.size()).split(QLatin1Char('.'));
    bool majorOk = false;
    bool minorOk = false;
    const int major = parts.value(0).toInt(&majorOk);
    const int minor = parts.size() == 2 ? parts[1].toInt(&minorOk) : 0;
    if (!majorOk || (parts.size() == 2 && !minorOk) || parts.size() > 2)
        return {-1, -1};
    return {major, minor};
}

bool PluginManager::isCompatible(const QString &iid)
{
    const auto [major, minor] = apiVersionOf(iid);
    return major == WPLUS_PLUGIN_API_MAJOR && minor >= kMinimumMinor && minor <= WPLUS_PLUGIN_API_MINOR;
}

void PluginManager::addExternal(const QString &path, bool bundled)
{
    if (!QLibrary::isLibrary(path))
        return;
    for (const QString &removed : std::as_const(m_removed)) { // removed, but not yet deleted
        if (path == removed || path.startsWith(removed + QLatin1Char('/')))
            return;
    }
    // metaData() reads the file without loading it, so other libraries next
    // to the plugin (e.g. zlib.dll) are skipped here and never loaded.
    auto loader = std::make_unique<QPluginLoader>(path);
    const QJsonObject meta = loader->metaData();
    const QString iid = meta.value(QStringLiteral("IID")).toString();
    const auto [major, minor] = apiVersionOf(iid);
    if (major < 0) // not a w+ plugin
        return;

    const QJsonObject data = meta.value(QStringLiteral("MetaData")).toObject();
    auto entry = std::make_unique<Entry>();
    entry->info.id = data.value(QStringLiteral("id")).toString();
    entry->info.name = data.value(QStringLiteral("name")).toString(QFileInfo(path).baseName());
    entry->info.description = data.value(QStringLiteral("description")).toString();
    // Translated like the plugin's own tr() texts, without loading the library.
    const QByteArray context = data.value(QStringLiteral("context")).toString().toUtf8();
    if (!context.isEmpty()) {
        entry->info.name = QCoreApplication::translate(context.constData(), entry->info.name.toUtf8().constData());
        if (!entry->info.description.isEmpty())
            entry->info.description =
                QCoreApplication::translate(context.constData(), entry->info.description.toUtf8().constData());
    }
    // Name and description in the UI language from the metadata (1.26): shown also
    // while the plugin is off and its library not loaded.
    const QJsonObject translated =
        data.value(QStringLiteral("translations")).toObject().value(currentLanguage()).toObject();
    if (const QString name = translated.value(QStringLiteral("name")).toString(); !name.isEmpty())
        entry->info.name = name;
    if (const QString text = translated.value(QStringLiteral("description")).toString(); !text.isEmpty())
        entry->info.description = text;
    entry->order = data.value(QStringLiteral("order")).toInt(1000);
    entry->info.apiVersion = QStringLiteral("%1.%2").arg(major).arg(minor);
    entry->iid = iid;
    entry->info.file = path;
    entry->info.bundled = bundled;
    entry->loader = std::move(loader);
    if (!isCompatible(iid)) // listed with the reason, never loaded
        entry->info.error = tr("Built for plugin API %1; this version of w+ loads plugins for %2.%3 to %2.%4.")
                                .arg(entry->info.apiVersion)
                                .arg(WPLUS_PLUGIN_API_MAJOR)
                                .arg(kMinimumMinor)
                                .arg(WPLUS_PLUGIN_API_MINOR);
    else if (entry->info.id.isEmpty())
        entry->info.error = tr("The plugin has no id.");
    else if (std::any_of(m_entries.begin(), m_entries.end(),
                         [&](const auto &other) { return other->info.id == entry->info.id; }))
        entry->info.error = tr("A plugin with this id is already loaded.");
    m_entries.push_back(std::move(entry));
}

void PluginManager::applyEnabled(const QStringList &disabledIds)
{
    bool changed = false;
    for (const auto &entry : m_entries) {
        const bool enabled = entry->info.error.isEmpty() && !disabledIds.contains(entry->info.id);
        if (entry->info.error.isEmpty())
            entry->info.enabled = enabled;
        if (enabled && !entry->info.active)
            changed |= activate(*entry);
        else if (!enabled && entry->info.active) {
            deactivate(*entry);
            changed = true;
        }
    }
    if (changed)
        emit pluginsChanged();
}

bool PluginManager::activate(Entry &entry)
{
    if (!entry.plugin && entry.loader) {
        const DependencySearchPath searchPath(QFileInfo(entry.info.file).absolutePath());
        // Cast with the plugin's own IID: one built for an older minor version answers to that
        // one only, and the interface is the same within a major version.
        QObject *instance = entry.loader->instance();
        entry.plugin = instance ? static_cast<Plugin *>(instance->qt_metacast(entry.iid.toLatin1().constData())) : nullptr;
        if (!entry.plugin) {
            entry.info.error = entry.loader->errorString();
            entry.info.enabled = false;
            return false;
        }
    }
    if (!entry.plugin)
        return false;
    if (!entry.context)
        entry.context = std::make_unique<Context>(this, entry.info.id);
    installTranslation(entry); // before the plugin's first tr()
    entry.context->setName(entry.plugin->name());
    if (LanguageEngine *engine = engineOf(entry))
        engine->setLanguagePacks(languagePacks()); // read with its first load, not again after
    QElapsedTimer clock;
    clock.start();
    entry.plugin->initialize(*entry.context);
    reportTiming(QStringLiteral("started %1").arg(entry.info.id), clock.elapsed());
    entry.info.active = true;
    return true;
}

void PluginManager::deactivate(Entry &entry)
{
    entry.plugin->shutdown();
    entry.context->cleanUp();
    entry.info.active = false;
    if (entry.translator) {
        QCoreApplication::removeTranslator(entry.translator.get());
        entry.translator.reset();
    }
}

void PluginManager::installTranslation(Entry &entry)
{
    const QString language = currentLanguage();
    if (entry.translator)
        return; // English too: a plugin may bring the plural forms of its %n texts

    // The user's own "<plugin id>_<language>.ts/.qm", else in the plugin's resources (its
    // library is loaded now), else in "translations" next to it.
    std::unique_ptr<QTranslator> translator = loadUserTranslation(entry.info.id, language);
    if (!translator) {
        translator = std::make_unique<QTranslator>();
        const QFileInfo file(entry.info.file);
        const bool loaded = translator->load(QStringLiteral(":/i18n/%1_%2.qm").arg(entry.info.id, language))
                            || translator->load(QStringLiteral("%1_%2").arg(file.completeBaseName(), language),
                                                file.absolutePath() + QStringLiteral("/translations"));
        if (!loaded)
            return;
    }
    QCoreApplication::installTranslator(translator.get());
    entry.translator = std::move(translator);
}

LanguageEngine *PluginManager::engineOf(const Entry &entry)
{
    return entry.plugin ? static_cast<LanguageEngine *>(entry.plugin->extension(kLanguageEngineExtension)) : nullptr;
}

QStringList PluginManager::languagePacks() const
{
    QStringList folders;
    for (const auto &entry : m_entries) {
        if (entry->context) // also the plugin being started (its list is emptied when it stops)
            folders += entry->context->languagePacks();
    }
    return folders;
}

void PluginManager::updateLanguagePacks()
{
    const QStringList folders = languagePacks();
    for (const auto &entry : m_entries) {
        if (entry->info.active) {
            if (LanguageEngine *engine = engineOf(*entry))
                engine->setLanguagePacks(folders);
        }
    }
}

LanguageEngine *PluginManager::languageEngine()
{
    for (const auto &entry : m_entries) {
        if (entry->info.active) {
            if (LanguageEngine *engine = engineOf(*entry))
                return engine;
        }
    }
    // Still being loaded in the background: started now, for the plugin that asks.
    for (const auto &entry : m_entries) {
        // Switched on, or still loading in the background (counted as off until it starts).
        const bool wanted = entry->info.enabled || std::find(m_pending.begin(), m_pending.end(), entry.get()) != m_pending.end();
        if (entry->info.id == QLatin1String(kLanguageEnginePlugin) && wanted && !entry->info.active
            && entry->info.error.isEmpty() && activate(*entry)) {
            entry->info.enabled = true;
            QMetaObject::invokeMethod(this, &PluginManager::pluginsChanged, Qt::QueuedConnection);
            return engineOf(*entry);
        }
    }
    return nullptr;
}

std::vector<PluginManager::Info> PluginManager::plugins() const
{
    std::vector<Info> infos;
    for (const auto &entry : m_entries)
        infos.push_back(entry->info);
    return infos;
}

std::vector<PluginManager::PluginCliCommand> PluginManager::cliCommands() const
{
    std::vector<PluginCliCommand> list;
    for (const auto &entry : m_entries) {
        if (!entry->info.active || !entry->context)
            continue;
        for (const CliCommand &command : entry->context->cliCommands())
            list.push_back({entry->info.id, entry->plugin ? entry->plugin->name() : entry->info.id, command});
    }
    return list;
}

std::vector<Plugin *> PluginManager::activePlugins() const
{
    std::vector<Plugin *> plugins;
    for (const auto &entry : m_entries) {
        if (entry->info.active)
            plugins.push_back(entry->plugin);
    }
    return plugins;
}

void PluginManager::setToolsMenu(QMenu *menu)
{
    m_toolsMenu = menu;
    updateToolsMenu();
}

void PluginManager::updateToolsMenu()
{
    if (m_toolsMenu)
        m_toolsMenu->menuAction()->setVisible(!m_toolsMenu->actions().isEmpty());
}

QAction *PluginManager::addMenuAction(QMenu *root, QAction *anchor, const QStringList &path, const QString &text)
{
    // Walk down (and create) the sub-menus of the Plugins (or Tools) menu.
    QMenu *menu = root;
    QAction *before = anchor;
    for (const QString &title : path) {
        QMenu *sub = nullptr;
        for (QAction *action : menu->actions()) {
            if (action->menu() && action->menu()->title() == title)
                sub = action->menu();
        }
        if (!sub) {
            sub = new QMenu(title, menu);
            if (before)
                menu->insertMenu(before, sub);
            else
                menu->addMenu(sub);
        }
        menu = sub;
        before = nullptr;
    }
    auto *action = new QAction(text, menu);
    if (before)
        menu->insertAction(before, action);
    else
        menu->addAction(action);
    return action;
}

QAction *PluginManager::addToolBarAction(const QString &text, const QIcon &icon)
{
    QToolBar *bar = m_services.toolBar;
    if (!bar) // no window (tests): an action nobody shows
        return new QAction(icon, text, m_menu);
    if (!m_toolBarSeparator)
        m_toolBarSeparator = bar->addSeparator();
    auto *action = new QAction(icon, text, bar);
    action->setToolTip(text);
    bar->addAction(action);
    updateToolBarSeparator();
    return action;
}

void PluginManager::updateToolBarSeparator()
{
    if (!m_toolBarSeparator || !m_services.toolBar)
        return;
    const QList<QAction *> actions = m_services.toolBar->actions();
    const qsizetype at = actions.indexOf(m_toolBarSeparator);
    m_toolBarSeparator->setVisible(at >= 0 && at + 1 < actions.size());
}

void PluginManager::removeMenuAction(QAction *action)
{
    const bool onToolBar = m_services.toolBar && action->parent() == m_services.toolBar;
    auto *menu = qobject_cast<QMenu *>(action->parent());
    delete action;
    if (onToolBar)
        updateToolBarSeparator();
    // Remove sub-menus that became empty, up to the Plugins (or Tools) menu itself.
    while (menu && menu != m_menu && menu != m_toolsMenu && menu != m_viewMenu && menu->actions().isEmpty()) {
        auto *parent = qobject_cast<QMenu *>(menu->parent());
        delete menu;
        menu = parent;
    }
    updateToolsMenu();
}

} // namespace wplus
