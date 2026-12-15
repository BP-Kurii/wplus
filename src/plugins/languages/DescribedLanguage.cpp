#include "DescribedLanguage.h"
#include "ProgramIndex.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>

namespace wplus::languages {

namespace {

QString message(const char *text)
{
    return QCoreApplication::translate("wplus::DescribedLanguage", text);
}

std::optional<TokenKind> kindFromName(const QString &name)
{
    static const QHash<QString, TokenKind> kinds{
        {QStringLiteral("keyword"), TokenKind::Keyword},     {QStringLiteral("type"), TokenKind::Type},
        {QStringLiteral("builtin"), TokenKind::Builtin},     {QStringLiteral("variable"), TokenKind::Variable},
        {QStringLiteral("directive"), TokenKind::Directive}, {QStringLiteral("label"), TokenKind::Label},
        {QStringLiteral("operator"), TokenKind::Operator},   {QStringLiteral("string"), TokenKind::String},
        {QStringLiteral("number"), TokenKind::Number},       {QStringLiteral("comment"), TokenKind::Comment},
        {QStringLiteral("constant"), TokenKind::Boolean},    {QStringLiteral("tag"), TokenKind::Tag},
        {QStringLiteral("attribute"), TokenKind::Attribute}, {QStringLiteral("link"), TokenKind::Link},
        {QStringLiteral("invalid"), TokenKind::Invalid},     {QStringLiteral("key"), TokenKind::Key},
        {QStringLiteral("punctuation"), TokenKind::Punctuation}, {QStringLiteral("program"), TokenKind::Program}};
    const auto it = kinds.constFind(name);
    if (it == kinds.cend())
        return std::nullopt;
    return *it;
}

QString closingOf(QChar open)
{
    switch (open.unicode()) {
    case '(': return QStringLiteral(")");
    case '[': return QStringLiteral("]");
    case '{': return QStringLiteral("}");
    }
    return {};
}

bool isBlank(QChar c)
{
    return c == QLatin1Char(' ') || c == QLatin1Char('\t');
}

} // namespace

// ---------------------------------------------------------------- reading a description

std::unique_ptr<DescribedLanguage> DescribedLanguage::fromJson(const QByteArray &json, QString *error, Loading loading)
{
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(json, &parseError);
    const auto fail = [error](const QString &text) {
        if (error)
            *error = text;
        return nullptr;
    };
    if (!document.isObject())
        return fail(parseError.errorString());
    const QJsonObject o = document.object();
    auto language = std::make_unique<DescribedLanguage>();
    language->m_id = o.value(QStringLiteral("id")).toString();
    language->m_name = o.value(QStringLiteral("name")).toString(language->m_id);
    if (language->m_id.isEmpty())
        return fail(message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "The description has no \"id\".")));
    for (const QJsonValue &v : o.value(QStringLiteral("extensions")).toArray())
        language->m_extensions << v.toString().toLower();
    for (const QJsonValue &v : o.value(QStringLiteral("fileNames")).toArray())
        language->m_fileNames << v.toString().toLower();
    for (const QJsonValue &v : o.value(QStringLiteral("shebang")).toArray())
        language->m_shebang << v.toString();
    language->m_caseSensitive = o.value(QStringLiteral("caseSensitive")).toBool(true);
    const auto regex = [&](const QString &pattern, QString *problem) {
        QRegularExpression re(pattern, language->m_caseSensitive ? QRegularExpression::NoPatternOption
                                                                  : QRegularExpression::CaseInsensitiveOption);
        if (!re.isValid() && problem)
            *problem = QStringLiteral("%1: %2").arg(pattern, re.errorString());
        return re;
    };
    QString problem;
    if (const QString first = o.value(QStringLiteral("firstLine")).toString(); !first.isEmpty())
        language->m_firstLine = regex(first, &problem);
    if (const QString notFirst = o.value(QStringLiteral("notFirstLine")).toString(); !notFirst.isEmpty())
        language->m_notFirstLine = regex(notFirst, &problem);
    if (const QString content = o.value(QStringLiteral("contentMatch")).toString(); !content.isEmpty())
        language->m_contentMatch = regex(content, &problem);
    // Embedded languages.
    const QJsonObject embedding = o.value(QStringLiteral("embedding")).toObject();
    if (!embedding.isEmpty()) {
        language->m_embedding.outside = embedding.value(QStringLiteral("outside")).toString();
        for (const QJsonValue &c : embedding.value(QStringLiteral("code")).toArray()) {
            const QJsonObject code = c.toObject();
            Embedding::Code entry{code.value(QStringLiteral("open")).toString().toUtf8().toLower(),
                                  code.value(QStringLiteral("close")).toString().toUtf8(), code.value(QStringLiteral("language")).toString()};
            if (entry.open.isEmpty() || entry.close.isEmpty())
                return fail(message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "An embedded code needs \"open\" and \"close\".")));
            language->m_embedding.codes.push_back(entry);
        }
        const QJsonObject directive = embedding.value(QStringLiteral("languageDirective")).toObject();
        if (!directive.isEmpty()) {
            language->m_embedding.directive = QRegularExpression(directive.value(QStringLiteral("match")).toString(),
                                                                 QRegularExpression::CaseInsensitiveOption);
            const QJsonObject names = directive.value(QStringLiteral("names")).toObject();
            for (auto it = names.begin(); it != names.end(); ++it)
                language->m_embedding.names.insert(it.key().toLower(), it.value().toString());
        }
    }
    if (loading == Loading::OnFirstUse) {
        language->m_lazy = true;
        language->m_json = json;
        return language;
    }
    language->m_identifier = regex(o.value(QStringLiteral("identifier")).toString(QStringLiteral("[A-Za-z_][A-Za-z0-9_]*")), &problem);
    language->m_number = regex(o.value(QStringLiteral("number"))
                                   .toString(QStringLiteral("0[xX][0-9A-Fa-f_]+|0[bB][01_]+|[0-9][0-9_]*(\\.[0-9_]+)?([eE][+-]?[0-9]+)?[A-Za-z]*|\\.[0-9]+")),
                               &problem);
    for (const QJsonValue &v : o.value(QStringLiteral("lineComments")).toArray()) {
        const QJsonObject c = v.isString() ? QJsonObject{{QStringLiteral("start"), v.toString()}} : v.toObject();
        language->m_lineComments.push_back({c.value(QStringLiteral("start")).toString(), c.value(QStringLiteral("word")).toBool(),
                                            c.value(QStringLiteral("atLineStart")).toBool(),
                                            c.value(QStringLiteral("notFollowedBy")).toString()});
    }
    {
        const QJsonObject display = o.value(QStringLiteral("displayFormat")).toObject();
        const auto character = [&](const char *key) {
            const QString text = display.value(QLatin1String(key)).toString();
            return text.size() == 1 && text[0].unicode() < 0x80 ? char(text[0].unicode()) : char(0);
        };
        language->m_displayFormat = {character("open"), character("close"), character("separator"), character("list"),
                                     display.value(QStringLiteral("keepShort")).toInt()};
    }
    // Names that hold an address (FUN_00401000, sub_401000): Ctrl+Click goes to it in the
    // program; the first capture group is the hex address.
    for (const QJsonValue &v : o.value(QStringLiteral("addressLinks")).toArray())
        language->m_addressLinks.push_back(regex(v.toString(), &problem));
    for (const QJsonValue &v : o.value(QStringLiteral("blockComments")).toArray())
        language->m_blockComments.emplace_back(v.toArray().at(0).toString(), v.toArray().at(1).toString());
    if (!language->m_lineComments.empty())
        language->m_commentSyntax.line = language->m_lineComments.front().start;
    if (!language->m_blockComments.empty()) {
        language->m_commentSyntax.blockStart = language->m_blockComments.front().first;
        language->m_commentSyntax.blockEnd = language->m_blockComments.front().second;
    }
    for (const QJsonValue &v : o.value(QStringLiteral("strings")).toArray()) {
        const QJsonObject s = v.toObject();
        StringKind kind;
        kind.open = s.value(QStringLiteral("open")).toString();
        // Without "close" the string ends with its quotes, without a prefix ($" and f" end with ").
        QString quotes = kind.open;
        while (quotes.size() > 1 && !QStringLiteral("\"'`").contains(quotes.front()))
            quotes.remove(0, 1);
        kind.close = s.value(QStringLiteral("close")).toString(quotes);
        const QString escape = s.value(QStringLiteral("escape")).toString();
        kind.escape = escape.isEmpty() ? QChar() : escape[0];
        kind.multiLine = s.value(QStringLiteral("multiLine")).toBool();
        kind.interpolate = s.value(QStringLiteral("interpolate")).toBool();
        kind.hole = s.value(QStringLiteral("hole")).toString();
        kind.nests = s.value(QStringLiteral("nests")).toBool();
        if (!kind.open.isEmpty())
            language->m_strings.push_back(kind);
    }
    // Longer openings first: """ before ", @" before ".
    std::stable_sort(language->m_strings.begin(), language->m_strings.end(),
                     [](const StringKind &a, const StringKind &b) { return a.open.size() > b.open.size(); });
    for (const QJsonValue &v : o.value(QStringLiteral("rules")).toArray()) {
        const QJsonObject r = v.toObject();
        const std::optional<TokenKind> kind = kindFromName(r.value(QStringLiteral("kind")).toString());
        if (!kind)
            return fail(message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "Unknown kind \"%1\".")).arg(r.value(QStringLiteral("kind")).toString()));
        Rule rule{regex(r.value(QStringLiteral("match")).toString(), &problem), *kind};
        rule.afterOperator = r.value(QStringLiteral("afterOperator")).toBool();
        if (r.value(QStringLiteral("inStrings")).toBool())
            language->m_stringRules.push_back(rule);
        language->m_rules.push_back(rule);
    }
    const QJsonObject words = o.value(QStringLiteral("words")).toObject();
    for (auto it = words.begin(); it != words.end(); ++it) {
        const std::optional<TokenKind> kind = kindFromName(it.key());
        if (!kind)
            return fail(message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "Unknown kind \"%1\".")).arg(it.key()));
        for (const QJsonValue &w : it.value().toArray()) {
            language->m_words.insert(language->normalized(w.toString()), *kind);
            language->m_completionWords << w.toString();
        }
    }
    language->m_completionWords.removeDuplicates();
    language->m_completionWords.sort(Qt::CaseInsensitive);
    // Spelling: words of its strings and comments that are no mistakes: its keywords,
    // builtins and constants ("Exec", "nsExec") and the programs its files call ("cmd",
    // "spellIgnore"). A text that uses them can still be checked by selecting it and checking
    // the selection, which ignores this list (user, 2026-11-15).
    language->m_spellingWords = language->m_completionWords;
    for (const QJsonValue &w : o.value(QStringLiteral("spellIgnore")).toArray())
        language->m_spellingWords << w.toString();
    language->m_spellingWords.removeDuplicates();
    language->m_brackets = o.value(QStringLiteral("brackets")).toString(language->m_brackets);
    language->m_operators = o.value(QStringLiteral("operators")).toString(language->m_operators);
    const QJsonObject syntaxChecks = o.value(QStringLiteral("syntaxChecks")).toObject();
    language->m_checkBrackets = syntaxChecks.value(QStringLiteral("brackets")).toBool();
    language->m_checkStrings = syntaxChecks.value(QStringLiteral("strings")).toBool();
    language->m_checkSemicolons = syntaxChecks.value(QStringLiteral("semicolons")).isArray();
    language->m_checkBlocks = syntaxChecks.value(QStringLiteral("blocks")).toBool();
    for (const QJsonValue &w : syntaxChecks.value(QStringLiteral("semicolons")).toArray())
        language->m_noSemicolonAfter.insert(language->normalized(w.toString()));
    const QJsonObject folding = o.value(QStringLiteral("folding")).toObject();
    language->m_foldBrackets = folding.value(QStringLiteral("brackets")).toString(language->m_foldBrackets);
    for (const QJsonValue &v : folding.value(QStringLiteral("blocks")).toArray()) {
        const QJsonObject b = v.toObject();
        Block block{language->normalized(b.value(QStringLiteral("open")).toString()),
                    language->normalized(b.value(QStringLiteral("close")).toString()), b.value(QStringLiteral("atLineStart")).toBool(),
                    b.value(QStringLiteral("close")).toString().trimmed(), {}};
        if (const QString unless = b.value(QStringLiteral("unless")).toString(); !unless.isEmpty())
            block.unless = regex(unless, &problem);
        block.notInside = language->normalized(b.value(QStringLiteral("notInside")).toString());
        language->m_blocks.push_back(block);
    }
    language->m_indentFolding = folding.value(QStringLiteral("indent")).toBool();
    // "lenientCloses": {"end.": "end"}: closes like "end" if a block is open, else nothing (Pascal).
    const QJsonObject lenient = folding.value(QStringLiteral("lenientCloses")).toObject();
    for (auto it = lenient.begin(); it != lenient.end(); ++it)
        language->m_lenientCloses.insert(language->normalized(it.key()), language->normalized(it.value().toString()));
    language->m_indentAfterColon = o.value(QStringLiteral("indentAfterColon")).toBool();
    if (const QString heredoc = o.value(QStringLiteral("heredoc")).toString(); !heredoc.isEmpty())
        language->m_heredoc = regex(heredoc, &problem);
    // Characters of words besides letters, digits and _: those the identifier allows
    // (Batch: ".-") and those in the word lists (NSIS: "!include").
    for (const QChar c : QStringLiteral("-.!:$@#?")) {
        const QString probe = QStringLiteral("a") + c + QStringLiteral("b");
        if (language->m_identifier.match(probe, 0, QRegularExpression::NormalMatch, QRegularExpression::AnchorAtOffsetMatchOption).capturedLength() == 3)
            language->m_wordCharacters += c;
    }
    language->m_wordCharacters += o.value(QStringLiteral("wordCharacters")).toString();
    for (const QString &word : std::as_const(language->m_completionWords))
        for (const QChar c : word)
            if (!c.isLetterOrNumber() && c != QLatin1Char('_') && !language->m_wordCharacters.contains(c))
                language->m_wordCharacters += c;

    const auto where = [](const QJsonObject &rule) {
        const QString w = rule.value(QStringLiteral("where")).toString();
        return w == QLatin1String("body") ? Where::Body : w == QLatin1String("class") ? Where::Class : Where::Any;
    };
    // Variables.
    const QJsonObject variables = o.value(QStringLiteral("variables")).toObject();
    if (const QString use = variables.value(QStringLiteral("use")).toString(); !use.isEmpty())
        language->m_variableUse = regex(use, &problem);
    for (const QJsonValue &v : variables.value(QStringLiteral("definitions")).toArray()) {
        const QJsonObject d = v.isString() ? QJsonObject{{QStringLiteral("match"), v.toString()}} : v.toObject();
        Definition definition;
        definition.pattern = regex(d.value(QStringLiteral("match")).toString(), &problem);
        definition.names = regex(d.value(QStringLiteral("names")).toString(QStringLiteral("[A-Za-z_][A-Za-z0-9_]*")), &problem);
        language->m_definitions.push_back(definition);
    }
    for (const QJsonValue &v : variables.value(QStringLiteral("builtins")).toArray()) {
        language->m_builtinVariables.insert(language->normalized(v.toString()));
        language->m_builtinVariableNames << v.toString();
    }
    if (const QString ignore = variables.value(QStringLiteral("ignore")).toString(); !ignore.isEmpty())
        language->m_ignoreVariables = QRegularExpression(ignore); // case matters (e.g. upper-case environment variables)
    language->m_checkVariables = variables.value(QStringLiteral("check")).toBool() && language->m_variableUse.isValid()
                                 && !language->m_variableUse.pattern().isEmpty();
    for (const QJsonValue &v : variables.value(QStringLiteral("completion")).toArray()) {
        const QJsonObject f = v.toObject();
        if (const QString prefix = f.value(QStringLiteral("prefix")).toString(); !prefix.isEmpty())
            language->m_variableForms.push_back({prefix, f.value(QStringLiteral("suffix")).toString()});
    }
    std::stable_sort(language->m_variableForms.begin(), language->m_variableForms.end(),
                     [](const VariableForm &a, const VariableForm &b) { return a.prefix.size() > b.prefix.size(); });
    // Symbols.
    const QJsonObject symbols = o.value(QStringLiteral("symbols")).toObject();
    if (const QString classes = symbols.value(QStringLiteral("classes")).toString(); !classes.isEmpty())
        language->m_classes = regex(classes, &problem);
    if (const QString namespaces = symbols.value(QStringLiteral("namespaces")).toString(); !namespaces.isEmpty())
        language->m_namespaces = regex(namespaces, &problem);
    for (const auto &[key, kind] : {std::pair{"functions", Symbol::Kind::Function}, std::pair{"fields", Symbol::Kind::Field}}) {
        for (const QJsonValue &v : symbols.value(QLatin1String(key)).toArray()) {
            const QJsonObject r = v.isString() ? QJsonObject{{QStringLiteral("match"), v.toString()}} : v.toObject();
            language->m_symbolRules.push_back({regex(r.value(QStringLiteral("match")).toString(), &problem), kind, where(r)});
        }
    }
    for (const QJsonValue &v : symbols.value(QStringLiteral("members")).toArray())
        language->m_memberRules.push_back(regex(v.toString(), &problem));
    for (const QJsonValue &v : symbols.value(QStringLiteral("memberAccess")).toArray())
        language->m_memberAccess << v.toString();
    // Signatures (ghost text).
    for (const QJsonValue &v : o.value(QStringLiteral("signatures")).toArray()) {
        const QJsonObject r = v.toObject();
        Signature signature;
        signature.pattern = regex(r.value(QStringLiteral("match")).toString(), &problem);
        signature.where = where(r);
        signature.ownLine = r.value(QStringLiteral("ownLine")).toBool();
        signature.text = r.value(QStringLiteral("text")).toString();
        signature.textOwnLine = r.value(QStringLiteral("textOwnLine")).toString();
        signature.textInClass = r.value(QStringLiteral("textInClass")).toString();
        signature.returnLine = r.value(QStringLiteral("return")).toString();
        const QJsonObject values = r.value(QStringLiteral("values")).toObject();
        for (auto it = values.begin(); it != values.end(); ++it)
            signature.values.insert(it.key(), it.value().toString());
        for (const QJsonValue &n : r.value(QStringLiteral("noReturn")).toArray())
            signature.noReturn << n.toString();
        if (!signature.text.isEmpty() || !signature.textOwnLine.isEmpty())
            language->m_signatures.push_back(signature);
    }
    // Checks of scripts.
    const QJsonObject programs = o.value(QStringLiteral("programs")).toObject();
    for (const QJsonValue &v : programs.value(QStringLiteral("commands")).toArray())
        language->m_commandPatterns.push_back(regex(v.toString(), &problem));
    if (const QString notCommand = programs.value(QStringLiteral("notCommand")).toString(); !notCommand.isEmpty())
        language->m_notCommand = regex(notCommand, &problem);
    language->m_programCheck = programs.value(QStringLiteral("check")).toString();
    for (const QJsonValue &v : programs.value(QStringLiteral("known")).toArray()) {
        language->m_knownPrograms.insert(language->normalized(v.toString()));
        language->m_knownProgramNames << v.toString();
    }
    for (const QJsonValue &v : programs.value(QStringLiteral("pathVariables")).toArray())
        language->m_pathVariables << v.toString();
    for (const QJsonValue &v : o.value(QStringLiteral("options")).toArray())
        if (!v.toString().isEmpty())
            language->m_optionPrefixes << v.toString();
    std::stable_sort(language->m_optionPrefixes.begin(), language->m_optionPrefixes.end(),
                     [](const QString &a, const QString &b) { return a.size() > b.size(); });
    const QJsonObject labels = o.value(QStringLiteral("labels")).toObject();
    if (const QString definition = labels.value(QStringLiteral("definition")).toString(); !definition.isEmpty())
        language->m_labelDefinition = regex(definition, &problem);
    for (const QJsonValue &v : labels.value(QStringLiteral("uses")).toArray())
        language->m_labelUses.push_back(regex(v.toString(), &problem));
    for (const QJsonValue &v : labels.value(QStringLiteral("builtins")).toArray())
        language->m_builtinLabels.insert(language->normalized(v.toString()));
    language->m_jumpLabels = labels.value(QStringLiteral("jumps")).toBool();
    const QJsonObject includes = o.value(QStringLiteral("includes")).toObject();
    for (const QJsonValue &v : includes.value(QStringLiteral("rules")).toArray()) {
        const QJsonObject r = v.toObject();
        IncludeRule rule;
        rule.pattern = regex(r.value(QStringLiteral("match")).toString(), &problem);
        const QString severity = r.value(QStringLiteral("severity")).toString();
        rule.severity = severity == QLatin1String("error")     ? SyntaxError::Severity::Error
                        : severity == QLatin1String("warning") ? SyntaxError::Severity::Warning
                                                               : SyntaxError::Severity::Hint;
        rule.system = r.value(QStringLiteral("system")).toBool();
        rule.macros = r.value(QStringLiteral("macros")).toBool();
        language->m_includes.push_back(rule);
    }
    if (const QString dirs = includes.value(QStringLiteral("dirs")).toString(); !dirs.isEmpty())
        language->m_includeDirs = regex(dirs, &problem);
    for (const QJsonValue &v : includes.value(QStringLiteral("systemDirs")).toArray())
        language->m_systemIncludeDirs << v.toString();
    for (const QJsonValue &v : includes.value(QStringLiteral("standard")).toArray())
        language->m_standardIncludes.insert(v.toString().toLower());
    const QJsonObject macros = o.value(QStringLiteral("macros")).toObject();
    if (const QString definition = macros.value(QStringLiteral("definition")).toString(); !definition.isEmpty())
        language->m_macroDefinition = regex(definition, &problem);
    if (const QString use = macros.value(QStringLiteral("use")).toString(); !use.isEmpty())
        language->m_macroUse = regex(use, &problem);
    const QJsonObject conditions = o.value(QStringLiteral("conditions")).toObject();
    if (const QString match = conditions.value(QStringLiteral("match")).toString(); !match.isEmpty())
        language->m_conditions = regex(match, &problem);
    for (const QJsonValue &v : conditions.value(QStringLiteral("text")).toArray())
        language->m_textOperators.insert(v.toString());
    for (const QJsonValue &v : conditions.value(QStringLiteral("number")).toArray())
        language->m_numberOperators.insert(v.toString());
    // Statements, redirections, program calls, labels and modifiers.
    for (const QJsonValue &v : o.value(QStringLiteral("statements")).toArray()) {
        const QJsonObject r = v.toObject();
        Statement statement;
        statement.pattern = regex(r.value(QStringLiteral("match")).toString(), &problem);
        const QJsonObject parts = r.value(QStringLiteral("parts")).toObject();
        for (auto it = parts.begin(); it != parts.end(); ++it) {
            const QJsonObject part = it.value().toObject();
            StatementPart entry;
            entry.group = it.key();
            if (part.contains(QStringLiteral("kind"))) {
                entry.kind = kindFromName(part.value(QStringLiteral("kind")).toString());
                if (!entry.kind)
                    return fail(message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "Unknown kind \"%1\".")).arg(part.value(QStringLiteral("kind")).toString()));
            }
            entry.label = part.value(QStringLiteral("label"));
            entry.text = part.value(QStringLiteral("text"));
            statement.parts.push_back(entry);
        }
        language->m_statements.push_back(statement);
    }
    const QJsonObject redirections = o.value(QStringLiteral("redirections")).toObject();
    if (const QString match = redirections.value(QStringLiteral("match")).toString(); !match.isEmpty()) {
        Redirections &r = language->m_redirections;
        r.pattern = regex(match, &problem);
        if (redirections.contains(QStringLiteral("targetKind")))
            r.targetKind = kindFromName(redirections.value(QStringLiteral("targetKind")).toString());
        const QJsonObject operators = redirections.value(QStringLiteral("operators")).toObject();
        for (auto it = operators.begin(); it != operators.end(); ++it) {
            const QJsonObject op = it.value().toObject();
            r.labels.insert(it.key(), op.value(QStringLiteral("label")));
            r.texts.insert(it.key(), op.value(QStringLiteral("text")));
        }
        const QJsonObject duplicates = redirections.value(QStringLiteral("duplicates")).toObject();
        for (auto it = duplicates.begin(); it != duplicates.end(); ++it)
            r.duplicates.insert(it.key(), it.value().toString());
        r.together = redirections.value(QStringLiteral("together")).toString();
    }
    language->m_highlightCommands = programs.value(QStringLiteral("highlight")).toBool();
    language->m_statementSeparators = programs.value(QStringLiteral("separators")).toString();
    for (const QJsonValue &v : labels.value(QStringLiteral("complete")).toArray())
        language->m_labelCompletion.push_back(regex(v.toString(), &problem));
    const QJsonObject modifiers = o.value(QStringLiteral("modifiers")).toObject();
    if (const QString loops = modifiers.value(QStringLiteral("loopVariables")).toString(); !loops.isEmpty())
        language->m_loopVariables = regex(loops, &problem);
    for (const QJsonValue &v : modifiers.value(QStringLiteral("forms")).toArray()) {
        const QJsonObject f = v.toObject();
        ModifierForm form;
        form.prefix = f.value(QStringLiteral("prefix")).toString();
        form.loop = f.value(QStringLiteral("loop")).toBool();
        for (const QJsonValue &n : f.value(QStringLiteral("names")).toArray())
            form.names << n.toString();
        if (!form.prefix.isEmpty())
            language->m_modifierForms.push_back(form);
    }
    // Longer prefixes first: %% before %.
    std::stable_sort(language->m_modifierForms.begin(), language->m_modifierForms.end(),
                     [](const ModifierForm &a, const ModifierForm &b) { return a.prefix.size() > b.prefix.size(); });
    for (const QJsonValue &v : modifiers.value(QStringLiteral("items")).toArray())
        language->m_modifiers.push_back({v.toObject().value(QStringLiteral("name")).toString(), v});
    if (!problem.isEmpty())
        return fail(message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "Invalid regular expression %1")).arg(problem));
    return language;
}

