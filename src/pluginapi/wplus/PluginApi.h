#pragma once

// The w+ plugin API.
//
// Header-only and made of pure interfaces, so an external plugin (a .dll/.so
// loaded with QPluginLoader) depends on nothing but this file and Qt. External
// plugins must be built with the same compiler as w+ and with a Qt 6 no newer than the w+
// they run in: Qt refuses plugins built with a newer Qt. Build them with Qt 6.8 (the oldest
// Qt w+ supports) and they load into every w+.
//
// A plugin:
//   class MyPlugin : public QObject, public wplus::Plugin {
//       Q_OBJECT
//       Q_PLUGIN_METADATA(IID WPLUS_PLUGIN_IID FILE "myplugin.json")
//       Q_INTERFACES(wplus::Plugin)
//       ...
//   };
// The JSON file holds {"id": "...", "name": "...", "description": "..."}, so
// w+ can list a plugin without loading it; optionally the name and description in other UI
// languages: "translations": {"de": {"name": "...", "description": "..."}} (1.26).
//
// Compatibility: the version is major.minor (WPLUS_PLUGIN_IID). w+ loads plugins
// built for its own major version and any minor version from its minimum (PluginManager::
// kMinimumMinor) up to its own, so a plugin keeps working with newer w+ versions. Within a
// major version this header only grows:
//   - existing functions keep their signatures; existing structs keep their members and layout
//   - new functions of interfaces w+ implements (PluginHost, EditorAccess ...) go at the end
//   - interfaces plugins implement (Plugin, FormatPlugin, BinaryFormat) get no new virtual
//     functions; new abilities come as new interfaces the plugin hands out through
//     extension(name), which w+ asks for (nullptr: not supported)
//   - new data comes in new structs; enums only get new values at the end
// Anything else needs a new major version (and, if old plugins must keep working, an adapter
// in w+ for the old one). tests/plugins/compat holds a plugin built against a frozen copy of
// this header; tst_plugins loads it and compares the sizes of the shared structs.

#include <QByteArray>
#include <QByteArrayView>
#include <QColor>
#include <QIcon>
#include <QKeySequence>
#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>
#include <QStringView>
#include <QVariant>
#include <QtPlugin>

#include "DataValue.h" // 1.28: converting between data formats

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

class QAction;
class QWidget;

