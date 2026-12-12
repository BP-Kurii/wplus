#pragma once

#include "PrintSettings.h"
#include "core/Document.h"
#include "editor/EditorSettings.h"

#include <QMap>
#include <QVariantMap>
#include <QObject>
#include <QSettings>
#include <QString>

#include <memory>
#include <vector>

namespace wplus {

// All user settings of the application.
struct AppSettingsValues
{
    EditorSettings editor;
    // Settings per document type: format id ("text": plain text) -> the settings the
    // type changes, by key (see AppSettings::documentTypeKeys()); everything else is `editor`.
    QMap<QString, QVariantMap> documentTypes;
    int zoomPercent = 100;

    // General
    bool restoreSession = true; // reopen the tabs of the last session
    bool singleInstance = true; // a second start opens its files in the running w+
    // The command line: other programs of this user (scripts, Claude Code) control w+.
    bool remoteControl = true;
    bool remoteMask = true; // passwords and BadWord-hidden words masked in what they read
    bool backupUnsaved = true;  // hot exit: keep unsaved changes without asking; also crash recovery
    int backupLimitMb = 10;     // larger unsaved documents are not backed up; w+ asks instead
    int backupDelaySeconds = 3; // after the last change, unsaved documents and the session are written
    bool rememberMarks = true;  // bookmarks and highlights are kept with the session
    // Notes: new notes go into the user's notes folder (0) or a ".notes.wplus" beside
    // the file (1); the folder (empty: <data>/notes); the author (empty: login (computer)).
    int notesStorage = 0;
    QString notesFolder;
    QString notesAuthor;
    // Markers: the color of Edit > Markers > Mark Selection (the last one chosen).
    QString markerColor = QStringLiteral("#66ffc400");
    int recentFilesCount = 10;  // File > Recent Files; 0: no list
    // The find dialog: the options it opens with. With rememberSearchOptions it starts with the
    // last ones used (as before), otherwise always with these.
    bool rememberSearchOptions = true;
    int searchMode = 0; // SearchQuery::Mode
    bool searchMatchCase = false;
    bool searchWholeWord = false;
    bool searchWrapAround = true;
    enum class SearchSeed { Selection, SelectionOrWord, Nothing };
    SearchSeed searchSeed = SearchSeed::Selection; // the search text when the dialog opens
    int searchHistorySize = 20;
    // Find in Files: folders whose name matches are not searched (';' separated, wildcards),
    // and files above the size (MB, 0: no limit).
    QString searchSkipFolders = QStringLiteral(".git;.svn;.hg;node_modules");
    // What marks a project's top folder (Preferences > Projects): ';' separated,
    // wildcards; empty: the defaults of ProjectMarkers.
    QString projectMarkersStrong;
    QString projectMarkersWeak;
    int searchMaxFileSizeMb = 0;
    // Search > Search on the Internet: %s becomes the text (URL-encoded).
    QString internetSearchUrl = QStringLiteral("https://duckduckgo.com/?q=%s");
    // The hex view's data inspector.
    bool showInspector = true;
    int inspectorByteOrder = 0; // 0 automatic (from the file format), 1 little, 2 big endian
    // File associations: what Preferences > File Associations registers. The
    // registry/files themselves are the truth; these are the choices shown.
    QStringList associationExtensions; // empty: FileAssociations::defaultExtensions()
    int associationContextMenu = 2;    // AssociationOptions::ContextMenu: 0 off, 1 the types, 2 all files
    bool associationOpenWith = true;
    bool associationAllUsers = false;
    // The theme: "system" (light or dark like the system), "light", "dark", "user:<file>".
    QString theme = QStringLiteral("system");
    // Spell checking. No languages chosen: the system's language and English.
    bool spellEnabled = true;
    QStringList spellLanguages;
    bool spellStrings = true;      // text in strings of code
    bool spellComments = true;     // text in comments
    bool spellSkipCapitals = true; // "HTTP", "TODO"
    bool spellGrammar = true;      // simple grammar rules
    QString spellDownloadSource;   // URL pattern with %1; empty: SpellDownloads::defaultSource()
    // Keyboard shortcuts the user changed: command id -> PortableText, "" = none.
    QMap<QString, QString> shortcuts;
    bool associationsOffered = false;  // the first start asked about them
    // Offline mode: w+ never goes to the Internet by itself (no dictionary downloads,
    // no Internet search); API requests still run, they are the user's own.
    bool offline = false;
    bool networkAsked = false; // the first start asked: online or offline
    // JSON Schema: checks and completion for JSON and YAML.
    bool schemaEnabled = true;
    bool schemaCatalog = true;  // assign schemas by file name (catalog)
    bool gitEnabled = true;     // the Git menu in repositories
    bool gitChangeBar = true;   // the change bar against the last commit
    bool gitBlame = true;       // who changed a line, over its number
    QString gitIssueUrl;        // issue keys like ABC-123 -> this address with %1
    bool gitProtect = true;     // no git where a repository's own configuration would start programs
    QStringList schemaMappings; // "pattern\tschema" (a path or URL)
    QStringList schemaHosts;    // servers schemas named by documents are downloaded from without asking
    // Log files: "file pattern\tregular expression" for where an entry starts; files
    // without a rule: automatic (time stamps, else indented lines and stack traces).
    QStringList logEntryRules;
    // Log statistics: the user's regular expressions for further variable parts.
    QStringList logVariableParts;
    // The color picker: the bar's channel ("h", "s", "v", "r", "g", "b"), alpha shown,
    // the colors chosen last (#AARRGGBB, newest first).
    QString colorChannel = QStringLiteral("h");
    bool colorAlpha = true;
    QStringList colorRecent;
    PrintSettings print;               // Preferences > Print
    QString language; // "" = system language, otherwise a code from availableLanguages()
    Document::LineEnding newDocumentLineEnding = Document::platformLineEnding();
    TextEncoding newDocumentEncoding;   // UTF-8 without BOM
    bool detectEncoding = true;         // of opened files; otherwise UTF-8 unless there is a BOM
    bool autoReload = false; // reload files changed by other programs without asking (if unmodified in w+)
    bool openBinaryInHex = true;    // files with NUL bytes open in the hex view
    bool openPicturesInGraphic = true; // pictures and videos open in the graphic view
    QString imageCompareMode = QStringLiteral("layers"); // "layers" or "parallel"
    // How pictures are shown (keys graphic/...): ImageOptions in src/imageview/ImageService.h.
    QString imageSmoothing = QStringLiteral("auto");   // "auto" or "smooth"
    bool imagePixelExact = false;                      // hard pixels at every zoom (image toolbar), overrides imageSmoothing
    bool imageEnhancedUpscaling = true;                // auto above 100 %: sharp-edged upscaling, else hard pixels
    QString imageReduction = QStringLiteral("fast");   // below 100 %: "fast", "blended" or "sharp"
    QString imageMinimap = QStringLiteral("zoomed");   // "off", "zoomed" (while the picture is larger than the view) or "always"
    QString imageMinimapCorner = QStringLiteral("topRight"); // topLeft, topRight, bottomLeft, bottomRight
    int imageMinimapSize = 200;
    bool imageCheckerboard = true;                     // behind transparent pixels, else white
    QString imageMarkerStyle = QStringLiteral("crosshair"); // crosshair, cross, circle, dot
    bool imageNumberedMarkers = true;
    bool imageMarkerColors = false;                    // each marker in its own color
    bool imageDoubleClickFits = true;
    bool imageHardwareDecoding = false;
    bool autoTemplates = true;      // 010 templates of <data>/structs applied by File Mask / ID Bytes
    bool readOnlyLargeFiles = true; // open files above readOnlyLimitMb write-protected
    // Clipboard history: how many entries (only copies made in w+ are recorded).
    int clipboardHistorySize = 30;
    int readOnlyLimitMb = 256;
    // Toolbar
    bool showToolbar = true;
    int toolbarIconSize = 16;
    // Appearance
    QString iconTheme = QStringLiteral("fugue");
    // API menu: where secret variables are kept: "keychain", "vault", "session";
    // "" = the default of the platform (the Windows Credential Manager, else the vault).
    QString apiSecretStorage;
    // Plugins (ids) that are switched off; applied immediately
    QStringList disabledPlugins;

