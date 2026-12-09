#pragma once

#include "editor/wplus_editor_export.h"

#include <QColor>
#include <QJsonObject>
#include <QString>

#include <functional>

#include <wplus/PluginApi.h>

#include <array>

namespace wplus {

// Colors of the editor widget, the hex view and the minimap. A theme names its colors
// by their keys ("background", "string", "highlight3" ...); a user's theme stores only the ones
// it changes and takes the rest from its base (light or dark).
struct WPLUS_EDITOR_EXPORT EditorTheme
{
    // The built-in themes.
    static EditorTheme light() { return EditorTheme(); }
    static EditorTheme dark();
    // Every color with its key, in a fixed order (groups: editor, syntax, Markdown, hex,
    // brackets and blocks, marks, compare, highlights, binary sections).
    void forEachColor(const std::function<void(const QString &key, QColor &color)> &visit);
    void forEachColor(const std::function<void(const QString &key, const QColor &color)> &visit) const;
    QColor color(const QString &key) const;
    bool setColor(const QString &key, const QColor &color);
    // {"key": "#RRGGBB" or "#AARRGGBB"}: only the colors that differ from `base`.
    QJsonObject toJson(const EditorTheme &base) const;
    // `base` with the colors of `colors` (unknown keys and bad colors are skipped).
    static EditorTheme fromJson(const QJsonObject &colors, const EditorTheme &base);

    QColor background = QColor::fromRgb(0xFFFFFF);
    QColor text = QColor::fromRgb(0x1E1E1E);
    QColor gutterBackground = QColor::fromRgb(0xF3F3F3);
    QColor lineNumber = QColor::fromRgb(0x8A8A8A);
    QColor currentLineNumber = QColor::fromRgb(0x1E1E1E);
    QColor currentLine = QColor::fromRgb(0xF5F7FA);
    QColor selection = QColor::fromRgb(0xADD6FF);
    QColor occurrence = QColor::fromRgb(0xDDE8C6);   // same text as the selection
    QColor caret = QColor::fromRgb(0x000000);
    QColor pageGuide = QColor(0, 0, 0, 77);          // black at 30 % opacity
    QColor modifiedLine = QColor::fromRgb(0xF0A030); // changed, not saved
    QColor savedLine = QColor::fromRgb(0x5CB85C);    // changed and saved
    QColor versionAdded = QColor::fromRgb(0x48A148);    // change bar against the last Git commit
    QColor versionModified = QColor::fromRgb(0x3A7BD5);
    QColor versionDeleted = QColor::fromRgb(0xE05050);
    QColor annotationRecent = QColor::fromRgb(0xF2C14E); // the blame column's newest lines
    QColor whitespace = QColor::fromRgb(0xD9C25A);   // invisible characters, subtle yellow
    QColor controlBackground = QColor::fromRgb(0x000000);
    QColor controlText = QColor::fromRgb(0xFFFFFF);