namespace wplus {

// ---------------------------------------------------------------- display filters

// How a filtered range is shown. The document is never changed.
enum class FilterStyle {
    Censor,   // every character is drawn as '*'
    Blackout, // a solid block in the text color; a selection does not reveal it
};

struct FilterRange
{
    qsizetype start = 0;  // in UTF-16 units of the decoded line
    qsizetype length = 0;
    FilterStyle style = FilterStyle::Censor;
};

// Changes how text is displayed (e.g. hides words), never the text itself.
// filter() is called for visible lines only, on the GUI thread.
class DisplayFilter
{
public:
    virtual ~DisplayFilter() = default;
    // Ranges of one line (without its line ending) to hide.
    virtual std::vector<FilterRange> filter(QStringView line) const = 0;
};

// ---------------------------------------------------------------- file formats

// What a piece of text is; the theme decides the color.
enum class TokenKind : quint8 {
    Plain,
    Key,         // JSON/YAML keys, INI keys
    String,
    Number,
    Boolean,
    Null,
    Bracket,     // { } [ ] ( ); colored by nesting depth when the structure is known
    Punctuation, // , : =
    Comment,
    Section,     // [section] in INI files
    Tag,         // XML/HTML element names
    Attribute,   // XML/HTML attribute names
    Invalid,     // text that cannot be valid here
    Heading,     // Markdown headings
    Link,        // links and URLs
    Markup,      // syntax characters shown dimmed, e.g. ** or # in Markdown
    Quote,       // block quotes
    Code,        // inline code and code blocks
    // Programming and script languages (IID 1.14)
    Keyword,     // if, for, function, Section ...
    Type,        // int, string, class names of the language
    Builtin,     // commands and functions the language brings: echo, Get-ChildItem, MessageBox
    Variable,    // $name, %name%, ${name}
    Directive,   // preprocessor and compiler directives: #include, !define, @echo
    Label,       // :label (Batch), goto targets
    Operator,    // + - == && ...
    // Log files (IID 1.30); the levels of wplus/LogLevel.h
    LogError,
    LogWarning,
    LogInfo,
    LogDebug,
    LogTrace,
    Timestamp,   // a time stamp, e.g. at the start of a log line
    // 1.37: programs and external commands a script calls (git, xcopy, bin\7z.exe),
    // apart from the commands the language brings (Builtin).
    Program,
};

// How a token is drawn besides its color (combinable).
enum TokenStyle : quint8 {
    StyleBold = 1,
    StyleItalic = 2,
    StyleStrikethrough = 4,
    StyleUnderline = 8,
    StyleCode = 16, // with a light background
    // Markup that the rendered view hides (e.g. ** or the # of a heading in Markdown). It
    // shows again in the lines that hold the caret or the selection, so it can be edited.
    StyleConceal = 32,
    // 1.30: the whole line gets a faint background in the token kind's line color
    // (for now LogError and LogWarning; other kinds have none).
    StyleLineTint = 64,
};

struct Token
{
    qsizetype start = 0; // byte offset inside the line
    qsizetype length = 0;
    TokenKind kind = TokenKind::Plain;
    quint8 style = 0;    // TokenStyle flags
    quint8 heading = 0;  // 1-6: drawn larger, as a heading of that level (rendered view only)
};

// A multi-line construct that line-by-line highlighting cannot see (e.g. a fenced
// code block): its lines are drawn with this kind and style instead. TokenKind::Plain with a
// style other than 0 adds the style and keeps the colors (emphasis over several lines).
struct StyledRange
{
    qint64 start = 0; // document offsets
    qint64 end = 0;
    TokenKind kind = TokenKind::Plain;
    quint8 style = 0;
    quint8 heading = 0;
};

// 1.19: a block the rendered view draws in a box or as a table (Markdown): fenced
// code with a background and a border (highlighted in its language's format), a quote, a
// table with aligned columns and a grid. The block whose lines hold the caret shows its
// markup. Colors and padding come from the plugin (its settings).
//
// 1.33: Columns, separated values (CSV): every line is a row whose fields (wplus/Csv.h)
// sit in `columns` (widths in characters) with `alignments`; `language` holds the separator (one
// character); a valid `headerBackground` marks the first line as the header (the view draws it
// in the theme's colors and keeps it at the top while scrolling). Only the line with the caret
// is shown as it is written.
struct BlockDecoration
{
    enum class Kind : quint8 { Code, Quote, Table, Columns };
    Kind kind = Kind::Code;
    qint64 start = 0;               // the first line's start
    qint64 end = 0;                 // the end of the last line (without its line ending)
    QString language;               // Code: the word after the opening fence, e.g. "json"
    std::vector<int> columns;       // Table: the width of each column in characters
    std::vector<quint8> alignments; // Table: per column 0 left, 1 center, 2 right
    QColor background;              // invalid: none
    QColor border;                  // invalid: none
    QColor headerBackground;        // Table: the first row
    int padding = 6;                // pixels inside the box, and around a table's cells
};

// Something the rendered view draws in place of markup, e.g. an image for ![alt](a.png)
// or a checkbox for [ ]. Lines that hold the caret or the selection show the markup.
struct InlineObject
{
    enum class Kind : quint8 {
        Image,    // `source` (a path relative to the document, or a URL), `width`/`height` in pixels (0: natural)
        Checkbox, // a click replaces the markup with `toggled`
        Bullet,   // a list bullet
        Rule,     // a horizontal line over the whole row
        Contents, // 1.20: a table of contents, the structure tree's Section nodes (depth < 4); a click jumps
        Text,     // 1.20: `text` drawn in place of the markup, e.g. an emoji for :smile:
    };
    Kind kind = Kind::Image;
    qsizetype start = 0;  // the markup it replaces: byte offset inside the line
    qsizetype length = 0;
    QString source;
    QString text;         // image: alternative text
    bool checked = false;
    int width = 0;
    int height = 0;
    QByteArray toggled;   // checkbox: the markup after a click
};

// How a line is laid out besides its tokens, e.g. a Markdown list item.
struct LineFormat
{
    qsizetype hangingIndent = -1; // byte offset in the line that wrapped rows align with (-1: none)
    // Rendered view: the line's block marker ("- ", "- [ ] ", "1. ") ends here. It stays
    // drawn (bullet, checkbox) when the caret is in the line but not inside the marker.
    qsizetype markerEnd = -1;
    qreal spacing = 0; // rendered view: extra space above and below the line, in line heights
};

// A formatting command of a format, e.g. "bold" in Markdown. The window shows
// it in the Format toolbar and menu; checkable commands show whether the selection has it.
struct FormatCommand
{
    QString id;       // e.g. "bold"
    QString text;     // shown in the menu and as tooltip (translated by the plugin)
    QString icon;     // a freedesktop icon name, e.g. "format-text-bold" (may be empty)
    QString symbol;   // drawn when the icon theme has no such icon: short text such as "H1",
                      // or "list", "numbered", "task", "quote", "code", "link"
    QString shortcut; // portable text, e.g. "Ctrl+B" (may be empty)
    bool checkable = true;
    bool separatorBefore = false; // starts a new group in the toolbar
};

// 1.23: the entries of a drop-down next to a toolbar command (Markdown: a code block in a
// language, the kinds of alert boxes, an image from a file). A format hands them out through
// FormatPlugin::extension(kFormatCommandVariantsExtension) as a `const std::vector<FormatCommandVariant> *`,
// called on the GUI thread; the vector stays valid until the next call. Choosing one calls
// applyCommand(id); for a variant with a file filter the host first asks for a file and calls
// applyCommand(id + '\n' + its path), relative to the document's folder where possible, with "/".
struct FormatCommandVariant
{
    QString command;    // the FormatCommand whose drop-down it is in
    QString id;         // handed to applyCommand
    QString text;       // shown (translated by the plugin)
    QString fileFilter; // not empty: ask for a file first, e.g. "Images (*.png *.jpg)"
    bool separatorBefore = false;
};
inline constexpr char kFormatCommandVariantsExtension[] = "org.wplus.FormatCommandVariants/1";

// 1.49: a variant that asks for values first (Markdown: rows and columns of a new
// table, the pattern of a conversion). A format hands out its forms through
// FormatPlugin::extension(kFormatCommandFormsExtension) as a `const std::vector<FormatCommandForm> *`
// (GUI thread, valid until the next call). Choosing the variant shows a dialog with the fields;
// OK calls applyCommand(id + '\n' + "key=value" lines joined by '\n', in the fields' order).
// Values are single lines; a check box gives "1" or "0", a choice its entry of `choiceValues`.
// With `preview` the dialog shows what applyCommand would make of the current lines.
struct FormatCommandField
{
    enum class Kind { Number, Check, Text, Choice };
    QString key;          // in "key=value"
    QString label;        // shown (translated by the plugin)
    Kind kind = Kind::Text;
    QString value;        // the default
    int minimum = 0;      // Number
    int maximum = 100;
    QStringList choiceValues; // Choice: handed to the command
    QStringList choiceTexts;  // Choice: shown
    QString toolTip;
};
struct FormatCommandForm
{
    QString variant; // the FormatCommandVariant's id
    QString title;
    QString help;    // shown below the fields (plain text, may be empty)
    std::vector<FormatCommandField> fields;
    bool preview = false;
};
inline constexpr char kFormatCommandFormsExtension[] = "org.wplus.FormatCommandForms/1";

// 1.34: a format that can be shown as a web page (Markdown) hands out a
// `const HtmlExporter *` through FormatPlugin::extension(kHtmlExporterExtension). File > Export as
// HTML then offers "rendered"; w+ wraps the body in a page with its style sheet. The text is UTF-8.
struct HtmlExportRequest
{
    // The HTML of a code block in its language ("json", "js", ... as written after the fence),
    // with w+'s highlighting classes; empty: the plugin writes the code escaped, without colors.
    std::function<QString(const QString &language, const QString &code)> highlightCode;
    // The src of an image (e.g. a data: URI when images are embedded); empty: as written.
    std::function<QString(const QString &source)> imageSource;
    bool tableOfContents = false; // a table of contents of the headings at the top
};
struct HtmlExport
{
    QString body;  // the content of <body>
    QString title; // e.g. the first heading; empty: the file name
};
class HtmlExporter
{
public:
    virtual ~HtmlExporter() = default;
    virtual HtmlExport toHtml(QByteArrayView text, const HtmlExportRequest &request) const = 0;
};
inline constexpr char kHtmlExporterExtension[] = "org.wplus.HtmlExporter/1";

// The lines a selection touches, for a formatting command.
struct FormatRequest
{
    QByteArrayView text;           // whole lines, with their line endings, without the last one
    qsizetype selectionStart = 0;  // in `text`; equal to selectionEnd: only the caret
    qsizetype selectionEnd = 0;
    QByteArrayView lineEnding;     // "\n" or "\r\n", for new lines
};

// What a command changes: `replacement` replaces `text` of the request (one undo step).
struct FormatEdit
{
    QByteArray replacement;
    qsizetype selectionStart = 0;  // in `replacement`
    qsizetype selectionEnd = 0;
};

// A link in a line (Ctrl+Click opens it).
struct LinkSpan
{
    qsizetype start = 0;  // byte offset inside the line
    qsizetype length = 0;
    QString target;       // a URL, a file path relative to the document, or "#anchor"
};

// A visual line break that display formatting adds.
struct LineBreak
{
    qsizetype offset = 0; // byte offset in the line where the new visual row starts
    int depth = 0;        // indentation of that row in levels, relative to the line's own indentation
};

// Typing help of a format ("Auto-Sign"): closing brackets and quotes,
// indentation on Enter, missing commas. All bytes are in the document's encoding.
struct TypingContext
{
    QByteArrayView before;     // the line up to the caret
    QByteArrayView after;      // from the caret on: the rest of the line and some lines after it
    QByteArrayView lineEnding; // "\n" or "\r\n"
    QByteArrayView indentUnit; // one level of indentation, e.g. "  " or "\t"
    bool softBreak = false;    // Ctrl+Enter: a new line inside the same item (Markdown lists)
};

// What to do instead of the plain key: replace [caret - removeBefore, caret + overwrite)
// with `text`, as one undo step.
struct TypingAction
{
    QByteArray text;
    qsizetype caret = -1;        // where the caret ends up inside `text`; -1: after it
    qsizetype overwrite = 0;     // bytes after the caret replaced (typing over a closing character)
    qsizetype removeBefore = 0;  // bytes before the caret removed (Backspace in "{|}")
};

struct StructureTree;

// Autocompletion.
struct CompletionItem
{
    QString label;              // what the list shows, e.g. "name"
    QString detail;             // a hint on the right, e.g. "in 3 of 3 entries"
    QByteArray text;            // what is inserted
    qsizetype caret = -1;       // where the caret ends up inside `text`; -1: after it
    qsizetype selectLength = 0; // the bytes after the caret that get selected (a placeholder)
};

struct CompletionRequest
{
    const StructureTree *tree = nullptr; // the structure of the current text
    int container = -1;                  // the innermost object/array around the caret, or -1
    qint64 offset = 0;                   // the caret
    QByteArrayView before;               // the line up to the caret
    QByteArrayView after;                // from the caret on (up to 4 KB)
    std::function<QByteArray(qint64, qint64)> read; // document bytes (offset, length)
    char32_t typed = 0;                  // the character just typed; 0 when asked for (Ctrl+Space)
    QByteArrayView lineEnding;           // 1.15: "\n" or "\r\n", for suggestions with several lines
    QByteArrayView indentUnit;           // 1.15: one level of indentation
};

struct CompletionResult
{
    std::vector<CompletionItem> items; // best first
    qsizetype replaceBefore = 0;       // bytes before the caret the chosen item replaces (what was typed)
    qsizetype replaceAfter = 0;        // bytes after the caret it replaces (e.g. a closing quote)
};

// 1.29: what w+ knows about a place, e.g. from a JSON Schema: keys an object may get,
// values a key may have. A format that uses them hands out a `const HintedCompletion *` through
// FormatPlugin::extension(kHintedCompletionExtension); w+ then calls it instead of complete().
struct CompletionHint
{
    enum class Kind : quint8 { Key, String, Number, Bool, Null };
    Kind kind = Kind::Key;
    QString text;          // the key, or the value (a number or true/false as written)
    QString detail;        // shown next to it, e.g. "string – The package name."
    bool preferred = false; // e.g. a required key: listed first
};

// Asked by the format: the keys the object `node` may get (`key` empty) or the values of its
// member `key`. `node` is an object (a mapping), or a list: then a new item of it.
// XML (an XML Schema): `key` empty asks for the child elements of element `node`
// (-1: the root element), "<name" for the attributes of a child element <name> of `node`, and
// "<name attribute" for the values of that attribute.
using CompletionHints = std::function<std::vector<CompletionHint>(int node, const QString &key)>;

class HintedCompletion
{
public:
    virtual ~HintedCompletion() = default;
    virtual CompletionResult complete(const CompletionRequest &request, const CompletionHints &hints) const = 0;
};

inline constexpr char kHintedCompletionExtension[] = "org.wplus.HintedCompletion/1";


// A grey inline preview at the caret ("ghost text"); Tab inserts it.
struct InlineSuggestion
{
    QByteArray text;            // inserted at the caret
    qsizetype replaceAfter = 0; // bytes after the caret it replaces
    // 1.15: where the caret goes inside `text` (-1: after it), and what the preview shows
    // when `text` has several lines (one line, e.g. "() { … }"); without it only
    // single-line text is offered.
    qsizetype caret = -1;
    QString display;
};

// 1.35: the grey inline suggestion with a schema's hints (the same CompletionHints as
// HintedCompletion): e.g. the next required key or attribute, or a partly typed name completed
// from the schema. A format hands out a `const HintedInlineSuggestion *` through
// FormatPlugin::extension(kHintedInlineSuggestionExtension); w+ asks it first when the document
// has a schema, and FormatPlugin::suggestInline when it has nothing.
class HintedInlineSuggestion
{
public:
    virtual ~HintedInlineSuggestion() = default;
    virtual std::optional<InlineSuggestion> suggestInline(const CompletionRequest &request, const CompletionHints &hints) const = 0;
};

inline constexpr char kHintedInlineSuggestionExtension[] = "org.wplus.HintedInlineSuggestion/1";

// 1.16: what the mouse rests on (FormatPlugin::hoverInfo).
struct HoverRequest
{
    const StructureTree *tree = nullptr; // may be nullptr while the document is analysed
    qint64 offset = 0;                   // the byte under the mouse
    qint64 lineStart = 0;
    QByteArrayView line;                 // the whole line, without its line ending
    qint64 documentSize = 0;
    std::function<QByteArray(qint64, qint64)> read; // document bytes (offset, length)
    QString filePath;                    // empty for new documents
};

// 1.17: where the word under the mouse or caret is defined (Ctrl+Click, F12), in the same document.
struct DefinitionTarget
{
    qint64 wordStart = 0; // the word that was clicked
    qint64 wordEnd = 0;
    qint64 offset = 0;    // the definition (e.g. the name of a label, macro or function)
    qint64 length = 0;
};

struct HoverInfo
{
    QString text;          // plain text, several lines allowed
    qint64 markStart = -1; // a range shown marked while the tooltip is up (e.g. a jump target)
    qint64 markEnd = -1;
};

// 1.16: grey names in front of arguments ("inlay hints"), only for the line with the caret
// (FormatPlugin::inlayHints). Like Visual Studio: Sum(a: 1, b: 2).
struct InlayRequest
{
    const StructureTree *tree = nullptr; // may be nullptr while the document is analysed
    qint64 lineStart = 0;
    QByteArrayView line;  // the caret's line, without its line ending
    qsizetype caret = 0;  // the caret, as an index into `line`
};

struct InlayHint
{
    qsizetype offset = 0; // index into the line; the hint is drawn before this byte
    QString text;         // e.g. "id:"
};

// For plugins that suggest asynchronously (e.g. with AI): the text around the caret.
struct InlineRequest
{
    quint64 id = 0;      // a newer request makes older answers worthless
    QString fileName;    // may be empty
    QString formatId;    // e.g. "json"; empty for plain text
    QString before;      // text before the caret (up to 8 KB)
    QString after;       // text after the caret (up to 4 KB)
};

// Registered with PluginHost::addInlineSuggestionProvider(). suggest() is called on the
// GUI thread and must return at once; answer later, on the GUI thread, by calling
// `respond` (with an empty string for "nothing"). Answers to outdated requests are ignored.
//
// 1.36: providers are also asked in plain text (formatId empty), and an answer may
// span lines: the editor shows its first line with a note, Tab inserts all of it.
class InlineSuggestionProvider
{
public:
    virtual ~InlineSuggestionProvider() = default;
    virtual void suggest(const InlineRequest &request, std::function<void(const QString &)> respond) = 0;
};

// 1.36: a grey inline suggestion about to be shown, for InlineSuggestionFilter.
struct InlineCandidate
{
    QString text;   // what Tab inserts (may span lines)
    QString source; // where it comes from: "format", "schema", or the id of the plugin that suggested it
};

// 1.36: changes or drops grey inline suggestions of any source before they are shown
// (the format's rules, a schema, other plugins), e.g. to keep hidden words out of them, or to
// rank or reword them with a model. Registered with PluginHost::addInlineSuggestionFilter().
// review() is called on the GUI thread and must return at once; answer by calling `respond`,
// also later on the GUI thread: the text to show instead, the same text to keep it, or an empty
// string to drop it. Filters run one after another in the order they were added; answers to
// outdated suggestions are ignored.
class InlineSuggestionFilter
{
public:
    virtual ~InlineSuggestionFilter() = default;
    virtual void review(const InlineRequest &context, const InlineCandidate &candidate,
                        std::function<void(const QString &)> respond) = 0;
};

// Colors one line at a time, on the GUI thread, for visible lines only, so
// huge files cost nothing. It must not depend on other lines.
class SyntaxHighlighter
{
public:
    virtual ~SyntaxHighlighter() = default;
    // `line` is in the document's byte encoding (UTF-8 or a single-byte code
    // page), without its line ending. Appends tokens in order.
    virtual void highlightLine(QByteArrayView line, std::vector<Token> &tokens) const = 0;
};

// The one structure tree of a document (spec: "Strukturbaum"). Folding, block
// highlighting, the status bar path and later autocompletion and the outline
// all use it. Offsets are byte offsets into the document.
struct StructureNode
{
    enum class Kind : quint8 { Object, Array, Section, Element, Scalar };
    Kind kind = Kind::Scalar;
    qint64 start = 0;      // first byte (e.g. the opening bracket)
    qint64 end = 0;        // after the last byte (e.g. after the closing bracket)
    bool closed = true;    // false if the closing bracket is missing
    int parent = -1;       // index into StructureTree::nodes
    int depth = 0;
    int index = 0;         // position among the parent's children
    int childCount = 0;
    qint64 nameStart = -1; // the key or element name (raw bytes, e.g. without quotes)
    int nameLength = 0;
};

struct SyntaxError
{
    // 1.15: hints (e.g. an unknown variable) are drawn dotted and can be switched off;
    // warnings are drawn in another color. Only errors are marked in the change bar.
    enum class Severity : quint8 { Error, Warning, Hint };
    qint64 offset = 0;
    qint64 length = 0; // 0: something is missing at `offset` (e.g. a comma)
    QString message;
    Severity severity = Severity::Error;
};

// A name defined in the document (1.15): a variable, function, class or member, or just a
// word used in it. Autocompletion offers them; `scope` ties members to their class.
struct Symbol
{
    enum class Kind : quint8 { Variable, Function, Method, Field, Class, Word };
    Kind kind = Kind::Word;
    QString name;
    QString detail;    // e.g. the parameters "(int a, int b)"
    qint64 offset = 0; // where it is defined (first seen)
    int scope = -1;    // the node whose members it belongs to (a class body), or -1
};

struct StructureTree
{
    std::vector<StructureNode> nodes; // parents before their children, in document order
    std::vector<SyntaxError> errors;  // sorted by offset
    std::vector<StyledRange> ranges;  // multi-line constructs, sorted by start
    std::vector<Symbol> symbols;      // 1.15: names defined in the document
    std::vector<BlockDecoration> blocks; // 1.19: boxes and tables of the rendered view, sorted by start
};

// 1.22: how a format writes comments (Edit > Comment, the context menu). A format hands it out
// through FormatPlugin::extension(kCommentSyntaxExtension) as a `const CommentSyntax *` that stays
// valid while the format is registered; nullptr: the format has no comments (e.g. JSON).
// The markers are ASCII. Without a line comment, lines are commented with the block markers.
struct CommentSyntax
{
    QString line;       // e.g. "//", "#", ";"
    QString blockStart; // e.g. "/*", "<!--"
    QString blockEnd;   // e.g. "*/", "-->"
};
inline constexpr char kCommentSyntaxExtension[] = "org.wplus.CommentSyntax/1";

// 1.24: words a format's files use that are not spelling mistakes: its keywords and commands,
// programs called from it ("cmd" in NSIS). FormatPlugin::extension(kSpellingWordsExtension)
// returns a `const QStringList *` (valid while the format is registered); compared ignoring case.
inline constexpr char kSpellingWordsExtension[] = "org.wplus.SpellingWords/1";

// 1.38: parts of a document in another language: the HTML around PHP, the scripts and
// styles of an HTML page, the VBScript of ASP. `language` is a format id or a name as after a
// Markdown code fence ("javascript", "css", "html"). w+ highlights each part in its language,
// analyses it with that format (folding, errors, symbols join the document's tree) and lets that
// format handle typing, completion and tooltips there. A part may embed further languages.
struct EmbeddedRange
{
    qint64 start = 0; // document offsets
    qint64 end = 0;
    QString language;
};

// A format with embedded languages hands out a `const EmbeddedLanguages *` through
// FormatPlugin::extension(kEmbeddedLanguagesExtension). Its own analyze() should leave the
// embedded parts alone (treat them as blank).
class EmbeddedLanguages
{
public:
    virtual ~EmbeddedLanguages() = default;
    // The languages it may embed; w+ looks their formats up before an analysis starts.
    virtual QStringList embeddedLanguages() const = 0;
    // The parts of `text` in another language, sorted and not overlapping (on a worker thread).
    virtual std::vector<EmbeddedRange> embeddedRanges(QByteArrayView text, const std::atomic_bool &cancelled) const = 0;
};
inline constexpr char kEmbeddedLanguagesExtension[] = "org.wplus.EmbeddedLanguages/1";

// 1.28: a format that reads and/or writes data (Language > Convert To) hands out a
// `const DataConverter *` through FormatPlugin::extension(kDataConverterExtension); see DataValue.h.

// A file format such as JSON. Registered by a plugin with PluginHost::addFormat().
class FormatPlugin
{
public:
    virtual ~FormatPlugin() = default;
    virtual QString formatId() const = 0;   // e.g. "json"
    virtual QString formatName() const = 0; // shown in the status bar, e.g. "JSON"
    // How sure the format is about a file (0: not this format, 100: certain),
    // from its name and its first bytes (up to 64 KB).
    virtual int detect(const QString &fileName, QByteArrayView head) const = 0;
    // A highlighter for one document (owned by the caller).
    virtual SyntaxHighlighter *createHighlighter() const = 0;
    // Builds the structure tree. Runs on a worker thread and must be
    // thread-safe; returns early (with anything) when `cancelled` becomes true.
    virtual StructureTree analyze(QByteArrayView text, const std::atomic_bool &cancelled) const = 0;
    // 1.16: the same with the document's file path (empty for new documents), for checks
    // that look at other files (includes, programs next to a script). Worker thread.
    virtual StructureTree analyzeFile(QByteArrayView text, const QString &filePath, const std::atomic_bool &cancelled) const
    {
        Q_UNUSED(filePath);
        return analyze(text, cancelled);
    }
    // Display formatting ("View -> Formatted View"): where
    // `line` gets visual line breaks, so e.g. minified JSON is shown indented. The file
    // is not changed. `tokens` come from this format's highlighter. Line-local, GUI thread.
    virtual void formatLine(QByteArrayView line, const std::vector<Token> &tokens, std::vector<LineBreak> &breaks) const
    {
        Q_UNUSED(line);
        Q_UNUSED(tokens);
        Q_UNUSED(breaks);
    }
    // Auto-Sign: a typed character, Enter and Backspace. nullopt: the plain key.
    virtual std::optional<TypingAction> typed(char32_t character, const TypingContext &context) const
    {
        Q_UNUSED(character);
        Q_UNUSED(context);
        return std::nullopt;
    }
    virtual std::optional<TypingAction> newline(const TypingContext &context) const
    {
        Q_UNUSED(context);
        return std::nullopt;
    }
    virtual std::optional<TypingAction> backspace(const TypingContext &context) const
    {
        Q_UNUSED(context);
        return std::nullopt;
    }
    // The link at `offset` in `line` (bytes of one line), or nullopt.
    virtual std::optional<LinkSpan> linkAt(QByteArrayView line, qsizetype offset) const
    {
        Q_UNUSED(line);
        Q_UNUSED(offset);
        return std::nullopt;
    }
    // What the rendered view draws in place of markup in `line`: images,
    // checkboxes, bullets, rules. Line-local and on the GUI thread, like highlighting.
    virtual void inlineObjects(QByteArrayView line, std::vector<InlineObject> &objects) const
    {
        Q_UNUSED(line);
        Q_UNUSED(objects);
    }
    // The markup of an image (`markup`, bytes of one InlineObject) after resizing it with the
    // mouse to `width` pixels, or nullopt if the format cannot express that.
    virtual std::optional<QByteArray> resizedImage(QByteArrayView markup, int width) const
    {
        Q_UNUSED(markup);
        Q_UNUSED(width);
        return std::nullopt;
    }
    // The layout of a line. Line-local, GUI thread, like highlighting.
    virtual LineFormat lineFormat(QByteArrayView line) const
    {
        Q_UNUSED(line);
        return {};
    }
    // One level of indentation for documents that show none yet (e.g. "  " for YAML);
    // empty: the tab width from the settings.
    virtual QByteArray defaultIndentUnit() const { return {}; }
    // Formatting commands for the toolbar, in toolbar order.
    virtual std::vector<FormatCommand> commands() const { return {}; }
    // The ids of the commands the selection has (checked buttons). GUI thread, after
    // every caret move: keep it fast.
    virtual QStringList activeCommands(const FormatRequest &request) const
    {
        Q_UNUSED(request);
        return {};
    }
    // Applies (or, if active, removes) a command, or nullopt if it does not apply here.
    virtual std::optional<FormatEdit> applyCommand(const QString &id, const FormatRequest &request) const
    {
        Q_UNUSED(id);
        Q_UNUSED(request);
        return std::nullopt;
    }
    // Suggestions at the caret. Called on the GUI thread with a tree that matches
    // the text; keep it bounded (e.g. look at a few thousand nodes at most).
    virtual CompletionResult complete(const CompletionRequest &request) const
    {
        Q_UNUSED(request);
        return {};
    }
    // The format's own inline suggestion at the caret (rules, no waiting), or nullopt.
    virtual std::optional<InlineSuggestion> suggestInline(const CompletionRequest &request) const
    {
        Q_UNUSED(request);
        return std::nullopt;
    }
    // 1.17: where the word at request.offset is defined in the document (labels, macros,
    // functions ...), or nullopt. GUI thread.
    virtual std::optional<DefinitionTarget> definitionAt(const HoverRequest &request) const
    {
        Q_UNUSED(request);
        return std::nullopt;
    }
    // 1.16: the names of the arguments around the caret. GUI thread, must be quick.
    virtual std::vector<InlayHint> inlayHints(const InlayRequest &request) const
    {
        Q_UNUSED(request);
        return {};
    }
    // 1.16: what the mouse rests on (e.g. how a command is used), shown as a tooltip. GUI thread.
    virtual std::optional<HoverInfo> hoverInfo(const HoverRequest &request) const
    {
        Q_UNUSED(request);
        return std::nullopt;
    }
    // The path of a node for the status bar, e.g. "$.users[3].name".
    // `read` returns document bytes (offset, length).
    virtual QString path(const StructureTree &tree, int node,
                         const std::function<QByteArray(qint64, qint64)> &read) const = 0;

