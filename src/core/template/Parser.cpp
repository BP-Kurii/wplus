#include "core/StackBudget.h"
#include "core/template/Parser.h"

#include <QSet>

namespace wplus::bt {

namespace {

Type *newType(Program &p, TypeKind kind, const QByteArray &name)
{
    p.types.push_back(std::make_unique<Type>());
    Type *type = p.types.back().get();
    type->kind = kind;
    type->name = name;
    return type;
}

void addBuiltinTypes(Program &p)
{
    auto number = [&](std::initializer_list<const char *> names, int size, bool isSigned, bool isChar = false) {
        Type *type = newType(p, TypeKind::Int, *names.begin());
        type->size = size;
        type->isSigned = isSigned;
        type->isChar = isChar;
        type->isText = isChar;
        for (const char *name : names)
            p.typeNames.insert(name, type);
        return type;
    };
    p.charType = number({"char", "CHAR", "int8", "INT8", "int8_t", "byte", "sbyte", "SBYTE", "__int8"}, 1, true, true);
    number({"uchar", "UCHAR", "ubyte", "UBYTE", "uint8", "UINT8", "uint8_t", "BYTE", "undefined", "undefined1",
            "unsigned __int8"},
           1, false);
    number({"short", "SHORT", "int16", "INT16", "int16_t", "__int16"}, 2, true);
    number({"ushort", "USHORT", "uint16", "UINT16", "uint16_t", "WORD", "word", "undefined2"}, 2, false);
    p.intType = number({"int", "INT", "int32", "INT32", "int32_t", "long", "LONG", "BOOL", "__int32", "LONG32", "INT_PTR32"}, 4, true);
    number({"uint", "UINT", "uint32", "UINT32", "uint32_t", "ulong", "ULONG", "DWORD", "dword", "DWORD32", "ULONG32",
            "undefined4"},
           4, false);
    p.int64Type = number({"int64", "INT64", "int64_t", "__int64", "quad", "QUAD", "LONGLONG", "longlong", "LONG64"}, 8, true);
    p.uint64Type = number({"uint64", "UINT64", "uint64_t", "__uint64", "uquad", "UQUAD", "QWORD", "qword", "ULONGLONG",
                           "ulonglong", "DWORD64", "ULONG64", "undefined8"},
                          8, false);
    Type *boolean = number({"bool", "BOOLEAN", "_Bool"}, 1, false);
    boolean->isBool = true;
    Type *wide = number({"wchar_t", "WCHAR", "char16_t"}, 2, false);
    wide->isText = true;
    wide->isWide = true;

    auto real = [&](std::initializer_list<const char *> names, int size) {
        Type *type = newType(p, TypeKind::Float, *names.begin());
        type->size = size;
        type->isSigned = true;
        for (const char *name : names)
            p.typeNames.insert(name, type);
        return type;
    };
    real({"float", "FLOAT"}, 4);
    p.doubleType = real({"double", "DOUBLE"}, 8);
    real({"hfloat", "HFLOAT"}, 2);

    p.stringType = newType(p, TypeKind::String, "string");
    p.typeNames.insert("string", p.stringType);
    p.typeNames.insert("wstring", newType(p, TypeKind::WString, "wstring"));
    p.voidType = newType(p, TypeKind::Void, "void");
    p.typeNames.insert("void", p.voidType);
    p.typeNames.insert("VOID", p.voidType);

    auto special = [&](const char *name, Special which, int size) {
        Type *type = newType(p, TypeKind::Special, name);
        type->special = which;
        type->size = size;
        p.typeNames.insert(name, type);
    };
    special("DOSDATE", Special::DosDate, 2);
    special("DOSTIME", Special::DosTime, 2);
    special("FILETIME", Special::FileTime, 8);
    special("OLETIME", Special::OleTime, 8);
    special("time_t", Special::TimeT, 4);
    special("time64_t", Special::Time64T, 8);

    Type *pointer = newType(p, TypeKind::Pointer, "pointer");
    pointer->target = p.voidType;
    p.pointerType = pointer;
    for (const char *name : {"size_t", "SIZE_T", "ULONG_PTR", "UINT_PTR", "DWORD_PTR", "uintptr_t", "HANDLE", "PVOID",
                             "LPVOID", "LPCVOID", "HMODULE", "HINSTANCE", "HWND", "LONG_PTR", "INT_PTR", "intptr_t",
                             "ptrdiff_t", "ssize_t", "pointer"})
        p.typeNames.insert(name, pointer);
}

const QSet<QByteArray> &qualifiers()
{
    static const QSet<QByteArray> set = {"const", "volatile", "static", "register", "extern", "inline", "__inline",
                                         "__forceinline", "__unaligned", "__ptr64", "__ptr32", "__restrict", "restrict",
                                         "mutable", "near", "far", "__near", "__far", "CONST", "UNALIGNED", "__cdecl",
                                         "__stdcall", "__fastcall", "WINAPI", "CALLBACK", "NTAPI", "APIENTRY", "local"};
    return set;
}

const QSet<QByteArray> &cWords()
{
    static const QSet<QByteArray> set = {"unsigned", "signed", "short", "long", "int", "char", "double", "float"};
    return set;
}

const QSet<QByteArray> &skippedWithParens()
{
    static const QSet<QByteArray> set = {"__attribute__", "__declspec", "alignas", "_Alignas", "__align"};
    return set;
}

class Parser
{
public:
    Parser(Program &program, std::vector<Token> tokens)
        : p(program)
        , t(std::move(tokens))
    {
    }

