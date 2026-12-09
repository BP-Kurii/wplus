#pragma once

#include "core/wplus_core_export.h"

#include <QByteArray>
#include <QByteArrayView>
#include <QString>

namespace wplus {

// Changes only the white space of JSON and XML: indented ("Apply Formatting",
// "Compare Formatted") or on one line ("Remove White Space"). Everything else stays byte
// for byte: strings, numbers (1.0 stays 1.0), key order, comments, entities. Works on the
// document's bytes; the structural characters are ASCII in every in-memory encoding
//.
namespace Reformat {

enum class Style { Pretty, Compact };

struct Options
{
    Style style = Style::Pretty;
    QByteArray indent = "    ";
    QByteArray newline = "\n";
    bool sortKeys = false; // JSON: keys of every object in order (for comparing; drops comments)
    int width = 100;       // decompiled C: longer lines are wrapped where they can be
};

struct Result
{
    bool ok = false;
    QByteArray text;
    QString error; // why the text cannot be reformatted (e.g. unbalanced brackets)
};

WPLUS_CORE_EXPORT Result json(QByteArrayView text, const Options &options);
WPLUS_CORE_EXPORT Result xml(QByteArrayView text, const Options &options);
// Decompiled C of Ghidra and IDA: indented by its braces (case and labels one level
// out, as Ghidra does), at most one empty line in a row, lines longer than `width` wrapped
// before operators or after commas of the outermost parentheses. Strings, comments and the
// tools' comments (/* WARNING: ... */) stay as they are. Pretty only.
WPLUS_CORE_EXPORT Result pseudoC(QByteArrayView text, const Options &options);
// By the id of a format plugin: "json", "xml", "pseudoc"; other formats: not supported.
WPLUS_CORE_EXPORT bool supports(const QString &formatId);
// Whether "Remove White Space" (Style::Compact) works for the format: JSON and XML.
WPLUS_CORE_EXPORT bool supportsCompact(const QString &formatId);
WPLUS_CORE_EXPORT Result byFormat(const QString &formatId, QByteArrayView text, const Options &options);

constexpr qint64 kMaxBytes = 64LL * 1024 * 1024; // larger documents are not reformatted

} // namespace Reformat

} // namespace wplus
