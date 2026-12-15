#pragma once

#include <wplus/PluginApi.h>

#include "ScriptChecks.h"

#include <QHash>
#include <QJsonValue>
#include <QMutex>
#include <QSet>
#include <QRegularExpression>
#include <QStringList>

#include <functional>
#include <memory>
#include <mutex>
#include <vector>

namespace wplus::languages {

// A programming or script language described in JSON: Batch, PowerShell, Shell,
// NSIS, PHP, JavaScript, C++ ... One engine highlights them line by line, finds
// multi-line comments, strings and heredocs, and folds by brackets, keyword pairs
// (Function/FunctionEnd, if/fi) or indentation. The format of a description is in
// `descriptions/README.md`.
class DescribedLanguage : public FormatPlugin
{
public:
    // "embedding": the language's code stands between markers (<?php ?>, <% %>), the
    // rest of the file is another language (HTML); the code may itself be another language (ASP:
    // VBScript, or JScript after <%@ Language="JScript" %>).
    class Embedding : public EmbeddedLanguages
    {
    public:
        struct Code
        {
            QByteArray open; // lower case
            QByteArray close;
            QString language; // empty: the described language itself
        };
        QString outside;
        std::vector<Code> codes;
        QRegularExpression directive; // group "name": the code's language, mapped by `names`
        QHash<QString, QString> names;
        bool enabled() const { return !codes.empty(); }

        QStringList embeddedLanguages() const override;
        std::vector<EmbeddedRange> embeddedRanges(QByteArrayView text, const std::atomic_bool &cancelled) const override;
        // The described language's own code (with its markers); the rest is someone else's.
        std::vector<std::pair<qint64, qint64>> ownCode(QByteArrayView text) const;

    private:
        struct Segment
        {
            qint64 start;
            qint64 end;
            int code; // -1: outside
            qint64 innerStart;
            qint64 innerEnd;
        };
        std::vector<Segment> segments(QByteArrayView text) const;
    };

    // OnFirstUse reads only what finding the language needs (id, name, extensions, file names,
    // shebang, first line, embedding); the rest is read by the first call that needs it, on
    // whatever thread that is (start-up reads 30+ descriptions, a session uses a few). Problems
    // in the rest (unknown kinds, invalid patterns) are found then: see setLoadErrorHandler().
    enum class Loading { Full, OnFirstUse };
    static std::unique_ptr<DescribedLanguage> fromJson(const QByteArray &json, QString *error,
                                                       Loading loading = Loading::Full);
    // Reads the rest of a description loaded OnFirstUse now; the problem, or empty.
    QString load() const;
    bool isLoaded() const { return !m_lazy || m_body; }
    // Called (on any thread) when reading the rest fails; the language then only colors nothing.
    void setLoadErrorHandler(std::function<void(const QString &)> handler) { m_loadErrorHandler = std::move(handler); }

    QString formatId() const override { return m_id; }

    // Comment markers for Edit > Comment (1.22).
    void *extension(QByteArrayView name) override
    {
        if (name == QByteArrayView(kEmbeddedLanguagesExtension))
            return m_embedding.enabled() ? static_cast<EmbeddedLanguages *>(&m_embedding) : nullptr;
        if (m_lazy)
            return const_cast<DescribedLanguage &>(body()).extension(name);
        if (name == QByteArrayView(kSpellingWordsExtension))
            return &m_spellingWords;
        if (name == QByteArrayView(kEmbeddedLanguagesExtension))
            return m_embedding.enabled() ? static_cast<EmbeddedLanguages *>(&m_embedding) : nullptr;
        return name == QByteArrayView(kCommentSyntaxExtension) ? &m_commentSyntax : nullptr;
    }
    QString formatName() const override { return m_name; }
    int detect(const QString &fileName, QByteArrayView head) const override;
    SyntaxHighlighter *createHighlighter() const override;
    StructureTree analyze(QByteArrayView text, const std::atomic_bool &cancelled) const override;
    StructureTree analyzeFile(QByteArrayView text, const QString &filePath, const std::atomic_bool &cancelled) const override;
    QString path(const StructureTree &tree, int node, const std::function<QByteArray(qint64, qint64)> &read) const override;
    std::optional<TypingAction> typed(char32_t character, const TypingContext &context) const override;
    std::optional<TypingAction> newline(const TypingContext &context) const override;
    std::optional<TypingAction> backspace(const TypingContext &context) const override;
    CompletionResult complete(const CompletionRequest &request) const override;
    std::optional<InlineSuggestion> suggestInline(const CompletionRequest &request) const override;
    std::optional<HoverInfo> hoverInfo(const HoverRequest &request) const override;
    std::vector<InlayHint> inlayHints(const InlayRequest &request) const override;
    std::optional<DefinitionTarget> definitionAt(const HoverRequest &request) const override;
    // "addressLinks": an address in a name, as the link "wplus-address:<hex>" that
    // the window resolves in an open program.
    std::optional<LinkSpan> linkAt(QByteArrayView line, qsizetype offset) const override;
    // "displayFormat": rows after the opening and the separator and around the closing
    // character, indented by depth, when the view formats automatically (e.g. minified CSS).
    void formatLine(QByteArrayView line, const std::vector<Token> &tokens, std::vector<LineBreak> &breaks) const override;