const DescribedLanguage &DescribedLanguage::body() const
{
    if (!m_lazy)
        return *this;
    std::call_once(m_loadOnce, [this] {
        std::unique_ptr<DescribedLanguage> full = fromJson(m_json, &m_loadError);
        if (!full) {
            if (m_loadErrorHandler)
                m_loadErrorHandler(m_loadError);
            // Found, but colors nothing: a description with only its name.
            full = fromJson(QJsonDocument(QJsonObject{{QStringLiteral("id"), m_id}, {QStringLiteral("name"), m_name}}).toJson(), nullptr);
        }
        full->m_source = m_source;
        full->m_referencePaths = m_referencePaths;
        full->m_programPaths = m_programPaths;
        m_json.clear();
        m_body = std::move(full);
    });
    return *m_body;
}

QString DescribedLanguage::load() const
{
    body();
    return m_loadError;
}

QString DescribedLanguage::normalized(const QString &word) const
{
    QString w = word;
    w.remove(QLatin1Char(' ')).remove(QLatin1Char('\t'));
    return m_caseSensitive ? w : w.toLower();
}

bool DescribedLanguage::startsAt(const QString &line, qsizetype at, const QString &text) const
{
    return !text.isEmpty() && QStringView(line).sliced(at).startsWith(text, m_caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive);
}

