#pragma once

// The parser of binary templates. Internal to wplus_core.

#include "core/template/Lexer.h"

#include <optional>

namespace wplus::bt {

// Fills `program` (whose `files` are set) from the tokens: types, functions, the top-level
// statements. Throws SyntaxError.
void parseProgram(Program &program, std::vector<Token> tokens);

// The type without typedefs, with the array lengths and attributes the typedefs add (outermost
// typedef first) and the name the template uses.
struct ResolvedType
{
    const Type *base = nullptr;
    std::vector<const Expr *> dims;
    std::vector<const Attr *> attrs;
    QByteArray name;
};
ResolvedType resolve(const Type *type);

// A constant expression's value (numbers, enumerators, operators, casts, sizeof of fixed types).
std::optional<qint64> constantValue(const Program &program, const Expr &expr, int pointerSize = 8);
// The size of a type whose size does not depend on the file (nullopt: it does).
std::optional<qint64> staticSize(const Program &program, const Type *type, int pointerSize = 8);

} // namespace wplus::bt
