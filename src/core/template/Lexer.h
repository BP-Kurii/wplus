#pragma once

// Tokens and the preprocessor of binary templates. Internal to wplus_core.

#include "core/template/Ast.h"

#include <functional>
#include <optional>

namespace wplus::bt {

enum class Tok : quint8 {
    End,
    Ident,
    Int,
    Float,
    String,
    Punct,
    Pack, // #pragma pack: `i` is the packing in force from here on (0: none)
};

struct Token
{
    Tok kind = Tok::End;
    QByteArray text; // Ident, Punct; String: the bytes
    qint64 i = 0;
    bool isUnsigned = false;
    double f = 0;
    Place place;
};

// Thrown while reading a template; caught by BinaryTemplate::parse.
struct SyntaxError
{
    QString message;
    Place place;
};

using IncludeFn = std::function<std::optional<QString>(const QString &name, const QString &fromFile)>;

// Reads the template and its includes into tokens: comments removed, #include, #define (also
// with parameters), #undef, #if/#ifdef/#ifndef/#elif/#else/#endif, #pragma pack/once applied.
// Other directives (#pragma displayname, #warning, ...) are ignored; #error is an error.
// `files` gets every file read (Place::file indexes it). Throws SyntaxError.
std::vector<Token> preprocess(const QString &source, const QString &fileName, const IncludeFn &include,
                              QStringList *files);

} // namespace wplus::bt