bool DescribedLanguage::isIdentifierChar(QChar c) const
{
    return c.isLetterOrNumber() || c == QLatin1Char('_');
}

bool DescribedLanguage::isKeyword(const QString &word) const
{
    const auto it = m_words.constFind(normalized(word));
    return it != m_words.cend() && *it == TokenKind::Keyword;
}

qsizetype DescribedLanguage::wordStart(QByteArrayView before) const
{
    qsizetype start = before.size();
    while (start > 0) {
        const char c = before[start - 1];
        if (!(std::isalnum(uchar(c)) || c == '_' || (uchar(c) < 0x80 && m_wordCharacters.contains(QLatin1Char(c)))))
            break;
        --start;
    }
    return start;
}

DescribedLanguage::ScopeKind DescribedLanguage::scopeKind(QStringView nodeName) const
{
    if (m_classes.isValid() && !m_classes.pattern().isEmpty() && m_classes.matchView(nodeName).hasMatch())
        return ScopeKind::Class;
    if (m_namespaces.isValid() && !m_namespaces.pattern().isEmpty() && m_namespaces.matchView(nodeName).hasMatch())
        return ScopeKind::Namespace;
    return ScopeKind::Other;
}

// ---------------------------------------------------------------- detection

int DescribedLanguage::detect(const QString &fileName, QByteArrayView head) const
{
    const QFileInfo info(fileName);
    const qsizetype end = head.indexOf('\n');
    const QString first = QString::fromLatin1(head.first(end < 0 ? std::min<qsizetype>(head.size(), 200) : end)).trimmed();
    // E.g. Qt's .ts translation files are XML, not TypeScript.
    if (!m_notFirstLine.pattern().isEmpty() && m_notFirstLine.match(first).hasMatch())
        return 0;
    // A kind of a language that its content tells (Ghidra's or IDA's pseudo-C in a .c file).
    if (!m_contentMatch.pattern().isEmpty() && m_contentMatch.isValid()
        && m_contentMatch.match(QString::fromLatin1(head.first(std::min<qsizetype>(head.size(), 16384)))).hasMatch())
        return 101;
    if (m_fileNames.contains(info.fileName().toLower()))
        return 100;
    const QString suffix = info.suffix().toLower();
    if (!suffix.isEmpty() && m_extensions.contains(suffix))
        return 100;
    if (first.startsWith(QLatin1String("#!"))) {
        // #!/bin/bash, #!/usr/bin/env pwsh
        const QStringList parts = first.mid(2).split(QLatin1Char(' '), Qt::SkipEmptyParts);
        QString interpreter = parts.value(0).section(QLatin1Char('/'), -1);
        if (interpreter == QLatin1String("env"))
            interpreter = parts.value(1);
        if (!interpreter.isEmpty() && m_shebang.contains(interpreter))
            return 95;
    }
    if (m_firstLine.isValid() && !m_firstLine.pattern().isEmpty() && m_firstLine.match(first).hasMatch())
        return 90;
    return 0;
}

// ---------------------------------------------------------------- lexing

void DescribedLanguage::emitString(const QString &line, qsizetype from, qsizetype to, std::vector<Token> &tokens, bool interpolate,
                                   QRegularExpression::MatchOptions anchored) const
{
    if (!interpolate || m_stringRules.empty()) {
        tokens.push_back({from, to - from, TokenKind::String});
        return;
    }
    qsizetype piece = from;
    for (qsizetype i = from; i < to;) {
        bool matched = false;
        for (const Rule &rule : m_stringRules) {
            const QRegularExpressionMatch m = rule.pattern.match(line, i, QRegularExpression::NormalMatch, anchored);
            if (m.hasMatch() && m.capturedLength() > 0 && i + m.capturedLength() <= to) {
                if (i > piece)
                    tokens.push_back({piece, i - piece, TokenKind::String});
                tokens.push_back({i, m.capturedLength(), rule.kind});
                i += m.capturedLength();
                piece = i;
                matched = true;
                break;
            }
        }
        if (!matched)
            ++i;
    }
    if (to > piece)
        tokens.push_back({piece, to - piece, TokenKind::String});
}

// Whether a value can start at `pos` (a JavaScript regular expression, not a division): at the
// line start, after an operator, an opening bracket, "," or ";", or after a keyword (return /x/).
bool DescribedLanguage::valueCanStart(const QString &line, qsizetype pos, const std::vector<Token> &tokens) const
{
    qsizetype k = pos;
    while (k > 0 && isBlank(line[k - 1]))
        --k;
    if (k == 0)
        return true;
    const QChar c = line[k - 1];
    if (QStringLiteral("(,=:[!&|?{};+-*%<>~^").contains(c))
        return true;
    if (!isIdentifierChar(c))
        return false;
    for (auto t = tokens.rbegin(); t != tokens.rend(); ++t)
        if (t->start + t->length == k)
            return t->kind == TokenKind::Keyword;
    return false;
}

// Where a string that goes on at `from` ends (after its closing quote, or the line end).
qsizetype DescribedLanguage::scanString(const StringKind &kind, const QString &line, qsizetype from, bool &closed) const
{
    const qsizetype n = line.size();
    qsizetype j = from;
    closed = false;
    // Ruby %q( ... ): the opening bracket of the string, counted inside.
    const QChar opening = kind.nests && !kind.open.isEmpty() ? kind.open.back() : QChar();
    int nested = 0;
    while (j < n) {
        if (!opening.isNull() && line[j] == opening) {
            ++nested;
            ++j;
            continue;
        }
        if (nested > 0 && startsAt(line, j, kind.close)) {
            --nested;
            j += kind.close.size();
            continue;
        }
        if (!kind.escape.isNull() && line[j] == kind.escape) {
            j += 2;
            continue;
        }
        // A hole with code ({x}, ${x}); "{{" is a brace of the text.
        if (!kind.hole.isEmpty() && startsAt(line, j, kind.hole)) {
            if (kind.hole == QLatin1String("{") && j + 1 < n && line[j + 1] == QLatin1Char('{')) {
                j += 2;
                continue;
            }
            j += kind.hole.size();
            int depth = 1;
            while (j < n && depth > 0) {
                const QChar c = line[j];
                if (c == QLatin1Char('{')) {
                    ++depth;
                } else if (c == QLatin1Char('}')) {
                    --depth;
                } else if (c == QLatin1Char('"') || c == QLatin1Char('\'') || c == QLatin1Char('`')) {
                    for (++j; j < n && line[j] != c; ++j)
                        if (line[j] == QLatin1Char('\\'))
                            ++j;
                }
                ++j;
            }
            continue;
        }
        if (startsAt(line, j, kind.close)) {
            j += kind.close.size();
            closed = true;
            break;
        }
        ++j;
    }
    return std::min(j, n);
}

void DescribedLanguage::lex(const QString &line, LexState &state, std::vector<Token> &tokens) const
{
    if (m_lazy)
        return body().lex(line, state, tokens);
    const qsizetype n = line.size();
    qsizetype i = 0;
    state.openString = -1;
    const QRegularExpression::MatchOptions anchored = anchoredIn(line); // checked once, not per token
    // What the line before left open.
    if (!state.heredoc.isEmpty()) {
        QString text = line;
        if (text.endsWith(QLatin1Char('\r')))
            text.chop(1);
        if (state.heredocTabs)
            while (text.startsWith(QLatin1Char('\t')))
                text.remove(0, 1);
        if (text == state.heredoc) {
            tokens.push_back({0, n, TokenKind::Label});
            state.heredoc.clear();
        } else if (n > 0) {
            tokens.push_back({0, n, TokenKind::String});
        }
        return;
    }
    if (state.blockComment >= 0) {
        const QString &close = m_blockComments[size_t(state.blockComment)].second;
        const qsizetype end = line.indexOf(close, 0, m_caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive);
        if (end < 0) {
            if (n > 0)
                tokens.push_back({0, n, TokenKind::Comment});
            return;
        }
        tokens.push_back({0, end + close.size(), TokenKind::Comment});
        i = end + close.size();
        state.blockComment = -1;
    }
    if (state.string >= 0) {
        const StringKind &kind = m_strings[size_t(state.string)];
        bool closed = false;
        qsizetype j = scanString(kind, line, i, closed);
        if (j > i)
            emitString(line, i, j, tokens, kind.interpolate, anchored);
        if (!closed)
            return;
        state.string = -1;
        i = j;
    }
    QString pendingHeredoc;
    bool pendingTabs = false;
    bool lineStart = true;
    while (i < n) {
        const QChar c = line[i];
        if (isBlank(c) || c == QLatin1Char('\r')) {
            ++i;
            continue;
        }
        const qsizetype tokenCount = qsizetype(tokens.size());
        // Block comments.
        bool block = false;
        for (size_t k = 0; k < m_blockComments.size(); ++k) {
            const auto &[open, close] = m_blockComments[k];
            if (!startsAt(line, i, open))
                continue;
            const qsizetype end = line.indexOf(close, i + open.size(), m_caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive);
            if (end < 0) {
                tokens.push_back({i, n - i, TokenKind::Comment});
                state.blockComment = int(k);
                i = n;
            } else {
                tokens.push_back({i, end + close.size() - i, TokenKind::Comment});
                i = end + close.size();
            }
            block = true;
            break;
        }
        if (block) {
            lineStart = false;
            continue;
        }
        // Line comments.
        bool comment = false;
        for (const LineComment &lc : m_lineComments) {
            if ((lc.atLineStart && !lineStart) || !startsAt(line, i, lc.start)
                || (!lc.notFollowedBy.isEmpty() && startsAt(line, i + lc.start.size(), lc.notFollowedBy)))
                continue;
            if (lc.word) {
                const qsizetype after = i + lc.start.size();
                if (after < n && !isBlank(line[after]) && line[after] != QLatin1Char('\r'))
                    continue;
            }
            tokens.push_back({i, n - i, TokenKind::Comment});
            comment = true;
            break;
        }
        if (comment)
            break;
        // A heredoc (<<EOF): the next lines up to the terminator are a string.
        if (m_heredoc.isValid() && !m_heredoc.pattern().isEmpty()) {
            const QRegularExpressionMatch m = m_heredoc.match(line, i, QRegularExpression::NormalMatch, anchored);
            if (m.hasMatch() && m.capturedLength() > 0) {
                tokens.push_back({i, m.capturedLength(), TokenKind::Operator});
                pendingHeredoc = m.captured(1);
                pendingTabs = m.captured(0).startsWith(QLatin1String("<<-"));
                i += m.capturedLength();
                lineStart = false;
                continue;
            }
        }
        // Rules (variables, directives, labels ...).
        bool ruled = false;
        for (const Rule &rule : m_rules) {
            if (rule.afterOperator && !valueCanStart(line, i, tokens))
                continue;
            const QRegularExpressionMatch m = rule.pattern.match(line, i, QRegularExpression::NormalMatch, anchored);
            if (m.hasMatch() && m.capturedLength() > 0) {
                tokens.push_back({i, m.capturedLength(), rule.kind});
                i += m.capturedLength();
                ruled = true;
                break;
            }
        }
        if (ruled) {
            lineStart = false;
            continue;
        }
        // Strings.
        bool string = false;
        for (size_t k = 0; k < m_strings.size(); ++k) {
            const StringKind &kind = m_strings[k];
            if (!startsAt(line, i, kind.open))
                continue;
            bool closed = false;
            const qsizetype j = scanString(kind, line, i + kind.open.size(), closed);
            emitString(line, i, j, tokens, kind.interpolate, anchored);
            if (!closed && kind.multiLine)
                state.string = int(k);
            else if (!closed)
                state.openString = i;
            i = j;
            string = true;
            break;
        }
        if (string) {
            lineStart = false;
            continue;
        }
        // Numbers (not inside a word).
        if ((c.isDigit() || (c == QLatin1Char('.') && i + 1 < n && line[i + 1].isDigit())) && (i == 0 || !isIdentifierChar(line[i - 1]))) {
            const QRegularExpressionMatch m = m_number.match(line, i, QRegularExpression::NormalMatch, anchored);
            if (m.hasMatch() && m.capturedLength() > 0) {
                tokens.push_back({i, m.capturedLength(), TokenKind::Number});
                i += m.capturedLength();
                lineStart = false;
                continue;
            }
        }
        // Words.
        const QRegularExpressionMatch word = m_identifier.match(line, i, QRegularExpression::NormalMatch, anchored);
        if (word.hasMatch() && word.capturedLength() > 0) {
            const auto kind = m_words.constFind(normalized(word.captured(0)));
            tokens.push_back({i, word.capturedLength(), kind != m_words.cend() ? *kind : TokenKind::Plain});
            i += word.capturedLength();
            lineStart = false;
            continue;
        }
        if (m_brackets.contains(c)) {
            tokens.push_back({i, 1, TokenKind::Bracket});
        } else if (m_operators.contains(c)) {
            qsizetype j = i + 1;
            while (j < n && m_operators.contains(line[j]))
                ++j;
            tokens.push_back({i, j - i, TokenKind::Operator});
            i = j;
            lineStart = false;
            continue;
        } else if (tokenCount == qsizetype(tokens.size())) {
            // Anything else: plain, one character.
        }
        ++i;
        lineStart = false;
    }
    if (!pendingHeredoc.isEmpty() && state.blockComment < 0 && state.string < 0) {
        state.heredoc = pendingHeredoc;
        state.heredocTabs = pendingTabs;
    }
}