    // Newer abilities as separate interfaces, e.g. "org.wplus.FormatPlugin.Xyz/1".
    // nullptr: not supported. The last virtual function of this class: add nothing after it.
    virtual void *extension(QByteArrayView name)
    {
        Q_UNUSED(name);
        return nullptr;
    }
};

// ---------------------------------------------------------------- binary formats

// What a part of a binary file is; the theme gives each kind a subtle color and, for the
// value at the caret, a strong one (metadata such as EXIF or ID3 is yellow, ...).
enum class BinaryCategory : quint8 { Signature, Header, Metadata, Index, Data, Text, Padding, Other };

// A section (e.g. "APP1 Exif") or a field (e.g. "DateTimeOriginal") of a binary file.
struct BinaryRegion
{
    qint64 start = 0; // byte offsets in the document
    qint64 end = 0;
    QString name;
    bool field = false;   // a value (a field) or a part that holds others (a section)
    QString type;         // fields: e.g. "UInt16 BE", "ASCII"
    QString value;        // fields: the value as text
    BinaryCategory category = BinaryCategory::Other; // sections; a field takes its section's
    int parent = -1;      // index into BinaryStructure::regions; parents come first
    // 1.18: rows for the hex view's data inspector while the caret is in this part (e.g. a save
    // game property: {"Type", "IntProperty"}, {"PropertyName", "ShadowQuality"}, ...). The
    // innermost part around the caret that has rows shows them.
    std::vector<std::pair<QString, QString>> details;
};

struct BinaryStructure
{
    std::vector<BinaryRegion> regions; // in the order of their start (parents before children)
    // 1.18: the byte order the data inspector uses by default for this file (a field whose
    // type names one, "Int32 BE", uses that). Unknown: little endian.
    enum class ByteOrder { Unknown, Little, Big } byteOrder = ByteOrder::Unknown;
};

// A binary file format (JPEG, PNG, ...): splits a file into sections and fields. Registered
// with PluginHost::addBinaryFormat(); used by the text view and the hex view.
class BinaryFormat
{
public:
    virtual ~BinaryFormat() = default;
    virtual QString formatId() const = 0;   // e.g. "jpeg"
    virtual QString formatName() const = 0; // shown in the status bar, e.g. "JPEG"
    // How sure the format is (0: not this one, 100: certain), from the name and the first bytes.
    virtual int detect(const QString &fileName, QByteArrayView head) const = 0;
    // Splits the file. Runs on a worker thread: thread-safe, returns early when `cancelled`
    // becomes true. `read` returns document bytes (offset, length); read only what is needed.
    virtual BinaryStructure analyze(qint64 size, const std::function<QByteArray(qint64, qint64)> &read,
                                    const std::atomic_bool &cancelled) const = 0;