    void run()
    {
        while (!atEnd()) {
            StmtP stmt = statement(true);
            if (stmt && stmt->kind != StmtKind::Empty)
                p.statements.push_back(std::move(stmt));
        }
    }

private:
    // ------------------------------------------------------------ tokens

    const Token &cur() const { return t[k]; }
    const Token &at(size_t n) const { return t[std::min(k + n, t.size() - 1)]; }
    bool atEnd() const { return cur().kind == Tok::End; }
    bool isP(const char *punct, size_t n = 0) const { return at(n).kind == Tok::Punct && at(n).text == punct; }
    bool isW(const char *word, size_t n = 0) const { return at(n).kind == Tok::Ident && at(n).text == word; }
    Place place() const { return cur().place; }

    [[noreturn]] void fail(const QString &message) const { throw SyntaxError{message, place()}; }

    // Templates come from other people: "((((", "- - - -", "a = b = c = ..." and nested
    // blocks recurse here, long chains ("1+1+1+...") make deep trees that the interpreter
    // recurses through. Both are limited, so neither runs out of stack (worker threads have
    // 1 MB on Windows).
    static constexpr int kMaxNesting = 100; // parentheses and calls count twice (assignment, unary)
    static constexpr int kMaxExpressionDepth = 500;
    struct Nesting
    {
        explicit Nesting(Parser &parser)
            : m_parser(parser)
        {
            if (++m_parser.m_nesting > kMaxNesting || m_parser.m_stack.exhausted()) {
                --m_parser.m_nesting;
                m_parser.fail(QStringLiteral("Nested too deeply."));
            }
        }
        ~Nesting() { --m_parser.m_nesting; }
        Nesting(const Nesting &) = delete;
        Nesting &operator=(const Nesting &) = delete;
        Parser &m_parser;
    };
    int m_nesting = 0;
    StackBudget m_stack; // from where parsing started

    void adopt(Expr &parent, ExprP kid)
    {
        if (kid) {
            parent.depth = std::max(parent.depth, kid->depth + 1);
            if (parent.depth > kMaxExpressionDepth)
                fail(QStringLiteral("The expression is nested too deeply."));
        }
        parent.kids.push_back(std::move(kid));
    }

    QString describe(const Token &token) const
    {
        switch (token.kind) {
        case Tok::End: return QStringLiteral("the end of the file");
        case Tok::Int: return QString::number(token.i);
        case Tok::Float: return QString::number(token.f);
        case Tok::String: return QStringLiteral("\"%1\"").arg(QString::fromUtf8(token.text));
        default: return QStringLiteral("'%1'").arg(QString::fromUtf8(token.text));
        }
    }

    void expect(const char *punct)
    {
        if (!isP(punct))
            fail(QStringLiteral("'%1' expected, found %2.").arg(QLatin1String(punct), describe(cur())));
        ++k;
    }

    bool accept(const char *punct)
    {
        if (!isP(punct))
            return false;
        ++k;
        return true;
    }

    QByteArray identifier(const char *what)
    {
        if (cur().kind != Tok::Ident)
            fail(QStringLiteral("%1 expected, found %2.").arg(QLatin1String(what), describe(cur())));
        return t[k++].text;
    }

    // Skips `( ... )` after __attribute__ and friends; true if it said "packed".
    bool skipParens()
    {
        bool packed = false;
        if (!isP("("))
            return false;
        int level = 0;
        do {
            if (isP("("))
                ++level;
            else if (isP(")"))
                --level;
            else if (isW("packed") || isW("__packed__"))
                packed = true;
            else if (atEnd())
                fail(QStringLiteral("')' is missing."));
            ++k;
        } while (level > 0);
        return packed;
    }

    // __attribute__((packed)), __declspec(...), alignas(...), __packed; true if packed.
    bool skipAttributes()
    {
        bool packed = false;
        while (true) {
            if (cur().kind == Tok::Ident && skippedWithParens().contains(cur().text)) {
                ++k;
                packed = skipParens() || packed;
            } else if (isW("__packed") || isW("_packed")) {
                ++k;
                packed = true;
            } else {
                return packed;
            }
        }
    }

    // ------------------------------------------------------------ types

    bool isTypeStart(size_t n = 0) const
    {
        const Token &token = at(n);
        if (token.kind != Tok::Ident)
            return false;
        const QByteArray &w = token.text;
        if (w == "struct" || w == "union" || w == "enum" || cWords().contains(w) || p.typeNames.contains(w))
            return true;
        if (qualifiers().contains(w) || skippedWithParens().contains(w))
            return isTypeStart(n + 1) || (skippedWithParens().contains(w)); // "const x" is no type
        return false;
    }