namespace {

class DescribedHighlighter : public SyntaxHighlighter
{
public:
    explicit DescribedHighlighter(const DescribedLanguage *language)
        : m_language(language)
    {
    }
    void highlightLine(QByteArrayView line, std::vector<Token> &tokens) const override
    {
        // Line-local: what is open from the lines before comes from analyze() as ranges.
        std::vector<Token> all;
        m_language->highlight(QString::fromLatin1(line.data(), line.size()), all);
        for (const Token &t : all)
            if (t.kind != TokenKind::Plain)
                tokens.push_back(t);
    }

private:
    const DescribedLanguage *m_language;
};

} // namespace

SyntaxHighlighter *DescribedLanguage::createHighlighter() const
{
    if (m_lazy)
        return body().createHighlighter();
    return new DescribedHighlighter(this);
}

// ---------------------------------------------------------------- embedded languages

QStringList DescribedLanguage::Embedding::embeddedLanguages() const
{
    QStringList list;
    if (!outside.isEmpty())
        list << outside;
    for (const Code &code : codes)
        if (!code.language.isEmpty() && !list.contains(code.language))
            list << code.language;
    for (const QString &name : names)
        if (!name.isEmpty() && !list.contains(name))
            list << name;
    return list;
}

std::vector<DescribedLanguage::Embedding::Segment> DescribedLanguage::Embedding::segments(QByteArrayView text) const
{
    std::vector<Segment> list;
    const QByteArray lower = text.toByteArray().toLower();
    qint64 position = 0;
    while (position < text.size()) {
        // The next opening marker (the longest at the same place: "<?php" before "<?").
        qint64 found = -1;
        int which = -1;
        for (int i = 0; i < int(codes.size()); ++i) {
            const qint64 at = lower.indexOf(codes[size_t(i)].open, position);
            if (at >= 0 && (found < 0 || at < found || (at == found && codes[size_t(i)].open.size() > codes[size_t(which)].open.size()))) {
                found = at;
                which = i;
            }
        }
        if (found < 0) {
            list.push_back({position, text.size(), -1, 0, 0});
            break;
        }
        if (found > position)
            list.push_back({position, found, -1, 0, 0});
        const Code &code = codes[size_t(which)];
        const qint64 inner = found + code.open.size();
        const qint64 close = text.indexOf(code.close, inner);
        const qint64 end = close < 0 ? text.size() : close + code.close.size();
        list.push_back({found, end, which, inner, close < 0 ? text.size() : close});
        position = end;
    }
    return list;
}

std::vector<EmbeddedRange> DescribedLanguage::Embedding::embeddedRanges(QByteArrayView text, const std::atomic_bool &cancelled) const
{
    Q_UNUSED(cancelled);
    // <%@ Language="JScript" %>: the code's language for the whole file.
    QString directed;
    if (directive.isValid() && !directive.pattern().isEmpty()) {
        const QRegularExpressionMatch m = directive.match(QString::fromUtf8(text.first(std::min<qsizetype>(text.size(), 4096))));
        if (m.hasMatch())
            directed = names.value(m.captured(u"name").toLower());
    }
    std::vector<EmbeddedRange> ranges;
    for (const Segment &segment : segments(text)) {
        if (segment.code < 0) {
            if (!outside.isEmpty() && segment.end > segment.start)
                ranges.push_back({segment.start, segment.end, outside});
            continue;
        }
        QString language = codes[size_t(segment.code)].language;
        if (language.isEmpty())
            continue; // the described language itself
        if (!directed.isEmpty())
            language = directed;
        // A directive block (<%@ ... %>) is no code.
        if (text.sliced(segment.innerStart).startsWith('@'))
            continue;
        if (segment.innerEnd > segment.innerStart)
            ranges.push_back({segment.innerStart, segment.innerEnd, language});
    }
    return ranges;
}

std::vector<std::pair<qint64, qint64>> DescribedLanguage::Embedding::ownCode(QByteArrayView text) const
{
    std::vector<std::pair<qint64, qint64>> own;
    for (const Segment &segment : segments(text))
        if (segment.code >= 0 && codes[size_t(segment.code)].language.isEmpty())
            own.emplace_back(segment.start, segment.end);
    return own;
}

// ---------------------------------------------------------------- structure

StructureTree DescribedLanguage::analyze(QByteArrayView text, const std::atomic_bool &cancelled) const
{
    if (m_lazy)
        return body().analyze(text, cancelled);
    return analyzeText(text, QString(), cancelled);
}

StructureTree DescribedLanguage::analyzeFile(QByteArrayView text, const QString &filePath, const std::atomic_bool &cancelled) const
{
    if (m_lazy)
        return body().analyzeFile(text, filePath, cancelled);
    return analyzeText(text, filePath, cancelled);
}

