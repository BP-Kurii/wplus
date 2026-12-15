#pragma once

#include <QString>

namespace wplus {

enum class WrapMode { Off, WindowWidth, PageWidth };

// What the Tab key inserts: a tab character (the default), the document's indentation
// (detected from its lines, else the format's or spaces), or spaces up to the next tab stop.
enum class TabInserts { Tab, Document, Spaces };

// How many bytes a row of the hex view shows.
enum class HexRowMode { WindowWidth, PageWidth, Fixed };

// The hex view's own settings (font, zoom and page width come from EditorSettings).
struct HexSettings
{
    HexRowMode rowMode = HexRowMode::WindowWidth;
    int fixedBytesPerRow = 16; // for HexRowMode::Fixed, 1 to 1024
    int groupSize = 1;         // bytes shown without a space between them: 1, 2, 4 or 8
    bool uppercase = true;
    bool decimalOffsets = false;
    bool showText = true;      // the text column next to the hex values
    bool startInOverwrite = true; // typing replaces bytes (Insert switches to inserting)
    bool showEntropy = true;      // the entropy bar beside the scroll bar
    bool ownFont = false;         // false: the editor's font (EditorSettings::fontFamily/fontPointSize)
    QString fontFamily;           // with ownFont; empty: the system's fixed-width font
    qreal fontPointSize = 10;
    // The text column's characters: empty ASCII, else an encoding key of a single-byte
    // code page ("windows-1252", "ibm850", "ibm273" for EBCDIC, ...; HexView::textCharsets()).
    QString textCharset;

    bool operator==(const HexSettings &) const = default;
};

// Large-file mode: what documents above `limitBytes` leave out, so they stay fluent.
struct LargeFileMode
{
    qint64 limitBytes = 8 * 1024 * 1024; // 0: no large-file mode
    bool noStructure = true;   // structure analysis: folding, outline, block highlight, path
    bool noSpelling = true;    // spelling and grammar
    bool noMinimapText = true; // the minimap shows only the marks, not the text
    bool noOccurrences = true; // counting the selected text in the whole document

    bool operator==(const LargeFileMode &) const = default;
};

// Everything that configures how an EditorView looks and behaves.
// Filled from the application settings; the view never reads settings itself.
struct EditorSettings
{
    QString fontFamily; // empty: the system's fixed-width font
    qreal fontPointSize = 10;
    int tabWidth = 4;

    bool showLineNumbers = true;
    bool readingLineNumbers = true; // line numbers (and change bar) also in the reading view
    bool showChangeBar = true;
    bool showPageGuide = true;
    int pageWidthColumns = 80;
    bool highlightCurrentLine = true;
    bool colorPreview = true; // a swatch in front of color values such as #FF8800
    bool gutterColors = true; // CSS, HTML, JavaScript/TypeScript: a line's colors next to its number; a click edits them
    bool highlightOccurrences = true;

    WrapMode wrapMode = WrapMode::Off;
    bool showWrapMarkers = true;
    bool autoFormat = true; // show structured files (e.g. minified JSON) formatted; the file is not changed
    bool autoSign = true;   // close brackets and quotes, indent and add commas while typing
    // What Auto-Sign does, each switchable; they only act while autoSign is on.
    bool closeBrackets = true;         // { [ ( get their closing bracket
    bool closeQuotes = true;           // " ' get their closing quote
    bool closeTags = true;             // XML/HTML: <a> gets </a>
    bool typeOverClosing = true;       // typing a closing character that is there steps over it
    bool enterLeavesValue = true;      // Enter before the closing quote at the line's end steps out of the value first
    bool addCommas = true;             // Enter after a value adds the comma for the next entry
    bool enterOpensBlock = true;       // Enter between { and } opens an indented block
    bool spaceAfterSeparators = true;  // "key": and key = get their spaces
    bool backspaceRemovesPairs = true; // Backspace in {} [] "" removes both
    bool smartHome = true; // Home goes to the line's first character first, then to its start
    bool showHints = true;  // hints of the formats, e.g. unknown variables
    bool showInlayHints = true; // names of parameters in front of arguments
    bool inlayHintsAllLines = true; // ... on every line (like VS Code), or only on the caret's line
    TabInserts tabInserts = TabInserts::Tab;
    bool autoCompletion = true; // the suggestion list opens while typing (Ctrl+Space always opens it)
    bool ghostText = true;      // grey inline suggestions, Tab accepts them
    bool highlightBlock = true; // the object/block around the caret and its brackets
    bool clickableLinks = true; // Ctrl+Click opens links
    bool linkUrls = true;       // web addresses in any text are links (not only those of the format)
    bool caretBlinking = true;
    int caretWidth = 2;         // pixels, 1 to 4 (read-only documents: 1)

    bool showWhitespace = false;
    bool showLineEndings = false;
    bool showControlCharacters = true; // invalid bytes are always shown

    bool showMinimap = true;
    int minimapWidth = 110;
    // The notes column right of the minimap, in the text and the hex view. Lines with
    // notes are marked at the line numbers either way.
    bool showNotes = true;
    int notesWidth = 240;

    HexSettings hex;
    LargeFileMode largeFile;
    bool binarySections = true; // color the sections of known binary formats

    bool operator==(const EditorSettings &) const = default;
};

} // namespace wplus