    // Newer abilities as separate interfaces; nullptr: not supported. Keep it last.
    virtual void *extension(QByteArrayView name)
    {
        Q_UNUSED(name);
        return nullptr;
    }
};

// 1.48: a binary format that splits large files piece by piece. A structure has at
// most so many parts; with this ability the hex view asks again for the part of the file the
// user looks at instead of leaving the rest "not analyzed". BinaryFormat::extension(
// kBinaryWindowsExtension) returns a `BinaryWindows *`.
struct BinaryWindow
{
    BinaryStructure structure;
    qint64 from = 0; // the parts of [from, to) are there; before and after only the
    qint64 to = 0;   // sections around them (and parts that say "not analyzed")
};

class BinaryWindows
{
public:
    virtual ~BinaryWindows() = default;
    // Like BinaryFormat::analyze(), but the parts start at `from` (0: the beginning): parts
    // before it are left out, except the sections around the later ones. Runs on a worker
    // thread and must be thread-safe.
    virtual BinaryWindow analyzeFrom(qint64 size, const std::function<QByteArray(qint64, qint64)> &read,
                                     const std::atomic_bool &cancelled, qint64 from) const = 0;
};

inline constexpr char kBinaryWindowsExtension[] = "org.wplus.BinaryWindows/1";

// 1.48: text fields whose length can change (a save game's strings): the format
// knows how the text is stored and which size fields around it count its bytes.
// BinaryFormat::extension(kBinaryTextEditingExtension) returns a `BinaryTextEditing *`.
struct BinaryChange
{
    qint64 start = 0; // [start, end) of the file before any change is replaced by `bytes`
    qint64 end = 0;
    QByteArray bytes;
};

class BinaryTextEditing
{
public:
    virtual ~BinaryTextEditing() = default;
    // Whether a field of this type (BinaryRegion::type, "FString[12]") holds text that can be
    // edited and get another length.
    virtual bool canEditText(const QString &fieldType) const = 0;
    // The changes for writing `text` into the field at [fieldStart, fieldEnd): the field's new
    // bytes and the size fields around it that count them. False with `error` if it is not
    // possible. Runs on a worker thread and must be thread-safe.
    virtual bool textChanges(qint64 size, const std::function<QByteArray(qint64, qint64)> &read,
                             const std::atomic_bool &cancelled, qint64 fieldStart, qint64 fieldEnd, const QString &text,
                             std::vector<BinaryChange> *changes, QString *error) const = 0;
};

inline constexpr char kBinaryTextEditingExtension[] = "org.wplus.BinaryTextEditing/1";

// ---------------------------------------------------------------- editing

// The editor that has the focus, for tools that work on the selection.
class EditorAccess
{
public:
    virtual ~EditorAccess() = default;
    virtual bool hasSelection() const = 0;
    // The selected bytes exactly as in the file (empty if nothing or too much is selected).
    virtual QByteArray selectedBytes() const = 0;
    // Replaces the selection (one undo step) and selects the new text. False if read-only.
    virtual bool replaceSelection(const QByteArray &bytes) = 0;
    // Encodes text in the document's encoding, e.g. for inserting generated text.
    virtual QByteArray encodeText(const QString &text) const = 0;

