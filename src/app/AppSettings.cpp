#include "AppSettings.h"

#include "Translations.h"
#include "editor/EditorView.h"

#include <QFileInfo>
#include <QCoreApplication>
#include <QSettings>
#include <QStandardPaths>

#include <QTemporaryDir>

#include <algorithm>

namespace wplus {

namespace {

QString wrapModeKeyOf(WrapMode mode)
{
    switch (mode) {
    case WrapMode::Off:
        return QStringLiteral("off");
    case WrapMode::WindowWidth:
        return QStringLiteral("window");
    case WrapMode::PageWidth:
        return QStringLiteral("page");
    }
    return QStringLiteral("off");
}

WrapMode wrapModeOf(const QString &key)
{
    if (key == QLatin1String("window"))
        return WrapMode::WindowWidth;
    if (key == QLatin1String("page"))
        return WrapMode::PageWidth;
    return WrapMode::Off;
}

} // namespace

AppSettings::AppSettings(std::unique_ptr<QSettings> storage, QObject *parent)
    : QObject(parent)
    , m_storage(storage ? std::move(storage) : std::make_unique<QSettings>())
{
    load();
}

AppSettings::~AppSettings() = default;

void AppSettings::setValues(const Values &values)
{
    Values wanted = values;
    if (m_networkLocked) { // the administrator's choice stays
        wanted.offline = m_lockedOffline;
        wanted.networkAsked = true;
    }
    if (m_offlineForSession && !wanted.offline)
        m_offlineForSession = false; // switched off by the user: that is stored
    if (wanted == m_values)
        return;
    m_values = wanted;
    save();
    emit changed();
}

namespace {

// A settings file nobody else sees: the settings written to and read from it (toMap/fromMap).
struct ScratchSettings
{
    QTemporaryDir dir;
    QSettings settings{dir.filePath(QStringLiteral("scratch.ini")), QSettings::IniFormat};
};

} // namespace

QVariantMap AppSettings::toMap(const Values &values) const
{
    ScratchSettings scratch;
    writeTo(scratch.settings, values, false);
    QVariantMap map;
    for (const QString &key : scratch.settings.allKeys())
        map.insert(key, scratch.settings.value(key)); // from the cache: the types as written
    return map;
}

AppSettings::Values AppSettings::fromMap(const Values &base, const QVariantMap &changes, const QStringList &removed) const
{
    ScratchSettings scratch;
    writeTo(scratch.settings, base, false);
    for (const QString &key : removed)
        scratch.settings.remove(key);
    for (auto change = changes.cbegin(); change != changes.cend(); ++change)
        scratch.settings.setValue(change.key(), change.value());
    return readFrom(scratch.settings, nullptr);
}

QString AppSettings::dataDirectory() const
{
    return dataDirectoryFor(*m_storage);
}

QString AppSettings::dataDirectoryFor(const QSettings &storage)
{
    if (storage.format() == QSettings::IniFormat)
        return QFileInfo(storage.fileName()).absolutePath();
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
}

const std::vector<AppSettings::BehaviorSwitch> &AppSettings::behaviorSwitches()
{
    static const std::vector<BehaviorSwitch> switches{
        {"closeBrackets", &EditorSettings::closeBrackets},
        {"closeQuotes", &EditorSettings::closeQuotes},
        {"closeTags", &EditorSettings::closeTags},
        {"typeOverClosing", &EditorSettings::typeOverClosing},
        {"enterLeavesValue", &EditorSettings::enterLeavesValue},
        {"addCommas", &EditorSettings::addCommas},
        {"enterOpensBlock", &EditorSettings::enterOpensBlock},
        {"spaceAfterSeparators", &EditorSettings::spaceAfterSeparators},
        {"backspaceRemovesPairs", &EditorSettings::backspaceRemovesPairs},
        {"smartHome", &EditorSettings::smartHome},
    };
    return switches;
}

const QStringList &AppSettings::documentTypeKeys()
{
    static const QStringList keys = [] {
        QStringList out{QStringLiteral("wrapMode"),   QStringLiteral("tabWidth"),
                        QStringLiteral("tabInserts"), QStringLiteral("pageWidthColumns"),
                        QStringLiteral("autoFormat"), QStringLiteral("autoSign"),
                        QStringLiteral("autoCompletion"), QStringLiteral("showWhitespace")};
        for (const BehaviorSwitch &behavior : behaviorSwitches())
            out << QString::fromLatin1(behavior.key);
        return out;
    }();
    return keys;
}

QString AppSettings::wrapModeKey(WrapMode mode)
{
    return wrapModeKeyOf(mode);
}

WrapMode AppSettings::wrapModeFromKey(const QString &key)
{
    return wrapModeOf(key);
}

QString AppSettings::documentTypeKeyOf(bool EditorSettings::*member)
{
    if (member == &EditorSettings::autoFormat)
        return QStringLiteral("autoFormat");
    if (member == &EditorSettings::autoSign)
        return QStringLiteral("autoSign");
    if (member == &EditorSettings::autoCompletion)
        return QStringLiteral("autoCompletion");
    if (member == &EditorSettings::showWhitespace)
        return QStringLiteral("showWhitespace");
    for (const BehaviorSwitch &behavior : behaviorSwitches())
        if (member == behavior.member)
            return QString::fromLatin1(behavior.key);
    return {};
}

EditorSettings AppSettings::editorSettingsFor(const Values &values, const QString &formatId)
{
    EditorSettings e = values.editor;
    const QVariantMap changes = values.documentTypes.value(formatId);
    if (changes.isEmpty())
        return e;
    const auto has = [&](const char *key) { return changes.contains(QLatin1String(key)); };
    const auto get = [&](const char *key) { return changes.value(QLatin1String(key)); };
    if (has("wrapMode"))
        e.wrapMode = wrapModeOf(get("wrapMode").toString());
    if (has("tabWidth"))
        e.tabWidth = std::clamp(get("tabWidth").toInt(), kMinTabWidth, kMaxTabWidth);
    if (has("tabInserts")) {
        const QString tab = get("tabInserts").toString();
        e.tabInserts = tab == QLatin1String("document") ? TabInserts::Document
                       : tab == QLatin1String("spaces")   ? TabInserts::Spaces
                                                          : TabInserts::Tab;
    }
    if (has("pageWidthColumns"))
        e.pageWidthColumns = std::clamp(get("pageWidthColumns").toInt(), kMinPageWidth, kMaxPageWidth);
    if (has("autoFormat"))
        e.autoFormat = get("autoFormat").toBool();
    if (has("autoSign"))
        e.autoSign = get("autoSign").toBool();
    if (has("autoCompletion"))
        e.autoCompletion = get("autoCompletion").toBool();
    if (has("showWhitespace"))
        e.showWhitespace = get("showWhitespace").toBool();
    for (const BehaviorSwitch &behavior : behaviorSwitches())
        if (has(behavior.key))
            e.*behavior.member = get(behavior.key).toBool();
    return e;
}

namespace {

QString &adminDefaultsOverride()
{
    static QString path;
    return path;
}

} // namespace

QString AppSettings::adminDefaultsFile()
{
    QStringList candidates;
    if (!adminDefaultsOverride().isEmpty())
        candidates << adminDefaultsOverride();
    else {
        candidates << QCoreApplication::applicationDirPath() + QStringLiteral("/wplus-defaults.ini");
#if defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)
        candidates << QStringLiteral("/etc/wplus/wplus-defaults.ini");
#endif
    }
    for (const QString &candidate : candidates) {
        if (QFileInfo(candidate).isFile())
            return candidate;
    }
    return {};
}

void AppSettings::setAdminDefaultsFile(const QString &path)
{
    adminDefaultsOverride() = path;
}

void AppSettings::setOfflineForSession()
{
    if (m_values.offline)
        return;
    m_storedOffline = m_values.offline;
    m_offlineForSession = true;
    m_values.offline = true;
    emit changed();
}

QString AppSettings::portableSettingsFile()
{
    const QString folder = QCoreApplication::applicationDirPath() + QStringLiteral("/data");
    return QFileInfo(folder).isDir() ? folder + QStringLiteral("/settings.ini") : QString();
}

void AppSettings::load()
{
    NetworkLock lock;
    m_values = readFrom(*m_storage, &lock);
    m_networkLocked = lock.locked;
    m_lockedOffline = lock.offline;
}

AppSettings::Values AppSettings::readFrom(QSettings &s, NetworkLock *lock) const
{
    const Values defaults;
    Values v;
    EditorSettings &e = v.editor;
    const EditorSettings &d = defaults.editor;

    e.fontFamily = s.value(QStringLiteral("editor/fontFamily"), d.fontFamily).toString();
    e.fontPointSize = std::clamp(s.value(QStringLiteral("editor/fontPointSize"), d.fontPointSize).toDouble(), 4.0, 72.0);
    e.tabWidth = std::clamp(s.value(QStringLiteral("editor/tabWidth"), d.tabWidth).toInt(), kMinTabWidth, kMaxTabWidth);

    e.showLineNumbers = s.value(QStringLiteral("view/showLineNumbers"), d.showLineNumbers).toBool();
    e.showChangeBar = s.value(QStringLiteral("view/showChangeBar"), d.showChangeBar).toBool();
    e.readingLineNumbers = s.value(QStringLiteral("view/readingLineNumbers"), d.readingLineNumbers).toBool();
    e.showPageGuide = s.value(QStringLiteral("view/showPageGuide"), d.showPageGuide).toBool();
    e.pageWidthColumns = std::clamp(s.value(QStringLiteral("view/pageWidthColumns"), d.pageWidthColumns).toInt(),
                                    kMinPageWidth, kMaxPageWidth);
    e.highlightCurrentLine = s.value(QStringLiteral("view/highlightCurrentLine"), d.highlightCurrentLine).toBool();
    e.colorPreview = s.value(QStringLiteral("view/colorPreview"), d.colorPreview).toBool();
    e.gutterColors = s.value(QStringLiteral("view/gutterColors"), d.gutterColors).toBool();
    e.highlightOccurrences = s.value(QStringLiteral("view/highlightOccurrences"), d.highlightOccurrences).toBool();
    e.wrapMode = wrapModeOf(s.value(QStringLiteral("view/wrapMode"), wrapModeKeyOf(d.wrapMode)).toString());
    // Document types: documentTypes/<format id>/<key>.
    s.beginGroup(QStringLiteral("documentTypes"));
    for (const QString &id : s.childGroups()) {
        s.beginGroup(id);
        QVariantMap changes;
        for (const QString &key : documentTypeKeys()) {
            if (s.contains(key))
                changes.insert(key, s.value(key));
        }
        if (!changes.isEmpty())
            v.documentTypes.insert(id, changes);
        s.endGroup();
    }
    s.endGroup();
    e.showWrapMarkers = s.value(QStringLiteral("view/showWrapMarkers"), d.showWrapMarkers).toBool();
    e.autoFormat = s.value(QStringLiteral("view/autoFormat"), d.autoFormat).toBool();
    e.autoSign = s.value(QStringLiteral("edit/autoSign"), d.autoSign).toBool();
    for (const BehaviorSwitch &behavior : behaviorSwitches())
        e.*behavior.member = s.value(QStringLiteral("edit/") + QLatin1String(behavior.key), d.*behavior.member).toBool();
    {
        const QString tab = s.value(QStringLiteral("edit/tabInserts")).toString();
        e.tabInserts = tab == QLatin1String("document") ? TabInserts::Document
                       : tab == QLatin1String("spaces")   ? TabInserts::Spaces
                                                          : TabInserts::Tab;
    }
    e.autoCompletion = s.value(QStringLiteral("edit/autoCompletion"), d.autoCompletion).toBool();
    e.ghostText = s.value(QStringLiteral("edit/ghostText"), d.ghostText).toBool();
    e.highlightBlock = s.value(QStringLiteral("view/highlightBlock"), d.highlightBlock).toBool();
    e.clickableLinks = s.value(QStringLiteral("edit/clickableLinks"), d.clickableLinks).toBool();
    e.linkUrls = s.value(QStringLiteral("edit/linkUrls"), d.linkUrls).toBool();
    e.caretBlinking = s.value(QStringLiteral("view/caretBlinking"), d.caretBlinking).toBool();
    e.caretWidth = std::clamp(s.value(QStringLiteral("view/caretWidth"), d.caretWidth).toInt(), 1, 4);
    e.showHints = s.value(QStringLiteral("view/showHints"), d.showHints).toBool();
    e.showInlayHints = s.value(QStringLiteral("view/showInlayHints"), d.showInlayHints).toBool();
    e.inlayHintsAllLines = s.value(QStringLiteral("view/inlayHintsAllLines"), d.inlayHintsAllLines).toBool();
    e.showWhitespace = s.value(QStringLiteral("view/showWhitespace"), d.showWhitespace).toBool();
    e.showLineEndings = s.value(QStringLiteral("view/showLineEndings"), d.showLineEndings).toBool();
    e.showControlCharacters = s.value(QStringLiteral("view/showControlCharacters"), d.showControlCharacters).toBool();
    e.showMinimap = s.value(QStringLiteral("view/showMinimap"), d.showMinimap).toBool();
    e.showNotes = s.value(QStringLiteral("view/showNotes"), d.showNotes).toBool();
    e.notesWidth = std::clamp(s.value(QStringLiteral("view/notesWidth"), d.notesWidth).toInt(), 120, 600);
    e.minimapWidth = std::clamp(s.value(QStringLiteral("view/minimapWidth"), d.minimapWidth).toInt(),
                                kMinMinimapWidth, kMaxMinimapWidth);
    {
        HexSettings &h = e.hex;
        const HexSettings hd;
        const QString mode = s.value(QStringLiteral("hex/rowMode")).toString();
        h.rowMode = mode == QLatin1String("page")    ? HexRowMode::PageWidth
                    : mode == QLatin1String("fixed") ? HexRowMode::Fixed
                                                     : hd.rowMode;
        h.fixedBytesPerRow = std::clamp(s.value(QStringLiteral("hex/bytesPerRow"), hd.fixedBytesPerRow).toInt(), 1, 1024);
        h.groupSize = s.value(QStringLiteral("hex/groupSize"), hd.groupSize).toInt();
        if (h.groupSize != 1 && h.groupSize != 2 && h.groupSize != 4 && h.groupSize != 8)
            h.groupSize = hd.groupSize;
        h.uppercase = s.value(QStringLiteral("hex/uppercase"), hd.uppercase).toBool();
        h.decimalOffsets = s.value(QStringLiteral("hex/decimalOffsets"), hd.decimalOffsets).toBool();
        h.showText = s.value(QStringLiteral("hex/showText"), hd.showText).toBool();
        h.startInOverwrite = s.value(QStringLiteral("hex/startInOverwrite"), hd.startInOverwrite).toBool();
        h.showEntropy = s.value(QStringLiteral("hex/showEntropy"), hd.showEntropy).toBool();
        h.textCharset = s.value(QStringLiteral("hex/textCharset"), hd.textCharset).toString();
        h.ownFont = s.value(QStringLiteral("hex/ownFont"), hd.ownFont).toBool();
        h.fontFamily = s.value(QStringLiteral("hex/fontFamily"), hd.fontFamily).toString();
        h.fontPointSize = std::clamp(s.value(QStringLiteral("hex/fontPointSize"), hd.fontPointSize).toDouble(), 4.0, 72.0);
    }
    v.openBinaryInHex = s.value(QStringLiteral("hex/openBinary"), defaults.openBinaryInHex).toBool();
    v.openPicturesInGraphic = s.value(QStringLiteral("graphic/openPictures"), defaults.openPicturesInGraphic).toBool();
    v.imageCompareMode = s.value(QStringLiteral("graphic/compareMode"), defaults.imageCompareMode).toString();
    if (v.imageCompareMode != QLatin1String("parallel"))
        v.imageCompareMode = QStringLiteral("layers");
    // A value out of `allowed` is the default (the first).
    const auto choice = [&s](const char *key, const QStringList &allowed) {
        const QString value = s.value(QLatin1String(key), allowed.first()).toString();
        return allowed.contains(value) ? value : allowed.first();
    };
    v.imageSmoothing = choice("graphic/smoothing", {QStringLiteral("auto"), QStringLiteral("smooth")});
    v.imagePixelExact = s.value(QStringLiteral("graphic/pixelExact"), defaults.imagePixelExact).toBool();
    v.imageEnhancedUpscaling = s.value(QStringLiteral("graphic/enhancedUpscaling"), defaults.imageEnhancedUpscaling).toBool();
    v.imageReduction = choice("graphic/reduction", {QStringLiteral("fast"), QStringLiteral("blended"), QStringLiteral("sharp")});
    v.imageMinimap = choice("graphic/minimap", {QStringLiteral("zoomed"), QStringLiteral("always"), QStringLiteral("off")});
    v.imageMinimapCorner = choice("graphic/minimapCorner", {QStringLiteral("topRight"), QStringLiteral("topLeft"),
                                                            QStringLiteral("bottomLeft"), QStringLiteral("bottomRight")});
    v.imageMinimapSize = std::clamp(s.value(QStringLiteral("graphic/minimapSize"), defaults.imageMinimapSize).toInt(), 60, 600);
    v.imageCheckerboard = s.value(QStringLiteral("graphic/checkerboard"), defaults.imageCheckerboard).toBool();
    v.imageMarkerStyle = choice("graphic/markerStyle", {QStringLiteral("crosshair"), QStringLiteral("cross"),
                                                        QStringLiteral("circle"), QStringLiteral("dot")});
    v.imageNumberedMarkers = s.value(QStringLiteral("graphic/numberedMarkers"), defaults.imageNumberedMarkers).toBool();
    v.imageMarkerColors = s.value(QStringLiteral("graphic/markerColors"), defaults.imageMarkerColors).toBool();
    v.imageDoubleClickFits = s.value(QStringLiteral("graphic/doubleClickFits"), defaults.imageDoubleClickFits).toBool();
    v.imageHardwareDecoding = s.value(QStringLiteral("graphic/hardwareDecoding"), defaults.imageHardwareDecoding).toBool();
    v.autoTemplates = s.value(QStringLiteral("hex/autoTemplates"), defaults.autoTemplates).toBool();
    e.binarySections = s.value(QStringLiteral("hex/binarySections"), d.binarySections).toBool();
    // Large-file mode.
    e.largeFile.limitBytes = qint64(std::clamp(s.value(QStringLiteral("performance/largeFileMb"),
                                                       int(d.largeFile.limitBytes / (1024 * 1024))).toInt(),
                                               0, kMaxLargeFileLimitMb))
                             * 1024 * 1024;
    e.largeFile.noStructure = s.value(QStringLiteral("performance/noStructure"), d.largeFile.noStructure).toBool();
    e.largeFile.noSpelling = s.value(QStringLiteral("performance/noSpelling"), d.largeFile.noSpelling).toBool();
    e.largeFile.noMinimapText = s.value(QStringLiteral("performance/noMinimapText"), d.largeFile.noMinimapText).toBool();
    e.largeFile.noOccurrences = s.value(QStringLiteral("performance/noOccurrences"), d.largeFile.noOccurrences).toBool();
    v.zoomPercent = std::clamp(s.value(QStringLiteral("view/zoom"), defaults.zoomPercent).toInt(),
                               EditorView::kMinZoom, EditorView::kMaxZoom);

    v.restoreSession = s.value(QStringLiteral("General/restoreSession"), defaults.restoreSession).toBool();
    v.singleInstance = s.value(QStringLiteral("General/singleInstance"), defaults.singleInstance).toBool();
    v.remoteControl = s.value(QStringLiteral("remote/enabled"), defaults.remoteControl).toBool();
    v.remoteMask = s.value(QStringLiteral("remote/mask"), defaults.remoteMask).toBool();
    v.backupDelaySeconds = std::clamp(s.value(QStringLiteral("General/backupDelaySeconds"), defaults.backupDelaySeconds).toInt(), 1, 600);
    v.rememberMarks = s.value(QStringLiteral("General/rememberMarks"), defaults.rememberMarks).toBool();
    v.notesStorage = std::clamp(s.value(QStringLiteral("notes/storage"), defaults.notesStorage).toInt(), 0, 1);
    v.notesFolder = s.value(QStringLiteral("notes/folder"), defaults.notesFolder).toString();
    v.notesAuthor = s.value(QStringLiteral("notes/author"), defaults.notesAuthor).toString();
    v.markerColor = s.value(QStringLiteral("notes/markerColor"), defaults.markerColor).toString();
    v.recentFilesCount = std::clamp(s.value(QStringLiteral("General/recentFilesCount"), defaults.recentFilesCount).toInt(), 0, 50);
    v.rememberSearchOptions = s.value(QStringLiteral("searchDefaults/remember"), defaults.rememberSearchOptions).toBool();
    v.searchMode = std::clamp(s.value(QStringLiteral("searchDefaults/mode"), defaults.searchMode).toInt(), 0, 3);
    v.searchMatchCase = s.value(QStringLiteral("searchDefaults/matchCase"), defaults.searchMatchCase).toBool();
    v.searchWholeWord = s.value(QStringLiteral("searchDefaults/wholeWord"), defaults.searchWholeWord).toBool();
    v.searchWrapAround = s.value(QStringLiteral("searchDefaults/wrapAround"), defaults.searchWrapAround).toBool();
    {
        const QString seed = s.value(QStringLiteral("searchDefaults/seed")).toString();
        v.searchSeed = seed == QLatin1String("word")      ? AppSettingsValues::SearchSeed::SelectionOrWord
                       : seed == QLatin1String("nothing") ? AppSettingsValues::SearchSeed::Nothing
                                                          : AppSettingsValues::SearchSeed::Selection;
    }
    v.searchHistorySize = std::clamp(s.value(QStringLiteral("searchDefaults/historySize"), defaults.searchHistorySize).toInt(), 1, 100);
    v.searchSkipFolders = s.value(QStringLiteral("searchDefaults/skipFolders"), defaults.searchSkipFolders).toString();
    v.projectMarkersStrong = s.value(QStringLiteral("projects/strongMarkers")).toString();
    v.projectMarkersWeak = s.value(QStringLiteral("projects/weakMarkers")).toString();
    v.internetSearchUrl = s.value(QStringLiteral("searchDefaults/internetUrl"), defaults.internetSearchUrl).toString();
    if (!v.internetSearchUrl.contains(QStringLiteral("%s")))
        v.internetSearchUrl = defaults.internetSearchUrl;
    v.searchMaxFileSizeMb = std::clamp(s.value(QStringLiteral("searchDefaults/maxFileSizeMb"), defaults.searchMaxFileSizeMb).toInt(), 0, 1024 * 1024);
    v.showInspector = s.value(QStringLiteral("hex/showInspector"), defaults.showInspector).toBool();
    v.inspectorByteOrder = std::clamp(s.value(QStringLiteral("hex/inspectorByteOrder"), defaults.inspectorByteOrder).toInt(), 0, 2);
    v.associationExtensions = s.value(QStringLiteral("associations/extensions")).toStringList();
    v.associationContextMenu = std::clamp(s.value(QStringLiteral("associations/contextMenu"), defaults.associationContextMenu).toInt(), 0, 2);
    v.associationOpenWith = s.value(QStringLiteral("associations/openWith"), defaults.associationOpenWith).toBool();
    v.associationAllUsers = s.value(QStringLiteral("associations/allUsers"), defaults.associationAllUsers).toBool();
    v.theme = s.value(QStringLiteral("appearance/theme"), defaults.theme).toString();
    v.spellEnabled = s.value(QStringLiteral("spelling/enabled"), defaults.spellEnabled).toBool();
    v.spellLanguages = s.value(QStringLiteral("spelling/languages")).toStringList();
    v.spellStrings = s.value(QStringLiteral("spelling/strings"), defaults.spellStrings).toBool();
    v.spellComments = s.value(QStringLiteral("spelling/comments"), defaults.spellComments).toBool();
    v.spellSkipCapitals = s.value(QStringLiteral("spelling/skipCapitals"), defaults.spellSkipCapitals).toBool();
    v.spellDownloadSource = s.value(QStringLiteral("spelling/downloadSource")).toString();
    v.spellGrammar = s.value(QStringLiteral("spelling/grammar"), defaults.spellGrammar).toBool();
    // One "id<Tab>shortcut" per command: ids hold ':' and '.', which QSettings keys would not keep.
    for (const QString &entry : s.value(QStringLiteral("shortcuts/custom")).toStringList()) {
        if (const qsizetype tab = entry.indexOf(QLatin1Char('\t')); tab > 0)
            v.shortcuts.insert(entry.left(tab), entry.mid(tab + 1));
    }
    v.associationsOffered = s.value(QStringLiteral("associations/offered"), defaults.associationsOffered).toBool();
    {
        // Network mode: the administrator's file gives the default or fixes it.
        bool adminSet = false;
        bool adminOffline = defaults.offline;
        bool networkLocked = false;
        if (const QString file = adminDefaultsFile(); !file.isEmpty()) {
            const QSettings admin(file, QSettings::IniFormat);
            if (admin.contains(QStringLiteral("network/offline"))) {
                adminSet = true;
                adminOffline = admin.value(QStringLiteral("network/offline")).toBool();
                networkLocked = admin.value(QStringLiteral("network/locked"), false).toBool();
            }
        }
        if (lock)
            *lock = {networkLocked, adminOffline};
        v.offline = networkLocked ? adminOffline : s.value(QStringLiteral("network/offline"), adminOffline).toBool();
        v.networkAsked = networkLocked || s.value(QStringLiteral("network/asked"), adminSet).toBool();
    }
    v.schemaEnabled = s.value(QStringLiteral("schema/enabled"), defaults.schemaEnabled).toBool();
    v.schemaCatalog = s.value(QStringLiteral("schema/catalog"), defaults.schemaCatalog).toBool();
    v.gitEnabled = s.value(QStringLiteral("git/enabled"), defaults.gitEnabled).toBool();
    v.gitChangeBar = s.value(QStringLiteral("git/changeBar"), defaults.gitChangeBar).toBool();
    v.gitBlame = s.value(QStringLiteral("git/blame"), defaults.gitBlame).toBool();
    v.gitIssueUrl = s.value(QStringLiteral("git/issueUrl"), defaults.gitIssueUrl).toString();
    v.gitProtect = s.value(QStringLiteral("git/protect"), defaults.gitProtect).toBool();
    v.schemaMappings = s.value(QStringLiteral("schema/mappings")).toStringList();
    v.schemaHosts = s.value(QStringLiteral("schema/hosts")).toStringList();
    v.logEntryRules = s.value(QStringLiteral("log/entryRules")).toStringList();
    v.logVariableParts = s.value(QStringLiteral("log/variableParts")).toStringList();
    v.colorChannel = s.value(QStringLiteral("color/channel"), defaults.colorChannel).toString();
    v.colorAlpha = s.value(QStringLiteral("color/alpha"), defaults.colorAlpha).toBool();
    v.colorRecent = s.value(QStringLiteral("color/recent")).toStringList();
    {
        PrintSettings &p = v.print;
        const PrintSettings pd;
        const auto margin = [&](const char *key, int fallback) {
            return std::clamp(s.value(QLatin1String("print/") + QLatin1String(key), fallback).toInt(), 0, 100);
        };
        p.marginTop = margin("marginTop", pd.marginTop);
        p.marginBottom = margin("marginBottom", pd.marginBottom);
        p.marginLeft = margin("marginLeft", pd.marginLeft);
        p.marginRight = margin("marginRight", pd.marginRight);
        p.headerLeft = s.value(QStringLiteral("print/headerLeft"), pd.headerLeft).toString();
        p.headerCenter = s.value(QStringLiteral("print/headerCenter"), pd.headerCenter).toString();
        p.headerRight = s.value(QStringLiteral("print/headerRight"), pd.headerRight).toString();
        p.footerLeft = s.value(QStringLiteral("print/footerLeft"), pd.footerLeft).toString();
        p.footerCenter = s.value(QStringLiteral("print/footerCenter"), pd.footerCenter).toString();
        p.footerRight = s.value(QStringLiteral("print/footerRight"), pd.footerRight).toString();
        p.lineNumbers = s.value(QStringLiteral("print/lineNumbers"), pd.lineNumbers).toBool();
        p.colors = s.value(QStringLiteral("print/colors"), pd.colors).toBool();
        p.highlights = s.value(QStringLiteral("print/highlights"), pd.highlights).toBool();
        p.bookmarks = s.value(QStringLiteral("print/bookmarks"), pd.bookmarks).toBool();
        p.formFeedBreaks = s.value(QStringLiteral("print/formFeedBreaks"), pd.formFeedBreaks).toBool();
        p.fontPointSize = std::clamp(s.value(QStringLiteral("print/fontPointSize"), pd.fontPointSize).toDouble(), 4.0, 36.0);
        p.pdfPageSize = s.value(QStringLiteral("print/pdfPageSize"), pd.pdfPageSize).toString();
    }
    s.remove(QStringLiteral("clipboard/recordExternal")); // no longer an option (only copies made in w+)
    v.clipboardHistorySize = std::clamp(s.value(QStringLiteral("clipboard/size"), defaults.clipboardHistorySize).toInt(), 1, 500);
    v.backupUnsaved = s.value(QStringLiteral("General/backupUnsaved"), defaults.backupUnsaved).toBool();
    v.backupLimitMb = std::clamp(s.value(QStringLiteral("General/backupLimitMb"), defaults.backupLimitMb).toInt(),
                                 kMinBackupLimitMb, kMaxBackupLimitMb);
    v.language = s.value(QStringLiteral("General/language"), defaults.language).toString();
    // Any language code: the user's own translation may be read only later.
    if (!v.language.isEmpty() && !isLanguageCode(v.language))
        v.language = defaults.language;
    const QString lineEnding = s.value(QStringLiteral("General/newDocumentLineEnding")).toString();
    v.newDocumentLineEnding = lineEnding == QLatin1String("crlf") ? Document::LineEnding::CRLF
                              : lineEnding == QLatin1String("lf") ? Document::LineEnding::LF
                              : lineEnding == QLatin1String("cr") ? Document::LineEnding::CR
                                                                   : defaults.newDocumentLineEnding;
    v.newDocumentEncoding = encodingFromKey(s.value(QStringLiteral("General/newDocumentEncoding")).toString())
                                .value_or(defaults.newDocumentEncoding);
    v.detectEncoding = s.value(QStringLiteral("General/detectEncoding"), defaults.detectEncoding).toBool();
    v.autoReload = s.value(QStringLiteral("General/autoReload"), defaults.autoReload).toBool();
    v.readOnlyLargeFiles = s.value(QStringLiteral("General/readOnlyLargeFiles"), defaults.readOnlyLargeFiles).toBool();
    v.readOnlyLimitMb = std::clamp(s.value(QStringLiteral("General/readOnlyLimitMb"), defaults.readOnlyLimitMb).toInt(),
                                   kMinReadOnlyLimitMb, kMaxReadOnlyLimitMb);
    v.showToolbar = s.value(QStringLiteral("toolbar/visible"), defaults.showToolbar).toBool();
    v.toolbarIconSize = s.value(QStringLiteral("toolbar/iconSize"), defaults.toolbarIconSize).toInt();
    if (v.toolbarIconSize != 16 && v.toolbarIconSize != 24 && v.toolbarIconSize != 32)
        v.toolbarIconSize = defaults.toolbarIconSize;
    v.iconTheme = s.value(QStringLiteral("appearance/iconTheme"), defaults.iconTheme).toString();
    if (v.iconTheme != QLatin1String("fugue") && v.iconTheme != QLatin1String("tango"))
        v.iconTheme = defaults.iconTheme;

    v.apiSecretStorage = s.value(QStringLiteral("api/secretStorage")).toString();
    if (!QStringList{QString(), QStringLiteral("keychain"), QStringLiteral("vault"), QStringLiteral("session")}.contains(
            v.apiSecretStorage))
        v.apiSecretStorage.clear();
    v.disabledPlugins = s.value(QStringLiteral("plugins/disabled")).toStringList();
    return v;
}

void AppSettings::save() const
{
    writeTo(*m_storage, m_values, true);
}

void AppSettings::writeTo(QSettings &s, const Values &v, bool storage) const
{
    const EditorSettings &e = v.editor;

    s.setValue(QStringLiteral("editor/fontFamily"), e.fontFamily);
    s.setValue(QStringLiteral("editor/fontPointSize"), e.fontPointSize);
    s.setValue(QStringLiteral("editor/tabWidth"), e.tabWidth);

    s.setValue(QStringLiteral("view/showLineNumbers"), e.showLineNumbers);
    s.setValue(QStringLiteral("view/showChangeBar"), e.showChangeBar);
    s.setValue(QStringLiteral("view/readingLineNumbers"), e.readingLineNumbers);
    s.setValue(QStringLiteral("view/showPageGuide"), e.showPageGuide);
    s.setValue(QStringLiteral("view/pageWidthColumns"), e.pageWidthColumns);
    s.setValue(QStringLiteral("view/highlightCurrentLine"), e.highlightCurrentLine);
    s.setValue(QStringLiteral("view/colorPreview"), e.colorPreview);
    s.setValue(QStringLiteral("view/gutterColors"), e.gutterColors);
    s.setValue(QStringLiteral("view/highlightOccurrences"), e.highlightOccurrences);
    s.setValue(QStringLiteral("view/wrapMode"), wrapModeKeyOf(e.wrapMode));
    s.remove(QStringLiteral("documentTypes"));
    for (auto type = v.documentTypes.cbegin(); type != v.documentTypes.cend(); ++type) {
        for (auto change = type.value().cbegin(); change != type.value().cend(); ++change)
            s.setValue(QStringLiteral("documentTypes/%1/%2").arg(type.key(), change.key()), change.value());
    }
    s.setValue(QStringLiteral("view/showWrapMarkers"), e.showWrapMarkers);
    s.setValue(QStringLiteral("view/autoFormat"), e.autoFormat);
    s.setValue(QStringLiteral("edit/autoSign"), e.autoSign);
    for (const BehaviorSwitch &behavior : behaviorSwitches())
        s.setValue(QStringLiteral("edit/") + QLatin1String(behavior.key), e.*behavior.member);
    s.setValue(QStringLiteral("edit/tabInserts"), e.tabInserts == TabInserts::Tab      ? QStringLiteral("tab")
                                                  : e.tabInserts == TabInserts::Spaces ? QStringLiteral("spaces")
                                                                                       : QStringLiteral("document"));
    s.setValue(QStringLiteral("edit/autoCompletion"), e.autoCompletion);
    s.setValue(QStringLiteral("edit/ghostText"), e.ghostText);
    s.setValue(QStringLiteral("view/highlightBlock"), e.highlightBlock);
    s.setValue(QStringLiteral("edit/clickableLinks"), e.clickableLinks);
    s.setValue(QStringLiteral("edit/linkUrls"), e.linkUrls);
    s.setValue(QStringLiteral("view/caretBlinking"), e.caretBlinking);
    s.setValue(QStringLiteral("view/caretWidth"), e.caretWidth);
    s.setValue(QStringLiteral("view/showHints"), e.showHints);
    s.setValue(QStringLiteral("view/showInlayHints"), e.showInlayHints);
    s.setValue(QStringLiteral("view/inlayHintsAllLines"), e.inlayHintsAllLines);
    s.setValue(QStringLiteral("view/showWhitespace"), e.showWhitespace);
    s.setValue(QStringLiteral("view/showLineEndings"), e.showLineEndings);
    s.setValue(QStringLiteral("view/showControlCharacters"), e.showControlCharacters);
    s.setValue(QStringLiteral("view/showMinimap"), e.showMinimap);
    s.setValue(QStringLiteral("view/showNotes"), e.showNotes);
    s.setValue(QStringLiteral("view/notesWidth"), e.notesWidth);
    s.setValue(QStringLiteral("view/minimapWidth"), e.minimapWidth);
    s.setValue(QStringLiteral("view/zoom"), v.zoomPercent);
    s.setValue(QStringLiteral("hex/rowMode"), e.hex.rowMode == HexRowMode::PageWidth ? QStringLiteral("page")
                                              : e.hex.rowMode == HexRowMode::Fixed   ? QStringLiteral("fixed")
                                                                                     : QStringLiteral("window"));
    s.setValue(QStringLiteral("hex/bytesPerRow"), e.hex.fixedBytesPerRow);
    s.setValue(QStringLiteral("hex/groupSize"), e.hex.groupSize);
    s.setValue(QStringLiteral("hex/uppercase"), e.hex.uppercase);
    s.setValue(QStringLiteral("hex/decimalOffsets"), e.hex.decimalOffsets);
    s.setValue(QStringLiteral("hex/showText"), e.hex.showText);
    s.setValue(QStringLiteral("hex/startInOverwrite"), e.hex.startInOverwrite);
    s.setValue(QStringLiteral("hex/showEntropy"), e.hex.showEntropy);
    s.setValue(QStringLiteral("hex/textCharset"), e.hex.textCharset);
    s.setValue(QStringLiteral("hex/ownFont"), e.hex.ownFont);
    s.setValue(QStringLiteral("hex/fontFamily"), e.hex.fontFamily);
    s.setValue(QStringLiteral("hex/fontPointSize"), e.hex.fontPointSize);
    s.setValue(QStringLiteral("hex/openBinary"), v.openBinaryInHex);
    s.setValue(QStringLiteral("graphic/openPictures"), v.openPicturesInGraphic);
    s.setValue(QStringLiteral("graphic/compareMode"), v.imageCompareMode);
    s.setValue(QStringLiteral("graphic/smoothing"), v.imageSmoothing);
    s.setValue(QStringLiteral("graphic/pixelExact"), v.imagePixelExact);
    s.setValue(QStringLiteral("graphic/enhancedUpscaling"), v.imageEnhancedUpscaling);
    s.setValue(QStringLiteral("graphic/reduction"), v.imageReduction);
    s.setValue(QStringLiteral("graphic/minimap"), v.imageMinimap);
    s.setValue(QStringLiteral("graphic/minimapCorner"), v.imageMinimapCorner);
    s.setValue(QStringLiteral("graphic/minimapSize"), v.imageMinimapSize);
    s.setValue(QStringLiteral("graphic/checkerboard"), v.imageCheckerboard);
    s.setValue(QStringLiteral("graphic/markerStyle"), v.imageMarkerStyle);
    s.setValue(QStringLiteral("graphic/numberedMarkers"), v.imageNumberedMarkers);
    s.setValue(QStringLiteral("graphic/markerColors"), v.imageMarkerColors);
    s.setValue(QStringLiteral("graphic/doubleClickFits"), v.imageDoubleClickFits);
    s.setValue(QStringLiteral("graphic/hardwareDecoding"), v.imageHardwareDecoding);
    s.setValue(QStringLiteral("hex/autoTemplates"), v.autoTemplates);
    s.setValue(QStringLiteral("hex/binarySections"), e.binarySections);
    s.setValue(QStringLiteral("performance/largeFileMb"), int(e.largeFile.limitBytes / (1024 * 1024)));
    s.setValue(QStringLiteral("performance/noStructure"), e.largeFile.noStructure);
    s.setValue(QStringLiteral("performance/noSpelling"), e.largeFile.noSpelling);
    s.setValue(QStringLiteral("performance/noMinimapText"), e.largeFile.noMinimapText);
    s.setValue(QStringLiteral("performance/noOccurrences"), e.largeFile.noOccurrences);

    s.setValue(QStringLiteral("General/restoreSession"), v.restoreSession);
    s.setValue(QStringLiteral("General/singleInstance"), v.singleInstance);
    s.setValue(QStringLiteral("remote/enabled"), v.remoteControl);
    s.setValue(QStringLiteral("remote/mask"), v.remoteMask);
    s.setValue(QStringLiteral("General/backupDelaySeconds"), v.backupDelaySeconds);
    s.setValue(QStringLiteral("General/rememberMarks"), v.rememberMarks);
    s.setValue(QStringLiteral("notes/storage"), v.notesStorage);
    s.setValue(QStringLiteral("notes/folder"), v.notesFolder);
    s.setValue(QStringLiteral("notes/author"), v.notesAuthor);
    s.setValue(QStringLiteral("notes/markerColor"), v.markerColor);
    s.setValue(QStringLiteral("General/recentFilesCount"), v.recentFilesCount);
    s.setValue(QStringLiteral("searchDefaults/remember"), v.rememberSearchOptions);
    s.setValue(QStringLiteral("searchDefaults/mode"), v.searchMode);
    s.setValue(QStringLiteral("searchDefaults/matchCase"), v.searchMatchCase);
    s.setValue(QStringLiteral("searchDefaults/wholeWord"), v.searchWholeWord);
    s.setValue(QStringLiteral("searchDefaults/wrapAround"), v.searchWrapAround);
    s.setValue(QStringLiteral("searchDefaults/seed"), v.searchSeed == AppSettingsValues::SearchSeed::SelectionOrWord ? QStringLiteral("word")
                                                      : v.searchSeed == AppSettingsValues::SearchSeed::Nothing       ? QStringLiteral("nothing")
                                                                                                                     : QStringLiteral("selection"));
    s.setValue(QStringLiteral("searchDefaults/historySize"), v.searchHistorySize);
    s.setValue(QStringLiteral("searchDefaults/skipFolders"), v.searchSkipFolders);
    if (v.projectMarkersStrong.isEmpty())
        s.remove(QStringLiteral("projects/strongMarkers"));
    else
        s.setValue(QStringLiteral("projects/strongMarkers"), v.projectMarkersStrong);
    if (v.projectMarkersWeak.isEmpty())
        s.remove(QStringLiteral("projects/weakMarkers"));
    else
        s.setValue(QStringLiteral("projects/weakMarkers"), v.projectMarkersWeak);
    s.setValue(QStringLiteral("searchDefaults/internetUrl"), v.internetSearchUrl);
    s.setValue(QStringLiteral("searchDefaults/maxFileSizeMb"), v.searchMaxFileSizeMb);
    s.setValue(QStringLiteral("hex/showInspector"), v.showInspector);
    s.setValue(QStringLiteral("hex/inspectorByteOrder"), v.inspectorByteOrder);
    s.setValue(QStringLiteral("associations/extensions"), v.associationExtensions);
    s.setValue(QStringLiteral("associations/contextMenu"), v.associationContextMenu);
    s.setValue(QStringLiteral("associations/openWith"), v.associationOpenWith);
    s.setValue(QStringLiteral("associations/allUsers"), v.associationAllUsers);
    s.setValue(QStringLiteral("appearance/theme"), v.theme);
    s.setValue(QStringLiteral("spelling/enabled"), v.spellEnabled);
    s.setValue(QStringLiteral("spelling/languages"), v.spellLanguages);
    s.setValue(QStringLiteral("spelling/strings"), v.spellStrings);
    s.setValue(QStringLiteral("spelling/comments"), v.spellComments);
    s.setValue(QStringLiteral("spelling/skipCapitals"), v.spellSkipCapitals);
    s.setValue(QStringLiteral("spelling/downloadSource"), v.spellDownloadSource);
    s.setValue(QStringLiteral("spelling/grammar"), v.spellGrammar);
    QStringList shortcuts;
    for (auto it = v.shortcuts.cbegin(); it != v.shortcuts.cend(); ++it)
        shortcuts << it.key() + QLatin1Char('\t') + it.value();
    if (shortcuts.isEmpty())
        s.remove(QStringLiteral("shortcuts/custom"));
    else
        s.setValue(QStringLiteral("shortcuts/custom"), shortcuts);
    s.setValue(QStringLiteral("associations/offered"), v.associationsOffered);
    // --offline for one session keeps the stored choice (only in the real storage; a map shows the mode).
    s.setValue(QStringLiteral("network/offline"), storage && m_offlineForSession ? m_storedOffline : v.offline);
    s.setValue(QStringLiteral("network/asked"), v.networkAsked);
    s.setValue(QStringLiteral("schema/enabled"), v.schemaEnabled);
    s.setValue(QStringLiteral("schema/catalog"), v.schemaCatalog);
    s.setValue(QStringLiteral("git/enabled"), v.gitEnabled);
    s.setValue(QStringLiteral("git/changeBar"), v.gitChangeBar);
    s.setValue(QStringLiteral("git/blame"), v.gitBlame);
    s.setValue(QStringLiteral("git/issueUrl"), v.gitIssueUrl);
    s.setValue(QStringLiteral("git/protect"), v.gitProtect);
    s.setValue(QStringLiteral("schema/mappings"), v.schemaMappings);
    s.setValue(QStringLiteral("schema/hosts"), v.schemaHosts);
    s.setValue(QStringLiteral("log/entryRules"), v.logEntryRules);
    s.setValue(QStringLiteral("log/variableParts"), v.logVariableParts);
    s.setValue(QStringLiteral("color/channel"), v.colorChannel);
    s.setValue(QStringLiteral("color/alpha"), v.colorAlpha);
    s.setValue(QStringLiteral("color/recent"), v.colorRecent);
    {
        const PrintSettings &p = v.print;
        s.setValue(QStringLiteral("print/marginTop"), p.marginTop);
        s.setValue(QStringLiteral("print/marginBottom"), p.marginBottom);
        s.setValue(QStringLiteral("print/marginLeft"), p.marginLeft);
        s.setValue(QStringLiteral("print/marginRight"), p.marginRight);
        s.setValue(QStringLiteral("print/headerLeft"), p.headerLeft);
        s.setValue(QStringLiteral("print/headerCenter"), p.headerCenter);
        s.setValue(QStringLiteral("print/headerRight"), p.headerRight);
        s.setValue(QStringLiteral("print/footerLeft"), p.footerLeft);
        s.setValue(QStringLiteral("print/footerCenter"), p.footerCenter);
        s.setValue(QStringLiteral("print/footerRight"), p.footerRight);
        s.setValue(QStringLiteral("print/lineNumbers"), p.lineNumbers);
        s.setValue(QStringLiteral("print/colors"), p.colors);
        s.setValue(QStringLiteral("print/highlights"), p.highlights);
        s.setValue(QStringLiteral("print/bookmarks"), p.bookmarks);
        s.setValue(QStringLiteral("print/formFeedBreaks"), p.formFeedBreaks);
        s.setValue(QStringLiteral("print/fontPointSize"), p.fontPointSize);
        s.setValue(QStringLiteral("print/pdfPageSize"), p.pdfPageSize);
    }
    s.setValue(QStringLiteral("clipboard/size"), v.clipboardHistorySize);
    s.setValue(QStringLiteral("General/backupUnsaved"), v.backupUnsaved);
    s.setValue(QStringLiteral("General/backupLimitMb"), v.backupLimitMb);
    s.setValue(QStringLiteral("General/language"), v.language);
    s.setValue(QStringLiteral("General/newDocumentLineEnding"),
               v.newDocumentLineEnding == Document::LineEnding::CRLF ? QStringLiteral("crlf")
               : v.newDocumentLineEnding == Document::LineEnding::CR ? QStringLiteral("cr")
                                                                       : QStringLiteral("lf"));
    s.setValue(QStringLiteral("General/newDocumentEncoding"), encodingKey(v.newDocumentEncoding));
    s.setValue(QStringLiteral("General/detectEncoding"), v.detectEncoding);
    s.setValue(QStringLiteral("General/autoReload"), v.autoReload);
    s.setValue(QStringLiteral("General/readOnlyLargeFiles"), v.readOnlyLargeFiles);
    s.setValue(QStringLiteral("General/readOnlyLimitMb"), v.readOnlyLimitMb);
    s.setValue(QStringLiteral("toolbar/visible"), v.showToolbar);
    s.setValue(QStringLiteral("toolbar/iconSize"), v.toolbarIconSize);
    s.setValue(QStringLiteral("appearance/iconTheme"), v.iconTheme);
    s.setValue(QStringLiteral("api/secretStorage"), v.apiSecretStorage);
    s.setValue(QStringLiteral("plugins/disabled"), v.disabledPlugins);
}

} // namespace wplus
