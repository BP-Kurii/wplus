#pragma once

// The w+ plugin API.
//
// Header-only and made of pure interfaces, so an external plugin (a .dll/.so
// loaded with QPluginLoader) depends on nothing but this file and Qt. External
// plugins must be built with the same compiler and Qt version as w+.
//
// A plugin:
//   class MyPlugin : public QObject, public wplus::Plugin {
//       Q_OBJECT
//       Q_PLUGIN_METADATA(IID WPLUS_PLUGIN_IID FILE "myplugin.json")
//       Q_INTERFACES(wplus::Plugin)
//       ...
//   };
// The JSON file holds {"id": "...", "name": "...", "description": "..."}, so
// w+ can list a plugin without loading it.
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
#include <QKeySequence>
#include <QList>
#include <QString>
#include <QStringList>
#include <QStringView>
#include <QVariant>
#include <QtPlugin>

#include <atomic>
#include <functional>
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
// code block): its lines are drawn with this kind and style instead.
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
struct BlockDecoration
{
    enum class Kind : quint8 { Code, Quote, Table };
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
class InlineSuggestionProvider
{
public:
    virtual ~InlineSuggestionProvider() = default;
    virtual void suggest(const InlineRequest &request, std::function<void(const QString &)> respond) = 0;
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
    // Display formatting ("View -> Word Wrap -> Format Automatically"): where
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
#define WPLUS_PLUGIN_API_MINOR 21
#define WPLUS_PLUGIN_IID "org.wplus.Plugin/1.21"
Q_DECLARE_INTERFACE(wplus::Plugin, WPLUS_PLUGIN_IID)