    // The document (1.13): its file (empty if it has none yet), its name and the size of
    // its text in bytes (UTF-16/32 files are UTF-8 in memory, so this may differ from the file).
    virtual QString filePath() const = 0;
    virtual QString displayName() const = 0;
    virtual qint64 size() const = 0;
    // Reads the text as it is now: the reader stays consistent while the user keeps editing
    // and may be used on another thread (e.g. to hash a huge file in the background).
    virtual std::function<QByteArray(qint64 offset, qint64 length)> textReader() const = 0;

    // 1.31, for tools that work on the word at the caret or the whole document:
    // the selection and the caret as byte offsets, selecting a range (the caret goes to its
    // end; other cursors are dropped), decoding bytes of the document, and its line ending
    // ("\n" or "\r\n") for inserted text of several lines.
    virtual qint64 selectionStart() const = 0;
    virtual qint64 selectionEnd() const = 0;
    virtual qint64 caretPosition() const = 0;
    virtual void setSelection(qint64 start, qint64 end) = 0;
    virtual QString decodeText(const QByteArray &bytes) const = 0;
    virtual QByteArray lineEnding() const = 0;
    // 1.40: the format at the caret ("markdown", "csharp"; the embedded language in a
    // part of another one, e.g. "css" in a <style>), empty for plain text.
    virtual QString formatId() const { return {}; }
};

// ---------------------------------------------------------------- progress

// A long operation with a progress bar in the status bar. Use it
// from the GUI thread only; post updates from worker threads to it.
class ProgressReporter
{
public:
    enum class Format { None, Percent, Count }; // e.g. "42 %" or "3 / 10"

    virtual ~ProgressReporter() = default;
    virtual void setText(const QString &text) = 0;
    // total <= 0: no known end; the bar shows a moving band ("busy").
    virtual void setRange(qint64 total) = 0;
    virtual void setValue(qint64 value) = 0;
    virtual void setFormat(Format format) = 0;
    // Ends the operation: the bar disappears. Do not use the reporter afterwards.
    virtual void finish() = 0;
    // Ends it with an error: the bar turns red and shows `message` for a while.
    virtual void fail(const QString &message) = 0;
};

// ---------------------------------------------------------------- host

// What w+ offers a plugin. Every plugin gets its own host object; settings
// are stored separately per plugin.
// 1.22: entries of the text editor's context menu (e.g. spelling suggestions later). The host
// asks every provider each time the menu opens, on the GUI thread: answer quickly.
struct ContextMenuRequest
{
    qint64 offset = 0;         // where the click was (byte offset in the document)
    qint64 selectionStart = 0; // the selection (equal: only the caret)
    qint64 selectionEnd = 0;
    QString formatId;          // the document's format, e.g. "markdown" (empty: plain text)
};

struct ContextMenuEntry
{
    QString id;          // handed back to run(); unique within the provider
    QString text;        // shown; "&" marks the access key
    QStringList path;    // sub-menus, e.g. {"Spelling"}; empty: in the plugins' section
    bool enabled = true;
    bool checkable = false;
    bool checked = false;
};

class ContextMenuProvider
{
public:
    virtual ~ContextMenuProvider() = default;
    // Appends the entries for this click (none: the provider shows nothing).
    virtual void entries(const ContextMenuRequest &request, std::vector<ContextMenuEntry> &entries) = 0;
    // The user chose the entry `id`. The editor is PluginHost::activeEditor().
    virtual void run(const ContextMenuRequest &request, const QString &id) = 0;
    // Newer abilities as separate interfaces; nullptr: not supported. Keep it last.
    virtual void *extension(QByteArrayView name)
    {
        Q_UNUSED(name);
        return nullptr;
    }
};

// ---------------------------------------------------------------- languages (1.39)

// A format that hands everything to another one (1.39). Derive from it to build on a
// language of the LanguageEngine (or any format) and override only what you add, calling the
// base class for the rest, e.g. analyze() to append errors of your own to the inner tree, or
// complete() to add suggestions. The inner format belongs to it.
class ForwardingFormat : public FormatPlugin
{
public:
    explicit ForwardingFormat(std::unique_ptr<FormatPlugin> inner)
        : m_inner(std::move(inner))
    {
    }
    FormatPlugin &inner() const { return *m_inner; }