StructureTree DescribedLanguage::analyzeText(QByteArrayView text, const QString &filePath, const std::atomic_bool &cancelled) const
{
    // Embedded in another language (PHP in HTML): only the own code is analysed, the
    // rest is blank (the editor analyses it with its own format).
    QByteArray own;
    if (m_embedding.enabled()) {
        own = QByteArray(text.size(), ' ');
        for (qsizetype i = text.indexOf('\n'); i >= 0; i = text.indexOf('\n', i + 1))
            own[i] = '\n';
        for (const auto &[start, end] : m_embedding.ownCode(text))
            std::copy(text.begin() + start, text.begin() + end, own.begin() + start);
        text = own;
    }
    StructureTree tree;
    ScriptChecks checks;
    std::vector<SyntaxError> hints; // of the checks, merged into the errors at the end
    struct Open
    {
        int node;
        QString close; // the closing bracket or word
    };
    std::vector<Open> stack;
    LexState state;
    std::vector<Token> tokens;
    qint64 rangeStart = -1;
    TokenKind rangeKind = TokenKind::Comment;
    qint64 previousLineStart = -1;
    qint64 previousLineEnd = -1;

    const auto lineName = [&](qint64 lineStart, qint64 from, qint64 to, StructureNode &node) {
        // The text of the line before the block, trimmed and short.
        qint64 a = from;
        qint64 b = to;
        while (a < b && (text[a] == ' ' || text[a] == '\t'))
            ++a;
        while (b > a && (text[b - 1] == ' ' || text[b - 1] == '\t' || text[b - 1] == '\r'))
            --b;
        Q_UNUSED(lineStart);
        node.nameStart = a;
        node.nameLength = int(std::min<qint64>(b - a, 80));
    };
    const auto push = [&](StructureNode::Kind kind, qint64 start, const QString &close) {
        StructureNode node;
        node.kind = kind;
        node.start = start;
        node.end = text.size();
        node.closed = false;
        node.parent = stack.empty() ? -1 : stack.back().node;
        node.depth = int(stack.size());
        if (node.parent >= 0)
            node.index = tree.nodes[size_t(node.parent)].childCount++;
        tree.nodes.push_back(node);
        stack.push_back({int(tree.nodes.size()) - 1, close});
        return int(tree.nodes.size()) - 1;
    };
    // Block words: the ends of blocks a pop closed without their own end, and the errors.
    std::vector<QString> unclosedWords;
    std::vector<SyntaxError> blockErrors;
    const auto closeTextOf = [&](const QString &close) {
        for (const Block &block : m_blocks)
            if (block.close == close)
                return block.closeText;
        return QString();
    };
    const auto pop = [&](const QString &close, qint64 end) {
        for (qsizetype k = qsizetype(stack.size()) - 1; k >= 0; --k) {
            if (stack[size_t(k)].close != close)
                continue;
            // Blocks left open inside end here too.
            while (qsizetype(stack.size()) > k) {
                if (qsizetype(stack.size()) - 1 > k)
                    unclosedWords.push_back(stack.back().close);
                StructureNode &node = tree.nodes[size_t(stack.back().node)];
                node.end = end;
                node.closed = qsizetype(stack.size()) - 1 == k;
                stack.pop_back();
            }
            return true;
        }
        return false;
    };

    // Indentation folding (Python): (indent, node) per open block.
    std::vector<std::pair<int, int>> indents;
    qint64 lastContentEnd = 0;

    // Symbols and variables. What kind of block a node is, from the line that
    // opens it ("class A", "namespace B"), is worked out once per node.
    std::vector<qint8> scopeKinds; // -1: not known yet
    const auto kindOf = [&](int node) {
        if (node < 0)
            return ScopeKind::Top;
        if (size_t(node) >= scopeKinds.size())
            scopeKinds.resize(tree.nodes.size(), -1);
        if (scopeKinds[size_t(node)] < 0) {
            const StructureNode &n = tree.nodes[size_t(node)];
            scopeKinds[size_t(node)] = qint8(n.nameStart >= 0 ? scopeKind(QString::fromLatin1(text.sliced(n.nameStart, n.nameLength)))
                                                              : ScopeKind::Other);
        }
        return ScopeKind(scopeKinds[size_t(node)]);
    };
    // Brackets that are not blocks (a parameter list over several lines) do not count.
    const auto blockOf = [&](int node) {
        while (node >= 0 && tree.nodes[size_t(node)].kind == StructureNode::Kind::Array)
            node = tree.nodes[size_t(node)].parent;
        return node;
    };
    const auto classOf = [&](int node) {
        for (node = blockOf(node); node >= 0; node = blockOf(tree.nodes[size_t(node)].parent))
            if (kindOf(node) == ScopeKind::Class)
                return node;
        return -1;
    };
    QSet<QString> symbolKeys;
    const auto addSymbol = [&](Symbol::Kind kind, const QString &name, const QString &detail, qint64 offset, int scope) {
        if (name.isEmpty() || tree.symbols.size() >= 20000)
            return;
        const QString key = QString::number(int(kind)) + QLatin1Char('|') + QString::number(scope) + QLatin1Char('|') + name;
        if (symbolKeys.contains(key))
            return;
        symbolKeys.insert(key);
        tree.symbols.push_back({kind, name, detail, offset, scope});
    };
    std::vector<Symbol> words; // words used in the file, after the other symbols
    QSet<QString> wordSet;
    QSet<QString> defined; // normalized variable names
    struct Use
    {
        QString name;
        QString text; // as written, e.g. "%name%"
        qint64 offset;
        qint64 length;
    };
    std::vector<Use> uses;
    const bool hasVariableUse = m_variableUse.isValid() && !m_variableUse.pattern().isEmpty();

    // Syntax checks: brackets, strings, ";" at the end of statements.
    struct OpenBracket
    {
        QChar bracket;
        qint64 gap;      // where the closing one is missing: the end of the code of its line
        bool statements; // "{" of a body with statements (not an initializer or enum)
    };
    std::vector<OpenBracket> openBrackets;
    const bool syntaxChecks = m_checkBrackets || m_checkStrings || m_checkSemicolons || m_checkBlocks;
    const auto syntaxError = [&](qint64 offset, qint64 length, const QString &text) {
        if (tree.errors.size() < 1000)
            tree.errors.push_back({offset, length, text, SyntaxError::Severity::Error});
    };
    const auto missing = [&](const QString &what) { return message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "Missing %1")).arg(what); };
    const auto closingBracket = [](QChar open) -> QString {
        return QString(open == QLatin1Char('(') ? QLatin1Char(')') : open == QLatin1Char('[') ? QLatin1Char(']') : QLatin1Char('}'));
    };
    QString previousCode;          // the code of the last line with code
    QChar previousLast;            // its last character
    QString statementWord;         // the first word of the statement the line belongs to
    bool statementSkipped = false; // the statement starts with "#", "[" or "@" (directive, attribute)
    qint64 pendingSemicolon = -1;  // a ";" is missing here unless the next line continues the statement
    qint64 lastCodeEnd = 0;
    const auto isStatementBlock = [&](const QString &before) {
        const QString t = before.trimmed();
        if (t.isEmpty() || t.endsWith(QLatin1Char(';')) || t.endsWith(QLatin1Char('{')) || t.endsWith(QLatin1Char('}')) || t.endsWith(QLatin1String("=>")))
            return true;
        static const QRegularExpression creates(QStringLiteral("\\bnew\\b"));
        if (t.endsWith(QLatin1Char(')')))
            return !creates.match(t).hasMatch();
        qsizetype w = t.size();
        while (w > 0 && isIdentifierChar(t[w - 1]))
            --w;
        static const QSet<QString> bodyWords{QStringLiteral("else"), QStringLiteral("try"), QStringLiteral("finally"), QStringLiteral("do"),
                                             QStringLiteral("get"), QStringLiteral("set"), QStringLiteral("init"), QStringLiteral("add"),
                                             QStringLiteral("remove"), QStringLiteral("unsafe"), QStringLiteral("checked"),
                                             QStringLiteral("unchecked"), QStringLiteral("static")};
        if (bodyWords.contains(t.mid(w)))
            return true;
        static const QRegularExpression type(QStringLiteral("\\b(class|struct|interface|record|namespace)\\b"));
        static const QRegularExpression enumeration(QStringLiteral("\\benum\\b"));
        return type.match(t).hasMatch() && !enumeration.match(t).hasMatch() && !creates.match(t).hasMatch();
    };

    for (qint64 lineStart = 0; lineStart < text.size() && !cancelled;) {
        qint64 lineEnd = text.indexOf('\n', lineStart);
        if (lineEnd < 0)
            lineEnd = text.size();
        const QByteArrayView bytes = text.sliced(lineStart, lineEnd - lineStart);
        const QString line = QString::fromLatin1(bytes.data(), bytes.size());
        const bool wasOpen = state.blockComment >= 0 || state.string >= 0 || !state.heredoc.isEmpty();
        const bool wasHeredoc = !state.heredoc.isEmpty();
        tokens.clear();
        lex(line, state, tokens);
        const bool isOpen = state.blockComment >= 0 || state.string >= 0 || !state.heredoc.isEmpty();
        // Multi-line comments, strings and heredocs become ranges.
        if (!wasOpen && isOpen) {
            if (!state.heredoc.isEmpty()) {
                rangeStart = lineEnd + 1; // the lines after the heredoc start
                rangeKind = TokenKind::String;
            } else if (!tokens.empty()) {
                rangeStart = lineStart + tokens.back().start;
                rangeKind = state.blockComment >= 0 ? TokenKind::Comment : TokenKind::String;
            }
        } else if (wasOpen && !isOpen && rangeStart >= 0) {
            const qint64 end = wasHeredoc ? lineStart : lineStart + (tokens.empty() ? 0 : tokens.front().start + tokens.front().length);
            if (end > rangeStart)
                tree.ranges.push_back({rangeStart, end, rangeKind, 0, 0});
            rangeStart = -1;
        }
        int lineScope = stack.empty() ? -1 : stack.back().node; // the block the line is in
        // Folding: brackets and keyword pairs outside comments and strings.
        if (!wasOpen || !isOpen) {
            bool firstToken = true;
            for (const Token &t : tokens) {
                if (t.kind == TokenKind::Comment || t.kind == TokenKind::String) {
                    firstToken = false;
                    continue;
                }
                const qint64 at = lineStart + t.start;
                if (t.kind == TokenKind::Bracket && t.length == 1) {
                    const QChar b = line[t.start];
                    // The folding brackets are named by their opening character ("{(").
                    const QChar opening = b == QLatin1Char(')') ? QLatin1Char('(') : b == QLatin1Char(']') ? QLatin1Char('[')
                                          : b == QLatin1Char('}') ? QLatin1Char('{') : b;
                    if (m_foldBrackets.contains(opening)) {
                        const QString close = closingOf(b);
                        if (!close.isEmpty()) {
                            const int node = push(b == QLatin1Char('{') ? StructureNode::Kind::Object : StructureNode::Kind::Array, at, close);
                            // The name: the line up to the bracket, or the line before ("void f()\n{").
                            if (QStringView(line).first(t.start).trimmed().isEmpty() && previousLineStart >= 0)
                                lineName(previousLineStart, previousLineStart, previousLineEnd, tree.nodes[size_t(node)]);
                            else
                                lineName(lineStart, lineStart, at, tree.nodes[size_t(node)]);
                        } else {
                            pop(QString(b), at + 1);
                        }
                    }
                } else if (!m_blocks.empty()) {
                    const QString word = normalized(line.mid(t.start, t.length));
                    if (const auto lenient = m_lenientCloses.constFind(word); lenient != m_lenientCloses.cend()) {
                        pop(*lenient, lineEnd);
                        firstToken = false;
                        continue;
                    }
                    for (const Block &block : m_blocks) {
                        if (word == block.close) {
                            unclosedWords.clear();
                            const bool closed = pop(block.close, lineEnd);
                            if (m_checkBlocks) {
                                // Blocks inside that were not closed: their end is missing before this line.
                                qsizetype indent = 0;
                                while (indent < line.size() && isBlank(line[indent]))
                                    ++indent;
                                for (const QString &missingClose : unclosedWords)
                                    if (const QString shown = closeTextOf(missingClose); !shown.isEmpty())
                                        blockErrors.push_back({lineStart + indent, 0,
                                                               message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "Missing %1")).arg(shown),
                                                               SyntaxError::Severity::Error});
                                if (!closed)
                                    blockErrors.push_back({at, t.length,
                                                           message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "%1 closes nothing"))
                                                               .arg(line.mid(t.start, t.length)),
                                                           SyntaxError::Severity::Error});
                            }
                            break;
                        }
                        if (word == block.open && block.unless.isValid() && !block.unless.pattern().isEmpty()
                            && block.unless.match(line).hasMatch())
                            break;
                        if (word == block.open && !block.notInside.isEmpty() && !stack.empty() && stack.back().close == block.notInside)
                            break;
                        if (word == block.open && (!block.atLineStart || firstToken)) {
                            const int node = push(StructureNode::Kind::Section, at, block.close);
                            lineName(lineStart, at, lineEnd, tree.nodes[size_t(node)]);
                            break;
                        }
                    }
                }
                firstToken = false;
            }
        }
        // Syntax checks, not on lines wholly inside a comment or string.
        if (syntaxChecks && !(wasOpen && isOpen)) {
            // The code of the line: comments blanked, without the line ending.
            QString code = line;
            if (code.endsWith(QLatin1Char('\r')))
                code.chop(1);
            for (const Token &t : tokens)
                if (t.kind == TokenKind::Comment)
                    for (qsizetype k = t.start; k < t.start + t.length && k < code.size(); ++k)
                        code[k] = QLatin1Char(' ');
            qsizetype first = 0;
            while (first < code.size() && code[first].isSpace())
                ++first;
            qsizetype last = code.size() - 1;
            while (last >= first && code[last].isSpace())
                --last;
            if (first <= last) {
                // Where a closing character is missing: after the code, before a final ";", "{" or ",".
                qsizetype gap = last + 1;
                if (code[last] == QLatin1Char(';') || code[last] == QLatin1Char('{') || code[last] == QLatin1Char(',')) {
                    gap = last;
                    while (gap > first && code[gap - 1].isSpace())
                        --gap;
                }
                // The line before ended a statement, or it was not one ("Foo(a,\n b)" goes on).
                const bool openBefore = std::any_of(openBrackets.begin(), openBrackets.end(),
                                                    [](const OpenBracket &b) { return b.bracket != QLatin1Char('{'); });
                qsizetype wordEnd = first;
                while (wordEnd < code.size() && isIdentifierChar(code[wordEnd]))
                    ++wordEnd;
                const QString firstWord = normalized(code.mid(first, wordEnd - first));
                // A ";" missing at the end of the line before: unless this line goes on with it.
                if (pendingSemicolon >= 0) {
                    static const QString continuing = QStringLiteral("{.?:+-*/%&|=<>,)]^");
                    static const QSet<QString> continuingWords{QStringLiteral("where"), QStringLiteral("when"), QStringLiteral("else"),
                                                               QStringLiteral("catch"), QStringLiteral("finally"), QStringLiteral("extends"),
                                                               QStringLiteral("implements"), QStringLiteral("throws"),
                                                               QStringLiteral("select"), QStringLiteral("orderby"), QStringLiteral("group"), QStringLiteral("join"),
                                                               QStringLiteral("let"), QStringLiteral("into"), QStringLiteral("on")};
                    if (!continuing.contains(code[first]) && !continuingWords.contains(firstWord))
                        syntaxError(pendingSemicolon, 0, missing(QStringLiteral(";")));
                    pendingSemicolon = -1;
                }
                const bool controlDone = previousLast == QLatin1Char(')') && !openBefore && m_noSemicolonAfter.contains(statementWord);
                const bool fresh = previousLast.isNull() || QStringLiteral(";{}:").contains(previousLast) || statementSkipped || controlDone
                                   || m_noSemicolonAfter.contains(normalized(previousCode.mid(previousCode.lastIndexOf(QLatin1Char(' ')) + 1)));
                if (fresh && !openBefore) {
                    statementWord = firstWord;
                    statementSkipped = code[first] == QLatin1Char('#') || code[first] == QLatin1Char('[') || code[first] == QLatin1Char('@');
                }
                if (m_checkStrings && state.openString >= 0)
                    syntaxError(lineStart + state.openString, std::max<qint64>(1, code.size() - state.openString),
                                message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "The string is not closed")));
                if (m_checkBrackets || m_checkSemicolons) {
                    for (const Token &t : tokens) {
                        if (t.kind != TokenKind::Bracket || t.length != 1)
                            continue;
                        const QChar b = line[t.start];
                        if (b == QLatin1Char('(') || b == QLatin1Char('[') || b == QLatin1Char('{')) {
                            const QString before = code.left(t.start).trimmed();
                            openBrackets.push_back({b, lineStart + gap, b == QLatin1Char('{') && isStatementBlock(before.isEmpty() ? previousCode : before)});
                            continue;
                        }
                        if (b != QLatin1Char(')') && b != QLatin1Char(']') && b != QLatin1Char('}'))
                            continue;
                        qsizetype k = qsizetype(openBrackets.size()) - 1;
                        while (k >= 0 && closingBracket(openBrackets[size_t(k)].bracket) != QString(b))
                            --k;
                        if (k < 0) {
                            if (m_checkBrackets)
                                syntaxError(lineStart + t.start, 1, message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "%1 closes nothing")).arg(b));
                            continue;
                        }
                        // Brackets opened after the matching one are not closed.
                        while (qsizetype(openBrackets.size()) - 1 > k) {
                            if (m_checkBrackets)
                                syntaxError(openBrackets.back().gap, 0, missing(closingBracket(openBrackets.back().bracket)));
                            openBrackets.pop_back();
                        }
                        openBrackets.pop_back();
                    }
                }
                // This line may need a ";": a statement in a body, ending with a word, number, string or bracket.
                if (m_checkSemicolons && !statementSkipped && !m_noSemicolonAfter.contains(statementWord)) {
                    const bool inBody = openBrackets.empty() || (openBrackets.back().bracket == QLatin1Char('{') && openBrackets.back().statements);
                    const QChar end = code[last];
                    qsizetype lastWord = last + 1;
                    while (lastWord > first && isIdentifierChar(code[lastWord - 1]))
                        --lastWord;
                    const bool ends = isIdentifierChar(end) || end == QLatin1Char('"') || end == QLatin1Char('\'') || end == QLatin1Char(')')
                                      || end == QLatin1Char(']');
                    if (inBody && ends && !isOpen && !m_noSemicolonAfter.contains(normalized(code.mid(lastWord, last + 1 - lastWord))))
                        pendingSemicolon = lineStart + last + 1;
                }
                lastCodeEnd = lineStart + last + 1;
                previousCode = code.mid(first, last + 1 - first);
                previousLast = code[last];
            }
        }
        // Indentation folding (lines inside a multi-line string belong to the block).
        if (m_indentFolding && wasOpen)
            lastContentEnd = lineEnd;
        if (m_indentFolding && !wasOpen) {
            int indent = 0;
            while (indent < line.size() && isBlank(line[indent]))
                ++indent;
            const bool content = indent < line.size() && line[indent] != QLatin1Char('\r') && line[indent] != QLatin1Char('#');
            if (content) {
                while (!indents.empty() && indents.back().first >= indent) {
                    StructureNode &node = tree.nodes[size_t(indents.back().second)];
                    node.end = lastContentEnd;
                    node.closed = true;
                    indents.pop_back();
                    stack.pop_back();
                }
                lineScope = stack.empty() ? -1 : stack.back().node;
                if (line.trimmed().endsWith(QLatin1Char(':'))) {
                    const int node = push(StructureNode::Kind::Section, lineStart + indent, QStringLiteral("\x01indent"));
                    lineName(lineStart, lineStart + indent, lineEnd, tree.nodes[size_t(node)]);
                    indents.emplace_back(indent, node);
                }
                lastContentEnd = lineEnd;
            }
        }
        // Symbols, variables and words (not on lines inside a comment or string).
        if (!wasOpen || !isOpen) {
            checkLine(checks, line, lineStart, tokens, hints);
            const auto inComment = [&](qsizetype pos) {
                for (const Token &t : tokens)
                    if (t.kind == TokenKind::Comment && pos >= t.start && pos < t.start + t.length)
                        return true;
                return false;
            };
            const int scope = blockOf(lineScope);
            const ScopeKind kind = kindOf(scope);
            const auto define = [&](const QString &name, qint64 offset) {
                defined.insert(normalized(name));
                addSymbol(Symbol::Kind::Variable, name, {}, offset, -1);
            };
            const QRegularExpression::MatchOptions anchored = hasVariableUse ? anchoredIn(line) : QRegularExpression::MatchOptions();
            for (const Token &t : tokens) {
                if (hasVariableUse && t.kind == TokenKind::Variable) {
                    const QRegularExpressionMatch m = m_variableUse.match(line, t.start, QRegularExpression::NormalMatch, anchored);
                    if (m.hasMatch() && m.capturedEnd(u"name") <= t.start + t.length && !m.captured(u"name").isEmpty()) {
                        QString written = line.mid(t.start, t.length);
                        if (written.endsWith(QLatin1Char('\r')))
                            written.chop(1);
                        uses.push_back({m.captured(u"name"), written, lineStart + t.start, t.length});
                    }
                } else if (t.kind == TokenKind::Plain && t.length >= 3 && wordSet.size() < 5000) {
                    const QString word = line.mid(t.start, t.length);
                    if (!wordSet.contains(word)) {
                        wordSet.insert(word);
                        words.push_back({Symbol::Kind::Word, word, {}, lineStart + t.start, -1});
                    }
                }
            }
            for (const Definition &d : m_definitions) {
                QRegularExpressionMatchIterator it = d.pattern.globalMatch(line);
                while (it.hasNext()) {
                    const QRegularExpressionMatch m = it.next();
                    if (m.hasCaptured(QStringLiteral("name"))) {
                        if (!inComment(m.capturedStart(u"name")))
                            define(m.captured(u"name"), lineStart + m.capturedStart(u"name"));
                    } else if (m.hasCaptured(QStringLiteral("names")) && !inComment(m.capturedStart(u"names"))) {
                        const QString list = m.captured(u"names");
                        QRegularExpressionMatchIterator names = d.names.globalMatch(list);
                        while (names.hasNext()) {
                            const QRegularExpressionMatch n = names.next();
                            const bool group = n.hasCaptured(QStringLiteral("name"));
                            const QString name = group ? n.captured(u"name") : n.captured(0);
                            const qsizetype at = group ? n.capturedStart(u"name") : n.capturedStart(0);
                            if (!name.isEmpty())
                                define(name, lineStart + m.capturedStart(u"names") + at);
                        }
                    }
                }
            }
            for (const SymbolRule &rule : m_symbolRules) {
                if ((rule.where == Where::Body && kind == ScopeKind::Other) || (rule.where == Where::Class && kind != ScopeKind::Class))
                    continue;
                const QRegularExpressionMatch m = rule.pattern.match(line);
                if (!m.hasMatch() || inComment(m.capturedStart()))
                    continue;
                const QString name = m.captured(u"name");
                const QString type = m.captured(u"type");
                // "return x(...)" or "else if (...)" are no declarations.
                if (name.isEmpty() || m_words.contains(normalized(name)) || (!type.isEmpty() && isKeyword(type)))
                    continue;
                const bool member = kind == ScopeKind::Class;
                const Symbol::Kind symbolKind = rule.kind == Symbol::Kind::Function ? (member ? Symbol::Kind::Method : Symbol::Kind::Function)
                                                                                    : (member ? Symbol::Kind::Field : Symbol::Kind::Variable);
                addSymbol(symbolKind, name, m.captured(u"params").simplified(), lineStart + m.capturedStart(u"name"), member ? scope : -1);
                break;
            }
            if (!m_memberRules.empty()) {
                if (const int owner = classOf(lineScope); owner >= 0) {
                    for (const QRegularExpression &rule : m_memberRules) {
                        QRegularExpressionMatchIterator it = rule.globalMatch(line);
                        while (it.hasNext()) {
                            const QRegularExpressionMatch m = it.next();
                            if (!inComment(m.capturedStart(u"name")))
                                addSymbol(Symbol::Kind::Field, m.captured(u"name"), {}, lineStart + m.capturedStart(u"name"), owner);
                        }
                    }
                }
            }
        }
        if (!QStringView(line).trimmed().isEmpty()) {
            previousLineStart = lineStart;
            previousLineEnd = lineEnd;
        }
        lineStart = lineEnd + 1;
    }
    // What is still open at the end.
    if (m_checkBlocks) {
        for (SyntaxError &error : blockErrors)
            if (tree.errors.size() < 1000)
                tree.errors.push_back(std::move(error));
        for (const Open &open : stack)
            if (const QString shown = open.close.startsWith(QLatin1Char('\x01')) ? QString() : closeTextOf(open.close); !shown.isEmpty())
                syntaxError(lastCodeEnd, 0, missing(shown));
    }
    if (syntaxChecks) {
        if (pendingSemicolon >= 0)
            syntaxError(pendingSemicolon, 0, missing(QStringLiteral(";")));
        if (m_checkBrackets)
            for (const OpenBracket &b : openBrackets)
                syntaxError(b.bracket == QLatin1Char('{') ? lastCodeEnd : b.gap, 0, missing(closingBracket(b.bracket)));
        if (m_checkStrings && (state.blockComment >= 0 || state.string >= 0) && rangeStart >= 0)
            syntaxError(rangeStart, 1, state.blockComment >= 0 ? message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "The comment is not closed"))
                                                               : message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "The string is not closed")));
    }
    if (rangeStart >= 0 && rangeStart < text.size())
        tree.ranges.push_back({rangeStart, qint64(text.size()), rangeKind, 0, 0});
    for (const auto &[indent, node] : indents) {
        Q_UNUSED(indent);
        tree.nodes[size_t(node)].end = lastContentEnd;
        tree.nodes[size_t(node)].closed = true;
    }
    // Classes, then the words.
    if (m_classes.isValid() && !m_classes.pattern().isEmpty()) {
        for (int node = 0; node < int(tree.nodes.size()) && !cancelled; ++node) {
            const StructureNode &n = tree.nodes[size_t(node)];
            if (n.kind == StructureNode::Kind::Array || n.nameStart < 0 || kindOf(node) != ScopeKind::Class)
                continue;
            const QRegularExpressionMatch m = m_classes.match(QString::fromLatin1(text.sliced(n.nameStart, n.nameLength)));
            addSymbol(Symbol::Kind::Class, m.captured(u"name"), {}, n.nameStart, -1);
        }
    }
    for (const Use &use : uses)
        addSymbol(Symbol::Kind::Variable, use.name, {}, use.offset, -1); // also those set elsewhere (environment)
    for (Symbol &word : words)
        if (!symbolKeys.contains(QStringLiteral("0|-1|") + word.name)) // not already a variable
            tree.symbols.push_back(std::move(word));
    // Programs, labels, includes and macros.
    QSet<QString> functions;
    for (const Symbol &symbol : tree.symbols)
        if (symbol.kind == Symbol::Kind::Function)
            functions.insert(normalized(symbol.name));
    finishChecks(checks, filePath, functions, hints, cancelled);
    for (SyntaxError &hint : hints)
        if (tree.errors.size() < 1000)
            tree.errors.push_back(std::move(hint));
    // Hints for variables that are used but never set in the file.
    if (m_checkVariables) {
        const bool ignore = m_ignoreVariables.isValid() && !m_ignoreVariables.pattern().isEmpty();
        for (const Use &use : uses) {
            if (tree.errors.size() >= 500)
                break;
            const QString name = normalized(use.name);
            if (defined.contains(name) || m_builtinVariables.contains(name) || (ignore && m_ignoreVariables.match(use.name).hasMatch()))
                continue;
            tree.errors.push_back({use.offset, use.length,
                                   message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "%1 is not defined in this file")).arg(use.text),
                                   SyntaxError::Severity::Hint});
        }
    }
    std::stable_sort(tree.errors.begin(), tree.errors.end(),
                     [](const SyntaxError &a, const SyntaxError &b) { return a.offset < b.offset; });
    return tree;
}