    const Type *typeSpec(bool *isLocal = nullptr, bool *isConst = nullptr)
    {
        while (true) {
            if (cur().kind == Tok::Ident && qualifiers().contains(cur().text)) {
                if (isW("local") && isLocal)
                    *isLocal = true;
                if (isW("const") && isConst)
                    *isConst = true;
                ++k;
            } else if (cur().kind == Tok::Ident && skippedWithParens().contains(cur().text)) {
                skipAttributes();
            } else {
                break;
            }
        }
        const Type *type = nullptr;
        if (isW("struct") || isW("union") || isW("class")) {
            type = structType();
        } else if (isW("enum")) {
            type = enumType();
        } else if (cur().kind == Tok::Ident && cWords().contains(cur().text)) {
            type = cType();
        } else if (cur().kind == Tok::Ident && p.typeNames.contains(cur().text)) {
            type = p.typeNames.value(t[k++].text);
        } else {
            fail(QStringLiteral("A type expected, found %1.").arg(describe(cur())));
        }
        while (cur().kind == Tok::Ident && (qualifiers().contains(cur().text) && !isW("local"))) {
            if (isW("const") && isConst)
                *isConst = true;
            ++k;
        }
        return type;
    }

    // unsigned long long, short int, signed char, long double, ...
    const Type *cType()
    {
        int isUnsigned = 0;
        int isSigned = 0;
        int shorts = 0;
        int longs = 0;
        bool hasChar = false;
        bool hasInt = false;
        bool hasDouble = false;
        bool hasFloat = false;
        while (cur().kind == Tok::Ident && cWords().contains(cur().text)) {
            const QByteArray w = t[k++].text;
            if (w == "unsigned") ++isUnsigned;
            else if (w == "signed") ++isSigned;
            else if (w == "short") ++shorts;
            else if (w == "long") ++longs;
            else if (w == "char") hasChar = true;
            else if (w == "int") hasInt = true;
            else if (w == "double") hasDouble = true;
            else if (w == "float") hasFloat = true;
            // `unsigned DWORD` does not exist, but `unsigned __int64` does
        }
        Q_UNUSED(hasInt);
        if (hasFloat)
            return p.typeNames.value("float");
        if (hasDouble)
            return p.doubleType;
        if (hasChar)
            return p.typeNames.value(isUnsigned ? "uchar" : "char");
        if (isW("__int64")) {
            ++k;
            return isUnsigned ? p.uint64Type : p.int64Type;
        }
        if (isW("__int8") || isW("__int16") || isW("__int32")) {
            const QByteArray w = t[k++].text;
            const QByteArray name = w == "__int8" ? "char" : w == "__int16" ? "short" : "int";
            return p.typeNames.value(isUnsigned ? "u" + name : name);
        }
        Q_UNUSED(isSigned);
        if (shorts)
            return p.typeNames.value(isUnsigned ? "ushort" : "short");
        if (longs >= 2)
            return isUnsigned ? p.uint64Type : p.int64Type;
        return p.typeNames.value(isUnsigned ? "uint" : "int");
    }

    const Type *structType()
    {
        const bool isUnion = isW("union");
        const Place where = place();
        ++k;
        bool packed = skipAttributes();
        QByteArray tag;
        if (cur().kind == Tok::Ident && !skippedWithParens().contains(cur().text))
            tag = t[k++].text;
        packed = skipAttributes() || packed;
        if (!isP("{") && !isP("(")) {
            if (tag.isEmpty())
                fail(QStringLiteral("A struct needs a name or a body."));
            // A use (or forward declaration): struct HEADER h; also a typedef'd name.
            if (const Type *known = p.tags.value(tag))
                return known;
            if (const Type *known = p.typeNames.value(tag); known && !isW("(", 0))
                return known;
            Type *type = newType(p, isUnion ? TypeKind::Union : TypeKind::Struct, tag);
            type->place = where;
            p.tags.insert(tag, type);
            if (!p.typeNames.contains(tag))
                p.typeNames.insert(tag, type);
            return type;
        }
        Type *type = nullptr;
        if (!tag.isEmpty()) {
            if (const Type *known = p.tags.value(tag)) {
                if (known->body)
                    throw SyntaxError{QStringLiteral("struct %1 is defined twice.").arg(QString::fromUtf8(tag)), where};
                type = const_cast<Type *>(known);
                type->kind = isUnion ? TypeKind::Union : TypeKind::Struct;
            }
        }
        if (!type) {
            type = newType(p, isUnion ? TypeKind::Union : TypeKind::Struct, tag);
            if (!tag.isEmpty()) {
                p.tags.insert(tag, type);
                if (!p.typeNames.contains(tag))
                    p.typeNames.insert(tag, type);
            }
        }
        type->place = where;
        if (accept("(")) { // struct parameters
            if (!isP(")")) {
                do {
                    type->params.push_back(param());
                } while (accept(","));
            }
            expect(")");
        }
        expect("{");
        auto body = std::make_shared<Stmt>();
        body->kind = StmtKind::Block;
        body->place = where;
        type->pack = m_pack;
        while (!isP("}")) {
            if (atEnd())
                throw SyntaxError{QStringLiteral("'}' is missing at the end of the struct."), where};
            StmtP stmt = statement(false);
            if (stmt && stmt->kind != StmtKind::Empty)
                body->stmts.push_back(std::move(stmt));
        }
        ++k;
        packed = skipAttributes() || packed;
        if (packed)
            type->pack = 1;
        type->body = body;
        if (!tag.isEmpty())
            addApplicable(tag);
        return type;
    }

