#pragma once

#include <wplus/PluginApi.h>

#include <QObject>
#include <QString>
#include <QStringList>

#include <deque>
#include <functional>
#include <memory>
#include <vector>

class QAction;
class QMenu;
class QSettings;
class QThreadPool;
class QStatusBar;
class QToolBar;
class QWidget;

namespace wplus {

class DisplayFilterSet;
class FormatRegistry;
class InlineSuggestionProviders;
class ProgressCenter;
class EditorView;

// Finds, loads and hosts plugins: .dll/.so files from the plugin directories.
// The plugins that come with w+ are such libraries too, in bundledDirectory();
// their metadata has an "order" (the order they are started in) and a "context" for
// translating their name and description before they are loaded.
//
// Plugins can be switched on and off at runtime. Switching off calls
// shutdown() and then removes whatever the plugin left behind (menu entries,
// display filters). External libraries stay loaded once they were loaded;
// switching a plugin on again calls initialize() on the same instance.
// Disabled plugins that were never active are only listed (from their
// metadata) and never loaded, so they cost nothing at startup.
//
// Layout of a plugin directory: plugin files directly inside it, or one
// sub-directory per plugin that may also hold the plugin's own DLLs
// (e.g. plugins/gzip/gzip.dll + plugins/gzip/zlib.dll). Libraries that are not
// w+ plugins are ignored without being loaded.
class PluginManager : public QObject
{
    Q_OBJECT

public:
    struct Info
    {
        QString id;
        QString name;
        QString description;
        QString file;
        bool bundled = false; // comes with w+ (from bundledDirectory())
        bool enabled = true;
        bool active = false; // initialized and running
        QString error;
        QString apiVersion;  // "1.21": the plugin API it was built for
    };

    // Plugin API compatibility: plugins of the same major version, from this minor
    // version up to WPLUS_PLUGIN_API_MINOR, are loaded. Raised only when a minor version broke
    // compatibility by mistake and plugins of the versions before cannot be supported.
    static constexpr int kMinimumMinor = 21;
    // The version in a plugin's IID ("org.wplus.Plugin/1.21"): {major, minor}, {-1, -1} if not a w+ plugin.
    static std::pair<int, int> apiVersionOf(const QString &iid);
    static bool isCompatible(const QString &iid);

    PluginManager(QSettings &storage, DisplayFilterSet *filters, FormatRegistry *formats, QMenu *menu,
                  QAction *menuAnchor,
                  std::function<EditorView *()> currentView, QWidget *window, QObject *parent = nullptr);
    ~PluginManager() override; // shuts all active plugins down

    enum class Loading {
        Now,          // loadAll() returns with every enabled plugin started
        InBackground, // the bundled libraries are loaded on worker threads
    };
    // Finds the plugins in `directories` and starts the enabled ones. InBackground keeps
    // start-up fast: a virus scanner may check each new library for seconds when it is first
    // loaded (after installing or updating w+). The bundled plugins then start one by one in
    // their order as soon as they are loaded; pluginsChanged() follows each.
    void loadAll(const QStringList &disabledIds, const QStringList &directories, Loading loading = Loading::Now);
    // True while plugins are still being loaded in the background.
    bool isLoading() const { return !m_pending.empty(); }
    // Starts or stops plugins so that exactly those not in `disabledIds` run.
    void applyEnabled(const QStringList &disabledIds);
    // The bundled plugins and the user's (<data>/plugins).
    static QStringList defaultDirectories(const QString &dataDirectory);
    // Where the user's own plugins go: <data>/plugins.
    static QString userDirectory(const QString &dataDirectory);

    // Installing and removing the user's plugins (Preferences > Plugins).
    struct Package
    {
        QString file;
        QString id;
        QString name;
        QString apiVersion;
        QString error;          // why it cannot be installed
        QStringList companions; // other libraries next to it that are not w+ plugins (its own DLLs)
    };
    // What `file` is, read without loading it.
    static Package inspect(const QString &file);
    // Copies the plugin (with its companions if `withCompanions`) into a folder of its own in
    // `userDirectory` and starts it. False with `error` if it cannot be installed.
    bool install(const Package &package, bool withCompanions, const QString &userDirectory, QString *error = nullptr);
    // Whether the plugin `id` lies in `userDirectory` (only those can be removed).
    bool isRemovable(const QString &id, const QString &userDirectory) const;
    // Stops the plugin, forgets it and deletes its files (its folder when it has one of its own).
    // What cannot be deleted now (Windows keeps a loaded library) goes at the next start.
    bool remove(const QString &id, const QString &userDirectory, QString *error = nullptr);
    // Where the plugins that come with w+ are: <application dir>/plugins, or on Linux after
    // installation <prefix>/lib/wplus/plugins.
    static QString bundledDirectory();