    QStringList extensions() const { return m_extensions; }
    QString source() const { return m_source; }
    void setSource(const QString &source) { m_source = source; }
    // Where the command reference is; the first file that exists is read.
    void setReferencePaths(const QStringList &paths) { m_referencePaths = paths; } // before the first use
    // Folders with the references of programs (git.json, curl.json ...), shared by the script
    // languages that call programs; the first folder with a name wins.
    void setProgramPaths(const QStringList &folders) { m_programPaths = folders; }
    bool callsPrograms() const { return !body().m_programCheck.isEmpty(); }

    // The command reference: how commands, cmdlets and instructions are used, in the UI
    // language. Read on first use (thread-safe), so start-up does not pay for it.
    struct CommandInfo
    {
        QString name; // as written in the reference
        QString syntax;
        QString summary;
        struct Parameter
        {
            QString name;  // "/C", "-o", "--output"
            QString text;  // what it does
            QString value; // what follows it ("file"); empty: a switch
        };
        std::vector<Parameter> parameters;
        struct Argument
        {
            QString text;
            QString label;     // short, for inlay hints ("less")
            bool jump = false; // a label or relative jump (NSIS)
            bool rest = false; // takes the rest of the statement ("echo text")
        };
        std::vector<Argument> arguments; // positional arguments, explained one by one
        std::vector<CommandInfo> subcommands; // git commit, git push ...
        const CommandInfo *subcommand(const QString &word) const;
    };
    // A function of a standard library: its overloads, for the names of the
    // arguments of a call, completion and tooltips.
    struct FunctionInfo
    {
        QString name;           // as written, may be qualified: "Console.WriteLine", "std::sort"
        QStringList signatures; // "(const char *format, ...)", one per overload
        QString summary;
    };
    struct Reference
    {
        QHash<QString, CommandInfo> commands; // by normalized name
        QHash<QString, QString> operators;    // e.g. "==" -> "compares text, ignoring case"
        QHash<QString, QString> variables;    // normalized name -> what it holds (%ERRORLEVEL%)
        QHash<QString, FunctionInfo> functions; // by name as written (case per language)
        // Instance methods ("methods", also in functions): member name -> full names, sorted
        // ("map" -> "Array.prototype.map"); "x.map(" finds them whatever x is.
        QHash<QString, QStringList> methods;
        // "preferredTypes": where several types have a method, these decide ("str", "list" in Python).
        QStringList preferredTypes;
    };
    std::shared_ptr<const Reference> reference() const;

    // What lexing a line leaves open for the next one.
    struct LexState
    {
        int blockComment = -1; // index into the block comments
        int string = -1;       // index into the strings (multi-line ones)
        QString heredoc;       // the terminator of a heredoc
        bool heredocTabs = false; // "<<-": the terminator may be indented with tabs
        qsizetype openString = -1; // this line: where a one-line string starts that is not closed
    };
    // The tokens of one line (bytes as Latin-1, so offsets are byte offsets).
    void lex(const QString &line, LexState &state, std::vector<Token> &tokens) const;
    // What is drawn: lex() plus the parts of statements, redirections and program calls.
    void highlight(const QString &line, std::vector<Token> &tokens) const;

private:
    // The fully read language: this one, or for OnFirstUse the one read on the first call.
    const DescribedLanguage &body() const;
    bool m_lazy = false;
    mutable QByteArray m_json; // the description, until the rest is read
    mutable std::once_flag m_loadOnce;
    mutable std::unique_ptr<DescribedLanguage> m_body;
    mutable QString m_loadError;
    std::function<void(const QString &)> m_loadErrorHandler;