    QString formatId() const override { return m_inner->formatId(); }
    QString formatName() const override { return m_inner->formatName(); }
    int detect(const QString &fileName, QByteArrayView head) const override { return m_inner->detect(fileName, head); }
    SyntaxHighlighter *createHighlighter() const override { return m_inner->createHighlighter(); }
    StructureTree analyze(QByteArrayView text, const std::atomic_bool &cancelled) const override
    {
        return m_inner->analyze(text, cancelled);
    }
    StructureTree analyzeFile(QByteArrayView text, const QString &filePath, const std::atomic_bool &cancelled) const override
    {
        return m_inner->analyzeFile(text, filePath, cancelled);
    }
    void formatLine(QByteArrayView line, const std::vector<Token> &tokens, std::vector<LineBreak> &breaks) const override
    {
        m_inner->formatLine(line, tokens, breaks);
    }
    std::optional<TypingAction> typed(char32_t character, const TypingContext &context) const override
    {
        return m_inner->typed(character, context);
    }
    std::optional<TypingAction> newline(const TypingContext &context) const override { return m_inner->newline(context); }
    std::optional<TypingAction> backspace(const TypingContext &context) const override { return m_inner->backspace(context); }
    std::optional<LinkSpan> linkAt(QByteArrayView line, qsizetype offset) const override { return m_inner->linkAt(line, offset); }
    void inlineObjects(QByteArrayView line, std::vector<InlineObject> &objects) const override
    {
        m_inner->inlineObjects(line, objects);
    }
    std::optional<QByteArray> resizedImage(QByteArrayView markup, int width) const override
    {
        return m_inner->resizedImage(markup, width);
    }
    LineFormat lineFormat(QByteArrayView line) const override { return m_inner->lineFormat(line); }
    QByteArray defaultIndentUnit() const override { return m_inner->defaultIndentUnit(); }
    std::vector<FormatCommand> commands() const override { return m_inner->commands(); }
    QStringList activeCommands(const FormatRequest &request) const override { return m_inner->activeCommands(request); }
    std::optional<FormatEdit> applyCommand(const QString &id, const FormatRequest &request) const override
    {
        return m_inner->applyCommand(id, request);
    }
    CompletionResult complete(const CompletionRequest &request) const override { return m_inner->complete(request); }
    std::optional<InlineSuggestion> suggestInline(const CompletionRequest &request) const override
    {
        return m_inner->suggestInline(request);
    }
    std::optional<DefinitionTarget> definitionAt(const HoverRequest &request) const override
    {
        return m_inner->definitionAt(request);
    }
    std::vector<InlayHint> inlayHints(const InlayRequest &request) const override { return m_inner->inlayHints(request); }
    std::optional<HoverInfo> hoverInfo(const HoverRequest &request) const override { return m_inner->hoverInfo(request); }
    QString path(const StructureTree &tree, int node, const std::function<QByteArray(qint64, qint64)> &read) const override
    {
        return m_inner->path(tree, node, read);
    }
    void *extension(QByteArrayView name) override { return m_inner->extension(name); }

private:
    std::unique_ptr<FormatPlugin> m_inner;
};

// The engine of the bundled plugin "Programming Languages". A language described in
// JSON (the format: languages/descriptions/README.md in w+'s sources) gets highlighting,
// folding, the outline, syntax checks (brackets, strings, block words, ";"), completion,
// signature ghost text, and tooltips and argument names from its function reference. A plugin
// gets it from PluginHost::languageEngine(); language packs need it not at all
// (PluginHost::addLanguageDescriptions).
class LanguageEngine
{
public:
    virtual ~LanguageEngine() = default;
    // A language from one description; the parts beyond its name, extensions and detection are
    // read when it is first used. `folders` hold its function reference (commands/<id>.json) and
    // the programs it calls (programs/), the first folder first; may be empty. nullptr and `error`
    // when the description is not a JSON object with an "id". Mistakes found later (an invalid
    // pattern) are shown in the status bar; the language then colors nothing. The caller owns
    // the language: register it with PluginHost::addFormat, or keep it inside a FormatPlugin of
    // its own that forwards to it and adds checks, completion or ghost text of its own.
    virtual std::unique_ptr<FormatPlugin> createLanguage(const QByteArray &description, const QStringList &folders,
                                                         QString *error) = 0;
    // Called by w+ (not by plugins): the folders of all language packs, in the order the plugins
    // were started (PluginHost::addLanguageDescriptions).
    virtual void setLanguagePacks(const QStringList &folders) = 0;
};
// Plugin::extension(kLanguageEngineExtension) of the plugin that has the engine.
inline constexpr char kLanguageEngineExtension[] = "org.wplus.LanguageEngine/1";

// 1.40: a command of w+'s menus (PluginHost::commands()).
struct HostCommand
{
    QString id;       // e.g. "save", "wordWrap"; for PluginHost::runCommand
    QString path;     // the menu path in the UI language, e.g. "File › Save"
    QString shortcut; // e.g. "Ctrl+S"; empty: none
    bool enabled = true;
    bool checkable = false;
    bool checked = false;
};

// 1.43: a new text a plugin proposes for the active document (PluginHost::proposeChange).
struct ProposedChange
{
    QString text;      // the new text; line breaks as "\n" (the document's own are used)
    qint64 start = -1; // the byte range of the active document it replaces; -1: all of it
    qint64 end = -1;
    QString title;     // above the proposal, e.g. "Claude's version"
};

// 1.44: an open document (PluginHost::openDocuments).
struct OpenDocument
{
    QString filePath;      // empty for a new, unsaved document
    QString name;          // the tab's name ("a.txt", "New 1"): unsaved documents are found by it
    QString formatId;      // empty while a restored tab is not loaded yet
    qint64 size = -1;      // bytes; -1 while not loaded
    bool active = false;   // the document in front
    bool modified = false; // unsaved changes
    bool proposal = false; // a proposal (proposeChange) is open for it
};

// 1.45: an entry of a document's outline, or a match of a structure query
// (PluginHost::documentOutline, queryDocument).
struct StructureEntry
{
    QString label;      // outline: a key, element, section, heading, "[3]", or a function's name and parameters;
                        // query: the matched node's path ("$.users[3].name")
    QString detail;     // outline: "{3}" (an object's entries), "[5]" (an array's), "class", "method", "function";
                        // query: the matched text (at most 200 characters)
    int depth = 0;      // outline: nesting, 0 at the top
    qint64 start = -1;  // byte range in the document
    qint64 end = -1;
    qint64 line = -1;   // the 0-based line of start; -1: unknown
};

// 1.45: what documentOutline and queryDocument answer.
struct StructureAnswer
{
    bool ok = false;
    QString error;      // why not: not open, no structure (plain text), too large, a wrong path
    QString formatId;   // the document's format, e.g. "json"
    std::vector<StructureEntry> entries;
    bool truncated = false; // more than maxEntries
};

// 1.46: a request of the API menu (PluginHost::apiRequests), as the user defined it:
// {parameters} and {{variables}} not filled in, never a secret value.
struct ApiRequestInfo
{
    QString id;
    QString path;           // its groups and name: "Jira / Issues / Get issue"
    QString method;         // "GET", "POST", ...
    QString url;
    QStringList headers;    // "Name: value"
    QString body;           // raw text; a form's fields as "name=value" lines; empty: none
    QStringList parameters; // "name (integer, required): description"
};

// 1.46: a request a plugin sends through the API menu (PluginHost::sendApiRequest): one of the
// menu's (`requestId`, with its authentication, certificates and groups' variables), or one of
// its own (method, url, headers, body). {name} placeholders take `values` like the menu's
// parameters (in the URL percent-encoded, in a JSON body JSON-escaped; values without a
// placeholder become query items); {{variables}} come from the active environment and the
// global ones, secret ones from the secret store.
struct ApiSendRequest
{
    QString requestId;
    QMap<QString, QString> values;
    QString method = QStringLiteral("GET");
    QString url;
    QStringList headers;    // "Name: value"
    QString body;
    QString contentType = QStringLiteral("application/json");
    int timeoutSeconds = 30;
};

// 1.46: the answer to sendApiRequest. Secret values are replaced by their {{placeholder}}
// everywhere, as in API > History, where every call also appears.
struct ApiSendAnswer
{
    bool sent = false;      // false: not sent; `error` says why
    QString error;          // also a network error after sending
    int status = 0;         // 0: no answer
    QString reason;         // "Not Found"
    QStringList headers;    // "Name: value"
    QByteArray body;        // UTF-8 for text answers
    bool binary = false;
    qint64 elapsedMs = 0;
    QString method;
    QString url;            // as sent
};

// 1.47: voice commands a plugin offers to the speech plugin (or any other that asks).
// A plugin hands out a `VoiceCommandProvider *` through Plugin::extension(kVoiceCommandsExtension);
// others find it with PluginHost::pluginExtensions(kVoiceCommandsExtension). Called on the GUI
// thread; the pointer is valid while the plugin is on, so ask again instead of keeping it.
struct VoiceCommandInfo
{
    QString id;          // handed back to runVoiceCommand
    QStringList phrases; // what the user says, in `language`; "{name}" stands for any words:
                         // "Prüfsumme {algorithmus}", "Ticket {nummer} öffnen"
    QString description; // shown in lists of commands (translated)
};

class VoiceCommandProvider
{
public:
    virtual ~VoiceCommandProvider() = default;
    // The commands for a language ("de", "en"); the same ids in every language.
    virtual std::vector<VoiceCommandInfo> voiceCommands(const QString &language) const = 0;
    // The user said one of the command's phrases; `values` holds the words said for each
    // {name}, without the braces. False: not possible now (the caller tells the user).
    virtual bool runVoiceCommand(const QString &id, const QMap<QString, QString> &values) = 0;
};

inline constexpr char kVoiceCommandsExtension[] = "org.wplus.VoiceCommands/1";

// 1.52: a plugin's command for the command line (PluginHost::addCliCommand). Text that
// leaves w+ this way is masked like every answer of the command line (passwords, hidden words).
struct CliCommand
{
    QString name;          // "checksum": letters, digits, '.', '-', '_'
    QString summary;       // one line for "wplus plugin list"
    QString usage;         // what `input` may be, e.g. "algorithms, comma-separated (default sha256)"
    bool changes = false;  // true: may change documents or settings (else it only reads)
    // Runs on the GUI thread with the text given after the name (empty if none). Call `done`
    // exactly once, now or later on the GUI thread: the output, or an error (non-empty).
    std::function<void(const QString &input, std::function<void(const QString &output, const QString &error)> done)> run;
};

class PluginHost
{
public:
    virtual ~PluginHost() = default;