    bool operator==(const AppSettingsValues &) const = default;
};

// The single source of truth for settings. The preferences dialog and the
// quick toggles in the View menu both change values here; the main window
// listens to changed() and applies them. Values are persisted immediately.
class AppSettings : public QObject
{
    Q_OBJECT

public:
    using Values = AppSettingsValues;

    // Uses `storage`, or the application's default QSettings if none is given.
    explicit AppSettings(std::unique_ptr<QSettings> storage = {}, QObject *parent = nullptr);
    ~AppSettings() override;

    const Values &values() const { return m_values; }
    void setValues(const Values &values); // emits changed() if anything differs

    // For state that is not a user setting, e.g. the window geometry.
    QSettings &storage() { return *m_storage; }
    // Where w+ keeps data such as the session: next to an INI settings file
    // (tests, portable use), otherwise the user's application data folder.
    QString dataDirectory() const;
    // The folder of w+'s data for settings stored in `storage`: next to an INI file (portable
    // mode, tests), else the user's application data folder.
    static QString dataDirectoryFor(const QSettings &storage);
    // Portable mode: a folder "data" next to the program holds the settings and all data.
    // Its settings file, or empty when w+ is not portable.
    static QString portableSettingsFile();

    // The administrator's defaults: wplus-defaults.ini next to the program (on Linux
    // also /etc/wplus/wplus-defaults.ini). "[network] offline=true" sets the mode, so the first
    // start does not ask; "locked=true" keeps it: the user cannot change it. The first file
    // that exists, or empty.
    static QString adminDefaultsFile();
    static void setAdminDefaultsFile(const QString &path); // tests; empty: the places above
    // The administrator fixed the network mode; `offline` keeps that value.
    bool isNetworkLocked() const { return m_networkLocked; }
    // --offline: offline for this session only. The stored choice stays as it was,
    // unless the user switches offline off in the preferences.
    void setOfflineForSession();
    bool isOfflineForSession() const { return m_offlineForSession; }