    struct DisplayFormat
    {
        char open = 0;      // e.g. '{'; 0: no display formatting
        char close = 0;     // '}'
        char separator = 0; // ';'
        char list = 0;      // ',': also a row per entry inside a block (object literals)
        int keepShort = 0;  // a block up to this many bytes without blocks inside stays in one row
    };
    DisplayFormat m_displayFormat;
    std::vector<QRegularExpression> m_addressLinks; // "addressLinks"
    struct LineComment
    {
        QString start;
        bool word = false;        // "rem": a word (followed by a space or the line end)
        bool atLineStart = false; // only as the first thing on a line
        QString notFollowedBy;    // "#" but not "#[" (PHP attributes)
    };
    struct StringKind
    {
        QString open;
        QString close;
        QChar escape;
        bool multiLine = false;
        bool interpolate = false; // variables inside are colored
        QString hole;             // "{" (C# $"..."), "${" (JavaScript `...`): code up to "}", with strings of its own
        bool nests = false;       // Ruby %q(a (b) c): the brackets inside pair up
    };
    qsizetype scanString(const StringKind &kind, const QString &line, qsizetype from, bool &closed) const;
    bool valueCanStart(const QString &line, qsizetype pos, const std::vector<Token> &tokens) const;
    struct Rule
    {
        QRegularExpression pattern;
        TokenKind kind;
        bool afterOperator = false; // only where a value can start (JavaScript /regex/, not a / b)
    };
    struct Block
    {
        QString open;
        QString close;
        bool atLineStart = false;
        QString closeText;         // as written, for "Missing End If"
        QRegularExpression unless; // a line it matches opens no block ("If x Then y" in VB)
        QString notInside;         // no block directly inside this one (VB: Function in an Interface)
    };

    // Where a symbol or signature rule applies: anywhere, in the body of a file,
    // namespace or class (not inside functions), or only in class bodies.
    enum class Where : quint8 { Any, Body, Class };
    enum class ScopeKind : quint8 { Top, Namespace, Class, Other };
    struct Definition
    {
        QRegularExpression pattern; // group "name", or group "names" with several
        QRegularExpression names;   // how to find each name in "names"
    };
    struct SymbolRule
    {
        QRegularExpression pattern; // groups "name", optional "type" and "params"
        Symbol::Kind kind = Symbol::Kind::Function;
        Where where = Where::Any;
    };
    struct VariableForm
    {
        QString prefix; // e.g. "$" or "%"
        QString suffix; // e.g. "%"
    };
    struct Signature
    {
        QRegularExpression pattern; // on the line up to the caret: groups "name", optional "type"
        Where where = Where::Any;
        bool ownLine = false;       // braces on their own line when the file does not show a style
        QString text;               // inserted: ${caret}, ${return}; line breaks and leading tabs follow the file
        QString textOwnLine;
        QString textInClass;
        QString returnLine;         // e.g. "return ${value};"
        QHash<QString, QString> values; // type -> value; "*" for others, "pointer" for T*
        QStringList noReturn;
    };

    // Parts of statements: a pattern whose named groups get a color, the name of
    // the argument shown in front of it and a tooltip ("echo" -> text, "set /p" -> variable
    // and prompt).
    struct StatementPart
    {
        QString group;
        std::optional<TokenKind> kind;
        QJsonValue label; // a string or one per UI language
        QJsonValue text;
    };
    struct Statement
    {
        QRegularExpression pattern;
        std::vector<StatementPart> parts;
    };
    // Redirections: groups "op" and "target"; what each operator does; the value
    // that usually follows an operator that duplicates a stream ("2>&" -> "1").
    struct Redirections
    {
        QRegularExpression pattern;
        std::optional<TokenKind> targetKind;
        QHash<QString, QJsonValue> labels;
        QHash<QString, QJsonValue> texts;
        QHash<QString, QString> duplicates;
        QString together; // "2>&1": offered after a redirection to a file when the file does it so
    };
    // Loop variables and the modifiers of variables (Batch: %%F, %%~nF, %~dp0).
    struct Modifier
    {
        QString name; // "~n", "~dp"
        QJsonValue text;
    };
    struct ModifierForm
    {
        QString prefix;      // "%%" or "%"
        bool loop = false;   // the loop variables of the file; else `names`
        QStringList names;   // "0" ... "9"
    };
    struct Spot
    {
        qsizetype start = 0;
        qsizetype end = 0;
    };