    const Type *enumType()
    {
        const Place where = place();
        ++k;
        if (isW("class") || isW("struct"))
            ++k;
        const Type *base = p.intType;
        if (accept("<")) {
            base = typeSpec();
            expect(">");
        }
        QByteArray tag;
        if (cur().kind == Tok::Ident)
            tag = t[k++].text;
        if (accept(":"))
            base = typeSpec();
        if (!isP("{")) {
            if (tag.isEmpty())
                fail(QStringLiteral("An enum needs a name or a body."));
            if (const Type *known = p.tags.value(tag))
                return known;
            if (const Type *known = p.typeNames.value(tag))
                return known;
            fail(QStringLiteral("The enum %1 is not defined.").arg(QString::fromUtf8(tag)));
        }
        Type *type = newType(p, TypeKind::Enum, tag);
        type->place = where;
        while (resolve(base).base && resolve(base).base->kind == TypeKind::Enum)
            base = resolve(base).base->base;
        type->base = base;
        expect("{");
        qint64 next = 0;
        while (!isP("}")) {
            const QByteArray name = identifier("A name");
            if (accept("=")) {
                ExprP value = assignment();
                const std::optional<qint64> v = constantValue(p, *value);
                if (!v)
                    fail(QStringLiteral("The value of %1 must be a constant.").arg(QString::fromUtf8(name)));
                next = *v;
            }
            type->enumerators.emplace_back(name, next);
            p.constants.insert(name, next);
            ++next;
            if (!accept(","))
                break;
        }
        expect("}");
        if (!tag.isEmpty()) {
            p.tags.insert(tag, type);
            if (!p.typeNames.contains(tag))
                p.typeNames.insert(tag, type);
            addApplicable(tag);
        }
        return type;
    }

    void addApplicable(const QByteArray &name)
    {
        const QString text = QString::fromUtf8(name);
        if (!p.applicable.contains(text))
            p.applicable.append(text);
    }

    Param param()
    {
        Param param;
        bool isConst = false;
        param.type = typeSpec(nullptr, &isConst);
        while (accept("*"))
            param.type = p.pointerType;
        if (accept("&"))
            param.byRef = true;
        if (cur().kind == Tok::Ident)
            param.name = t[k++].text;
        if (accept("[")) {
            if (!isP("]"))
                assignment(); // a length is allowed, but the array is passed whole
            expect("]");
            param.isArray = true;
            param.byRef = true;
        }
        return param;
    }

    // ------------------------------------------------------------ declarations

    std::vector<Attr> attributes()
    {
        std::vector<Attr> attrs;
        if (!accept("<"))
            return attrs;
        do {
            Attr attr;
            attr.name = identifier("An attribute name");
            if (accept("=")) {
                const bool previous = m_noGreater;
                m_noGreater = true;
                attr.value = assignment();
                m_noGreater = previous;
            }
            attrs.push_back(std::move(attr));
        } while (accept(","));
        expect(">");
        return attrs;
    }

    // The part of a declarator before its name: pointers and function pointers `(*name)(...)`.
    void declaratorName(Declarator *d)
    {
        while (true) {
            if (accept("*")) {
                ++d->pointers;
            } else if (cur().kind == Tok::Ident && qualifiers().contains(cur().text) && !isW("local")) {
                ++k;
            } else if (cur().kind == Tok::Ident && skippedWithParens().contains(cur().text)) {
                skipAttributes();
            } else {
                break;
            }
        }
        if (isP("(") && (isP("*", 1) || (at(1).kind == Tok::Ident && qualifiers().contains(at(1).text) && isP("*", 2)))) {
            // A function pointer: (*name)(params) is a pointer.
            ++k;
            while (!isP("*"))
                ++k;
            while (accept("*"))
                ;
            d->pointers = std::max(d->pointers, 0) + 1;
            d->name = identifier("A name");
            while (isP("["))
                dimension(d);
            expect(")");
            skipParens();
            return;
        }
        d->name = identifier("A name");
    }

    void dimension(Declarator *d)
    {
        expect("[");
        if (accept("]")) {
            d->dims.push_back(nullptr);
            return;
        }
        d->dims.push_back(expression());
        expect("]");
    }

    Declarator declarator(bool allowInit)
    {
        Declarator d;
        d.place = place();
        declaratorName(&d);
        while (isP("["))
            dimension(&d);
        if (accept(":"))
            d.bits = ternary();
        if (isP("(")) {
            ++k;
            d.hasArgs = true;
            if (!isP(")")) {
                do {
                    d.args.push_back(assignment());
                } while (accept(","));
            }
            expect(")");
        }
        skipAttributes();
        if (allowInit && accept("=")) {
            if (accept("{")) {
                while (!isP("}")) {
                    d.initList.push_back(assignment());
                    if (!accept(","))
                        break;
                }
                expect("}");
            } else {
                d.init = assignment();
            }
        }
        d.attrs = attributes();
        return d;
    }

    StmtP typedefStatement()
    {
        ++k; // typedef
        const Type *target = typeSpec();
        if (accept(";")) // typedef struct X {...};
            return emptyStatement();
        do {
            Declarator d;
            d.place = place();
            declaratorName(&d);
            while (isP("["))
                dimension(&d);
            skipAttributes();
            d.attrs = attributes();
            Type *type = newType(p, TypeKind::Typedef, d.name);
            type->place = d.place;
            type->target = d.pointers > 0 ? p.pointerType : target;
            for (ExprP &dim : d.dims) {
                if (!dim)
                    throw SyntaxError{QStringLiteral("A typedef needs the length of its array."), d.place};
                type->dims.push_back(std::shared_ptr<Expr>(std::move(dim)));
            }
            for (Attr &attr : d.attrs) {
                auto shared = std::make_shared<Attr>();
                shared->name = attr.name;
                shared->value = std::move(attr.value);
                type->attrs.push_back(shared);
            }
            if (d.name != target->name || target->kind == TypeKind::Typedef || !p.tags.contains(d.name))
                p.typeNames.insert(d.name, type);
            const ResolvedType resolved = resolve(type);
            const TypeKind kind = resolved.base ? resolved.base->kind : TypeKind::Void;
            if (d.pointers == 0
                && (kind == TypeKind::Struct || kind == TypeKind::Union || kind == TypeKind::Enum || !resolved.dims.empty()))
                addApplicable(d.name);
        } while (accept(","));
        expect(";");
        return emptyStatement();
    }

