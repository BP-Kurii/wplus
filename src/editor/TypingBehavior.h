#pragma once

#include "editor/EditorSettings.h"
#include "editor/wplus_editor_export.h"

#include <wplus/PluginApi.h>

#include <optional>

namespace wplus {

// The editor behavior switches applied to what a format plugin's Auto-Sign wants to
// do: the plugin proposes, the user's settings decide. Works on any plugin's TypingAction by
// its shape (a pair inserted, a character stepped over, a comma before the new line, ...), so
// the plugin API needs no options. nullopt: the plain key.
enum class TypingKey : quint8 { Character, Newline, Backspace };
WPLUS_EDITOR_EXPORT std::optional<TypingAction> adjustTyping(std::optional<TypingAction> action, TypingKey key,
                                                             char32_t character, const EditorSettings &settings);

} // namespace wplus