    // Syntax
    QColor key = QColor::fromRgb(0x0451A5);
    QColor string = QColor::fromRgb(0xA31515);
    QColor number = QColor::fromRgb(0x098658);
    QColor boolean = QColor::fromRgb(0x0000FF);
    QColor null = QColor::fromRgb(0x0000FF);
    QColor punctuation = QColor::fromRgb(0x5A5A5A);
    QColor comment = QColor::fromRgb(0x008000);
    QColor section = QColor::fromRgb(0x800080);
    QColor tag = QColor::fromRgb(0x800000);
    QColor attribute = QColor::fromRgb(0xE50000);
    QColor invalid = QColor::fromRgb(0xCD3131);
    QColor heading = QColor::fromRgb(0x1F3A6E);
    // Programming and script languages
    QColor keyword = QColor::fromRgb(0x0000FF);
    QColor type = QColor::fromRgb(0x267F99);
    QColor builtin = QColor::fromRgb(0x0030A8); // commands of the language: a darker blue than keywords
    QColor program = QColor::fromRgb(0x0086B3);  // programs a script calls: cyan, as in Notepad++
    QColor variable = QColor::fromRgb(0x0070C1);
    QColor directive = QColor::fromRgb(0xAF00DB);
    QColor label = QColor::fromRgb(0x6F42C1);
    QColor operatorColor = QColor::fromRgb(0x5A5A5A);
    // Log files: the level words, time stamps, and the faint background of error and warning lines.
    QColor logError = QColor::fromRgb(0xC62828);
    QColor logWarning = QColor::fromRgb(0xB26A00);
    QColor logInfo = QColor::fromRgb(0x2E7D32);
    QColor logDebug = QColor::fromRgb(0x5C6BC0);
    QColor logTrace = QColor::fromRgb(0x8A8A8A);
    QColor timestamp = QColor::fromRgb(0x6A737D);
    QColor logErrorLine = QColor::fromRgb(0xFDECEC);
    QColor logWarningLine = QColor::fromRgb(0xFFF6E0);
    QColor link = QColor::fromRgb(0x0969DA);
    QColor linkHover = QColor::fromRgb(0x0550AE);     // a link under the mouse
    QColor linkHoverBackground = QColor::fromRgb(0xDDEBFB);
    QColor markup = QColor::fromRgb(0xA8A8A8);        // ** # > and the like
    QColor quote = QColor::fromRgb(0x57606A);
    QColor code = QColor::fromRgb(0xB31D28);
    QColor codeBackground = QColor::fromRgb(0xF2F2F2);
    QColor rule = QColor::fromRgb(0xD8DEE4);
    // Hex view: byte values by class, so structure stands out.
    QColor hexZero = QColor::fromRgb(0xB4B4B4);     // 00
    QColor hexControl = QColor::fromRgb(0x2F6FB3);  // 01-1F, 7F
    QColor hexHigh = QColor::fromRgb(0x8E44AD);     // 80-FF
    QColor hexCaret = QColor::fromRgb(0x3874D8);    // the byte at the caret (in the active column)
    QColor hexChanged = QColor::fromRgb(0xD9480F);  // bytes changed since opening or saving           // horizontal rules, the line under large headings
    // Brackets by nesting depth (repeating), and without a known structure.
    std::array<QColor, 3> bracketDepth{QColor::fromRgb(0x0431FA), QColor::fromRgb(0x319331), QColor::fromRgb(0x7B3814)};
    QColor bracket = QColor::fromRgb(0x1E1E1E);
    QColor blockBackground = QColor::fromRgb(0xF1F5FC); // the object/array around the caret
    QColor blockBracket = QColor::fromRgb(0xC9D9F5);    // its brackets
    QColor error = QColor::fromRgb(0xE51400);           // wavy underline and change-bar mark
    QColor warning = QColor::fromRgb(0xC98A00);         // wavy underline of warnings
    QColor hint = QColor::fromRgb(0x5B8DD6);            // dotted underline of hints (e.g. unknown variables)
    QColor spelling = QColor::fromRgb(0xE51400);        // wavy underline of misspelled words
    QColor grammar = QColor::fromRgb(0x1E6FD9);         // wavy underline of grammar mistakes
    QColor hoverMark = QColor::fromRgb(0xFFF1BF);       // lines a tooltip points at (e.g. a jump target)
    QColor foldMarker = QColor::fromRgb(0x8A8A8A);      // the boxes in the fold margin
    QColor foldPlaceholder = QColor::fromRgb(0xE4E4E4); // background of "⋯ }" after a folded line
    QColor foldPlaceholderText = QColor::fromRgb(0x6A6A6A);

    // Compare mode: changed lines and their changed words, lines only on the left
    // (deleted) or only on the right (inserted), filler rows that keep both sides aligned,
    // and the frame of the current difference.
    QColor diffChanged = QColor::fromRgb(0xFFF4C7);
    QColor diffChangedWord = QColor::fromRgb(0xFFD36B);
    QColor diffDeleted = QColor::fromRgb(0xFDDCDC);
    QColor diffInserted = QColor::fromRgb(0xDDF4DD);
    QColor diffFiller = QColor::fromRgb(0xEFEFEF);
    QColor diffFillerHatch = QColor::fromRgb(0xD6D6D6);
    QColor diffCurrent = QColor::fromRgb(0x3874D8);
    QColor diffBar(bool changed, bool left) const { return changed ? diffChangedWord : left ? QColor::fromRgb(0xE57373) : QColor::fromRgb(0x66BB6A); }