    ScopeKind scopeKind(QStringView nodeName) const;
    // Replaces the tokens in [from, to) by one of `kind`, keeping variables (and with
    // `keepOperators` operators) inside.
    static void overlay(std::vector<Token> &tokens, qsizetype from, qsizetype to, TokenKind kind, bool keepOperators = false);
    // Where statements start with a command on the line: the name, and where the statement ends.
    struct CommandSpot
    {
        QString name;
        qsizetype start = 0;   // of the name
        qsizetype nameEnd = 0;
        qsizetype end = 0;     // of the statement (before & | && || or the line end)
    };
    std::vector<CommandSpot> commandSpots(const QString &line, const std::vector<Token> &tokens) const;
    // The labels the document defines (and the language's own, e.g. "eof"), with their lines.
    std::vector<std::pair<QString, int>> documentLabels(const std::function<QByteArray(qint64, qint64)> &read, qint64 size) const;
    // qualifiedName may start with "." for a method call on an expression ("foo().bar", "$x->bar").
    // Instance methods come after qualified names and before plain functions; `methods` gets all
    // methods with that member name.
    const FunctionInfo *function(const Reference &reference, const QString &qualifiedName,
                                 QList<const FunctionInfo *> *methods = nullptr) const;
    QString localizedText(const QJsonValue &value) const;
    std::optional<InlineSuggestion> suggestRedirection(const CompletionRequest &request) const;
    std::vector<InlayHint> commandHints(const QString &line, const std::vector<Token> &tokens, const Reference *reference,
                                        const StructureTree *tree) const;
    // Completion helpers; nullopt: not this kind of place.
    std::optional<CompletionResult> completeLabels(const CompletionRequest &request) const;
    std::optional<CompletionResult> completeModifiers(const CompletionRequest &request) const;
    std::optional<CompletionResult> completeCommandLine(const CompletionRequest &request) const; // subcommands, options
    std::optional<CompletionResult> completeMembers(const CompletionRequest &request) const;     // Console. -> WriteLine
    std::optional<HoverInfo> describedHover(const HoverRequest &request) const; // redirections, parts, variables, functions
    // The parameter names of a macro (NSIS !macro): the file's, the included files', the reference's.
    std::optional<QStringList> macroParameters(const QString &name, const StructureTree *tree, int depth = 0) const;
    bool isKeyword(const QString &word) const;
    qsizetype wordStart(QByteArrayView before) const;
    std::optional<InlineSuggestion> expandSignature(const Signature &signature, const QRegularExpressionMatch &match,
                                                    const CompletionRequest &request, bool ownLine, bool inClass) const;

    StructureTree analyzeText(QByteArrayView text, const QString &filePath, const std::atomic_bool &cancelled) const;
    void checkLine(ScriptChecks &checks, const QString &line, qint64 lineStart, const std::vector<Token> &tokens,
                   std::vector<SyntaxError> &hints) const;
    void finishChecks(ScriptChecks &checks, const QString &filePath, const QSet<QString> &functions,
                      std::vector<SyntaxError> &hints, const std::atomic_bool &cancelled) const;
    const CommandInfo *command(const Reference &reference, const QString &word) const;
    // The command a statement on this line starts with, before `offset` (index into the line).
    std::optional<std::pair<QString, qsizetype>> commandBefore(const QString &line, qsizetype offset) const;
    QString pathWithScriptFolder(const QString &path, const QString &filePath) const;

    bool startsAt(const QString &line, qsizetype at, const QString &text) const;
    bool isIdentifierChar(QChar c) const;
    QString normalized(const QString &word) const;
    void emitString(const QString &line, qsizetype from, qsizetype to, std::vector<Token> &tokens, bool interpolate,
                    QRegularExpression::MatchOptions anchored) const;
    // Options for a match anchored at an offset of `line`. PCRE2 checks the whole subject for
    // valid UTF-16 before every match: per token that made lexing a line quadratic (a web page's
    // 850 KB line of script took minutes). The line is checked once here instead.
    static QRegularExpression::MatchOptions anchoredIn(const QString &line)
    {
        return QStringView(line).isValidUtf16()
                   ? QRegularExpression::AnchorAtOffsetMatchOption | QRegularExpression::DontCheckSubjectStringMatchOption
                   : QRegularExpression::MatchOptions(QRegularExpression::AnchorAtOffsetMatchOption);
    }