    StmtP emptyStatement()
    {
        auto stmt = std::make_unique<Stmt>();
        stmt->kind = StmtKind::Empty;
        stmt->place = place();
        return stmt;
    }

    // After the type and the name: `(` starts a function (or its prototype), not struct arguments.
    bool functionFollows() const
    {
        if (!isP("(", 1) || at(0).kind != Tok::Ident)
            return false;
        if (isP(")", 2)) { // f() or HEADER h(): look past the parentheses
            return isP("{", 3) || isP(";", 3);
        }
        if (isW("void", 2) && isP(")", 3))
            return true;
        if (!isTypeStart(2))
            return false;
        // a type name could also be a value: HEADER h(DWORD) is rare; a type is a parameter
        return true;
    }

    StmtP declaration(bool topLevel)
    {
        auto stmt = std::make_unique<Stmt>();
        stmt->kind = StmtKind::Decl;
        stmt->place = place();
        bool isLocal = false;
        bool isConst = false;
        const Type *type = typeSpec(&isLocal, &isConst);
        stmt->type = type;
        stmt->local = isLocal;
        stmt->isConst = isConst;
        if (accept(";")) {
            stmt->kind = StmtKind::Empty; // struct X {...}; or enum E {...};
            return stmt;
        }
        // A function: type name(params) { ... }
        size_t pointerSkip = 0;
        while (isP("*", pointerSkip) || isP("&", pointerSkip))
            ++pointerSkip;
        if (topLevel) {
            const size_t saved = k;
            k += pointerSkip;
            if (functionFollows()) {
                function(pointerSkip > 0 ? p.pointerType : type);
                return emptyStatement();
            }
            k = saved;
        }
        do {
            stmt->decls.push_back(declarator(true));
        } while (accept(","));
        expect(";");
        return stmt;
    }

    void function(const Type *returns)
    {
        auto fn = std::make_shared<Function>();
        fn->place = place();
        fn->returns = returns;
        fn->name = identifier("A function name");
        expect("(");
        if (isW("void") && isP(")", 1))
            ++k;
        if (!isP(")")) {
            do {
                if (accept("..."))
                    break;
                fn->params.push_back(param());
            } while (accept(","));
        }
        expect(")");
        skipAttributes();
        if (accept(";")) // a prototype
            return;
        if (!isP("{"))
            fail(QStringLiteral("'{' expected after the function's parameters."));
        fn->body = std::shared_ptr<Stmt>(block().release());
        p.functions.insert(fn->name, fn);
    }

    // ------------------------------------------------------------ statements

    StmtP block()
    {
        auto stmt = std::make_unique<Stmt>();
        stmt->kind = StmtKind::Block;
        stmt->place = place();
        expect("{");
        while (!isP("}")) {
            if (atEnd())
                throw SyntaxError{QStringLiteral("'}' is missing."), stmt->place};
            StmtP inner = statement(false);
            if (inner && inner->kind != StmtKind::Empty)
                stmt->stmts.push_back(std::move(inner));
        }
        ++k;
        return stmt;
    }

