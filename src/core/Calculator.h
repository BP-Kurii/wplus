#pragma once

#include "core/BinaryTemplate.h"
#include "core/wplus_core_export.h"

#include <QHash>
#include <QString>

namespace wplus {

// The programmer's calculator: C expressions evaluated by the binary template
// interpreter, so its operators, casts, overflow and functions (ReadUInt(0x3C), ...)
// work on the current file, plus variables (`ans`, `cur`, `sel`, the user's own) and "1F40h".
namespace Calculator {

struct Context
{
    QHash<QString, TemplateValue> variables;
    qint64 size = 0;                  // of the file the functions read
    BinaryTemplate::Reader read;      // empty: no file
    bool bigEndian = false;           // for ReadUInt & co.
};

struct Result
{
    TemplateValue value;
    QString assignedTo; // "x = 5": x
    QString error;      // empty: fine
    QStringList output; // Printf
};

// "0x1F40 * 2", "x = cur + 0x10", "(uchar)-1", "ReadUShort(4)"; at most a million steps.
WPLUS_CORE_EXPORT Result evaluate(const QString &text, const Context &context = {});

// The value as an unsigned number of `bits` (8-64); floats are cut to integers.
WPLUS_CORE_EXPORT quint64 truncated(const TemplateValue &value, int bits);
// `bits` as text: base 16 (upper case), 10 (signed: sign-extended from `width` bits), 8 or 2
// (in groups of four).
WPLUS_CORE_EXPORT QString toText(quint64 bits, int base, int width, bool isSigned = false);
// The bytes from the highest down, '.' for unprintable ones ("ABCD" for 0x41424344).
WPLUS_CORE_EXPORT QString characters(quint64 bits, int width);
// The `width / 8` bytes in the given order.
WPLUS_CORE_EXPORT QByteArray bytes(quint64 bits, int width, bool bigEndian);
// A value as one would type it again: decimal (floats with up to 17 digits) or "0x..." when hex.
WPLUS_CORE_EXPORT QString plainText(const TemplateValue &value, bool hex = false);

} // namespace Calculator

} // namespace wplus