    // Adds an action to the "Plugins" menu, below `path` (e.g. {"Converter"}).
    // The host owns the action; connect to its triggered() signal.
    // 1.21: `id` names the command for keyboard shortcuts: never translated and unique
    // within the plugin, e.g. "toHex"; w+ makes it "plugin:<plugin id>:<id>", so it cannot clash
    // with other plugins. A default shortcut is set on the action (setShortcut); the user can
    // change it in Preferences > Keyboard Shortcuts. Without an id the command is numbered in
    // the order it was added, and a user's shortcut moves when that order changes.
    virtual QAction *addMenuAction(const QStringList &path, const QString &text, const QString &id = {}) = 0;
    // The same in the "Tools" menu (1.13), for tools such as checksums or encoders.
    virtual QAction *addToolAction(const QStringList &path, const QString &text, const QString &id = {}) = 0;
    // 1.21: a keyboard shortcut without a menu entry. It works anywhere in the main window and is
    // listed in Preferences > Keyboard Shortcuts as "Plugins > <plugin name> > <text>"; `key` is its
    // default (may be empty: the user picks one). The host owns the action; connect to triggered().
    virtual QAction *addShortcut(const QString &id, const QString &text, const QKeySequence &key) = 0;

    // Display filters stay owned by the plugin and must live until shutdown().
    virtual void addDisplayFilter(DisplayFilter *filter) = 0;
    virtual void removeDisplayFilter(DisplayFilter *filter) = 0;
    // Redraws everything after a filter's settings changed.
    virtual void refreshDisplay() = 0;
    // Temporarily shows the real text (e.g. while a key is held down).
    virtual void setDisplayFiltersSuspended(bool suspended) = 0;

    // Inline suggestion providers stay owned by the plugin and must live until shutdown().
    virtual void addInlineSuggestionProvider(InlineSuggestionProvider *provider) = 0;
    virtual void removeInlineSuggestionProvider(InlineSuggestionProvider *provider) = 0;

    // File formats stay owned by the plugin and must live until shutdown().
    virtual void addFormat(FormatPlugin *format) = 0;
    virtual void removeFormat(FormatPlugin *format) = 0;
    // Binary file formats; not owned.
    virtual void addBinaryFormat(BinaryFormat *format) = 0;
    virtual void removeBinaryFormat(BinaryFormat *format) = 0;

    // Starts a progress bar in the status bar (percent, 0..100 by default). The host
    // owns it; it stays valid until finish() or fail(), or until the plugin is switched off.
    virtual ProgressReporter *beginProgress(const QString &text) = 0;

    // The focused editor, or nullptr.
    virtual EditorAccess *activeEditor() = 0;
    // Parent for dialogs.
    virtual QWidget *window() = 0;

    // Settings of this plugin.
    virtual QVariant value(const QString &key, const QVariant &defaultValue = {}) const = 0;
    virtual void setValue(const QString &key, const QVariant &value) = 0;

    // 1.22: entries of the text editor's context menu. The provider stays owned by the
    // plugin and must live until it is removed or shutdown() returns.
    virtual void addContextMenuProvider(ContextMenuProvider *provider) = 0;
    virtual void removeContextMenuProvider(ContextMenuProvider *provider) = 0;

    // 1.25: w+'s folder for the user's own files, e.g. "<data>/languages". In portable
    // mode it lies next to the program; never use QStandardPaths for w+'s data. May not exist yet.
    virtual QString dataDirectory() const = 0;

    // 1.26: the UI language w+ shows, e.g. "de" or "en". w+ installs the plugin's own
    // translation for it before initialize(): ":/i18n/<plugin id>_<language>.qm" in the plugin's
    // resources, else "translations/<plugin file name>_<language>.qm" next to the plugin. Use a
    // tr() context of your own (e.g. your namespace) so texts do not mix with other plugins'.
    virtual QString uiLanguage() const = 0;

    // 1.27: a key field for the shortcut of one of this plugin's commands (addMenuAction,
    // addToolAction, addShortcut), for the plugin's settings page. It shows and changes
    // the same shortcut as Preferences > Keyboard Shortcuts (a key taken from another command is
    // removed there) and is saved with OK/Apply; the plugin stores nothing itself. Read the
    // current shortcut from the action (shortcut()). The field belongs to `parent`.
    virtual QWidget *createShortcutEdit(QAction *action, QWidget *parent) = 0;

    // 1.31: opens a new tab with `text` (UTF-8) named `name` (e.g. "token.json"), in the
    // format `formatId` (empty: detected from the name and the text). It counts as unsaved.
    virtual void openText(const QString &name, const QByteArray &text, const QString &formatId) = 0;

    // 1.32: w+'s color picker (Photoshop-like: a field and a bar per channel, HSB,
    // RGB, alpha, hex, recent colors). pickColor shows it as a dialog (nullopt: cancelled);
    // createColorButton makes a button with a swatch that opens it, with the property "color"
    // (QColor) and the signal colorChanged(QColor). The button belongs to `parent`.
    virtual std::optional<QColor> pickColor(const QColor &initial, const QString &title, bool allowAlpha) = 0;
    virtual QWidget *createColorButton(const QColor &color, bool allowAlpha, QWidget *parent) = 0;

    // 1.36: filters of the grey inline suggestions. They stay owned by the plugin and
    // must live until they are removed or shutdown() returns.
    virtual void addInlineSuggestionFilter(InlineSuggestionFilter *filter) = 0;
    virtual void removeInlineSuggestionFilter(InlineSuggestionFilter *filter) = 0;

    // 1.39: a language pack. The descriptions (*.json) in `folder`, a folder or a ":/"
    // path in the plugin's own resources, become languages like the built-in ones, with all their
    // features (see LanguageEngine); their function references and programs are in commands/ and
    // programs/ beside them. One with the id of a built-in language replaces it; the user's own
    // descriptions replace the packs'. A language is read only when a file of it is opened. They
    // are removed when the plugin is switched off. Nothing happens while "Programming Languages"
    // is switched off.
    virtual void addLanguageDescriptions(const QString &folder) = 0;
    // The language engine; starts "Programming Languages" if it is not running yet. nullptr while
    // the user switched it off.
    virtual LanguageEngine *languageEngine() = 0;