QString DescribedLanguage::path(const StructureTree &tree, int node, const std::function<QByteArray(qint64, qint64)> &read) const
{
    if (m_lazy)
        return body().path(tree, node, read);
    QStringList names;
    for (int n = node; n >= 0; n = tree.nodes[size_t(n)].parent) {
        const StructureNode &current = tree.nodes[size_t(n)];
        if (current.nameStart >= 0 && current.nameLength > 0) {
            QString name = QString::fromUtf8(read(current.nameStart, current.nameLength)).simplified();
            if (name.endsWith(QLatin1Char('{')))
                name.chop(1);
            if (!name.trimmed().isEmpty())
                names.prepend(name.trimmed());
        }
    }
    return names.join(QStringLiteral(" › "));
}

// ---------------------------------------------------------------- typing

std::optional<TypingAction> DescribedLanguage::typed(char32_t character, const TypingContext &context) const
{
    if (m_lazy)
        return body().typed(character, context);
    if (character > 0x7F)
        return std::nullopt;
    const QChar c = QChar(char16_t(character));
    const QByteArrayView after = context.after;
    const char next = after.isEmpty() ? 0 : after.front();
    const char previous = context.before.isEmpty() ? 0 : context.before.back();
    // Typing over the closing character that is already there.
    if ((c == QLatin1Char(')') || c == QLatin1Char(']') || c == QLatin1Char('}')) && next == char(character) && m_brackets.contains(c))
        return TypingAction{QByteArray(1, char(character)), -1, 1, 0};
    if (m_brackets.contains(c) && !closingOf(c).isEmpty()) {
        if (next == 0 || next == '\n' || next == '\r' || next == ' ' || next == '\t' || next == ')' || next == ']' || next == '}' || next == ';'
            || next == ',')
            return TypingAction{QByteArray(1, char(character)) + closingOf(c).toLatin1(), 1, 0, 0};
        return std::nullopt;
    }
    // Quotes of single-character strings.
    for (const StringKind &kind : m_strings) {
        if (kind.open.size() != 1 || kind.open[0] != c || kind.close != kind.open)
            continue;
        if (next == char(character))
            return TypingAction{QByteArray(1, char(character)), -1, 1, 0};
        const bool word = (previous && (std::isalnum(uchar(previous)) || previous == '_')) || (next && (std::isalnum(uchar(next)) || next == '_'));
        if (word || previous == char(character))
            return std::nullopt;
        return TypingAction{QByteArray(2, char(character)), 1, 0, 0};
    }
    return std::nullopt;
}