    QString m_id;
    QString m_name;
    QString m_source;
    QStringList m_extensions;
    QStringList m_fileNames;
    QStringList m_shebang;
    QRegularExpression m_firstLine;
    QRegularExpression m_notFirstLine; // detected never when the first line matches
    QRegularExpression m_contentMatch; // found in the head: beats the extension (decompiler output in .c files)
    bool m_caseSensitive = true;
    QRegularExpression m_identifier;
    QRegularExpression m_number;
    std::vector<LineComment> m_lineComments;
    CommentSyntax m_commentSyntax; // the first line and block comment (Edit > Comment)
    QStringList m_spellingWords;   // no spelling mistakes in its strings: its words and "spellIgnore"
    Embedding m_embedding;
    std::vector<std::pair<QString, QString>> m_blockComments;
    std::vector<StringKind> m_strings;
    std::vector<Rule> m_rules;
    std::vector<Rule> m_stringRules; // variables inside strings
    QHash<QString, TokenKind> m_words;
    QStringList m_completionWords;
    QString m_brackets = QStringLiteral("()[]{}");
    QString m_foldBrackets = QStringLiteral("{}");
    QString m_operators = QStringLiteral("+-*/%=<>!&|^~?:");
    std::vector<Block> m_blocks;
    bool m_indentFolding = false;
    // "syntaxChecks": brackets that are not closed or do not match, strings that are not
    // closed, and (C#, Java) statements without ";" (the words after which a line needs none).
    bool m_checkBrackets = false;
    bool m_checkStrings = false;
    bool m_checkSemicolons = false;
    bool m_checkBlocks = false; // block words of the folding (End If, end, EndFunction)
    QHash<QString, QString> m_lenientCloses; // "end." -> "end" (Pascal)
    QSet<QString> m_noSemicolonAfter;
    bool m_indentAfterColon = false;
    QRegularExpression m_heredoc; // capture 1: the terminator
    QString m_wordCharacters;     // characters of words besides letters, digits and _ (e.g. "-" in cmdlets)

    // Variables: how a use looks (anchored at a variable token), where they are
    // defined, the built-in ones, and whether unknown ones are hinted at.
    QRegularExpression m_variableUse;
    std::vector<Definition> m_definitions;
    QSet<QString> m_builtinVariables; // normalized
    QStringList m_builtinVariableNames;
    QRegularExpression m_ignoreVariables;
    bool m_checkVariables = false;
    std::vector<VariableForm> m_variableForms; // longest prefix first
    // Symbols: classes and namespaces (by the line that opens a block), functions and fields,
    // members set through this./self., and how members are reached.
    QRegularExpression m_classes;
    QRegularExpression m_namespaces;
    std::vector<SymbolRule> m_symbolRules;
    std::vector<QRegularExpression> m_memberRules;
    QStringList m_memberAccess;
    std::vector<Signature> m_signatures;
    std::vector<Statement> m_statements;
    Redirections m_redirections;
    bool m_highlightCommands = false; // program calls colored like commands
    QString m_statementSeparators;    // characters that end a statement on a line (Batch: "&|)")
    std::vector<QRegularExpression> m_labelCompletion; // the line up to the caret; group "name": the label typed so far
    QRegularExpression m_loopVariables;                // group "name": a loop variable defined (for %%F in)
    std::vector<ModifierForm> m_modifierForms;
    std::vector<Modifier> m_modifiers;
    QStringList m_programPaths;

    // Checks of scripts.
    QStringList m_referencePaths;
    mutable QMutex m_referenceMutex;
    mutable std::shared_ptr<const Reference> m_reference;
    mutable bool m_referenceRead = false;
    std::vector<QRegularExpression> m_commandPatterns; // group "name": where a statement starts with a command
    QRegularExpression m_notCommand;                    // matched at the name: not a command (a case label)
    QString m_programCheck;                             // "windows", "unix" or empty: where programs are checked
    QSet<QString> m_knownPrograms;                      // normalized; never reported (common Unix commands)
    QStringList m_knownProgramNames;
    QStringList m_pathVariables;                        // stand for the script's folder ("%~dp0", "$PSScriptRoot")
    QStringList m_optionPrefixes;                       // "/", "-", "--"
    QRegularExpression m_labelDefinition;
    std::vector<QRegularExpression> m_labelUses;
    QSet<QString> m_builtinLabels;
    bool m_jumpLabels = false; // jump arguments of the reference's commands are label uses
    struct IncludeRule
    {
        QRegularExpression pattern;
        SyntaxError::Severity severity = SyntaxError::Severity::Hint;
        bool system = false; // also searched in the language's system folders
        bool macros = false; // macros defined in the file count
    };
    std::vector<IncludeRule> m_includes;
    QRegularExpression m_includeDirs;
    QStringList m_systemIncludeDirs;
    QSet<QString> m_standardIncludes; // lower case; assumed to exist when no system folder is found
    QRegularExpression m_macroDefinition; // groups "name", "params"
    QRegularExpression m_macroUse;        // groups "name", "args"
    QRegularExpression m_conditions;      // groups "left", "op", "right"
    QSet<QString> m_textOperators;
    QSet<QString> m_numberOperators;
};

} // namespace wplus::languages