    StmtP statement(bool topLevel)
    {
        const Nesting nesting(*this);
        if (cur().kind == Tok::Pack) {
            m_pack = int(cur().i);
            ++k;
            return emptyStatement();
        }
        if (isP("{"))
            return block();
        if (accept(";"))
            return emptyStatement();
        auto stmt = std::make_unique<Stmt>();
        stmt->place = place();
        if (cur().kind == Tok::Ident) {
            const QByteArray w = cur().text;
            if (w == "typedef")
                return typedefStatement();
            if (w == "extern" && at(1).kind == Tok::String) { // extern "C" { ... }
                k += 2;
                if (!isP("{"))
                    return statement(topLevel);
                ++k;
                stmt->kind = StmtKind::Block;
                while (!isP("}")) {
                    if (atEnd())
                        fail(QStringLiteral("'}' is missing."));
                    StmtP inner = statement(topLevel);
                    if (inner && inner->kind != StmtKind::Empty)
                        stmt->stmts.push_back(std::move(inner));
                }
                ++k;
                if (topLevel) { // keep the top level flat: its declarations are global
                    for (StmtP &inner : stmt->stmts)
                        p.statements.push_back(std::move(inner));
                    return emptyStatement();
                }
                return stmt;
            }
            if (w == "if") {
                ++k;
                stmt->kind = StmtKind::If;
                expect("(");
                stmt->expr = expression();
                expect(")");
                stmt->body = statement(false);
                if (isW("else")) {
                    ++k;
                    stmt->elseBody = statement(false);
                }
                return stmt;
            }
            if (w == "while") {
                ++k;
                stmt->kind = StmtKind::While;
                expect("(");
                stmt->expr = expression();
                expect(")");
                stmt->body = statement(false);
                return stmt;
            }
            if (w == "do") {
                ++k;
                stmt->kind = StmtKind::DoWhile;
                stmt->body = statement(false);
                if (!isW("while"))
                    fail(QStringLiteral("'while' expected after the do block."));
                ++k;
                expect("(");
                stmt->expr = expression();
                expect(")");
                expect(";");
                return stmt;
            }
            if (w == "for") {
                ++k;
                stmt->kind = StmtKind::For;
                expect("(");
                if (!accept(";")) {
                    if (isTypeStart())
                        stmt->init = declaration(false);
                    else {
                        auto init = std::make_unique<Stmt>();
                        init->kind = StmtKind::Expr;
                        init->place = place();
                        init->expr = expression();
                        expect(";");
                        stmt->init = std::move(init);
                    }
                }
                if (!isP(";"))
                    stmt->expr = expression();
                expect(";");
                if (!isP(")"))
                    stmt->step = expression();
                expect(")");
                stmt->body = statement(false);
                return stmt;
            }
            if (w == "switch") {
                ++k;
                stmt->kind = StmtKind::Switch;
                expect("(");
                stmt->expr = expression();
                expect(")");
                stmt->body = statement(false);
                return stmt;
            }
            if (w == "case") {
                ++k;
                stmt->kind = StmtKind::Case;
                stmt->expr = ternary();
                expect(":");
                return stmt;
            }
            if (w == "default" && isP(":", 1)) {
                k += 2;
                stmt->kind = StmtKind::Default;
                return stmt;
            }
            if (w == "break" || w == "continue") {
                ++k;
                stmt->kind = w == "break" ? StmtKind::Break : StmtKind::Continue;
                expect(";");
                return stmt;
            }
            if (w == "return") {
                ++k;
                stmt->kind = StmtKind::Return;
                if (!isP(";"))
                    stmt->expr = expression();
                expect(";");
                return stmt;
            }
            if (isTypeStart())
                return declaration(topLevel);
        }
        stmt->kind = StmtKind::Expr;
        stmt->expr = expression();
        expect(";");
        return stmt;
    }

    // ------------------------------------------------------------ expressions

    ExprP make(ExprKind kind, Place where)
    {
        auto e = std::make_unique<Expr>();
        e->kind = kind;
        e->place = where;
        return e;
    }

    ExprP expression()
    {
        ExprP left = assignment();
        if (!isP(","))
            return left;
        ExprP comma = make(ExprKind::Comma, left->place);
        adopt(*comma, std::move(left));
        while (accept(","))
            adopt(*comma, assignment());
        return comma;
    }

    ExprP assignment()
    {
        const Nesting nesting(*this);
        ExprP left = ternary();
        static const QSet<QByteArray> ops = {"=", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "<<=", ">>="};
        if (cur().kind == Tok::Punct && ops.contains(cur().text) && !(m_noGreater && cur().text == ">>=")) {
            ExprP e = make(ExprKind::Assign, place());
            e->op = t[k++].text;
            adopt(*e, std::move(left));
            adopt(*e, assignment());
            return e;
        }
        return left;
    }

    ExprP ternary()
    {
        ExprP cond = binary(0);
        if (!isP("?"))
            return cond;
        ExprP e = make(ExprKind::Ternary, place());
        ++k;
        adopt(*e, std::move(cond));
        adopt(*e, expression());
        expect(":");
        adopt(*e, assignment());
        return e;
    }

    ExprP binary(int level)
    {
        static const std::vector<std::vector<QByteArray>> kLevels = {
            {"||"}, {"&&"}, {"|"}, {"^"}, {"&"}, {"==", "!="}, {"<", ">", "<=", ">="}, {"<<", ">>"}, {"+", "-"}, {"*", "/", "%"}};
        if (level >= int(kLevels.size()))
            return unary();
        ExprP left = binary(level + 1);
        while (cur().kind == Tok::Punct) {
            const QByteArray op = cur().text;
            const auto &ops = kLevels[size_t(level)];
            if (std::find(ops.begin(), ops.end(), op) == ops.end())
                break;
            if (m_noGreater && (op == ">" || op == ">>" || op == ">="))
                break;
            ExprP e = make(level <= 1 ? ExprKind::Logical : ExprKind::Binary, place());
            ++k;
            e->op = op;
            adopt(*e, std::move(left));
            adopt(*e, binary(level + 1));
            left = std::move(e);
        }
        return left;
    }

    // '(' type ')' : a cast
    bool castFollows() const
    {
        if (!isP("(") || !isTypeStart(1))
            return false;
        // (x) where x is also a variable name: types win; but (HEADER) h is not valid C anyway
        return true;
    }

    const Type *castType()
    {
        expect("(");
        const Type *type = typeSpec();
        while (accept("*"))
            type = p.pointerType;
        expect(")");
        return type;
    }

