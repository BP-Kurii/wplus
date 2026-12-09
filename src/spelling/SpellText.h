#pragma once

#include "spelling/wplus_spelling_export.h"

#include "core/Encoding.h"
#include "editor/SpellService.h"

#include <wplus/PluginApi.h>

#include <vector>

namespace wplus {

// Which words of a line are spell checked. Prose (plain text, Markdown, the text of
// XML/HTML) is checked as text; in code only strings that hold text and comments. Strings that
// are references ("Enum::Entry1", "$this->property", "user_id", "ShowDialog", a single word in
// small letters) are skipped, and in mixed strings the placeholders: "Hallo $username." checks
// "Hallo" only. Also skipped everywhere: URLs, e-mail addresses, paths, words with digits or
// underscores, camelCase, words in capitals (if wanted), Chinese/Japanese/Korean text.
struct SpellScope
{
    bool plainIsText = true; // untokenized text is prose (plain text, Markdown, XML/HTML text)
    bool strings = true;     // text inside strings
    bool comments = true;    // text inside comments
    bool skipCapitals = true; // "HTTP", "TODO"
};

WPLUS_SPELLING_EXPORT std::vector<SpellWord> spellWords(QByteArrayView line, Encoding encoding, const std::vector<Token> &tokens,
                                                        const SpellScope &scope);

// Grammar mistakes in the same text: repeated words ("the the"; German "das das"
// and the like are right), a space before "," or ".", none after "," or ";", two spaces
// between words, a small letter after the end of a sentence (not after abbreviations such as
// "z. B." or "e.g." and ordinals "1."), doubled punctuation (",,", ".." but not "...").
WPLUS_SPELLING_EXPORT std::vector<GrammarIssue> grammarIssues(QByteArrayView line, Encoding encoding,
                                                              const std::vector<Token> &tokens, const SpellScope &scope);

// The scope for a format: prose for plain text, Markdown, XML and HTML; strings and comments
// for everything else.
WPLUS_SPELLING_EXPORT SpellScope spellScopeFor(const QString &formatId);

} // namespace wplus
