#pragma once

// The syntax tree of a binary template. Internal to wplus_core: not installed.

#include <QByteArray>
#include <QHash>
#include <QString>
#include <QStringList>

#include <deque>
#include <memory>
#include <vector>

namespace wplus::bt {

struct Expr;
struct Stmt;
struct Type;
using ExprP = std::unique_ptr<Expr>;
using StmtP = std::unique_ptr<Stmt>;

// Where something was written: the file (index into Program::files) and the line.
struct Place
{
    int file = 0;
    int line = 0;
};

// ---------------------------------------------------------------- types

enum class TypeKind {
    Void,
    Int,      // also char, bool, enums' storage
    Float,    // float, double, hfloat
    String,   // string: NUL-terminated
    WString,  // wstring: NUL-terminated UTF-16
    Struct,
    Union,
    Enum,
    Typedef,  // `target` with `dims` and `attrs`
    Pointer,  // C headers: an unsigned number of the pointer size
    Special,  // dates and times
};

enum class Special { None, DosDate, DosTime, FileTime, OleTime, TimeT, Time64T };

struct Attr
{
    QByteArray name;
    ExprP value;
};

struct Param
{
    const Type *type = nullptr;
    QByteArray name;
    bool byRef = false;  // `int &x`, arrays `uchar b[]`
    bool isArray = false;
};

struct Type
{
    TypeKind kind = TypeKind::Void;
    QByteArray name;        // "uint", "struct HEADER" is written as "HEADER" with tag set
    int size = 0;           // Int, Float, Special: bytes
    bool isSigned = false;
    bool isChar = false;    // char/uchar arrays are text (only char, as in 010) ...
    bool isText = false;    // ... this one: char, wchar_t
    bool isWide = false;    // wchar_t
    bool isBool = false;
    Special special = Special::None;
    // Struct, Union
    std::vector<Param> params;
    std::shared_ptr<Stmt> body; // a Block; nullptr until defined
    int pack = 0;               // #pragma pack / __attribute__((packed)) in force when defined (0: none)
    // Enum
    const Type *base = nullptr;
    std::vector<std::pair<QByteArray, qint64>> enumerators;
    // Typedef / Pointer
    const Type *target = nullptr;
    std::vector<std::shared_ptr<Expr>> dims; // typedef char ID[4]
    std::vector<std::shared_ptr<Attr>> attrs;
    Place place;
};

// ---------------------------------------------------------------- expressions

enum class ExprKind {
    Int,
    Float,
    String,
    Name,
    This,
    Unary,      // op: - + ! ~ ++ -- (prefix), & (address: ignored)
    Postfix,    // ++ --
    Binary,     // op
    Logical,    // && ||
    Assign,     // op: = += -= ...
    Ternary,
    Call,       // name(args)
    Member,     // kids[0].name
    Index,      // kids[0][kids[1]]
    Cast,       // (type)kids[0]
    SizeofType,
    SizeofExpr,
    Comma,
};

struct Expr
{
    ExprKind kind = ExprKind::Int;
    Place place;
    QByteArray op;
    QByteArray name;
    qint64 i = 0;
    bool isUnsigned = false;
    double f = 0;
    QByteArray s;           // string literals (bytes)
    const Type *type = nullptr;
    std::vector<ExprP> kids;
    int depth = 1; // levels of this tree (the parser limits it: evaluating recurses per level)
};

// ---------------------------------------------------------------- statements

struct Declarator
{
    QByteArray name;
    std::vector<ExprP> dims;     // nullptr: `[]`
    int pointers = 0;            // `T *p` (C headers)
    ExprP bits;                  // `int a : 3`
    ExprP init;                  // locals: `= value`
    std::vector<ExprP> initList; // locals: `= {1, 2, 3}`
    std::vector<ExprP> args;     // struct parameters: `HEADER h(5)`
    bool hasArgs = false;
    std::vector<Attr> attrs;     // <format=hex, comment="...">
    Place place;
};

enum class StmtKind {
    Block,
    Expr,
    Decl,
    If,
    While,
    DoWhile,
    For,
    Switch,
    Case,
    Default,
    Break,
    Continue,
    Return,
    Empty,
};

struct Stmt
{
    StmtKind kind = StmtKind::Empty;
    Place place;
    ExprP expr;              // Expr, Return (may be null), If/While/DoWhile/Switch condition, Case value
    StmtP init;              // For
    ExprP step;              // For
    StmtP body;
    StmtP elseBody;
    std::vector<StmtP> stmts; // Block
    // Decl
    const Type *type = nullptr;
    bool local = false;
    bool isConst = false;
    std::vector<Declarator> decls;
};

struct Function
{
    QByteArray name;
    const Type *returns = nullptr;
    std::vector<Param> params;
    std::shared_ptr<Stmt> body;
    Place place;
};

// ---------------------------------------------------------------- the program

struct Program
{
    QStringList files;                          // [0]: the template, then its includes
    std::deque<std::unique_ptr<Type>> types;    // owns every type
    QHash<QByteArray, const Type *> typeNames;  // typedef names and builtin names
    QHash<QByteArray, const Type *> tags;       // struct/union/enum tags
    QStringList applicable;                     // what the user can apply, in order
    QHash<QByteArray, std::shared_ptr<Function>> functions;
    QHash<QByteArray, qint64> constants;        // enumerators: global names
    std::vector<StmtP> statements;              // the top level
    QString fileMask;
    QString idBytes;

    const Type *voidType = nullptr;
    const Type *intType = nullptr;    // int
    const Type *int64Type = nullptr;
    const Type *uint64Type = nullptr;
    const Type *doubleType = nullptr;
    const Type *stringType = nullptr;
    const Type *charType = nullptr;
    const Type *pointerType = nullptr; // `T *p`: a number of the pointer size
};

} // namespace wplus::bt
