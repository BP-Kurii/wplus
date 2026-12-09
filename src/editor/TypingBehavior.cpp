#include "TypingBehavior.h"

namespace wplus {

namespace {

char closingOf(char opening)
{
    switch (opening) {
    case '{': return '}';
    case '[': return ']';
    case '(': return ')';
    default: return 0;
    }
}

bool isQuote(char c)
{
    return c == '"' || c == '\'' || c == '`';
}

std::optional<TypingAction> adjustCharacter(TypingAction action, char32_t character, const EditorSettings &settings)
{
    const QByteArray &text = action.text;
    const bool plainChar = character < 128;
    const QByteArray typed = plainChar ? QByteArray(1, char(character)) : QByteArray();
    // Stepping over a closing character that is there, or swallowing a space that is there.
    if (action.removeBefore == 0 && ((action.overwrite > 0 && text == typed) || (action.overwrite == 0 && text.isEmpty())))
        return settings.typeOverClosing ? std::optional(action) : std::nullopt;
    // XML/HTML: "<a" + '>' gets "</a>".
    if (character == U'>' && text.startsWith("></"))
        return settings.closeTags ? std::optional(action) : std::nullopt;
    // A pair: the caret between an opening and its closing character.
    if (action.overwrite == 0 && action.caret >= 1 && action.caret < text.size()) {
        const char open = text[action.caret - 1];
        const char close = text[action.caret];
        const bool bracket = closingOf(open) != 0 && closingOf(open) == close;
        const bool quote = isQuote(open) && open == close;
        if ((bracket && !settings.closeBrackets) || (quote && !settings.closeQuotes)) {
            action.text = text.left(action.caret); // what comes before the closing one stays ("=\"")
            action.caret = -1;
            return action.text == typed ? std::nullopt : std::optional(action);
        }
        return action;
    }
    // ": " after a key, " = " in INI: the character with spaces.
    if (plainChar && text != typed && text.trimmed() == typed)
        return settings.spaceAfterSeparators ? std::optional(action) : std::nullopt;
    return action;
}

std::optional<TypingAction> adjustNewline(TypingAction action, const EditorSettings &settings)
{
    // Out of the value first: the closing quote (and what follows it on the line) is overwritten.
    if (action.overwrite > 0 && !settings.enterLeavesValue)
        return std::nullopt;
    // "{|}" opens a block: the caret inside the text, before the closing line.
    if (action.caret >= 0 && action.caret < action.text.size() && action.text.indexOf('\n') >= 0 && !settings.enterOpensBlock)
        return std::nullopt;
    if (!settings.addCommas) {
        // A comma right before the line break that was not on the line already.
        const qsizetype newline = action.text.indexOf('\n');
        qsizetype comma = newline - 1;
        if (comma >= 0 && action.text[comma] == '\r')
            --comma;
        if (comma >= 0 && action.text[comma] == ',' && comma >= action.overwrite) {
            action.text.remove(comma, 1);
            if (action.caret > comma)
                --action.caret;
        }
    }
    return action;
}

} // namespace

std::optional<TypingAction> adjustTyping(std::optional<TypingAction> action, TypingKey key, char32_t character,
                                         const EditorSettings &settings)
{
    if (!action)
        return action;
    switch (key) {
    case TypingKey::Character:
        return adjustCharacter(*action, character, settings);
    case TypingKey::Newline:
        return adjustNewline(*action, settings);
    case TypingKey::Backspace:
        if (action->text.isEmpty() && action->overwrite > 0 && action->removeBefore > 0 && !settings.backspaceRemovesPairs)
            return std::nullopt;
        return action;
    }
    return action;
}

} // namespace wplus