std::optional<TypingAction> DescribedLanguage::newline(const TypingContext &context) const
{
    if (m_lazy)
        return body().newline(context);
    const QByteArrayView before = context.before;
    qsizetype indentLength = 0;
    while (indentLength < before.size() && (before[indentLength] == ' ' || before[indentLength] == '\t'))
        ++indentLength;
    const QByteArray indent = before.first(indentLength).toByteArray();
    const QByteArray deeper = indent + context.indentUnit.toByteArray();
    const QByteArray lineEnding = context.lineEnding.toByteArray();
    QByteArrayView line = before;
    while (!line.isEmpty() && (line.back() == ' ' || line.back() == '\t'))
        line.chop(1);
    const char last = line.isEmpty() ? 0 : line.back();
    qsizetype k = 0;
    while (k < context.after.size() && (context.after[k] == ' ' || context.after[k] == '\t'))
        ++k;
    const char next = k < context.after.size() ? context.after[k] : 0;
    if ((last == '{' || last == '[' || last == '(') && m_brackets.contains(QLatin1Char(last))) {
        const char closing = last == '{' ? '}' : last == '[' ? ']' : ')';
        if (next == closing)
            return TypingAction{lineEnding + deeper + lineEnding + indent, lineEnding.size() + deeper.size(), 0, 0};
        return TypingAction{lineEnding + deeper, -1, 0, 0};
    }
    if (m_indentAfterColon && last == ':')
        return TypingAction{lineEnding + deeper, -1, 0, 0};
    return TypingAction{lineEnding + indent, -1, 0, 0};
}

std::optional<TypingAction> DescribedLanguage::backspace(const TypingContext &context) const
{
    if (m_lazy)
        return body().backspace(context);
    if (context.before.isEmpty() || context.after.isEmpty())
        return std::nullopt;
    const char open = context.before.back();
    const char close = context.after.front();
    const bool pair = (open == '(' && close == ')') || (open == '[' && close == ']') || (open == '{' && close == '}')
                      || ((open == '"' || open == '\'') && open == close);
    if (pair && (m_brackets.contains(QLatin1Char(open)) || open == '"' || open == '\''))
        return TypingAction{QByteArray(), -1, 1, 1};
    return std::nullopt;
}

namespace {

// The innermost block around `offset` that is not a bracket pair inside a line.
int enclosingBlock(const StructureTree &tree, qint64 offset)
{
    int best = -1;
    for (int i = 0; i < int(tree.nodes.size()); ++i) {
        const StructureNode &n = tree.nodes[size_t(i)];
        if (n.kind == StructureNode::Kind::Array || n.start >= offset)
            continue;
        // Indented blocks (Python) end at the end of their last line: the caret there is inside.
        const bool inside = offset < n.end || (offset == n.end && (n.kind == StructureNode::Kind::Section || !n.closed));
        if (inside && (best < 0 || n.depth >= tree.nodes[size_t(best)].depth))
            best = i;
    }
    return best;
}

QString kindName(Symbol::Kind kind)
{
    switch (kind) {
    case Symbol::Kind::Variable: return message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "variable"));
    case Symbol::Kind::Function: return message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "function"));
    case Symbol::Kind::Method: return message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "method"));
    case Symbol::Kind::Field: return message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "field"));
    case Symbol::Kind::Class: return message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "class"));
    case Symbol::Kind::Word: break;
    }
    return {};
}

// "(self, a, b)" -> "(a, b)": Python's self and cls are not passed.
QString shownParameters(const QString &params)
{
    static const QRegularExpression self(QStringLiteral("^\\(\\s*(?:self|cls)\\s*(?:,\\s*|(?=\\)))"));
    QString shown = params;
    shown.replace(self, QStringLiteral("("));
    return shown;
}

CompletionItem symbolItem(const Symbol &symbol)
{
    CompletionItem item;
    item.label = symbol.name;
    item.detail = kindName(symbol.kind);
    item.text = symbol.name.toLatin1();
    const bool callable = symbol.kind == Symbol::Kind::Function || symbol.kind == Symbol::Kind::Method;
    if (callable && symbol.detail.startsWith(QLatin1Char('('))) {
        const QString params = shownParameters(symbol.detail);
        item.label += params.endsWith(QLatin1Char(')')) ? params : params + QStringLiteral("…)");
        item.text += "()";
        // Inside the parentheses when there are parameters to type.
        if (!QStringView(params).mid(1).trimmed().startsWith(QLatin1Char(')')))
            item.caret = item.text.size() - 1;
    }
    return item;
}

} // namespace

CompletionResult DescribedLanguage::complete(const CompletionRequest &request) const
{
    if (m_lazy)
        return body().complete(request);
    CompletionResult result;
    const Qt::CaseSensitivity cs = m_caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
    const qsizetype start = wordStart(request.before);
    const QString prefix = QString::fromLatin1(request.before.sliced(start));
    // Not inside a comment; inside a string only variables (interpolation).
    LexState state;
    std::vector<Token> tokens;
    lex(QString::fromLatin1(request.before), state, tokens);
    const bool inText = !tokens.empty() && tokens.back().start + tokens.back().length >= request.before.size()
                        && tokens.back().start < request.before.size();
    if (inText && tokens.back().kind == TokenKind::Comment)
        return result;
    const bool inString = inText && tokens.back().kind == TokenKind::String;
    const auto matches = [&](const QString &name, const QString &typed) {
        return name.size() > typed.size() && name.startsWith(typed, cs);
    };
    // Labels after goto, loop variables and modifiers (%%~nF), members of library classes.
    if (!inString) {
        if (std::optional<CompletionResult> labels = completeLabels(request))
            return *labels;
    }
    if (std::optional<CompletionResult> modifiers = completeModifiers(request))
        return *modifiers;
    if (!inString) {
        if (std::optional<CompletionResult> members = completeMembers(request))
            return *members;
    }

    // Members of the own class after this. / self. / $this->.
    // The word may contain characters that are no identifier characters here ("$this->x").
    qsizetype memberStart = request.before.size();
    while (memberStart > 0 && (std::isalnum(uchar(request.before[memberStart - 1])) || request.before[memberStart - 1] == '_'))
        --memberStart;
    const QString member = QString::fromLatin1(request.before.sliced(memberStart));
    for (const QString &access : m_memberAccess) {
        const QByteArray a = access.toLatin1();
        if (inString || !request.before.first(memberStart).endsWith(a) || !request.tree)
            continue;
        // "x.this." is not the own object.
        const qsizetype accessStart = memberStart - a.size();
        if (accessStart > 0 && std::isalnum(uchar(a.front())) && (std::isalnum(uchar(request.before[accessStart - 1])) || request.before[accessStart - 1] == '_'
                                                                  || request.before[accessStart - 1] == '.'))
            continue;
        int cls = -1;
        for (int node = enclosingBlock(*request.tree, request.offset); node >= 0; node = request.tree->nodes[size_t(node)].parent) {
            const StructureNode &n = request.tree->nodes[size_t(node)];
            if (n.kind != StructureNode::Kind::Array && n.nameStart >= 0
                && scopeKind(QString::fromLatin1(request.read(n.nameStart, n.nameLength))) == ScopeKind::Class) {
                cls = node;
                break;
            }
        }
        if (cls < 0)
            return result;
        std::vector<const Symbol *> members;
        for (const Symbol &symbol : request.tree->symbols)
            if (symbol.scope == cls && (member.isEmpty() || matches(symbol.name, member)))
                members.push_back(&symbol);
        std::stable_sort(members.begin(), members.end(), [](const Symbol *a, const Symbol *b) {
            return a->name.compare(b->name, Qt::CaseInsensitive) < 0;
        });
        for (const Symbol *symbol : members) {
            result.items.push_back(symbolItem(*symbol));
            if (result.items.size() >= 50)
                break;
        }
        result.replaceBefore = member.size();
        return result;
    }

    // Variables after their sign: $na -> $name, %us -> %username%.
    for (const VariableForm &form : m_variableForms) {
        const QByteArray sign = form.prefix.toLatin1();
        const QByteArrayView word = request.before.sliced(memberStart);
        if (!request.before.first(memberStart).endsWith(sign))
            continue;
        const qsizetype signStart = memberStart - sign.size();
        // %%i in Batch is a loop variable, $$ a literal.
        if (signStart > 0 && request.before[signStart - 1] == sign.back())
            break;
        if (request.typed && word.size() < 1) {
            // The sign was just typed: it opens a variable unless it closes one ("%name%").
            const QByteArrayView opened = request.before.first(signStart);
            const qsizetype signs = opened.count(QByteArrayView(sign)) - 2 * opened.count(QByteArray(sign + sign));
            if (form.suffix.isEmpty() || request.typed != char32_t(uchar(sign.back())) || signs % 2 != 0)
                break;
        }
        const QString typed = QString::fromLatin1(word);
        QStringList names;
        QSet<QString> seen;
        const auto add = [&](const QString &name) {
            if ((typed.isEmpty() || matches(name, typed)) && !seen.contains(normalized(name))) {
                seen.insert(normalized(name));
                names << name;
            }
        };
        if (request.tree)
            for (const Symbol &symbol : request.tree->symbols)
                if (symbol.kind == Symbol::Kind::Variable)
                    add(symbol.name);
        for (const QString &name : m_builtinVariableNames)
            add(name);
        names.sort(Qt::CaseInsensitive);
        const std::shared_ptr<const Reference> ref = reference();
        for (const QString &name : std::as_const(names)) {
            CompletionItem item;
            item.label = form.prefix + name + form.suffix;
            const QString about = ref ? ref->variables.value(normalized(name)) : QString();
            item.detail = about.isEmpty() ? kindName(Symbol::Kind::Variable) : about.size() > 60 ? about.left(59) + QStringLiteral("…") : about;
            item.text = item.label.toLatin1();
            result.items.push_back(item);
            if (result.items.size() >= 80)
                break;
        }
        result.replaceBefore = sign.size() + word.size();
        return result;
    }
    if (inString)
        return result;

    // Options of the command on the line ("/C" after choice, "-Recurse" after Get-ChildItem,
    // "--amend" after git commit) and subcommands ("git co" -> commit).
    if (std::optional<CompletionResult> line = completeCommandLine(request))
        return *line;

    // Words: what the file defines, the language's keywords, words used in the file.
    if (prefix.size() < (request.typed ? 3 : 1))
        return result;
    QSet<QString> seen;
    const auto add = [&](CompletionItem item) {
        if (seen.contains(QString::fromLatin1(item.text)) || result.items.size() >= 50)
            return;
        seen.insert(QString::fromLatin1(item.text));
        result.items.push_back(std::move(item));
    };
    std::vector<const Symbol *> defined;
    std::vector<const Symbol *> used;
    if (request.tree) {
        for (const Symbol &symbol : request.tree->symbols) {
            // Members too (called without this. inside the class, or after obj.); variables
            // with a sign only after the sign.
            if (!matches(symbol.name, prefix))
                continue;
            if (symbol.kind == Symbol::Kind::Variable && !m_variableForms.empty())
                continue;
            (symbol.kind == Symbol::Kind::Word ? used : defined).push_back(&symbol);
        }
    }
    const auto byName = [](const Symbol *a, const Symbol *b) { return a->name.compare(b->name, Qt::CaseInsensitive) < 0; };
    std::stable_sort(defined.begin(), defined.end(), byName);
    std::stable_sort(used.begin(), used.end(), byName);
    for (const Symbol *symbol : defined)
        add(symbolItem(*symbol));
    for (const QString &word : m_completionWords) {
        if (matches(word, prefix)) {
            CompletionItem item;
            item.label = word;
            item.text = word.toLatin1();
            add(item);
        }
    }
    // The commands of the reference and the programs in the PATH, the functions of
    // the standard library.
    if (const std::shared_ptr<const Reference> ref = reference()) {
        QStringList functions;
        for (const FunctionInfo &info : ref->functions)
            if (matches(info.name, prefix) && !info.name.contains(QLatin1Char('.')) && !info.name.mid(prefix.size()).contains(QLatin1String("::")))
                functions << info.name;
        functions.sort(Qt::CaseInsensitive);
        for (const QString &name : std::as_const(functions)) {
            const FunctionInfo &info = ref->functions[name];
            CompletionItem item;
            item.label = name;
            const QString signature = info.signatures.value(0);
            item.detail = signature.size() > 60 ? signature.left(59) + QStringLiteral("…") : signature;
            item.text = name.toLatin1();
            add(item);
        }
        QStringList names;
        for (const CommandInfo &info : ref->commands)
            if (matches(info.name, prefix))
                names << info.name;
        names.sort(Qt::CaseInsensitive);
        for (const QString &name : std::as_const(names)) {
            CompletionItem item;
            item.label = name;
            const QString summary = ref->commands.value(normalized(name)).summary;
            item.detail = summary.size() > 60 ? summary.left(59) + QStringLiteral("…") : summary;
            item.text = name.toLatin1();
            add(item);
        }
    }
    if (!m_programCheck.isEmpty()) {
        const auto addProgram = [&](const QString &name) {
            if (matches(name, prefix)) {
                CompletionItem item;
                item.label = name;
                item.detail = message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "program"));
                item.text = name.toLatin1();
                add(item);
            }
        };