    // Settings per document type. The keys a type can change, in the order the
    // preferences show them: wrapMode ("off", "window", "page"), tabWidth, tabInserts ("tab",
    // "document", "spaces"), pageWidthColumns, autoFormat, autoSign, autoCompletion, showWhitespace.
    static const QStringList &documentTypeKeys();
    // The editor settings for documents of `formatId`: the general ones with the type's changes.
    static EditorSettings editorSettingsFor(const Values &values, const QString &formatId);
    // The key of a quick toggle's setting, or empty if a document type cannot change it.
    static QString documentTypeKeyOf(bool EditorSettings::*member);
    static QString wrapModeKey(WrapMode mode);
    // The editor behavior switches: settings key (edit/<key>, also a document type key)
    // and member, in the order the preferences show them.
    struct BehaviorSwitch
    {
        const char *key;
        bool EditorSettings::*member;
    };
    static const std::vector<BehaviorSwitch> &behaviorSwitches();
    static WrapMode wrapModeFromKey(const QString &key);

    static constexpr int kMinBackupLimitMb = 1;
    static constexpr int kMaxBackupLimitMb = 1024;
    static constexpr int kMinReadOnlyLimitMb = 1;
    static constexpr int kMaxReadOnlyLimitMb = 1024 * 1024;
    static constexpr int kMaxLargeFileLimitMb = 256; // DocumentStructure::kAnalyzedSizeCeiling
    static constexpr int kMinTabWidth = 1;
    static constexpr int kMaxTabWidth = 16;
    static constexpr int kMinPageWidth = 20;
    static constexpr int kMaxPageWidth = 400;
    static constexpr int kMinMinimapWidth = 40;
    static constexpr int kMaxMinimapWidth = 300;

    // The settings as stored keys and values ("editor/tabWidth" -> 4), and back: the same keys,
    // checks and limits as the settings file (the command line and profiles). fromMap
    // changes `base` by `changes` (keys removed: their defaults); values out of range are
    // corrected like in the settings file.
    QVariantMap toMap(const Values &values) const;
    Values fromMap(const Values &base, const QVariantMap &changes, const QStringList &removed = {}) const;

signals:
    void changed();

private:
    struct NetworkLock
    {
        bool locked = false;
        bool offline = false;
    };
    void load();
    void save() const;
    Values readFrom(QSettings &s, NetworkLock *lock) const;
    void writeTo(QSettings &s, const Values &values, bool storage) const;

    std::unique_ptr<QSettings> m_storage;
    Values m_values;
    bool m_networkLocked = false;
    bool m_offlineForSession = false;
    bool m_storedOffline = false;
    bool m_lockedOffline = false;
};

} // namespace wplus