    std::vector<Info> plugins() const;
    std::vector<Plugin *> activePlugins() const;
    // The command line commands of the active plugins (PluginHost::addCliCommand, 1.52).
    struct PluginCliCommand
    {
        QString pluginId;
        QString pluginName;
        CliCommand command;
    };
    std::vector<PluginCliCommand> cliCommands() const;
    // The context menu entries of the active plugins (1.22), in the order they were added.
    const std::vector<ContextMenuProvider *> &contextMenuProviders() const { return m_contextMenuProviders; }
    // Where plugins' progress bars go (PluginHost::beginProgress).
    void setProgressCenter(ProgressCenter *center) { m_progress = center; }
    void setInlineSuggestionProviders(InlineSuggestionProviders *providers) { m_inline = providers; }
    // The Tools menu (PluginHost::addToolAction); it is hidden while it has no entries.
    void setToolsMenu(QMenu *menu);
    // The View menu (PluginHost::addViewAction, 1.51): plugins' panels go before `anchor`.
    void setViewMenu(QMenu *menu, QAction *anchor)
    {
        m_viewMenu = menu;
        m_viewAnchor = anchor;
    }
    // PluginHost::openText (1.31): the window opens a new tab with the text.
    void setTextOpener(std::function<void(const QString &, const QByteArray &, const QString &)> open) { m_openText = std::move(open); }
    // What the window does for plugins (1.40): its toolbar, commands, find and count,
    // the offline mode. Without them (tests) the functions do nothing.
    struct WindowServices
    {
        QToolBar *toolBar = nullptr;
        QStatusBar *statusBar = nullptr; // 1.41
        std::function<std::vector<HostCommand>()> commands;
        std::function<bool(const QString &)> runCommand;
        std::function<void(const QString &, bool, bool)> findText;
        std::function<void(const QString &, bool, bool)> countText;
        std::function<bool()> offline;
        std::function<void(const QString &, int)> statusMessage;
        // 1.42: the secret store, by the full key ("plugins/<id>/<name>").
        std::function<std::optional<QString>(const QString &)> readSecret;
        std::function<bool(const QString &, const QString &)> writeSecret; // empty value: remove
        // 1.43: a comparison with the active document (title, text, start, end).
        std::function<bool(const QString &, const QString &, qint64, qint64)> proposeChange;
        // 1.44: the open documents; a document's text; a proposal for a document (document,
        // title, text, start, end); a proposal's working copy.
        std::function<std::vector<OpenDocument>()> openDocuments;
        std::function<std::optional<QString>(const QString &)> documentText;
        std::function<bool(const QString &, const QString &, const QString &, qint64, qint64)> proposeDocumentChange;
        std::function<std::optional<QString>(const QString &)> proposalText;
        // 1.45: a document's outline (empty path) or a structure query's matches (document, path,
        // maxEntries, done); `done` once, on the GUI thread.
        std::function<void(const QString &, const QString &, int, std::function<void(const StructureAnswer &)>)> documentStructure;
        // 1.46: the API menu's requests, its active environment, a request sent without windows.
        std::function<std::vector<ApiRequestInfo>()> apiRequests;
        std::function<QString()> apiEnvironment;
        std::function<void(const ApiSendRequest &, std::function<void(const ApiSendAnswer &)>)> sendApiRequest;
        // 1.50: opens a file in a tab (path, read-only); false if it was not opened.
        std::function<bool(const QString &, bool)> openFile;
    };
    void setWindowServices(WindowServices services) { m_services = std::move(services); }
    // 1.50: the window tells that the active document changed (another tab, loaded,
    // reloaded, saved); the plugins' listeners run once soon after, however often it is called.
    void activeDocumentChanged();

signals:
    void pluginsChanged();
    void loadingFinished(); // the last plugin loaded in the background was started

private:
    class Context;
    std::function<void(const QString &, const QByteArray &, const QString &)> m_openText;
    struct Entry;

    void addExternal(const QString &path, bool bundled);
    // Deletes what remove() could not (the paths in m_storage), before the plugins are found.
    void removeLeftovers();
    bool activate(Entry &entry);
    void deactivate(Entry &entry);
    void installTranslation(Entry &entry); // the plugin's own .qm for the UI language
    void startLoaded(); // starts the loaded plugins at the front of m_pending
    // Language packs and the language engine (1.39).
    static constexpr const char *kLanguageEnginePlugin = "org.wplus.languages";
    static LanguageEngine *engineOf(const Entry &entry);
    QStringList languagePacks() const; // of the active plugins, in start order
    void updateLanguagePacks();        // tells the engine
    LanguageEngine *languageEngine();  // starts the plugin that has it if needed
    QAction *addMenuAction(QMenu *root, QAction *anchor, const QStringList &path, const QString &text);
    QAction *addToolBarAction(const QString &text, const QIcon &icon);
    void updateToolBarSeparator();
    void updateToolsMenu();
    void removeMenuAction(QAction *action);

    QSettings &m_storage;
    DisplayFilterSet *m_filters;
    FormatRegistry *m_formats;
    ProgressCenter *m_progress = nullptr;
    InlineSuggestionProviders *m_inline = nullptr;
    QMenu *m_menu;
    QAction *m_menuAnchor; // plugin entries go above this action
    QMenu *m_toolsMenu = nullptr;
    QMenu *m_viewMenu = nullptr;
    QAction *m_viewAnchor = nullptr;
    std::function<EditorView *()> m_currentView;
    QWidget *m_window;
    std::vector<std::unique_ptr<Entry>> m_entries;
    std::vector<ContextMenuProvider *> m_contextMenuProviders;
    std::deque<Entry *> m_pending; // being loaded in the background, in start order
    QStringList m_removed;         // removed plugins' files that could not be deleted yet: never loaded
    QThreadPool *m_loadPool = nullptr;
    WindowServices m_services;
    QAction *m_toolBarSeparator = nullptr; // before the plugins' toolbar buttons
    bool m_documentNoticePending = false;  // 1.50: activeDocumentChanged() waits for the event loop
};

} // namespace wplus
