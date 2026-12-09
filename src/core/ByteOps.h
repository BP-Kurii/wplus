#pragma once

#include "core/wplus_core_export.h"

#include <QByteArray>
#include <QString>

#include <optional>

namespace wplus {

// Byte operations of the hex view, like 010 Editor's: arithmetic and bit operations on
// units of 1, 2, 4 or 8 bytes in either byte order, filling with a pattern, reversing.
namespace ByteOps {

enum class Op {
    Set,         // every unit becomes the operand
    Add,
    Subtract,
    Multiply,
    Divide,      // signed or unsigned
    Modulo,
    And,
    Or,
    Xor,
    Not,         // no operand
    Negate,      // two's complement, no operand
    ShiftLeft,   // by `operand` bits
    ShiftRight,  // logical, arithmetic when signed
    RotateLeft,
    RotateRight,
    SwapOrder,   // the bytes of each unit reversed (LE <-> BE), no operand
    Reverse,     // all bytes in reverse order, no operand
    Fill,        // `pattern` repeated over the bytes
};

struct Options
{
    Op op = Op::Xor;
    int unit = 1;           // 1, 2, 4 or 8 bytes
    bool bigEndian = false;
    bool isSigned = false;  // Divide, Modulo, ShiftRight
    quint64 operand = 0;    // the value (two's complement for negative numbers)
    QByteArray pattern;     // Fill
};

// Whether the operation takes a number.
WPLUS_CORE_EXPORT bool needsOperand(Op op);

// The bytes after the operation. Bytes after the last whole unit stay as they are. nullopt and
// `error` for a division by zero or an empty fill pattern.
WPLUS_CORE_EXPORT std::optional<QByteArray> apply(const QByteArray &bytes, const Options &options, QString *error = nullptr);

// A number as typed: decimal, "0x" hex, "0b" binary, negative; nullopt if it is none or does not
// fit `unit` bytes (signed or unsigned).
WPLUS_CORE_EXPORT std::optional<quint64> parseOperand(const QString &text, int unit);

// Hex bytes ("DE AD BE EF", "deadbeef", "?" not allowed) for a fill pattern; nullopt if invalid.
WPLUS_CORE_EXPORT std::optional<QByteArray> parseHexPattern(const QString &text);

} // namespace ByteOps

} // namespace wplus