    // 1.40: a button at the end of the main toolbar (after a separator for all
    // plugins). The host owns the action; make it checkable for an on/off state. `id` names
    // it like addMenuAction's. Removed when the plugin is switched off.
    virtual QAction *addToolBarAction(const QString &text, const QIcon &icon, const QString &id) = 0;
    // The commands of w+'s menus (also the plugins' own), as the command palette lists them.
    virtual std::vector<HostCommand> commands() = 0;
    // Runs a command by its id as if chosen from the menu; false when there is none or it is
    // disabled.
    virtual bool runCommand(const QString &id) = 0;
    // Finds the next `text` after the caret in the current document (wrapping around) and
    // selects it, as if typed into the Find dialog; F3 then continues.
    virtual void findText(const QString &text, bool matchCase, bool wholeWord) = 0;
    // Counts `text` in the current document on a worker thread; the number is shown in the
    // status bar.
    virtual void countText(const QString &text, bool matchCase, bool wholeWord) = 0;
    // Offline mode: true when w+ must not go to the Internet by itself; downloads a
    // plugin starts on its own (models, dictionaries) must then wait for the user.
    virtual bool isOffline() const = 0;
    // A short message in the status bar, gone after `milliseconds` (0: until the next one).
    virtual void showStatusMessage(const QString &text, int milliseconds) = 0;

    // 1.41: a widget at the right of the status bar (a level meter, a small state).
    // The host takes ownership; it is removed and deleted when the plugin is switched off.
    // Keep it small; hide it while it has nothing to show.
    virtual void addStatusBarWidget(QWidget *widget) = 0;

    // 1.42: the plugin's secrets (API keys, tokens) in w+'s secret store, the one of
    // the API menu (the system keychain or the encrypted vault, Preferences > API); never in a
    // file or the settings. Names are the plugin's own (other plugins cannot read them). The
    // vault may ask for its master password, so read a secret when it is needed, not at start.
    // nullopt: not stored, or the store could not be opened.
    virtual std::optional<QString> secret(const QString &name) = 0;
    // An empty `value` removes the secret. False when the store could not be opened.
    virtual bool setSecret(const QString &name, const QString &value) = 0;

    // 1.43: shows `change` as a comparison with the active document: the document on
    // the left, the proposal on the right (read-only). The user takes differences over one by
    // one (Parallel menu), takes all of it, or discards it; nothing changes without that.
    // False without an active document (or when it is too large).
    virtual bool proposeChange(const ProposedChange &change) = 0;

    // 1.44: the documents open in w+, the active one marked.
    virtual std::vector<OpenDocument> openDocuments() = 0;
    // The text of an open document as the editor has it (unsaved changes too), by its path or,
    // unsaved, its name. nullopt when it is not open or larger than 16 MB.
    virtual std::optional<QString> documentText(const QString &document) = 0;
    // proposeChange() for `document` (a path, an open document's name; empty: the active one).
    // A file that is not open is opened first; an absolute path that does not exist yet (in an
    // existing folder) opens as a new, empty document for that path, written only when the user
    // saves it (and closed again when the proposal is discarded). A proposal open for it already gets the new text
    // (its comparison stays); the proposal side is a working copy the user may edit.
    virtual bool proposeDocumentChange(const QString &document, const ProposedChange &change) = 0;
    // The working copy of the proposal open for `document`, with the user's edits; nullopt when
    // none is open (taken over, discarded or closed).
    virtual std::optional<QString> proposalText(const QString &document) = 0;

    // 1.45: the outline of an open `document` (a path, an open document's name; empty:
    // the active one), as View > Outline shows it: keys, elements, sections, headings, or the
    // functions and classes of a programming language. `done` is called once on the GUI thread,
    // at once or after the structure analysis caught up with the text; never after the plugin
    // was switched off.
    virtual void documentOutline(const QString &document, int maxEntries, std::function<void(const StructureAnswer &)> done) = 0;
    // A JSONPath (JSON, YAML, INI, TOML) or XPath (XML, HTML) query on an open document's
    // structure, as the Find dialog's "Structure path" mode runs it; the matches in document
    // order. Called like documentOutline.
    virtual void queryDocument(const QString &document, const QString &path, int maxEntries,
                               std::function<void(const StructureAnswer &)> done) = 0;

    // 1.46: the requests of the API menu, depth first.
    virtual std::vector<ApiRequestInfo> apiRequests() = 0;
    // The active environment of the API menu; empty: none.
    virtual QString apiEnvironment() = 0;
    // Sends a request through the API menu, without documents or windows (it appears in
    // API > History); `done` once on the GUI thread, never after the plugin was switched off.
    // A request the menu's request needs first (a login) runs before it as there. Ask the user
    // before sending anything that changes data: this sends at once.
    virtual void sendApiRequest(const ApiSendRequest &request, std::function<void(const ApiSendAnswer &)> done) = 0;

    // 1.47: what the other plugins that are on hand out through Plugin::extension(name)
    // (not the asking plugin's own), in start order; e.g. kVoiceCommandsExtension. Each pointer is
    // valid while its plugin is on: ask again each time instead of keeping it.
    virtual std::vector<void *> pluginExtensions(QByteArrayView name) = 0;

    // 1.50: `changed` runs on the GUI thread after the active document changed: another
    // tab became active, or the active document was loaded, reloaded or saved (also under another
    // name). Edits not saved yet do not call it. One listener per plugin; an empty function
    // removes it (so does switching the plugin off). Read the document through activeEditor().
    virtual void setActiveDocumentListener(std::function<void()> changed) = 0;
    // Opens a file in a tab as File > Open does (an open one is shown); `readOnly` protects the
    // document against changes (e.g. a file taken out of an archive). False if it was not opened.
    virtual bool openFile(const QString &path, bool readOnly) = 0;
    // 1.51: the same as addMenuAction in the "View" menu, among w+'s own panels: for a plugin's
    // side panel, so every panel is switched on and off in one place (make the action
    // checkable). Docks stay hidden until the user wants them or the document needs them.
    virtual QAction *addViewAction(const QStringList &path, const QString &text, const QString &id = {}) = 0;
    // 1.52: a command of the plugin for the command line, `wplus plugin run <name>
    // [input]` (listed by `wplus plugin list`). Removed when the plugin is switched off; a name
    // another plugin already uses is ignored.
    virtual void addCliCommand(const CliCommand &command) = 0;
};

// A page of the plugin in Preferences -> Plugins -> <plugin name>.
class PluginSettingsPage
{
public:
    virtual ~PluginSettingsPage() = default;
    virtual QWidget *widget() = 0;
    // Called when the user presses OK or Apply.
    virtual void apply() = 0;
};

// ---------------------------------------------------------------- plugin

class Plugin
{
public:
    virtual ~Plugin() = default;

    virtual QString id() const = 0;   // stable, e.g. "org.wplus.badwordfilter"
    virtual QString name() const = 0; // shown in menus and preferences (may be translated)
    virtual QString description() const = 0;

    // Called when the plugin is switched on: after loading, and again after a
    // shutdown() when the user switches it back on. Register menu actions and
    // filters here. The host object stays valid until w+ exits.
    virtual void initialize(PluginHost &host) = 0;
    // Called when the plugin is switched off or w+ exits. Remove event filters
    // and stop work here; menu actions and display filters that are still
    // registered are removed by the host afterwards.
    virtual void shutdown() {}

    // Optional settings page; the host takes ownership of the widget.
    virtual PluginSettingsPage *createSettingsPage(QWidget *parent)
    {
        Q_UNUSED(parent);
        return nullptr;
    }

    // Newer abilities as separate interfaces; nullptr: not supported. Keep it last.
    virtual void *extension(QByteArrayView name)
    {
        Q_UNUSED(name);
        return nullptr;
    }
};

} // namespace wplus

// The API version: major.minor. Raise the minor version when something is added,
// the major version only for a change that breaks plugins built before.
#define WPLUS_PLUGIN_API_MAJOR 1
#define WPLUS_PLUGIN_API_MINOR 52
#define WPLUS_PLUGIN_IID "org.wplus.Plugin/1.52"
Q_DECLARE_INTERFACE(wplus::Plugin, WPLUS_PLUGIN_IID)