    ExprP unary()
    {
        const Nesting nesting(*this);
        const Place where = place();
        if (cur().kind == Tok::Punct) {
            const QByteArray op = cur().text;
            if (op == "-" || op == "+" || op == "!" || op == "~" || op == "++" || op == "--" || op == "&" || op == "*") {
                ++k;
                ExprP e = make(ExprKind::Unary, where);
                e->op = op;
                adopt(*e, unary());
                return e;
            }
            if (castFollows()) {
                ExprP e = make(ExprKind::Cast, where);
                e->type = castType();
                adopt(*e, unary());
                return e;
            }
        }
        if (isW("sizeof")) {
            ++k;
            if (isP("(") && isTypeStart(1)) {
                ExprP e = make(ExprKind::SizeofType, where);
                ++k;
                e->type = typeSpec();
                while (accept("*"))
                    e->type = p.pointerType;
                if (accept("[")) { // sizeof(int[4])
                    adopt(*e, expression());
                    expect("]");
                }
                expect(")");
                return e;
            }
            ExprP e = make(ExprKind::SizeofExpr, where);
            adopt(*e, unary());
            return e;
        }
        return postfix(primary());
    }

    ExprP postfix(ExprP e)
    {
        while (true) {
            const Place where = place();
            if (accept("[")) {
                ExprP index = make(ExprKind::Index, where);
                adopt(*index, std::move(e));
                const bool previous = m_noGreater;
                m_noGreater = false;
                adopt(*index, expression());
                m_noGreater = previous;
                expect("]");
                e = std::move(index);
            } else if (accept(".") || accept("->")) {
                ExprP member = make(ExprKind::Member, where);
                member->name = identifier("A member name");
                adopt(*member, std::move(e));
                e = std::move(member);
            } else if (isP("(") && e->kind == ExprKind::Name) {
                ++k;
                ExprP call = make(ExprKind::Call, e->place);
                call->name = e->name;
                const bool previous = m_noGreater;
                m_noGreater = false;
                if (!isP(")")) {
                    do {
                        adopt(*call, assignment());
                    } while (accept(","));
                }
                m_noGreater = previous;
                expect(")");
                e = std::move(call);
            } else if (isP("++") || isP("--")) {
                ExprP post = make(ExprKind::Postfix, where);
                post->op = t[k++].text;
                adopt(*post, std::move(e));
                e = std::move(post);
            } else {
                return e;
            }
        }
    }

    ExprP primary()
    {
        const Token &token = cur();
        const Place where = token.place;
        switch (token.kind) {
        case Tok::Int: {
            ExprP e = make(ExprKind::Int, where);
            e->i = token.i;
            e->isUnsigned = token.isUnsigned;
            ++k;
            return e;
        }
        case Tok::Float: {
            ExprP e = make(ExprKind::Float, where);
            e->f = token.f;
            ++k;
            return e;
        }
        case Tok::String: {
            ExprP e = make(ExprKind::String, where);
            while (cur().kind == Tok::String) // "a" "b"
                e->s += t[k++].text;
            return e;
        }
        case Tok::Ident: {
            if (token.text == "this") {
                ++k;
                return make(ExprKind::This, where);
            }
            ExprP e = make(ExprKind::Name, where);
            e->name = token.text;
            ++k;
            return e;
        }
        case Tok::Punct:
            if (token.text == "(") {
                ++k;
                const bool previous = m_noGreater;
                m_noGreater = false;
                ExprP e = expression();
                m_noGreater = previous;
                expect(")");
                return e;
            }
            break;
        default: break;
        }
        fail(QStringLiteral("Unexpected %1.").arg(describe(token)));
    }

