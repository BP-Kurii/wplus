#pragma once

#include "core/wplus_core_export.h"

#include <QByteArrayView>
#include <QHash>
#include <QList>
#include <QString>

#include <optional>

namespace wplus {

// How a document indents.
struct Indentation
{
    bool tabs = false;
    int size = 0; // spaces per level (with tabs: the tab width to show), 0: unknown

    bool operator==(const Indentation &) const = default;
};

// Guesses the indentation from a sample of the text (whole lines, e.g. the first 256 KB):
// tabs if more lines start with a tab than with spaces; for spaces the most frequent step
// between the indentations of neighbouring lines. nullopt: nothing indented.
WPLUS_CORE_EXPORT std::optional<Indentation> detectIndentation(QByteArrayView text);

// .editorconfig files (https://editorconfig.org): sections with glob patterns and
// properties; the files from the file's folder upward until one says root = true, the
// nearer one winning. Only read, never written.
namespace EditorConfig {

struct Section
{
    QString pattern;
    QList<std::pair<QString, QString>> properties; // keys lower case; values as written
};

struct File
{
    bool root = false;
    QList<Section> sections;
};

WPLUS_CORE_EXPORT File parse(QByteArrayView text);

// Whether `pattern` of a .editorconfig matches `path` (relative to the file's folder, with
// '/'): * ** ? [abc] [!abc] {a,b} {1..3}; a pattern without '/' matches the name in any folder.
WPLUS_CORE_EXPORT bool matches(const QString &pattern, const QString &path);

// The properties for the file at `filePath` (keys and the known values lower case; "unset"
// removes a property). Empty if no .editorconfig applies.
WPLUS_CORE_EXPORT QHash<QString, QString> propertiesFor(const QString &filePath);

// What w+ uses of them.
struct Settings
{
    std::optional<bool> indentTabs; // indent_style: tab (true) or space (false)
    int indentSize = 0;             // indent_size (spaces per level; "tab": the tab width), 0: not set
    int tabWidth = 0;               // tab_width (default: a numeric indent_size), 0: not set
    QString endOfLine;                      // "lf", "crlf", "cr" or empty
    bool trimTrailingWhitespace = false;
    bool insertFinalNewline = false;
};

WPLUS_CORE_EXPORT Settings settingsFrom(const QHash<QString, QString> &properties);

} // namespace EditorConfig

} // namespace wplus