    // Bookmarks and the five highlight colors of Edit → Highlight.
    QColor bookmark = QColor::fromRgb(0x2F7FD8);
    // Notes: the stripe at the line numbers and the notes' frames, the noted text's
    // background, the notes column.
    QColor note = QColor::fromRgb(0x1F6FE5);
    QColor noteBackground = QColor::fromRgb(0xDCE9FB);
    QColor notesColumn = QColor::fromRgb(0xF3F5F8);
    QColor noteBox = QColor::fromRgb(0xFFFFFF);
    std::array<QColor, 5> highlight{QColor::fromRgb(0x9FE3F5), QColor::fromRgb(0xFFC48A), QColor::fromRgb(0xFFEC70),
                                    QColor::fromRgb(0xD8B9F2), QColor::fromRgb(0xB2E59C)};

    // Sections of binary files, per BinaryCategory: a subtle color for the section
    // and a strong one for the field at the caret.
    std::array<QColor, 8> binarySection{QColor::fromRgb(0xFADBD8), QColor::fromRgb(0xDCE8F8), QColor::fromRgb(0xFFF5C4),
                                        QColor::fromRgb(0xEADFF6), QColor::fromRgb(0xDDF2DD), QColor::fromRgb(0xFCE5CF),
                                        QColor::fromRgb(0xEDEDED), QColor::fromRgb(0xDCF1EF)};
    std::array<QColor, 8> binaryField{QColor::fromRgb(0xEF9A92), QColor::fromRgb(0x92B8EC), QColor::fromRgb(0xFFD84D),
                                      QColor::fromRgb(0xBE9DE6), QColor::fromRgb(0x95D195), QColor::fromRgb(0xF3B57B),
                                      QColor::fromRgb(0xC4C4C4), QColor::fromRgb(0x8ED2CB)};
    QColor binaryColor(BinaryCategory category, bool strong, bool alternate = false) const
    {
        QColor color = (strong ? binaryField : binarySection)[size_t(category) % binarySection.size()];
        return alternate ? color.darker(106) : color; // neighbouring sections of the same kind
    }

    QColor tokenColor(TokenKind kind) const
    {
        switch (kind) {
        case TokenKind::Plain: return text;
        case TokenKind::Key: return key;
        case TokenKind::String: return string;
        case TokenKind::Number: return number;
        case TokenKind::Boolean: return boolean;
        case TokenKind::Null: return null;
        case TokenKind::Bracket: return bracket;
        case TokenKind::Punctuation: return punctuation;
        case TokenKind::Comment: return comment;
        case TokenKind::Section: return section;
        case TokenKind::Tag: return tag;
        case TokenKind::Attribute: return attribute;
        case TokenKind::Invalid: return invalid;
        case TokenKind::Heading: return heading;
        case TokenKind::Link: return link;
        case TokenKind::Markup: return markup;
        case TokenKind::Quote: return quote;
        case TokenKind::Code: return code;
        case TokenKind::Keyword: return keyword;
        case TokenKind::Type: return type;
        case TokenKind::Builtin: return builtin;
        case TokenKind::Variable: return variable;
        case TokenKind::Directive: return directive;
        case TokenKind::Label: return label;
        case TokenKind::Operator: return operatorColor;
        case TokenKind::LogError: return logError;
        case TokenKind::LogWarning: return logWarning;
        case TokenKind::LogInfo: return logInfo;
        case TokenKind::LogDebug: return logDebug;
        case TokenKind::LogTrace: return logTrace;
        case TokenKind::Timestamp: return timestamp;
        case TokenKind::Program: return program;
        }
        return text;
    }
    // The line background of StyleLineTint; invalid: none.
    QColor lineTint(TokenKind kind) const
    {
        switch (kind) {
        case TokenKind::LogError: return logErrorLine;
        case TokenKind::LogWarning: return logWarningLine;
        default: return {};
        }
    }
};

} // namespace wplus