#ifdef Q_OS_WIN
        const bool here = m_programCheck == QLatin1String("windows");
#else
        const bool here = m_programCheck == QLatin1String("unix");
#endif
        if (here)
            if (const auto programs = ProgramIndex::instance().programs(false))
                for (const QString &name : programs->display)
                    addProgram(name);
        for (const QString &name : m_knownProgramNames)
            addProgram(name);
    }
    for (const Symbol *symbol : used)
        add(symbolItem(*symbol));
    result.replaceBefore = prefix.size();
    return result;
}

// ---------------------------------------------------------------- signatures (ghost text)

std::optional<InlineSuggestion> DescribedLanguage::suggestInline(const CompletionRequest &request) const
{
    if (m_lazy)
        return body().suggestInline(request);
    // Only at the end of a line.
    for (const char c : request.after) {
        if (c == '\n' || c == '\r')
            break;
        if (c != ' ' && c != '\t')
            return std::nullopt;
    }
    // Where output went before: ">> log.txt", "2>&1".
    if (std::optional<InlineSuggestion> redirection = suggestRedirection(request))
        return redirection;
    if (m_signatures.empty() || !request.tree)
        return std::nullopt;
    const QString before = QString::fromLatin1(request.before);
    // Not in a comment or string.
    LexState state;
    std::vector<Token> tokens;
    lex(before, state, tokens);
    if (!tokens.empty() && (tokens.back().kind == TokenKind::Comment || tokens.back().kind == TokenKind::String)
        && tokens.back().start + tokens.back().length >= before.size())
        return std::nullopt;
    const int block = enclosingBlock(*request.tree, request.offset);
    ScopeKind scope = ScopeKind::Top;
    if (block >= 0) {
        const StructureNode &n = request.tree->nodes[size_t(block)];
        scope = n.nameStart >= 0 ? scopeKind(QString::fromLatin1(request.read(n.nameStart, n.nameLength))) : ScopeKind::Other;
    }
    for (const Signature &signature : m_signatures) {
        if ((signature.where == Where::Body && scope == ScopeKind::Other) || (signature.where == Where::Class && scope != ScopeKind::Class))
            continue;
        const QRegularExpressionMatch m = signature.pattern.match(before);
        if (!m.hasMatch())
            continue;
        const QString name = m.captured(u"name");
        const QString type = m.captured(u"type");
        // "return value", "public static", "new Foo" ...
        if (name.isEmpty() || m_words.contains(normalized(name)) || (!type.isEmpty() && isKeyword(type)))
            continue;
        // Braces on their own line or not: as the file does it, else the language's habit.
        bool ownLine = signature.ownLine;
        if (!signature.textOwnLine.isEmpty() && !signature.text.isEmpty()) {
            int own = 0;
            int same = 0;
            for (const StructureNode &n : request.tree->nodes) {
                if (n.kind != StructureNode::Kind::Object || own + same >= 40)
                    continue;
                const qint64 from = std::max<qint64>(0, n.start - 200);
                const QByteArray head = request.read(from, n.start - from);
                const QByteArray line = head.mid(head.lastIndexOf('\n') + 1);
                (line.trimmed().isEmpty() ? own : same) += 1;
            }
            if (own != same)
                ownLine = own > same;
        }
        return expandSignature(signature, m, request, ownLine, scope == ScopeKind::Class);
    }
    return std::nullopt;
}

std::optional<InlineSuggestion> DescribedLanguage::expandSignature(const Signature &signature, const QRegularExpressionMatch &match,
                                                                   const CompletionRequest &request, bool ownLine, bool inClass) const
{
    QString pattern = inClass && !signature.textInClass.isEmpty() ? signature.textInClass
                      : ownLine && !signature.textOwnLine.isEmpty() ? signature.textOwnLine
                      : !signature.text.isEmpty()                   ? signature.text
                                                                    : signature.textOwnLine;
    // What is returned: by type; nothing for void (or without a type).
    QString type = match.captured(u"type");
    type.remove(QLatin1Char(' ')).remove(QLatin1Char('\t'));
    QString value;
    if (!type.isEmpty() && !signature.noReturn.contains(type) && !signature.returnLine.isEmpty()) {
        if (type.endsWith(QLatin1Char('*')) && signature.values.contains(QStringLiteral("pointer")))
            value = signature.values.value(QStringLiteral("pointer"));
        else
            value = signature.values.value(type, signature.values.value(QStringLiteral("*")));
    }
    qsizetype indentLength = 0;
    while (indentLength < request.before.size() && (request.before[indentLength] == ' ' || request.before[indentLength] == '\t'))
        ++indentLength;
    const QByteArray indent = request.before.first(indentLength).toByteArray();
    const QByteArray lineEnding = request.lineEnding.isEmpty() ? QByteArray("\n") : request.lineEnding.toByteArray();
    const QByteArray unit = request.indentUnit.isEmpty() ? QByteArray("    ") : request.indentUnit.toByteArray();
    const QString caretMark = QStringLiteral("${caret}");
    InlineSuggestion suggestion;
    QStringList shown;
    const QStringList lines = pattern.split(QLatin1Char('\n'));
    for (qsizetype i = 0; i < lines.size(); ++i) {
        QString line = lines[i];
        if (line.contains(QLatin1String("${return}"))) {
            if (value.isEmpty())
                continue;
            line.replace(QLatin1String("${return}"), QString(signature.returnLine).replace(QLatin1String("${value}"), value));
        }
        qsizetype tabs = 0;
        while (tabs < line.size() && line[tabs] == QLatin1Char('\t'))
            ++tabs;
        QByteArray piece = i == 0 ? QByteArray() : lineEnding + indent;
        for (qsizetype t = 0; t < tabs; ++t)
            piece += unit;
        const QString rest = line.mid(tabs);
        if (const qsizetype caret = rest.indexOf(caretMark); caret >= 0) {
            suggestion.caret = suggestion.text.size() + piece.size() + caret;
            piece += (rest.left(caret) + rest.mid(caret + caretMark.size())).toLatin1();
        } else {
            piece += rest.toLatin1();
        }
        suggestion.text += piece;
        const QString visible = QString(rest).remove(caretMark).trimmed();
        if (i == 0)
            shown << QString(rest).remove(caretMark);
        else if (!visible.isEmpty())
            shown << visible;
    }
    if (suggestion.text.isEmpty())
        return std::nullopt;
    suggestion.display = shown.join(QLatin1Char(' '));
    if (!suggestion.text.contains('\n'))
        suggestion.display.clear();
    return suggestion;
}

std::optional<LinkSpan> DescribedLanguage::linkAt(QByteArrayView line, qsizetype offset) const
{
    if (m_lazy)
        return body().linkAt(line, offset);
    if (m_addressLinks.empty())
        return std::nullopt;
    const QString text = QString::fromLatin1(line); // offsets stay byte offsets
    for (const QRegularExpression &pattern : m_addressLinks) {
        for (QRegularExpressionMatchIterator it = pattern.globalMatch(text); it.hasNext();) {
            const QRegularExpressionMatch match = it.next();
            if (match.capturedStart() > offset)
                break;
            if (offset < match.capturedEnd() && match.lastCapturedIndex() >= 1)
                return LinkSpan{match.capturedStart(), match.capturedLength(), QStringLiteral("wplus-address:") + match.captured(1).toUpper()};
        }
    }
    return std::nullopt;
}

void DescribedLanguage::formatLine(QByteArrayView line, const std::vector<Token> &tokens, std::vector<LineBreak> &breaks) const
{
    if (m_lazy)
        return body().formatLine(line, tokens, breaks);
    const DisplayFormat &f = m_displayFormat;
    if (!f.open)
        return;
    // Adds a break unless only blanks come before it (the line starts there anyway) or after it.
    const auto add = [&](qsizetype offset, int depth) {
        depth = std::max(0, depth);
        qsizetype rest = offset;
        while (rest < line.size() && (line[rest] == ' ' || line[rest] == '\t'))
            ++rest;
        qsizetype before = 0;
        while (before < offset && (line[before] == ' ' || line[before] == '\t'))
            ++before;
        if (before >= offset || rest >= line.size())
            return;
        if (!breaks.empty() && breaks.back().offset >= offset) {
            if (breaks.back().offset == offset)
                breaks.back().depth = depth;
            return;
        }
        breaks.push_back({rest, depth}); // the row starts at the next non-blank byte
    };
    // The characters that matter, outside strings and comments, with the partner of each block.
    struct Mark
    {
        qsizetype offset;
        char c;
        qsizetype partner = -1; // index of the closing mark of a block
    };
    std::vector<Mark> marks;
    {
        size_t next = 0;
        std::vector<size_t> open;
        for (qsizetype i = 0; i < line.size(); ++i) {
            const char c = line[i];
            if (c != f.open && c != f.close && c != '(' && c != ')' && c != '[' && c != ']' && c != f.separator
                && (!f.list || c != f.list))
                continue;
            while (next < tokens.size() && tokens[next].start + tokens[next].length <= i)
                ++next;
            if (next < tokens.size() && tokens[next].start <= i
                && (tokens[next].kind == TokenKind::String || tokens[next].kind == TokenKind::Comment))
                continue;
            if (c == f.open) {
                open.push_back(marks.size());
            } else if (c == f.close && !open.empty()) {
                marks[open.back()].partner = qsizetype(marks.size());
                open.pop_back();
            }
            marks.push_back({i, c});
        }
    }
    // The next non-blank byte after `offset`.
    const auto following = [&](qsizetype offset) {
        while (offset < line.size() && (line[offset] == ' ' || line[offset] == '\t'))
            ++offset;
        return offset < line.size() ? line[offset] : '\0';
    };
    // After a block a new row starts, unless what follows belongs to it: "};", "},", "})".
    const auto afterBlock = [&](qsizetype offset, int depth) {
        const char c = following(offset);
        if (c != f.separator && c != ')' && c != ']' && (!f.list || c != f.list))
            add(offset, depth);
    };
    // Brackets: '{' (blocks, counting the depth), '(' and '[' (inside them a separator is no new
    // row: for(;;), url(data:...;...)), but a block inside one still is (callbacks).
    std::vector<char> stack;
    int depth = 0;
    const auto inBlock = [&] { return stack.empty() || stack.back() == f.open; };
    for (size_t k = 0; k < marks.size(); ++k) {
        const Mark &m = marks[k];
        const char c = m.c;
        if (c == '(' || c == '[') {
            stack.push_back(c);
        } else if (c == ')' || c == ']') {
            const char opening = c == ')' ? '(' : '[';
            if (!stack.empty() && stack.back() == opening)
                stack.pop_back();
        } else if (c == f.open) {
            const qsizetype close = m.partner >= 0 ? marks[size_t(m.partner)].offset : -1;
            bool flat = close >= 0;
            for (qsizetype j = qsizetype(k) + 1; flat && j < m.partner; ++j)
                flat = marks[size_t(j)].c != f.open;
            const bool empty = close >= 0 && following(m.offset + 1) == f.close;
            if (empty || (flat && close - m.offset <= f.keepShort)) { // "{}", "{x: 1}" stay in one row
                k = size_t(m.partner);
                afterBlock(close + 1, depth);
                continue;
            }
            stack.push_back(c);
            ++depth;
            add(m.offset + 1, depth);
        } else if (c == f.close) {
            while (!stack.empty() && stack.back() != f.open) // a bracket left open inside the block
                stack.pop_back();
            if (!stack.empty())
                stack.pop_back();
            --depth;
            add(m.offset, depth);
            afterBlock(m.offset + 1, depth);
        } else if (c == f.separator ? inBlock() : !stack.empty() && stack.back() == f.open) { // "var a, b" stays
            add(m.offset + 1, depth);
        }
    }
}

} // namespace wplus::languages