    Program &p;
    std::vector<Token> t;
    size_t k = 0;
    int m_pack = 0;
    bool m_noGreater = false;
};

// ---------------------------------------------------------------- static sizes

std::optional<qint64> structSize(const Program &program, const Type *type, int pointerSize, int depth);

std::optional<qint64> sizeOf(const Program &program, const Type *type, int pointerSize, int depth)
{
    if (!type || depth > 64)
        return std::nullopt;
    const ResolvedType r = resolve(type);
    if (!r.base)
        return std::nullopt;
    qint64 count = 1;
    for (const Expr *dim : r.dims) {
        const std::optional<qint64> n = dim ? constantValue(program, *dim, pointerSize) : std::nullopt;
        if (!n || *n < 0)
            return std::nullopt;
        count *= *n;
    }
    std::optional<qint64> one;
    switch (r.base->kind) {
    case TypeKind::Int:
    case TypeKind::Float:
    case TypeKind::Special: one = r.base->size; break;
    case TypeKind::Pointer: one = pointerSize; break;
    case TypeKind::Enum: one = sizeOf(program, r.base->base, pointerSize, depth + 1); break;
    case TypeKind::Struct:
    case TypeKind::Union: one = structSize(program, r.base, pointerSize, depth + 1); break;
    default: return std::nullopt;
    }
    if (!one)
        return std::nullopt;
    return *one * count;
}

std::optional<qint64> structSize(const Program &program, const Type *type, int pointerSize, int depth)
{
    if (!type->body || !type->params.empty())
        return std::nullopt;
    const bool isUnion = type->kind == TypeKind::Union;
    qint64 total = 0;
    // bitfields: the open unit
    qint64 unitSize = 0;
    int unitBits = 0;
    for (const StmtP &stmt : type->body->stmts) {
        if (stmt->kind == StmtKind::Empty || (stmt->kind == StmtKind::Decl && stmt->local))
            continue;
        if (stmt->kind != StmtKind::Decl)
            return std::nullopt; // control flow: depends on the file
        for (const Declarator &d : stmt->decls) {
            if (d.hasArgs)
                return std::nullopt;
            std::optional<qint64> size = d.pointers > 0 ? std::optional<qint64>(pointerSize)
                                                        : sizeOf(program, stmt->type, pointerSize, depth);
            if (!size)
                return std::nullopt;
            if (d.bits) {
                const std::optional<qint64> bits = constantValue(program, *d.bits, pointerSize);
                if (!bits || *bits < 0 || *bits > *size * 8)
                    return std::nullopt;
                if (isUnion) {
                    total = std::max(total, *size);
                    continue;
                }
                if (unitSize != *size || unitBits + *bits > unitSize * 8 || *bits == 0) {
                    unitSize = *size;
                    unitBits = 0;
                    if (*bits == 0) {
                        unitSize = 0;
                        continue;
                    }
                    total += *size;
                }
                unitBits += int(*bits);
                continue;
            }
            unitSize = 0;
            qint64 count = 1;
            for (const ExprP &dim : d.dims) {
                const std::optional<qint64> n = dim ? constantValue(program, *dim, pointerSize) : std::nullopt;
                if (!n || *n < 0)
                    return std::nullopt;
                count *= *n;
            }
            if (isUnion)
                total = std::max(total, *size * count);
            else
                total += *size * count;
        }
    }
    return total;
}

} // namespace

void parseProgram(Program &program, std::vector<Token> tokens)
{
    addBuiltinTypes(program);
    Parser parser(program, std::move(tokens));
    parser.run();
}

ResolvedType resolve(const Type *type)
{
    ResolvedType r;
    if (type)
        r.name = type->name;
    int guard = 0;
    while (type && type->kind == TypeKind::Typedef && ++guard < 64) {
        for (const auto &dim : type->dims)
            r.dims.push_back(dim.get());
        for (const auto &attr : type->attrs)
            r.attrs.push_back(attr.get());
        type = type->target;
    }
    r.base = type;
    if (r.name.isEmpty() && type)
        r.name = type->name;
    return r;
}

std::optional<qint64> constantValue(const Program &program, const Expr &e, int pointerSize)
{
    auto kid = [&](size_t n) { return constantValue(program, *e.kids[n], pointerSize); };
    switch (e.kind) {
    case ExprKind::Int: return e.i;
    case ExprKind::Name: {
        const auto found = program.constants.constFind(e.name);
        if (found != program.constants.constEnd())
            return *found;
        if (e.name == "true" || e.name == "TRUE")
            return 1;
        if (e.name == "false" || e.name == "FALSE")
            return 0;
        return std::nullopt;
    }
    case ExprKind::Unary: {
        const std::optional<qint64> v = kid(0);
        if (!v)
            return std::nullopt;
        if (e.op == "-") return qint64(0 - quint64(*v));
        if (e.op == "+") return *v;
        if (e.op == "~") return ~*v;
        if (e.op == "!") return qint64(!*v);
        return std::nullopt;
    }
    case ExprKind::Binary:
    case ExprKind::Logical: {
        const std::optional<qint64> a = kid(0);
        const std::optional<qint64> b = kid(1);
        if (!a || !b)
            return std::nullopt;
        const QByteArray &op = e.op;
        if (op == "+") return qint64(quint64(*a) + quint64(*b));
        if (op == "-") return qint64(quint64(*a) - quint64(*b));
        if (op == "*") return qint64(quint64(*a) * quint64(*b));
        if (op == "/") return *b ? std::optional<qint64>(*a / *b) : std::nullopt;
        if (op == "%") return *b ? std::optional<qint64>(*a % *b) : std::nullopt;
        if (op == "<<") return *b >= 0 && *b < 64 ? qint64(quint64(*a) << *b) : 0;
        if (op == ">>") return *b >= 0 && *b < 64 ? *a >> *b : 0;
        if (op == "&") return *a & *b;
        if (op == "|") return *a | *b;
        if (op == "^") return *a ^ *b;
        if (op == "&&") return qint64(*a && *b);
        if (op == "||") return qint64(*a || *b);
        if (op == "==") return qint64(*a == *b);
        if (op == "!=") return qint64(*a != *b);
        if (op == "<") return qint64(*a < *b);
        if (op == ">") return qint64(*a > *b);
        if (op == "<=") return qint64(*a <= *b);
        if (op == ">=") return qint64(*a >= *b);
        return std::nullopt;
    }
    case ExprKind::Ternary: {
        const std::optional<qint64> c = kid(0);
        if (!c)
            return std::nullopt;
        return *c ? kid(1) : kid(2);
    }
    case ExprKind::Cast: {
        const std::optional<qint64> v = kid(0);
        const ResolvedType r = resolve(e.type);
        if (!v || !r.base || r.base->kind != TypeKind::Int || r.base->size >= 8)
            return v;
        const int shift = 64 - 8 * r.base->size;
        return r.base->isSigned ? qint64(quint64(*v) << shift) >> shift : qint64((quint64(*v) << shift) >> shift);
    }
    case ExprKind::SizeofType: {
        std::optional<qint64> size = sizeOf(program, e.type, pointerSize, 0);
        if (size && !e.kids.empty()) {
            const std::optional<qint64> n = kid(0);
            size = n ? std::optional<qint64>(*size * *n) : std::nullopt;
        }
        return size;
    }
    case ExprKind::Comma: return e.kids.empty() ? std::nullopt : constantValue(program, *e.kids.back(), pointerSize);
    default: return std::nullopt;
    }
}

std::optional<qint64> staticSize(const Program &program, const Type *type, int pointerSize)
{
    return sizeOf(program, type, pointerSize, 0);
}

} // namespace wplus::bt
