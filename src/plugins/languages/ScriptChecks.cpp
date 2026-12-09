// Checks of scripts and the command reference: programs that are not in the
// PATH, labels that do not exist, includes that are missing, macros that are unknown or
// called with the wrong number of arguments, comparisons that probably mean something
// else; and what a command, option or instruction does, as a tooltip.

#include "DescribedLanguage.h"
#include "ProgramIndex.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace wplus::languages {

namespace {

QString message(const char *text)
{
    return QCoreApplication::translate("wplus::DescribedLanguage", text);
}

QString unquoted(QString text)
{
    text = text.trimmed();
    if (text.size() >= 2 && (text.front() == QLatin1Char('"') || text.front() == QLatin1Char('\'') || text.front() == QLatin1Char('`'))
        && text.back() == text.front())
        text = text.mid(1, text.size() - 2);
    return text;
}

bool isWindows()
{
#ifdef Q_OS_WIN
    return true;
#else
    return false;
#endif
}

// The words of a line as NSIS (and most scripts) split them: blanks separate, quotes
// group, a comment (";" or "#") ends the line.
struct Argument
{
    QString text; // without quotes
    qsizetype start;
    qsizetype length;
};

std::vector<Argument> splitArguments(const QString &line, qsizetype from = 0)
{
    std::vector<Argument> arguments;
    const qsizetype n = line.size();
    qsizetype i = from;
    while (i < n) {
        while (i < n && line[i].isSpace())
            ++i;
        if (i >= n || line[i] == QLatin1Char(';') || line[i] == QLatin1Char('#'))
            break;
        const qsizetype start = i;
        const QChar quote = line[i];
        if (quote == QLatin1Char('"') || quote == QLatin1Char('\'') || quote == QLatin1Char('`')) {
            ++i;
            while (i < n && line[i] != quote) {
                if (line[i] == QLatin1Char('$') && i + 1 < n && line[i + 1] == QLatin1Char('\\'))
                    i += 2; // NSIS escapes: $\"
                else
                    ++i;
            }
            i = std::min(i + 1, n);
            arguments.push_back({line.mid(start + 1, std::max<qsizetype>(0, i - start - 2)), start, i - start});
        } else {
            while (i < n && !line[i].isSpace())
                ++i;
            arguments.push_back({line.mid(start, i - start), start, i - start});
        }
    }
    return arguments;
}

QString languageCode()
{
    // The translation names its language ("de"); English is the fallback.
    return message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "en"));
}

QString localized(const QJsonValue &value, const QString &language)
{
    if (value.isString())
        return value.toString();
    const QJsonObject o = value.toObject();
    if (o.contains(language))
        return o.value(language).toString();
    if (o.contains(QLatin1String("en")))
        return o.value(QLatin1String("en")).toString();
    return o.isEmpty() ? QString() : o.begin().value().toString();
}

bool isNumber(const QString &text)
{
    static const QRegularExpression number(QStringLiteral("^[+-]?(?:0[xX][0-9A-Fa-f]+|[0-9]+)$"));
    return number.match(text).hasMatch();
}

// Macros defined in an included file and the files it includes in turn, cached by path
// and modification time (worker threads).
struct IncludedFile
{
    QDateTime modified;
    QHash<QString, int> macros; // normalized name -> parameters
    QHash<QString, QStringList> parameterNames; // normalized name -> the names of its parameters
    QStringList includes;       // as written
};

QMutex includedMutex;
QHash<QString, IncludedFile> includedFiles;

} // namespace

// ---------------------------------------------------------------- the command reference

namespace {

DescribedLanguage::CommandInfo readCommand(const QString &name, const QJsonObject &c, const QString &language)
{
    DescribedLanguage::CommandInfo info;
    info.name = name;
    info.syntax = c.value(QStringLiteral("syntax")).toString();
    info.summary = localized(c.value(QStringLiteral("summary")), language);
    const QJsonObject parameters = c.value(QStringLiteral("parameters")).toObject();
    for (auto p = parameters.begin(); p != parameters.end(); ++p) {
        // A string, one text per language, or {"en": ..., "value": "file"} for an option with a value.
        const QJsonValue value = p.value().toObject().value(QStringLiteral("value"));
        info.parameters.push_back({p.key(), localized(p.value(), language), value.isUndefined() ? QString() : localized(value, language)});
    }
    for (const QJsonValue &a : c.value(QStringLiteral("arguments")).toArray()) {
        const QString text = localized(a, language);
        const QJsonValue label = a.toObject().value(QStringLiteral("label"));
        info.arguments.push_back({text, label.isUndefined() ? text : localized(label, language),
                                  a.toObject().value(QStringLiteral("jump")).toBool(), a.toObject().value(QStringLiteral("rest")).toBool()});
    }
    const QJsonObject subcommands = c.value(QStringLiteral("subcommands")).toObject();
    for (auto it = subcommands.begin(); it != subcommands.end(); ++it)
        info.subcommands.push_back(readCommand(it.key(), it.value().toObject(), language));
    return info;
}

} // namespace

const DescribedLanguage::CommandInfo *DescribedLanguage::CommandInfo::subcommand(const QString &word) const
{
    for (const CommandInfo &sub : subcommands)
        if (sub.name.compare(word, Qt::CaseInsensitive) == 0)
            return &sub;
    return nullptr;
}

std::shared_ptr<const DescribedLanguage::Reference> DescribedLanguage::reference() const
{
    if (m_lazy)
        return body().reference();
    QMutexLocker lock(&m_referenceMutex);
    if (m_referenceRead)
        return m_reference;
    m_referenceRead = true;
    const QString language = languageCode();
    auto reference = std::make_shared<Reference>();
    bool found = false;
    // Functions: "(signature)", a list of overloads, or {"signatures": [...], "summary": ...}.
    const auto readFunctions = [&](const QJsonObject &functions, bool methods) {
        for (auto it = functions.begin(); it != functions.end(); ++it) {
            if (reference->functions.contains(it.key()))
                continue; // the extending file wins
            FunctionInfo info;
            info.name = it.key();
            const QJsonValue v = it.value();
            if (v.isString()) {
                info.signatures << v.toString();
            } else if (v.isArray()) {
                for (const QJsonValue &signature : v.toArray())
                    info.signatures << signature.toString();
            } else {
                const QJsonObject f = v.toObject();
                if (f.contains(QStringLiteral("signature")))
                    info.signatures << f.value(QStringLiteral("signature")).toString();
                for (const QJsonValue &signature : f.value(QStringLiteral("signatures")).toArray())
                    info.signatures << signature.toString();
                info.summary = localized(f.value(QStringLiteral("summary")), language);
            }
            if (methods) {
                // Array.prototype.map, str.split, PDO.prepare -> "map", "split", "prepare"
                const qsizetype dot = info.name.lastIndexOf(QLatin1Char('.'));
                reference->methods[info.name.mid(dot + 1)] << info.name;
            }
            reference->functions.insert(info.name, info);
        }
    };
    // One file, then the one it extends ("extends": "javascript" for TypeScript), at most 3 deep.
    QString wanted;
    for (int depth = 0; depth < 3; ++depth) {
        QString next;
        for (const QString &path : m_referencePaths) {
            QFile file(wanted.isEmpty() ? path : path.left(path.lastIndexOf(QLatin1Char('/')) + 1) + wanted + QStringLiteral(".json"));
            if (!file.open(QIODevice::ReadOnly))
                continue;
            const QJsonObject o = QJsonDocument::fromJson(file.readAll()).object();
            const QJsonObject commands = o.value(QStringLiteral("commands")).toObject();
            for (auto it = commands.begin(); it != commands.end(); ++it) {
                const CommandInfo info = readCommand(it.key(), it.value().toObject(), language);
                if (!reference->commands.contains(normalized(info.name)))
                    reference->commands.insert(normalized(info.name), info);
            }
            const QJsonObject operators = o.value(QStringLiteral("operators")).toObject();
            for (auto it = operators.begin(); it != operators.end(); ++it)
                if (!reference->operators.contains(it.key()))
                    reference->operators.insert(it.key(), localized(it.value(), language));
            const QJsonObject variables = o.value(QStringLiteral("variables")).toObject();
            for (auto it = variables.begin(); it != variables.end(); ++it)
                if (!reference->variables.contains(normalized(it.key())))
                    reference->variables.insert(normalized(it.key()), localized(it.value(), language));
            readFunctions(o.value(QStringLiteral("functions")).toObject(), false);
            readFunctions(o.value(QStringLiteral("methods")).toObject(), true);
            for (const QJsonValue &type : o.value(QStringLiteral("preferredTypes")).toArray())
                if (!reference->preferredTypes.contains(type.toString()))
                    reference->preferredTypes << type.toString();
            next = o.value(QStringLiteral("extends")).toString();
            found = true;
            break;
        }
        if (next.isEmpty() || next.contains(QLatin1Char('/')) || next.contains(QLatin1Char('\\')))
            break;
        wanted = next;
    }
    // The preferred types first (str.split before Pattern.split), then by name.
    const QStringList &preferred = reference->preferredTypes;
    for (QStringList &names : reference->methods)
        std::sort(names.begin(), names.end(), [&preferred](const QString &a, const QString &b) {
            qsizetype ra = preferred.indexOf(a.section(QLatin1Char('.'), 0, 0));
            qsizetype rb = preferred.indexOf(b.section(QLatin1Char('.'), 0, 0));
            ra = ra < 0 ? preferred.size() : ra;
            rb = rb < 0 ? preferred.size() : rb;
            return ra != rb ? ra < rb : a.compare(b, Qt::CaseInsensitive) < 0;
        });
    // Programs the scripts call (git, curl ...): one file each, shared by the script languages;
    // the user's own folder first; only for languages that call programs.
    QSet<QString> programs;
    for (const QString &folder : m_programCheck.isEmpty() ? QStringList() : m_programPaths) {
        const QDir dir(folder);
        for (const QString &fileName : dir.entryList({QStringLiteral("*.json")}, QDir::Files, QDir::Name)) {
            QFile file(dir.filePath(fileName));
            if (!file.open(QIODevice::ReadOnly))
                continue;
            const QJsonObject commands = QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("commands")).toObject();
            for (auto it = commands.begin(); it != commands.end(); ++it) {
                const QString key = normalized(it.key());
                if (programs.contains(key))
                    continue;
                programs.insert(key);
                reference->commands.insert(key, readCommand(it.key(), it.value().toObject(), language));
                found = true;
            }
        }
    }
    if (found)
        m_reference = reference;
    return m_reference;
}

const DescribedLanguage::CommandInfo *DescribedLanguage::command(const Reference &reference, const QString &word) const
{
    auto it = reference.commands.constFind(normalized(word));
    if (it == reference.commands.cend()) {
        // curl.exe -> curl, bin\PrintText.exe -> printtext, "C:\Tools\git.exe" -> git
        static const QRegularExpression extension(QStringLiteral("\\.(?:exe|com|bat|cmd)$"), QRegularExpression::CaseInsensitiveOption);
        QString plain = word.mid(std::max(word.lastIndexOf(QLatin1Char('\\')), word.lastIndexOf(QLatin1Char('/'))) + 1);
        plain.remove(extension);
        if (plain != word && !plain.isEmpty())
            it = reference.commands.constFind(normalized(plain));
    }
    return it == reference.commands.cend() ? nullptr : &*it;
}

std::optional<std::pair<QString, qsizetype>> DescribedLanguage::commandBefore(const QString &line, qsizetype offset) const
{
    std::optional<std::pair<QString, qsizetype>> found;
    for (const QRegularExpression &pattern : m_commandPatterns) {
        QRegularExpressionMatchIterator it = pattern.globalMatch(line);
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            const qsizetype start = m.capturedStart(u"name");
            if (start < 0 || start >= offset)
                continue;
            if (!found || start > found->second)
                found = std::pair{unquoted(m.captured(u"name")), start};
        }
    }
    return found;
}

QString DescribedLanguage::pathWithScriptFolder(const QString &path, const QString &filePath) const
{
    for (const QString &variable : m_pathVariables) {
        if (!path.startsWith(variable, Qt::CaseInsensitive))
            continue;
        if (filePath.isEmpty())
            return {};
        QString rest = path.mid(variable.size());
        while (rest.startsWith(QLatin1Char('/')) || rest.startsWith(QLatin1Char('\\')))
            rest.remove(0, 1);
        return QFileInfo(filePath).absolutePath() + QLatin1Char('/') + rest;
    }
    return path;
}

// ---------------------------------------------------------------- collecting line by line

void DescribedLanguage::checkLine(ScriptChecks &checks, const QString &line, qint64 lineStart, const std::vector<Token> &tokens,
                                  std::vector<SyntaxError> &hints) const
{
    // Inside a comment, or inside a string that started before (a quoted command is fine).
    const auto hidden = [&](qsizetype pos) {
        for (const Token &t : tokens) {
            if (pos < t.start || pos >= t.start + t.length)
                continue;
            return t.kind == TokenKind::Comment || (t.kind == TokenKind::String && t.start < pos);
        }
        return false;
    };
    for (const QRegularExpression &pattern : m_commandPatterns) {
        if (m_programCheck.isEmpty())
            break;
        QRegularExpressionMatchIterator it = pattern.globalMatch(line);
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            const qsizetype start = m.capturedStart(u"name");
            if (start < 0 || hidden(start))
                continue;
            // On the rest of the line from the name, so that "^" in the pattern means "at the name"
            // (with a start offset "^" would only match at the start of the line).
            if (m_notCommand.isValid() && !m_notCommand.pattern().isEmpty()
                && m_notCommand.matchView(QStringView(line).mid(start), 0, QRegularExpression::NormalMatch,
                                          QRegularExpression::AnchorAtOffsetMatchOption).hasMatch())
                continue;
            checks.programs.push_back({m.captured(u"name"), lineStart + start, m.capturedLength(u"name")});
        }
    }
    if (m_labelDefinition.isValid() && !m_labelDefinition.pattern().isEmpty()) {
        const QRegularExpressionMatch m = m_labelDefinition.match(line);
        if (m.hasMatch() && !hidden(m.capturedStart(u"name")))
            checks.labels.insert(normalized(m.captured(u"name")));
    }
    for (const QRegularExpression &use : m_labelUses) {
        QRegularExpressionMatchIterator it = use.globalMatch(line);
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            if (!hidden(m.capturedStart(u"name")))
                checks.labelUses.push_back({m.captured(u"name"), lineStart + m.capturedStart(u"name"), m.capturedLength(u"name")});
        }
    }
    // Jump arguments of instructions (NSIS: IntCmp $0 5 equal less more).
    if (m_jumpLabels) {
        const std::vector<Argument> arguments = splitArguments(line);
        const std::shared_ptr<const Reference> ref = arguments.empty() ? nullptr : reference();
        if (const CommandInfo *info = ref ? command(*ref, arguments.front().text) : nullptr) {
            static const QRegularExpression relative(QStringLiteral("^[+-]?[0-9]+$"));
            for (size_t i = 0; i < info->arguments.size() && i + 1 < arguments.size(); ++i) {
                const Argument &a = arguments[i + 1];
                if (info->arguments[i].jump && !a.text.isEmpty() && !relative.match(a.text).hasMatch() && !a.text.contains(QLatin1Char('$')))
                    checks.labelUses.push_back({a.text, lineStart + a.start, a.length});
            }
        }
    }
    for (size_t r = 0; r < m_includes.size(); ++r) {
        const QRegularExpressionMatch m = m_includes[r].pattern.match(line);
        if (m.hasMatch() && !hidden(m.capturedStart(u"name")))
            checks.includes.push_back({m.captured(u"name"), lineStart + m.capturedStart(u"name"), m.capturedLength(u"name"), int(r)});
    }
    if (m_includeDirs.isValid() && !m_includeDirs.pattern().isEmpty()) {
        const QRegularExpressionMatch m = m_includeDirs.match(line);
        if (m.hasMatch() && !hidden(m.capturedStart(u"name")))
            checks.includeDirs << unquoted(m.captured(u"name"));
    }
    if (m_macroDefinition.isValid() && !m_macroDefinition.pattern().isEmpty()) {
        const QRegularExpressionMatch m = m_macroDefinition.match(line);
        if (m.hasMatch() && !hidden(m.capturedStart(u"name")))
            checks.macros.insert(normalized(m.captured(u"name")), int(splitArguments(m.captured(u"params")).size()));
    }
    if (m_macroUse.isValid() && !m_macroUse.pattern().isEmpty()) {
        const QRegularExpressionMatch m = m_macroUse.match(line);
        if (m.hasMatch() && !hidden(m.capturedStart(u"name")))
            checks.macroUses.push_back({m.captured(u"name"), int(splitArguments(m.captured(u"args")).size()),
                                        lineStart + m.capturedStart(u"name"), m.capturedLength(u"name")});
    }
    // Comparisons that probably mean something else (NSIS LogicLib: == compares text).
    if (m_conditions.isValid() && !m_conditions.pattern().isEmpty()) {
        const QRegularExpressionMatch m = m_conditions.match(line);
        if (m.hasMatch() && !hidden(m.capturedStart(u"op"))) {
            const QString op = m.captured(u"op");
            const QString left = m.captured(u"left");
            const QString right = m.captured(u"right");
            const auto bareNumber = [](const QString &side) { return isNumber(side); }; // unquoted
            const auto text = [](const QString &side) {
                const QString value = unquoted(side);
                return !side.startsWith(QLatin1Char('$')) && !value.startsWith(QLatin1Char('$')) && !isNumber(value);
            };
            QString hint;
            if (m_textOperators.contains(op) && (bareNumber(left) || bareNumber(right))) {
                const QString numeric = op.endsWith(QLatin1String("!=")) ? QStringLiteral("<>") : QStringLiteral("=");
                hint = message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "%1 compares text (\"1\" is not \"01\"); for numbers use %2"))
                           .arg(op, numeric);
            } else if (m_numberOperators.contains(op) && (text(left) || text(right))) {
                const QString side = text(left) ? left : right;
                const QString textual = op == QLatin1String("<>") ? QStringLiteral("!=") : QStringLiteral("==");
                hint = message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "%1 compares numbers; %2 is not a number (for text use %3)"))
                           .arg(op, side, textual);
            }
            if (!hint.isEmpty())
                hints.push_back({lineStart + m.capturedStart(u"op"), m.capturedLength(u"op"), hint, SyntaxError::Severity::Hint});
        }
    }
}

// ---------------------------------------------------------------- checks of the whole file

void DescribedLanguage::finishChecks(ScriptChecks &checks, const QString &filePath, const QSet<QString> &functions,
                                     std::vector<SyntaxError> &hints, const std::atomic_bool &cancelled) const
{
    const QString folder = filePath.isEmpty() ? QString() : QFileInfo(filePath).absolutePath();
    const auto hint = [&](const ScriptChecks::Found &found, SyntaxError::Severity severity, const QString &text) {
        hints.push_back({found.offset, found.length, text, severity});
    };
    // A file, or on Windows the same with an extension of PATHEXT.
    const auto exists = [](const QString &path) {
        if (QFileInfo(path).isFile())
            return true;
        if (isWindows() && QFileInfo(path).suffix().isEmpty())
            if (const auto programs = ProgramIndex::instance().programs(false))
                for (const QString &extension : programs->extensions)
                    if (QFileInfo(path + extension).isFile())
                        return true;
        return false;
    };

    // Programs.
    const bool platform = (m_programCheck == QLatin1String("windows") && isWindows())
                          || (m_programCheck == QLatin1String("unix") && !isWindows());
    static const QRegularExpression programExtension(QStringLiteral("^\\.(?:exe|com|bat|cmd|ps1|sh|py|pl|rb)$"),
                                                     QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression leading(QStringLiteral("^[A-Za-z][A-Za-z0-9_]*"));
    for (const ScriptChecks::Found &found : checks.programs) {
        if (cancelled || !platform)
            break;
        QString name = pathWithScriptFolder(unquoted(found.name), filePath);
        if (name.isEmpty() || name.contains(QRegularExpression(QStringLiteral("[%!$*?`]"))) || name.startsWith(QLatin1Char(':'))
            || name.startsWith(QLatin1Char('-')) || QString(name).remove(QLatin1Char('.')).isEmpty())
            continue;
        if (m_words.contains(normalized(name)) || functions.contains(normalized(name)) || m_knownPrograms.contains(normalized(name)))
            continue;
        // "echo." and "cd\" are the commands echo and cd.
        const QString lead = leading.match(name).captured(0);
        const QString rest = name.mid(lead.size());
        if (!lead.isEmpty() && !rest.isEmpty() && m_words.contains(normalized(lead)) && !programExtension.match(rest).hasMatch())
            continue;
        const bool isPath = name.contains(QLatin1Char('/')) || name.contains(QLatin1Char('\\'));
        if (isPath) {
            QString path = name;
            if (QFileInfo(path).isRelative()) {
                if (folder.isEmpty())
                    continue;
                path = folder + QLatin1Char('/') + path;
            }
            if (!exists(path))
                hint(found, SyntaxError::Severity::Hint, message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "%1 was not found")).arg(name));
        } else {
            if (!folder.isEmpty() && exists(folder + QLatin1Char('/') + name))
                continue; // next to the script
            if (!ProgramIndex::instance().contains(name))
                hint(found, SyntaxError::Severity::Hint,
                     message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "%1 was not found in the PATH")).arg(name));
        }
    }

    // Labels (once per place: "Goto x" is also a jump argument).
    QSet<qint64> seen;
    for (const ScriptChecks::Found &use : checks.labelUses) {
        if (seen.contains(use.offset))
            continue;
        seen.insert(use.offset);
        const QString name = normalized(use.name);
        if (name.contains(QRegularExpression(QStringLiteral("[%!$]"))) || checks.labels.contains(name) || m_builtinLabels.contains(name))
            continue;
        hint(use, SyntaxError::Severity::Hint, message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "Label %1 not found")).arg(use.name));
    }

    // Includes, and the macros they define.
    QStringList systemDirs;
    for (QString dir : m_systemIncludeDirs) {
        static const QRegularExpression variable(QStringLiteral("%([^%]+)%"));
        for (QRegularExpressionMatch m = variable.match(dir); m.hasMatch(); m = variable.match(dir))
            dir.replace(m.capturedStart(), m.capturedLength(), qEnvironmentVariable(m.captured(1).toLocal8Bit().constData()));
        if (!dir.isEmpty() && QFileInfo(dir).isDir())
            systemDirs << QDir::cleanPath(dir);
    }
    const QString systemRoot = systemDirs.isEmpty() ? QString() : QDir::cleanPath(systemDirs.first() + QStringLiteral("/.."));
    const auto expand = [&](QString name) {
        if (!systemRoot.isEmpty())
            name.replace(QStringLiteral("${NSISDIR}"), systemRoot, Qt::CaseInsensitive);
        return pathWithScriptFolder(name, filePath);
    };
    QStringList dirs;
    if (!folder.isEmpty())
        dirs << folder;
    for (const QString &dir : std::as_const(checks.includeDirs)) {
        const QString expanded = expand(dir);
        if (!expanded.isEmpty() && !expanded.contains(QLatin1Char('$')))
            dirs << (QFileInfo(expanded).isRelative() && !folder.isEmpty() ? QDir(folder).filePath(expanded) : expanded);
    }
    const auto resolve = [&](const QString &name, const QStringList &where) -> QString {
        if (!QFileInfo(name).isRelative())
            return QFileInfo(name).isFile() ? name : QString();
        for (const QString &dir : where)
            if (const QString path = QDir(dir).filePath(name); QFileInfo(path).isFile())
                return path;
        return {};
    };
    QHash<QString, int> macros = checks.macros;
    bool allMacrosKnown = true;
    // Reads the macros of an included file and of the files it includes (depth-limited).
    std::function<void(const QString &, int)> readMacros = [&](const QString &path, int depth) {
        if (depth > 6 || cancelled)
            return;
        const QFileInfo info(path);
        IncludedFile included;
        bool cached = false;
        {
            QMutexLocker lock(&includedMutex);
            const auto it = includedFiles.constFind(info.absoluteFilePath());
            if (it != includedFiles.cend() && it->modified == info.lastModified()) {
                included = *it;
                cached = true;
            }
        }
        if (!cached) {
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly) || file.size() > 8 * 1024 * 1024) {
                allMacrosKnown = false;
                return;
            }
            included.modified = info.lastModified();
            const QStringList lines = QString::fromLatin1(file.readAll()).split(QLatin1Char('\n'));
            for (const QString &line : lines) {
                if (m_macroDefinition.isValid() && !m_macroDefinition.pattern().isEmpty()) {
                    const QRegularExpressionMatch m = m_macroDefinition.match(line);
                    if (m.hasMatch()) {
                        QStringList names;
                        for (const Argument &a : splitArguments(m.captured(u"params")))
                            names << a.text;
                        included.macros.insert(normalized(m.captured(u"name")), int(names.size()));
                        included.parameterNames.insert(normalized(m.captured(u"name")), names);
                    }
                }
                for (const IncludeRule &rule : m_includes) {
                    const QRegularExpressionMatch m = rule.pattern.match(line);
                    if (m.hasMatch() && rule.macros)
                        included.includes << unquoted(m.captured(u"name"));
                }
            }
            QMutexLocker lock(&includedMutex);
            includedFiles.insert(info.absoluteFilePath(), included);
        }
        for (auto it = included.macros.cbegin(); it != included.macros.cend(); ++it)
            if (!macros.contains(it.key()))
                macros.insert(it.key(), it.value());
        for (const QString &name : std::as_const(included.includes)) {
            const QString expanded = expand(name);
            const QString found = expanded.isEmpty() || expanded.contains(QLatin1Char('$'))
                                      ? QString()
                                      : resolve(expanded, QStringList{info.absolutePath()} + dirs + systemDirs);
            if (found.isEmpty())
                allMacrosKnown = false;
            else
                readMacros(found, depth + 1);
        }
    };
    for (const ScriptChecks::Found &include : checks.includes) {
        if (cancelled)
            return;
        const IncludeRule &rule = m_includes[size_t(include.rule)];
        const QString name = expand(unquoted(include.name));
        if (name.isEmpty() || name.contains(QRegularExpression(QStringLiteral("[$%*?]")))) {
            allMacrosKnown = false;
            continue;
        }
        const QString found = resolve(name, rule.system ? dirs + systemDirs : dirs);
        if (found.isEmpty()) {
            allMacrosKnown = false;
            // Without the language installed its standard files cannot be checked.
            if (rule.system && systemDirs.isEmpty() && m_standardIncludes.contains(QFileInfo(name).fileName().toLower()))
                continue;
            if (folder.isEmpty() && QFileInfo(name).isRelative())
                continue; // a new document: relative to what?
            hint(include, rule.severity,
                 rule.system ? message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "The include file %1 was not found")).arg(name)
                             : message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "%1 was not found")).arg(name));
            continue;
        }
        if (rule.macros)
            readMacros(found, 0);
    }
    for (const ScriptChecks::MacroUse &use : checks.macroUses) {
        const QString name = normalized(use.name);
        if (name.contains(QLatin1Char('$')))
            continue;
        const auto it = macros.constFind(name);
        if (it == macros.cend()) {
            if (allMacrosKnown)
                hints.push_back({use.offset, use.length,
                                 message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "The macro %1 is not defined (here or in the included files)"))
                                     .arg(use.name),
                                 SyntaxError::Severity::Hint});
        } else if (*it != use.arguments) {
            hints.push_back({use.offset, use.length,
                             message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "The macro %1 expects %2 arguments, %3 are given"))
                                 .arg(use.name)
                                 .arg(*it)
                                 .arg(use.arguments),
                             SyntaxError::Severity::Warning});
        }
    }
}

// ---------------------------------------------------------------- go to definition

std::optional<DefinitionTarget> DescribedLanguage::definitionAt(const HoverRequest &request) const
{
    if (m_lazy)
        return body().definitionAt(request);
    const QString line = QString::fromLatin1(request.line);
    qsizetype pos = request.offset - request.lineStart;
    if (pos < 0 || pos > line.size())
        return std::nullopt;
    // Letters, digits, _ and the word characters of names ("Get-Thing", ".onInit", "my-label").
    const auto wordChar = [&](QChar c) {
        return isIdentifierChar(c) || ((c == QLatin1Char('-') || c == QLatin1Char('.')) && m_wordCharacters.contains(c));
    };
    if ((pos == line.size() || !wordChar(line[pos])) && pos > 0 && wordChar(line[pos - 1]))
        --pos; // the caret right after the word (F12)
    if (pos >= line.size() || !wordChar(line[pos]))
        return std::nullopt;
    qsizetype a = pos;
    qsizetype b = pos;
    while (a > 0 && wordChar(line[a - 1]))
        --a;
    while (b < line.size() && wordChar(line[b]))
        ++b;
    // A leading "." is part of NSIS names (.onInit), a trailing one ends a sentence.
    while (b > a + 1 && line[b - 1] == QLatin1Char('.'))
        --b;
    const QString word = line.mid(a, b - a);
    const QString name = normalized(word);
    const qint64 wordStart = request.lineStart + a;
    const qint64 wordEnd = request.lineStart + b;
    const auto found = [&](qint64 offset, qint64 length) -> std::optional<DefinitionTarget> {
        if (offset == wordStart)
            return std::nullopt; // this is the definition
        return DefinitionTarget{wordStart, wordEnd, offset, length};
    };

    // Labels and macros: the lines that define them.
    const bool labels = m_labelDefinition.isValid() && !m_labelDefinition.pattern().isEmpty();
    const bool macros = m_macroDefinition.isValid() && !m_macroDefinition.pattern().isEmpty();
    if ((labels || macros) && request.read) {
        const QByteArray all = request.read(0, std::min<qint64>(request.documentSize, 16 * 1024 * 1024));
        for (qint64 start = 0; start < all.size();) {
            qint64 end = all.indexOf('\n', start);
            if (end < 0)
                end = all.size();
            const QString text = QString::fromLatin1(QByteArrayView(all).sliced(start, end - start));
            for (const QRegularExpression *pattern : {labels ? &m_labelDefinition : nullptr, macros ? &m_macroDefinition : nullptr}) {
                if (!pattern)
                    continue;
                const QRegularExpressionMatch m = pattern->match(text);
                if (m.hasMatch() && normalized(m.captured(u"name")) == name)
                    if (const auto target = found(start + m.capturedStart(u"name"), m.capturedLength(u"name")))
                        return target;
            }
            start = end + 1;
        }
    }
    // Functions, classes, members and variables of the file; functions and classes first.
    if (!request.tree)
        return std::nullopt;
    const Symbol *best = nullptr;
    const auto rank = [](Symbol::Kind kind) {
        switch (kind) {
        case Symbol::Kind::Function:
        case Symbol::Kind::Method:
        case Symbol::Kind::Class: return 0;
        case Symbol::Kind::Field: return 1;
        case Symbol::Kind::Variable: return 2;
        case Symbol::Kind::Word: break;
        }
        return 3;
    };
    for (const Symbol &symbol : request.tree->symbols) {
        if (symbol.kind == Symbol::Kind::Word || normalized(symbol.name) != name)
            continue;
        if (!best || rank(symbol.kind) < rank(best->kind))
            best = &symbol;
    }
    if (!best)
        return std::nullopt;
    return found(best->offset, best->name.size());
}

// ---------------------------------------------------------------- inlay hints

std::vector<InlayHint> DescribedLanguage::inlayHints(const InlayRequest &request) const
{
    if (m_lazy)
        return body().inlayHints(request);
    std::vector<InlayHint> hints;
    const QString line = QString::fromLatin1(request.line);
    // Statements, redirections, instructions with positional arguments (IntCmp [value 1:]$0
    // [value 2:]5 [equal:]done), options with values, macros.
    {
        std::vector<Token> tokens;
        highlight(line, tokens);
        const std::shared_ptr<const Reference> ref = reference();
        hints = commandHints(line, tokens, ref.get(), request.tree);
        if (!hints.empty())
            return hints;
    }
    // A call of a function of the file around the caret: Sum([a:]1, [b:]2).
    if (!request.tree)
        return hints;
    const qsizetype caret = std::min<qsizetype>(request.caret, line.size());
    qsizetype open = -1;
    int depth = 0;
    for (qsizetype i = caret - 1; i >= 0; --i) {
        const QChar c = line[i];
        if (c == QLatin1Char(')') || c == QLatin1Char(']'))
            ++depth;
        else if (c == QLatin1Char('[') && depth > 0)
            --depth;
        else if (c == QLatin1Char('(')) {
            if (depth == 0) {
                open = i;
                break;
            }
            --depth;
        }
    }
    if (open <= 0)
        return hints;
    qsizetype nameEnd = open;
    while (nameEnd > 0 && line[nameEnd - 1] == QLatin1Char(' '))
        --nameEnd;
    qsizetype nameStart = nameEnd;
    while (nameStart > 0 && isIdentifierChar(line[nameStart - 1]))
        --nameStart;
    const QString name = line.mid(nameStart, nameEnd - nameStart);
    // Keywords and types ("if (", "sizeof(", "int(") are no calls; builtins (printf) are.
    if (const auto word = m_words.constFind(normalized(name));
        name.isEmpty() || (word != m_words.cend() && (*word == TokenKind::Keyword || *word == TokenKind::Type)))
        return hints;
    // A declaration line ("int Sum(int a") is no call (words merely used there are no declarations).
    for (const Symbol &symbol : request.tree->symbols)
        if (request.lineStart + nameStart == symbol.offset && symbol.kind != Symbol::Kind::Word)
            return hints;
    const Symbol *function = nullptr;
    for (const Symbol &symbol : request.tree->symbols) {
        if ((symbol.kind == Symbol::Kind::Function || symbol.kind == Symbol::Kind::Method) && symbol.name == name
            && symbol.detail.startsWith(QLatin1Char('('))) {
            function = &symbol;
            break;
        }
    }
    // Parameter names: the last word before "=" of each part ("int a = 2" -> a, "$who" -> $who).
    const auto splitTopLevel = [](const QString &text, qsizetype from, qsizetype to) {
        std::vector<std::pair<qsizetype, qsizetype>> parts; // start, end
        int level = 0;
        QChar quote;
        qsizetype start = from;
        for (qsizetype i = from; i < to; ++i) {
            const QChar c = text[i];
            if (!quote.isNull()) {
                if (c == QLatin1Char('\\'))
                    ++i;
                else if (c == quote)
                    quote = QChar();
            } else if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
                quote = c;
            } else if (c == QLatin1Char('(') || c == QLatin1Char('[') || c == QLatin1Char('{') || c == QLatin1Char('<')) {
                ++level;
            } else if ((c == QLatin1Char(')') || c == QLatin1Char(']') || c == QLatin1Char('}') || c == QLatin1Char('>')) && level > 0) {
                --level;
            } else if (c == QLatin1Char(')') && level == 0) {
                parts.emplace_back(start, i);
                return std::pair{parts, i};
            } else if (c == QLatin1Char(',') && level == 0) {
                parts.emplace_back(start, i);
                start = i + 1;
            }
        }
        parts.emplace_back(start, to);
        return std::pair{parts, to};
    };
    const auto parameterNames = [&](QString detail) {
        if (detail.endsWith(QLatin1Char(')')))
            detail.chop(1);
        const auto [paramParts, unused] = splitTopLevel(detail, 1, detail.size());
        Q_UNUSED(unused);
        static const QRegularExpression lastWord(QStringLiteral("([$@&*]*[A-Za-z_][A-Za-z0-9_]*)\\s*(?::[^=]*)?$"));
        QStringList names;
        for (const auto &[from, to] : paramParts) {
            QString part = detail.mid(from, to - from);
            part = part.section(QLatin1Char('='), 0, 0).trimmed();
            // Python: "/" ends the positional-only ones (no argument of its own), "*" starts the
            // keyword-only ones, which are always named.
            if (part == QLatin1String("/"))
                continue;
            if (part == QLatin1String("*"))
                break;
            // "name: type" (TypeScript, Python, Rust): the name comes first.
            if (const qsizetype colon = part.indexOf(QLatin1Char(':')); colon > 0 && !part.contains(QLatin1String("::")))
                part = part.left(colon).trimmed();
            // "thisArg?" (an optional JavaScript or TypeScript parameter)
            if (part.endsWith(QLatin1Char('?')))
                part.chop(1);
            // "ByVal name As Integer" (VB): the name comes before "As".
            static const QRegularExpression visualBasicAs(QStringLiteral("\\s+As\\s+.*$"), QRegularExpression::CaseInsensitiveOption);
            part.remove(visualBasicAs);
            const QRegularExpressionMatch m = lastWord.match(part);
            names << (part == QLatin1String("...") || !m.hasMatch() ? QString() : m.captured(1).remove(QLatin1Char('&')).remove(QLatin1Char('*')));
            // "*args", "**kwargs", "...items": every further argument goes there; only the first is named.
            if ((part.startsWith(QLatin1Char('*')) || part.contains(QLatin1String("...")))
                && !names.back().isEmpty())
                break;
        }
        if (!names.isEmpty() && (names.front() == QLatin1String("self") || names.front() == QLatin1String("cls")))
            names.removeFirst();
        return names;
    };
    // Else a function of the standard library: Console.WriteLine, std::sort, memcpy.
    QStringList libraryNames;
    if (!function) {
        qsizetype qualifiedStart = nameStart;
        while (qualifiedStart > 0) {
            if (line[qualifiedStart - 1] == QLatin1Char('.') && qualifiedStart >= 2 && isIdentifierChar(line[qualifiedStart - 2]))
                --qualifiedStart;
            else if (qualifiedStart >= 3 && line.mid(qualifiedStart - 2, 2) == QLatin1String("::") && isIdentifierChar(line[qualifiedStart - 3]))
                qualifiedStart -= 2;
            else
                break;
            while (qualifiedStart > 0 && isIdentifierChar(line[qualifiedStart - 1]))
                --qualifiedStart;
        }
        QString qualified = line.mid(qualifiedStart, nameEnd - qualifiedStart);
        // A method of an expression or of a PHP object: "foo().bar(", "$db->prepare(".
        if (qualifiedStart == nameStart
            && ((nameStart >= 1 && line[nameStart - 1] == QLatin1Char('.')) || (nameStart >= 2 && line.mid(nameStart - 2, 2) == QLatin1String("->"))))
            qualified.prepend(QLatin1Char('.'));
        const std::shared_ptr<const Reference> ref = reference();
        QList<const FunctionInfo *> methods;
        const FunctionInfo *info = ref ? this->function(*ref, qualified, &methods) : nullptr;
        if (!info || info->signatures.isEmpty())
            return hints;
        // The overload with the fewest parameters that takes the arguments given.
        int given = 0;
        {
            int level = 0;
            QChar quote;
            bool any = false;
            for (qsizetype i = open + 1; i < line.size(); ++i) {
                const QChar c = line[i];
                if (!quote.isNull()) {
                    if (c == QLatin1Char('\\'))
                        ++i;
                    else if (c == quote)
                        quote = QChar();
                    continue;
                }
                if (c == QLatin1Char('"') || c == QLatin1Char('\''))
                    quote = c, any = true;
                else if (c == QLatin1Char('(') || c == QLatin1Char('[') || c == QLatin1Char('{'))
                    ++level, any = true;
                else if ((c == QLatin1Char(')') || c == QLatin1Char(']') || c == QLatin1Char('}')) && level > 0)
                    --level;
                else if (c == QLatin1Char(')'))
                    break;
                else if (c == QLatin1Char(',') && level == 0)
                    ++given;
                else if (!c.isSpace())
                    any = true;
            }
            given += any ? 1 : 0;
        }
        // Methods of several types with this name (dict.get, Queue.get): only names all of them agree on.
        // A preferred type ("preferredTypes") decides alone (str.split, not Pattern.split).
        if (methods.isEmpty() || ref->preferredTypes.contains(methods.front()->name.section(QLatin1Char('.'), 0, 0)))
            methods = {info};
        bool first = true;
        for (const FunctionInfo *candidate : std::as_const(methods)) {
            int best = -1;
            int bestCount = 0;
            for (int k = 0; k < candidate->signatures.size(); ++k) {
                const QString &signature = candidate->signatures[k];
                const bool variadic = signature.contains(QLatin1String("...")) || signature.contains(QLatin1Char('*'));
                const int count = signature.trimmed() == QLatin1String("()") ? 0 : int(signature.count(QLatin1Char(',')) + 1);
                if ((count >= given || variadic) && (best < 0 || count < bestCount)) {
                    best = k;
                    bestCount = count;
                }
            }
            if (best < 0 && methods.size() > 1)
                continue; // this type's method takes fewer arguments
            if (candidate->signatures.isEmpty())
                continue;
            QStringList these = parameterNames(candidate->signatures[best < 0 ? candidate->signatures.size() - 1 : best]);
            these = these.mid(0, std::max(given, 1));
            if (first)
                libraryNames = these;
            else if (these != libraryNames)
                return hints;
            first = false;
        }
    }
    const QStringList names = function ? parameterNames(function->detail) : libraryNames;
    const auto [argumentParts, close] = splitTopLevel(line, open + 1, line.size());
    if (caret > close && close < line.size())
        return hints; // the caret is after the closing bracket
    for (size_t i = 0; i < argumentParts.size() && i < size_t(names.size()); ++i) {
        qsizetype start = argumentParts[i].first;
        const qsizetype end = argumentParts[i].second;
        while (start < end && line[start].isSpace())
            ++start;
        const QString argument = line.mid(start, end - start).trimmed();
        // Nothing to name, already named ("a: 1", "b = 2"), or named like the parameter.
        if (argument.isEmpty() || names[qsizetype(i)].isEmpty() || argument == names[qsizetype(i)]
            || QRegularExpression(QStringLiteral("^[$A-Za-z_]\\w*\\s*[:=](?![=>:])")).match(argument).hasMatch())
            continue;
        hints.push_back({start, names[qsizetype(i)] + QLatin1Char(':')});
    }
    return hints;
}

// ---------------------------------------------------------------- tooltips

std::optional<HoverInfo> DescribedLanguage::hoverInfo(const HoverRequest &request) const
{
    if (m_lazy)
        return body().hoverInfo(request);
    if (std::optional<HoverInfo> described = describedHover(request))
        return described;
    const std::shared_ptr<const Reference> ref = reference();
    if (!ref)
        return std::nullopt;
    const QString line = QString::fromLatin1(request.line);
    const qsizetype pos = request.offset - request.lineStart;
    if (pos < 0 || pos >= line.size())
        return std::nullopt;
    // The word under the mouse: "Get-ChildItem", "curl.exe", "${If}", "!include".
    const auto wordChar = [](QChar c) { return c.isLetterOrNumber() || c == QLatin1Char('_') || c == QLatin1Char('-') || c == QLatin1Char('.'); };
    qsizetype a = pos;
    qsizetype b = pos;
    while (a > 0 && wordChar(line[a - 1]))
        --a;
    while (b < line.size() && wordChar(line[b]))
        ++b;
    QString word = line.mid(a, b - a);
    if (a >= 2 && line.mid(a - 2, 2) == QLatin1String("${") && b < line.size() && line[b] == QLatin1Char('}')) {
        a -= 2;
        word = line.mid(a, b + 1 - a);
    } else if (a >= 1 && line[a - 1] == QLatin1Char('!')) {
        --a;
        word = line.mid(a, b - a);
    }
    QStringList out;
    HoverInfo info;

    // An operator of a condition.
    if (m_conditions.isValid() && !m_conditions.pattern().isEmpty()) {
        const QRegularExpressionMatch m = m_conditions.match(line);
        if (m.hasMatch() && pos >= m.capturedStart(u"op") && pos < m.capturedEnd(u"op"))
            if (const auto it = ref->operators.constFind(m.captured(u"op")); it != ref->operators.cend())
                out << QStringLiteral("%1  %2").arg(m.captured(u"op"), *it);
    }
    // An option of the command on the line: "/C" of choice, "-Recurse" of Get-ChildItem.
    if (out.isEmpty()) {
        QString option;
        qsizetype optionStart = a;
        for (const QString &prefix : m_optionPrefixes) {
            if (word.startsWith(prefix)) {
                option = word;
                break;
            }
            if (a >= prefix.size() && line.mid(a - prefix.size(), prefix.size()) == prefix) {
                option = prefix + word;
                optionStart = a - prefix.size();
                break;
            }
        }
        if (!option.isEmpty()) {
            if (const auto name = commandBefore(line, optionStart)) {
                if (const CommandInfo *c = command(*ref, name->first)) {
                    // The subcommand's options first (git commit --amend).
                    std::vector<const CommandInfo *> owners{c};
                    for (const Argument &arg : splitArguments(line.left(optionStart), name->second))
                        if (const CommandInfo *sub = owners.back()->subcommand(arg.text))
                            owners.push_back(sub);
                    std::reverse(owners.begin(), owners.end());
                    for (const CommandInfo *owner : owners) {
                        bool shown = false;
                        for (const CommandInfo::Parameter &parameter : owner->parameters) {
                            const QString &p = parameter.name;
                            const bool same = option.compare(p, Qt::CaseInsensitive) == 0
                                              || (option.startsWith(p, Qt::CaseInsensitive) && option.size() > p.size()
                                                  && (option[p.size()] == QLatin1Char(':') || option[p.size()] == QLatin1Char('=')));
                            if (same) {
                                out << (owner->syntax.isEmpty() ? c->syntax : owner->syntax) << QString()
                                    << QStringLiteral("%1%2  %3").arg(p, parameter.value.isEmpty() ? QString() : QStringLiteral(" <%1>").arg(parameter.value), parameter.text);
                                shown = true;
                                break;
                            }
                        }
                        if (shown)
                            break;
                    }
                }
            }
        }
    }
    // An instruction with positional arguments (NSIS): what each argument is, and where
    // the jumps go.
    if (out.isEmpty()) {
        const std::vector<Argument> arguments = splitArguments(line);
        const CommandInfo *c = arguments.empty() ? nullptr : command(*ref, arguments.front().text);
        if (c && !c->arguments.empty()) {
            out << c->syntax;
            if (!c->summary.isEmpty())
                out << c->summary;
            out << QString();
            QByteArray text;
            const auto document = [&]() -> const QByteArray & {
                if (text.isEmpty() && request.read)
                    text = request.read(0, std::min<qint64>(request.documentSize, 16 * 1024 * 1024));
                return text;
            };
            // The line a jump goes to: a label, or +n / -n instructions (0: the next one).
            const auto target = [&](const QString &value) -> std::optional<std::tuple<qint64, qint64, qint64, bool>> {
                const QByteArray &all = document();
                QList<QByteArrayView> lines;
                QList<qint64> starts;
                for (qint64 s = 0; s <= all.size();) {
                    qint64 e = all.indexOf('\n', s);
                    if (e < 0)
                        e = all.size();
                    starts << s;
                    lines << QByteArrayView(all).sliced(s, e - s);
                    s = e + 1;
                }
                static const QRegularExpression relative(QStringLiteral("^([+-]?)([0-9]+)$"));
                if (const QRegularExpressionMatch r = relative.match(value); r.hasMatch()) {
                    int steps = r.captured(2).toInt();
                    const int direction = r.captured(1) == QLatin1String("-") ? -1 : 1;
                    if (steps == 0)
                        steps = 1; // 0: go on with the next instruction
                    qsizetype current = starts.indexOf(request.lineStart);
                    bool unsure = false;
                    for (qsizetype i = current + direction; i >= 0 && i < lines.size(); i += direction) {
                        const QString l = QString::fromLatin1(lines[i]).trimmed();
                        const bool macro = l.startsWith(QLatin1String("${")) || l.startsWith(QLatin1String("!insertmacro"), Qt::CaseInsensitive);
                        if (!macro && (l.isEmpty() || l.startsWith(QLatin1Char(';')) || l.startsWith(QLatin1Char('#')) || l.startsWith(QLatin1Char('!'))
                            || (m_labelDefinition.isValid() && m_labelDefinition.match(l).hasMatch() && l.endsWith(QLatin1Char(':')))))
                            continue;
                        if (macro)
                            unsure = true; // a macro can be several instructions
                        if (--steps == 0)
                            return std::tuple{qint64(i + 1), starts[i], starts[i] + lines[i].size(), unsure};
                    }
                    return std::nullopt;
                }
                for (qsizetype i = 0; i < lines.size(); ++i) {
                    const QRegularExpressionMatch m = m_labelDefinition.match(QString::fromLatin1(lines[i]));
                    if (m.hasMatch() && normalized(m.captured(u"name")) == normalized(value))
                        return std::tuple{qint64(i + 1), starts[i], starts[i] + lines[i].size(), false};
                }
                return std::nullopt;
            };
            for (size_t i = 0; i < c->arguments.size(); ++i) {
                const CommandInfo::Argument &role = c->arguments[i];
                if (i + 1 >= arguments.size()) {
                    out << QStringLiteral("  (%1)  %2%3").arg(message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "not given")), role.text,
                                                            role.jump ? QStringLiteral(": ")
                                                                            + message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "the next instruction"))
                                                                      : QString());
                    continue;
                }
                const Argument &value = arguments[i + 1];
                QString entry = QStringLiteral("  %1  %2").arg(value.text.isEmpty() ? QStringLiteral("\"\"") : value.text, role.text);
                if (role.jump && !value.text.isEmpty() && !value.text.contains(QLatin1Char('$'))) {
                    if (const auto t = target(value.text)) {
                        const auto [number, start, end, unsure] = *t;
                        entry += QStringLiteral(" → ") + message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "line %1")).arg(number);
                        if (unsure)
                            entry += QLatin1Char(' ') + message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "(macros in between: maybe further)"));
                        // The target of the argument under the mouse, or of the only jump.
                        if ((pos >= value.start && pos < value.start + value.length) || info.markStart < 0) {
                            info.markStart = start;
                            info.markEnd = end;
                        }
                    } else {
                        entry += QStringLiteral(" → ") + message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "Label %1 not found")).arg(value.text);
                    }
                }
                out << entry;
            }
        }
    }
    // A command, cmdlet or program.
    if (out.isEmpty() && !word.isEmpty()) {
        if (const CommandInfo *c = command(*ref, word)) {
            out << c->syntax;
            if (!c->summary.isEmpty())
                out << c->summary;
            if (!c->parameters.empty()) {
                out << QString();
                int shown = 0;
                for (const CommandInfo::Parameter &parameter : c->parameters) {
                    if (++shown > 14) {
                        out << QStringLiteral("  …");
                        break;
                    }
                    out << QStringLiteral("  %1  %2").arg(parameter.name, parameter.text);
                }
            }
            if (!c->subcommands.empty()) {
                QStringList names;
                for (const CommandInfo &sub : c->subcommands)
                    names << sub.name;
                out << QString() << message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "Subcommands: %1")).arg(names.join(QStringLiteral(", ")));
            }
        }
    }
    while (!out.isEmpty() && out.back().isEmpty())
        out.removeLast();
    if (out.isEmpty())
        return std::nullopt;
    info.text = out.join(QLatin1Char('\n'));
    return info;
}


// ---------------------------------------------------------------- statements

QString DescribedLanguage::localizedText(const QJsonValue &value) const
{
    return value.isUndefined() || value.isNull() ? QString() : localized(value, languageCode());
}

void DescribedLanguage::overlay(std::vector<Token> &tokens, qsizetype from, qsizetype to, TokenKind kind, bool keepOperators)
{
    if (to <= from)
        return;
    std::vector<Token> out;
    out.reserve(tokens.size() + 3);
    std::vector<Token> kept; // inside the range, keeping their own color
    for (const Token &t : tokens) {
        const qsizetype a = t.start;
        const qsizetype b = t.start + t.length;
        if (b <= from || a >= to) {
            out.push_back(t);
            continue;
        }
        const bool keep = t.kind == TokenKind::Variable || (keepOperators && t.kind == TokenKind::Operator);
        if (keep && a >= from && b <= to) {
            kept.push_back(t);
            continue;
        }
        if (a < from)
            out.push_back({a, from - a, t.kind});
        if (b > to)
            out.push_back({to, b - to, t.kind});
    }
    std::sort(kept.begin(), kept.end(), [](const Token &x, const Token &y) { return x.start < y.start; });
    qsizetype pos = from;
    for (const Token &t : kept) {
        if (t.start > pos)
            out.push_back({pos, t.start - pos, kind});
        out.push_back(t);
        pos = t.start + t.length;
    }
    if (pos < to)
        out.push_back({pos, to - pos, kind});
    std::sort(out.begin(), out.end(), [](const Token &x, const Token &y) { return x.start < y.start; });
    tokens = std::move(out);
}

namespace {

// Whether options of a program start with this character: "-" for curl even in Batch, where
// options usually start with "/".
bool optionCharacter(const DescribedLanguage::CommandInfo &info, QChar c)
{
    for (const DescribedLanguage::CommandInfo::Parameter &p : info.parameters)
        if (p.name.startsWith(c))
            return true;
    for (const DescribedLanguage::CommandInfo &sub : info.subcommands)
        if (optionCharacter(sub, c))
            return true;
    return false;
}

// Inside a comment, or inside a string that started before `pos`.
bool hiddenIn(const std::vector<Token> &tokens, qsizetype pos)
{
    for (const Token &t : tokens) {
        if (pos < t.start || pos >= t.start + t.length)
            continue;
        return t.kind == TokenKind::Comment || (t.kind == TokenKind::String && t.start < pos);
    }
    return false;
}

} // namespace

std::vector<DescribedLanguage::CommandSpot> DescribedLanguage::commandSpots(const QString &line, const std::vector<Token> &tokens) const
{
    std::vector<CommandSpot> spots;
    for (const QRegularExpression &pattern : m_commandPatterns) {
        QRegularExpressionMatchIterator it = pattern.globalMatch(line);
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            const qsizetype start = m.capturedStart(u"name");
            if (start < 0 || m.capturedLength(u"name") == 0 || hiddenIn(tokens, start))
                continue;
            if (m_notCommand.isValid() && !m_notCommand.pattern().isEmpty()
                && m_notCommand.matchView(QStringView(line).mid(start), 0, QRegularExpression::NormalMatch,
                                          QRegularExpression::AnchorAtOffsetMatchOption).hasMatch())
                continue;
            if (std::any_of(spots.begin(), spots.end(), [&](const CommandSpot &s) { return s.start == start; }))
                continue;
            CommandSpot spot{unquoted(m.captured(u"name")), start, m.capturedEnd(u"name"), line.size()};
            // The statement ends at a separator outside quotes, or where a comment starts.
            QChar quote;
            for (qsizetype i = spot.nameEnd; i < line.size(); ++i) {
                const QChar c = line[i];
                if (!quote.isNull()) {
                    if (c == quote)
                        quote = QChar();
                    continue;
                }
                if (c == QLatin1Char('"')) {
                    quote = c;
                    continue;
                }
                if (!m_statementSeparators.isEmpty() && c == QLatin1Char('^')) { // Batch: an escaped character
                    ++i;
                    continue;
                }
                const bool comment = std::any_of(tokens.begin(), tokens.end(), [&](const Token &t) { return t.start == i && t.kind == TokenKind::Comment; });
                if (m_statementSeparators.contains(c) || comment) {
                    spot.end = i;
                    break;
                }
            }
            spots.push_back(spot);
        }
    }
    std::sort(spots.begin(), spots.end(), [](const CommandSpot &a, const CommandSpot &b) { return a.start < b.start; });
    return spots;
}

void DescribedLanguage::highlight(const QString &line, std::vector<Token> &tokens) const
{
    if (m_lazy)
        return body().highlight(line, tokens);
    LexState state;
    lex(line, state, tokens);
    // Program calls: a command word nothing else colors (bin\PrintText.exe, git).
    if (m_highlightCommands) {
        for (const CommandSpot &spot : commandSpots(line, tokens)) {
            const bool plain = std::none_of(tokens.begin(), tokens.end(), [&](const Token &t) {
                return t.start < spot.nameEnd && t.start + t.length > spot.start && t.kind != TokenKind::Plain;
            });
            if (!plain)
                continue;
            // "echo." and "cd\" are the commands echo and cd: their own color.
            static const QRegularExpression leading(QStringLiteral("^[A-Za-z][A-Za-z0-9_]*"));
            const auto word = m_words.constFind(normalized(leading.match(spot.name).captured(0)));
            overlay(tokens, spot.start, spot.nameEnd, word != m_words.cend() ? word.value() : TokenKind::Program);
        }
    }
    // The parts of statements: the text of echo, the variable of set /p ...
    for (const Statement &statement : m_statements) {
        QRegularExpressionMatchIterator it = statement.pattern.globalMatch(line);
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            if (m.capturedLength() == 0 || hiddenIn(tokens, m.capturedStart()))
                continue;
            for (const StatementPart &part : statement.parts) {
                const qsizetype from = m.capturedStart(part.group);
                if (!part.kind || from < 0 || m.capturedLength(part.group) == 0)
                    continue;
                overlay(tokens, from, m.capturedEnd(part.group), *part.kind);
            }
        }
    }
    // Redirections: the operator, and where the output goes.
    if (m_redirections.pattern.isValid() && !m_redirections.pattern.pattern().isEmpty()) {
        QRegularExpressionMatchIterator it = m_redirections.pattern.globalMatch(line);
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            const qsizetype op = m.capturedStart(u"op");
            if (op < 0 || m.capturedLength(u"op") == 0 || hiddenIn(tokens, op))
                continue;
            overlay(tokens, op, m.capturedEnd(u"op"), TokenKind::Operator);
            if (m_redirections.targetKind && m.capturedLength(u"target") > 0)
                overlay(tokens, m.capturedStart(u"target"), m.capturedEnd(u"target"), *m_redirections.targetKind);
        }
    }
}

std::vector<std::pair<QString, int>> DescribedLanguage::documentLabels(const std::function<QByteArray(qint64, qint64)> &read, qint64 size) const
{
    std::vector<std::pair<QString, int>> labels;
    QSet<QString> seen;
    if (read && m_labelDefinition.isValid() && !m_labelDefinition.pattern().isEmpty()) {
        const QByteArray text = read(0, size);
        int number = 0;
        for (qsizetype start = 0; start < text.size();) {
            qsizetype end = text.indexOf('\n', start);
            if (end < 0)
                end = text.size();
            ++number;
            const QRegularExpressionMatch m = m_labelDefinition.match(QString::fromLatin1(text.mid(start, end - start)));
            if (m.hasMatch() && !seen.contains(normalized(m.captured(u"name")))) {
                seen.insert(normalized(m.captured(u"name")));
                labels.emplace_back(m.captured(u"name"), number);
            }
            start = end + 1;
        }
    }
    QStringList builtins(m_builtinLabels.begin(), m_builtinLabels.end());
    builtins.sort();
    for (const QString &name : std::as_const(builtins))
        if (!seen.contains(name))
            labels.emplace_back(name, 0);
    return labels;
}

const DescribedLanguage::FunctionInfo *DescribedLanguage::function(const Reference &reference, const QString &qualifiedName,
                                                                   QList<const FunctionInfo *> *methods) const
{
    QString name = qualifiedName;
    while (!name.isEmpty()) {
        if (const auto it = reference.functions.constFind(name); it != reference.functions.cend())
            return &*it;
        if (!m_caseSensitive) // VB: msgbox finds MsgBox
            for (const FunctionInfo &info : reference.functions)
                if (info.name.compare(name, Qt::CaseInsensitive) == 0)
                    return &info;
        // System.IO.File.ReadAllText -> IO.File.ReadAllText -> File.ReadAllText ...
        const qsizetype dot = name.indexOf(QLatin1Char('.'));
        const qsizetype colons = name.indexOf(QLatin1String("::"));
        if (dot < 0 && colons < 0)
            break;
        const bool byDot = dot >= 0 && (colons < 0 || dot < colons);
        name = byDot ? name.mid(dot + 1) : name.mid(colons + 2);
        // "items.map", "s.split", "$pdo->prepare": a method of an object, whatever the object is;
        // before plain functions, so "s.format" is str.format and not format().
        if (byDot && !reference.methods.isEmpty() && !name.contains(QLatin1Char('.')) && !name.contains(QLatin1String("::"))) {
            auto it = reference.methods.constFind(name);
            if (it == reference.methods.cend() && !m_caseSensitive)
                for (auto m = reference.methods.cbegin(); m != reference.methods.cend(); ++m)
                    if (m.key().compare(name, Qt::CaseInsensitive) == 0) {
                        it = m;
                        break;
                    }
            if (it != reference.methods.cend() && !it->isEmpty()) {
                if (methods)
                    for (const QString &full : *it)
                        methods->append(&*reference.functions.constFind(full));
                return &*reference.functions.constFind(it->front());
            }
        }
    }
    return nullptr;
}

// ---------------------------------------------------------------- ghost text: redirections

std::optional<InlineSuggestion> DescribedLanguage::suggestRedirection(const CompletionRequest &request) const
{
    const Redirections &r = m_redirections;
    if (!r.pattern.isValid() || r.pattern.pattern().isEmpty())
        return std::nullopt;
    const QString before = QString::fromLatin1(request.before);
    {
        std::vector<Token> tokens;
        highlight(before, tokens);
        if (!tokens.empty() && (tokens.back().kind == TokenKind::Comment || tokens.back().kind == TokenKind::String)
            && tokens.back().start + tokens.back().length >= before.size() && !before.endsWith(QLatin1Char('"')))
            return std::nullopt;
    }
    // A stream duplicated: "2>&" -> "1".
    QStringList duplicates = r.duplicates.keys();
    std::sort(duplicates.begin(), duplicates.end(), [](const QString &a, const QString &b) { return a.size() > b.size(); });
    for (const QString &op : std::as_const(duplicates)) {
        if (!before.endsWith(op))
            continue;
        const qsizetype at = before.size() - op.size();
        if (at > 0 && (before[at - 1].isLetterOrNumber() || before[at - 1] == QLatin1Char('^') || before[at - 1] == QLatin1Char('>')))
            continue;
        return InlineSuggestion{r.duplicates.value(op).toLatin1()};
    }
    if (!request.read)
        return std::nullopt;
    const qint64 lineStart = request.offset - request.before.size();
    const qint64 from = std::max<qint64>(0, lineStart - 512 * 1024);
    const QByteArray earlier = request.read(from, lineStart - from);
    // Where output went before, for the same stream (output or errors), the closest first.
    static const QRegularExpression trailing(QStringLiteral("(?<![\\w^>&])([0-9]?)(>>?)([ \\t]*)$"));
    if (const QRegularExpressionMatch t = trailing.match(before); t.hasMatch()) {
        const bool errors = t.captured(1) == QLatin1String("2");
        const QList<QByteArray> lines = earlier.split('\n');
        for (qsizetype i = lines.size() - 1; i >= 0; --i) {
            const QString l = QString::fromLatin1(lines[i]);
            std::vector<Token> tokens;
            lex(l, *std::make_unique<LexState>(), tokens);
            QString target;
            bool spaced = false;
            QRegularExpressionMatchIterator it = r.pattern.globalMatch(l);
            while (it.hasNext()) {
                const QRegularExpressionMatch m = it.next();
                const QString op = m.captured(u"op");
                if (m.capturedLength(u"target") == 0 || op.contains(QLatin1Char('&')) || op.contains(QLatin1Char('<'))
                    || hiddenIn(tokens, m.capturedStart(u"op")) || op.startsWith(QLatin1Char('2')) != errors)
                    continue;
                target = m.captured(u"target");
                spaced = m.capturedStart(u"target") > m.capturedEnd(u"op");
            }
            if (!target.isEmpty())
                return InlineSuggestion{((t.captured(3).isEmpty() && spaced ? QStringLiteral(" ") : QString()) + target).toLatin1()};
        }
        return std::nullopt;
    }
    // After a redirection to a file: the errors too, when the file does it so ("2>&1").
    if (!r.together.isEmpty() && !before.contains(r.together) && earlier.contains(r.together.toLatin1())) {
        static const QRegularExpression afterTarget(QStringLiteral("(?<![\\w^>&])1?>>?[ \\t]*(?:\"[^\"]+\"|[^\\s&|()<>\"]+)[ \\t]+$"));
        if (afterTarget.match(before).hasMatch())
            return InlineSuggestion{r.together.toLatin1()};
    }
    return std::nullopt;
}

// ---------------------------------------------------------------- argument names

std::optional<QStringList> DescribedLanguage::macroParameters(const QString &name, const StructureTree *tree, int depth) const
{
    if (depth > 4 || name.isEmpty())
        return std::nullopt;
    const QString key = normalized(name);
    if (tree) {
        for (const Symbol &symbol : tree->symbols) {
            if (symbol.kind != Symbol::Kind::Function || normalized(symbol.name) != key || symbol.detail.startsWith(QLatin1Char('(')))
                continue;
            // !define Name "!insertmacro _Name": the macro it stands for.
            if (symbol.detail.startsWith(QLatin1String("!insertmacro"), Qt::CaseInsensitive))
                return macroParameters(symbol.detail.mid(12).trimmed(), tree, depth + 1);
            if (symbol.detail.isEmpty())
                continue;
            QStringList names;
            for (const Argument &a : splitArguments(symbol.detail))
                names << a.text;
            return names;
        }
    }
    {
        QMutexLocker lock(&includedMutex);
        for (const IncludedFile &file : std::as_const(includedFiles))
            if (const auto it = file.parameterNames.constFind(key); it != file.parameterNames.cend())
                return *it;
    }
    if (const std::shared_ptr<const Reference> ref = reference()) {
        if (const CommandInfo *c = command(*ref, name); c && !c->arguments.empty()) {
            QStringList names;
            for (const CommandInfo::Argument &a : c->arguments)
                names << a.label;
            return names;
        }
    }
    return std::nullopt;
}

std::vector<InlayHint> DescribedLanguage::commandHints(const QString &line, const std::vector<Token> &tokens, const Reference *reference,
                                                       const StructureTree *tree) const
{
    std::vector<InlayHint> hints;
    QSet<qsizetype> used;
    const auto add = [&](qsizetype at, const QString &label) {
        if (label.isEmpty() || at < 0 || at > line.size() || used.contains(at))
            return;
        used.insert(at);
        hints.push_back({at, label + QLatin1Char(':')});
    };
    // The parts of statements: echo [text:]Hello, set /p [variable:]name=[prompt:]Name?
    for (const Statement &statement : m_statements) {
        QRegularExpressionMatchIterator it = statement.pattern.globalMatch(line);
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            if (m.capturedLength() == 0 || hiddenIn(tokens, m.capturedStart()))
                continue;
            for (const StatementPart &part : statement.parts)
                if (m.capturedLength(part.group) > 0)
                    add(m.capturedStart(part.group), localizedText(part.label));
        }
    }
    // Redirections: [append to:]>> log.txt, [errors to output:]2>&1.
    std::vector<std::pair<qsizetype, qsizetype>> redirected;
    if (m_redirections.pattern.isValid() && !m_redirections.pattern.pattern().isEmpty()) {
        QRegularExpressionMatchIterator it = m_redirections.pattern.globalMatch(line);
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            const qsizetype op = m.capturedStart(u"op");
            if (op < 0 || m.capturedLength(u"op") == 0 || hiddenIn(tokens, op))
                continue;
            redirected.emplace_back(m.capturedStart(), m.capturedEnd());
            const QString name = m.captured(u"op");
            QJsonValue label = m_redirections.labels.value(name);
            if (label.isUndefined() && name.startsWith(QLatin1Char('1')))
                label = m_redirections.labels.value(name.mid(1)); // 1> is >
            add(op, localizedText(label));
        }
    }
    const auto isOption = [&](const Argument &a, const CommandInfo *owner) {
        if (a.length == 0 || line[a.start] == QLatin1Char('"'))
            return false;
        if (owner && a.text.size() > 1 && (a.text[0] == QLatin1Char('-') || a.text[0] == QLatin1Char('/')) && optionCharacter(*owner, a.text[0]))
            return true;
        return std::any_of(m_optionPrefixes.begin(), m_optionPrefixes.end(),
                           [&](const QString &p) { return a.text.startsWith(p) && a.text.size() > p.size(); });
    };
    for (const CommandSpot &spot : commandSpots(line, tokens)) {
        // Macros: !insertmacro [file:]Name a b, ${Name} a b.
        const bool insert = spot.name.compare(QLatin1String("!insertmacro"), Qt::CaseInsensitive) == 0;
        const bool braced = spot.name.startsWith(QLatin1String("${")) && spot.name.endsWith(QLatin1Char('}'));
        const CommandInfo *info = reference && !insert ? command(*reference, spot.name) : nullptr;
        if (insert || (braced && (!info || info->arguments.empty()))) {
            std::vector<Argument> arguments = splitArguments(line.left(spot.end), spot.nameEnd);
            QString macro = braced ? spot.name.mid(2, spot.name.size() - 3) : QString();
            if (insert) {
                if (arguments.empty())
                    continue;
                macro = arguments.front().text;
                arguments.erase(arguments.begin());
            }
            if (const std::optional<QStringList> names = macroParameters(macro, tree))
                for (size_t i = 0; i < arguments.size() && i < size_t(names->size()); ++i)
                    add(arguments[i].start, names->at(qsizetype(i)));
            continue;
        }
        if (!info)
            continue;
        // Positional arguments, options with values, subcommands (git [repository:]url).
        const std::vector<Argument> arguments = splitArguments(line.left(spot.end), spot.nameEnd);
        const CommandInfo *active = info;
        bool subcommandPlace = !info->subcommands.empty();
        size_t positional = 0;
        // The exact spelling first: curl has -o (a file) and -O (none).
        const auto parameterOf = [&](const QString &option) -> const CommandInfo::Parameter * {
            for (const Qt::CaseSensitivity cs : {Qt::CaseSensitive, Qt::CaseInsensitive})
                for (const CommandInfo *owner : {active, info})
                    for (const CommandInfo::Parameter &p : owner->parameters)
                        if (p.name.compare(option, cs) == 0)
                            return &p;
            return nullptr;
        };
        for (size_t k = 0; k < arguments.size(); ++k) {
            const Argument &a = arguments[k];
            if (std::any_of(redirected.begin(), redirected.end(), [&](const auto &r) { return a.start < r.second && a.start + a.length > r.first; }))
                continue;
            if (isOption(a, info)) {
                const CommandInfo::Parameter *p = parameterOf(a.text);
                if (p && !p->value.isEmpty() && k + 1 < arguments.size()) {
                    add(arguments[k + 1].start, p->value);
                    ++k;
                }
                continue;
            }
            if (subcommandPlace) {
                subcommandPlace = false;
                if (const CommandInfo *sub = active->subcommand(a.text)) {
                    active = sub;
                    continue;
                }
            }
            if (positional < active->arguments.size()) {
                const CommandInfo::Argument &role = active->arguments[positional];
                add(a.start, role.label);
                if (role.rest)
                    break;
                ++positional;
            }
        }
    }
    std::sort(hints.begin(), hints.end(), [](const InlayHint &a, const InlayHint &b) { return a.offset < b.offset; });
    return hints;
}

// ---------------------------------------------------------------- completion

std::optional<CompletionResult> DescribedLanguage::completeLabels(const CompletionRequest &request) const
{
    if (m_labelCompletion.empty() && !m_jumpLabels)
        return std::nullopt;
    const QString before = QString::fromLatin1(request.before);
    qsizetype typed = -1;
    for (const QRegularExpression &pattern : m_labelCompletion) {
        const QRegularExpressionMatch m = pattern.match(before);
        if (m.hasMatch() && m.capturedEnd() == before.size()) {
            typed = std::max<qsizetype>(0, m.capturedLength(u"name"));
            break;
        }
    }
    // The jump arguments of instructions: IntCmp $0 5 <equal> <less> <more>.
    if (typed < 0 && m_jumpLabels) {
        const std::vector<Argument> arguments = splitArguments(before);
        const bool fresh = !before.isEmpty() && before.back().isSpace();
        if (arguments.size() >= (fresh ? 1u : 2u)) {
            const std::shared_ptr<const Reference> ref = reference();
            const CommandInfo *info = ref ? command(*ref, arguments.front().text) : nullptr;
            const size_t index = fresh ? arguments.size() - 1 : arguments.size() - 2;
            if (info && index < info->arguments.size() && info->arguments[index].jump)
                typed = fresh ? 0 : arguments.back().length;
        }
    }
    if (typed < 0)
        return std::nullopt;
    const QString partial = before.right(typed);
    CompletionResult result;
    for (const auto &[name, number] : documentLabels(request.read, 4 * 1024 * 1024)) {
        if ((!partial.isEmpty() && !name.startsWith(partial, Qt::CaseInsensitive)) || name.compare(partial, Qt::CaseInsensitive) == 0)
            continue;
        CompletionItem item;
        item.label = name;
        item.detail = number > 0 ? message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "label, line %1")).arg(number)
                                 : message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "built-in label"));
        item.text = name.toLatin1();
        result.items.push_back(item);
        if (result.items.size() >= 100)
            break;
    }
    result.replaceBefore = typed;
    return result;
}

std::optional<CompletionResult> DescribedLanguage::completeModifiers(const CompletionRequest &request) const
{
    if (m_modifierForms.empty())
        return std::nullopt;
    const QString before = QString::fromLatin1(request.before);
    static const QRegularExpression tailPattern(QStringLiteral("(~[A-Za-z$:]*)?([A-Za-z0-9]?)$"));
    for (const ModifierForm &form : m_modifierForms) {
        // The prefix, then what is typed after it: "%%", "%%F", "%%~n", "%~dp".
        const qsizetype at = before.lastIndexOf(form.prefix);
        if (at < 0)
            continue;
        const QString tail = before.mid(at + form.prefix.size());
        const QRegularExpressionMatch m = tailPattern.match(tail);
        if (!m.hasMatch() || m.capturedStart() != 0)
            continue;
        if (form.prefix.size() == 1 && at > 0 && before[at - 1] == form.prefix[0])
            continue; // "%%" belongs to the longer form
        if (!form.loop && !tail.startsWith(QLatin1Char('~')) && !(tail.size() == 1 && tail[0].isDigit()))
            return std::nullopt; // "%" alone: the variables
        // The names: the file's loop variables (for %%F in ...), or the arguments 0-9.
        QStringList names = form.names;
        if (form.loop) {
            names.clear();
            if (request.read && m_loopVariables.isValid() && !m_loopVariables.pattern().isEmpty()) {
                const QString text = QString::fromLatin1(request.read(0, 4 * 1024 * 1024));
                QRegularExpressionMatchIterator it = m_loopVariables.globalMatch(text);
                while (it.hasNext()) {
                    const QString name = it.next().captured(u"name");
                    if (!names.contains(name))
                        names << name;
                }
            }
        }
        CompletionResult result;
        const QString typed = form.prefix + tail;
        const auto offer = [&](const QString &label, const QString &detail) {
            if (label.size() <= typed.size() || !label.startsWith(typed, Qt::CaseInsensitive) || result.items.size() >= 100)
                return;
            CompletionItem item;
            item.label = label;
            item.detail = detail;
            item.text = label.toLatin1();
            result.items.push_back(item);
        };
        if (!tail.startsWith(QLatin1Char('~'))) {
            for (const QString &name : std::as_const(names))
                offer(form.prefix + name, form.loop ? message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "loop variable"))
                                      : name == QLatin1String("0") ? message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "the script itself"))
                                                                   : message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "argument %1")).arg(name));
            offer(form.prefix + QLatin1Char('~'), message(QT_TRANSLATE_NOOP("wplus::DescribedLanguage", "modifiers: parts of a path")));
        } else {
            for (const Modifier &modifier : m_modifiers)
                for (const QString &name : std::as_const(names))
                    offer(form.prefix + modifier.name + name, localizedText(modifier.text));
        }
        if (result.items.empty())
            return std::nullopt;
        result.replaceBefore = typed.size();
        return result;
    }
    return std::nullopt;
}

std::optional<CompletionResult> DescribedLanguage::completeCommandLine(const CompletionRequest &request) const
{
    if (m_commandPatterns.empty())
        return std::nullopt;
    const QString before = QString::fromLatin1(request.before);
    std::vector<Token> tokens;
    lex(before, *std::make_unique<LexState>(), tokens);
    const std::vector<CommandSpot> spots = commandSpots(before, tokens);
    if (spots.empty())
        return std::nullopt;
    const CommandSpot &spot = spots.back();
    if (spot.end < before.size() || before.size() <= spot.nameEnd)
        return std::nullopt; // the statement ended, or the command is being typed
    const std::shared_ptr<const Reference> ref = reference();
    const CommandInfo *info = ref ? command(*ref, spot.name) : nullptr;
    if (!info)
        return std::nullopt;
    qsizetype wordStart = before.size();
    while (wordStart > spot.nameEnd && !before[wordStart - 1].isSpace())
        --wordStart;
    if (wordStart == spot.nameEnd)
        return std::nullopt;
    const QString word = before.mid(wordStart);
    const auto isOption = [&](const QString &text) {
        if (!text.isEmpty() && (text[0] == QLatin1Char('-') || text[0] == QLatin1Char('/')) && optionCharacter(*info, text[0]))
            return true;
        return std::any_of(m_optionPrefixes.begin(), m_optionPrefixes.end(), [&](const QString &p) { return text.startsWith(p); });
    };
    // The subcommand typed before (git commit ...).
    const CommandInfo *active = info;
    bool subcommandPlace = !info->subcommands.empty();
    for (const Argument &a : splitArguments(before.left(wordStart), spot.nameEnd)) {
        if (isOption(a.text))
            continue;
        if (subcommandPlace)
            if (const CommandInfo *sub = active->subcommand(a.text))
                active = sub;
        subcommandPlace = false;
        break;
    }
    CompletionResult result;
    const auto shorten = [](const QString &text) { return text.size() > 60 ? text.left(59) + QStringLiteral("…") : text; };
    if (!word.isEmpty() && isOption(word)) {
        QSet<QString> seen;
        for (const CommandInfo *owner : {active, info}) {
            for (const CommandInfo::Parameter &p : owner->parameters) {
                if (p.name.size() <= word.size() || !p.name.startsWith(word, Qt::CaseInsensitive) || seen.contains(p.name))
                    continue;
                seen.insert(p.name);
                CompletionItem item;
                item.label = p.value.isEmpty() ? p.name : QStringLiteral("%1 <%2>").arg(p.name, p.value);
                item.detail = shorten(p.text);
                item.text = p.name.toLatin1();
                result.items.push_back(item);
            }
        }
    } else if (subcommandPlace) {
        for (const CommandInfo &sub : info->subcommands) {
            if (!word.isEmpty() && (sub.name.size() <= word.size() || !sub.name.startsWith(word, Qt::CaseInsensitive)))
                continue;
            CompletionItem item;
            item.label = sub.name;
            item.detail = shorten(sub.summary);
            item.text = sub.name.toLatin1();
            result.items.push_back(item);
        }
    }
    if (result.items.empty())
        return std::nullopt;
    result.replaceBefore = word.size();
    return result;
}

std::optional<CompletionResult> DescribedLanguage::completeMembers(const CompletionRequest &request) const
{
    const std::shared_ptr<const Reference> ref = reference();
    if (!ref || ref->functions.isEmpty())
        return std::nullopt;
    static const QRegularExpression qualified(QStringLiteral("((?:[A-Za-z_][A-Za-z0-9_]*(?:\\.|::))+)([A-Za-z_][A-Za-z0-9_]*)?$"));
    const QRegularExpressionMatch m = qualified.match(QString::fromLatin1(request.before));
    if (!m.hasMatch())
        return std::nullopt;
    const QString typed = m.captured(2);
    const Qt::CaseSensitivity cs = m_caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
    CompletionResult result;
    // System.Console. -> the functions of "Console." (the namespace may be left out).
    for (QString q = m.captured(1); !q.isEmpty() && result.items.empty();) {
        QStringList names;
        for (const FunctionInfo &info : ref->functions) {
            if (!info.name.startsWith(q, cs))
                continue;
            const QString rest = info.name.mid(q.size());
            if (rest.contains(QLatin1Char('.')) || rest.contains(QLatin1String("::")) || !rest.startsWith(typed, cs) || rest.size() <= typed.size())
                continue;
            names << info.name;
        }
        names.sort(Qt::CaseInsensitive);
        for (const QString &name : std::as_const(names)) {
            const FunctionInfo &info = ref->functions[name];
            CompletionItem item;
            item.label = name.mid(q.size());
            const QString signature = info.signatures.value(0);
            item.detail = (signature.size() > 60 ? signature.left(59) + QStringLiteral("…") : signature)
                          + (info.signatures.size() > 1 ? QStringLiteral(" (+%1)").arg(info.signatures.size() - 1) : QString());
            item.text = item.label.toLatin1();
            result.items.push_back(item);
            if (result.items.size() >= 100)
                break;
        }
        const qsizetype dot = q.indexOf(QLatin1Char('.'));
        const qsizetype colons = q.indexOf(QLatin1String("::"));
        if (dot < 0 && colons < 0)
            break;
        q = dot >= 0 && (colons < 0 || dot < colons) ? q.mid(dot + 1) : q.mid(colons + 2);
    }
    if (result.items.empty())
        return std::nullopt;
    result.replaceBefore = typed.size();
    return result;
}

// ---------------------------------------------------------------- tooltips

std::optional<HoverInfo> DescribedLanguage::describedHover(const HoverRequest &request) const
{
    const QString line = QString::fromLatin1(request.line);
    const qsizetype pos = request.offset - request.lineStart;
    if (pos < 0 || pos >= line.size())
        return std::nullopt;
    std::vector<Token> tokens;
    highlight(line, tokens);
    const auto within = [&](const QRegularExpressionMatch &m, QStringView group) {
        return m.capturedLength(group) > 0 && pos >= m.capturedStart(group) && pos < m.capturedEnd(group);
    };
    // A redirection: what >>, 2>&1 or < does.
    if (m_redirections.pattern.isValid() && !m_redirections.pattern.pattern().isEmpty()) {
        QRegularExpressionMatchIterator it = m_redirections.pattern.globalMatch(line);
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            if (!within(m, u"op") || hiddenIn(tokens, m.capturedStart(u"op")))
                continue;
            const QString op = m.captured(u"op");
            QString text = localizedText(m_redirections.texts.value(op));
            if (text.isEmpty() && op.startsWith(QLatin1Char('1')))
                text = localizedText(m_redirections.texts.value(op.mid(1)));
            if (text.isEmpty())
                text = localizedText(m_redirections.labels.value(op));
            if (!text.isEmpty())
                return HoverInfo{QStringLiteral("%1  %2").arg(op, text)};
        }
    }
    // A part of a statement: the prompt of set /p ...
    for (const Statement &statement : m_statements) {
        QRegularExpressionMatchIterator it = statement.pattern.globalMatch(line);
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            if (m.capturedLength() == 0 || hiddenIn(tokens, m.capturedStart()))
                continue;
            for (const StatementPart &part : statement.parts) {
                const QString text = localizedText(part.text);
                if (!text.isEmpty() && within(m, part.group)) {
                    const QString label = localizedText(part.label);
                    return HoverInfo{label.isEmpty() ? text : QStringLiteral("%1: %2").arg(label, text)};
                }
            }
        }
    }
    const std::shared_ptr<const Reference> ref = reference();
    if (!ref)
        return std::nullopt;
    // A variable the reference describes: %ERRORLEVEL%, %~dp0.
    if (!ref->variables.isEmpty()) {
        for (const Token &t : tokens) {
            if (t.kind != TokenKind::Variable || pos < t.start || pos >= t.start + t.length)
                continue;
            QString name = line.mid(t.start, t.length);
            if (const auto it = ref->variables.constFind(normalized(name)); it != ref->variables.cend())
                return HoverInfo{QStringLiteral("%1  %2").arg(name, *it)};
            if (m_variableUse.isValid() && !m_variableUse.pattern().isEmpty()) {
                const QRegularExpressionMatch m = m_variableUse.match(line, t.start, QRegularExpression::NormalMatch,
                                                                      QRegularExpression::AnchorAtOffsetMatchOption);
                if (m.hasMatch())
                    if (const auto it = ref->variables.constFind(normalized(m.captured(u"name"))); it != ref->variables.cend())
                        return HoverInfo{QStringLiteral("%1  %2").arg(name, *it)};
            }
        }
    }
    // A function of the standard library: Console.WriteLine, memcpy, std::sort.
    if (!ref->functions.isEmpty()) {
        qsizetype a = pos;
        qsizetype b = pos;
        while (b < line.size() && isIdentifierChar(line[b]))
            ++b;
        while (a > 0 && (isIdentifierChar(line[a - 1]) || line[a - 1] == QLatin1Char('.') || line[a - 1] == QLatin1Char(':')))
            --a;
        QString word = line.mid(a, b - a);
        while (word.startsWith(QLatin1Char(':')))
            word.remove(0, 1);
        if (!word.isEmpty() && !word.startsWith(QLatin1Char('.')) && a >= 2 && line.mid(a - 2, 2) == QLatin1String("->"))
            word.prepend(QLatin1Char('.')); // $db->prepare
        QList<const FunctionInfo *> methods;
        const FunctionInfo *info = word.isEmpty() ? nullptr : function(*ref, word, &methods);
        // A method the file defines itself (self.close) is not the library's.
        if (info && !methods.isEmpty() && request.tree) {
            const QString member = word.mid(word.lastIndexOf(QLatin1Char('.')) + 1);
            for (const Symbol &symbol : request.tree->symbols)
                if ((symbol.kind == Symbol::Kind::Function || symbol.kind == Symbol::Kind::Method) && symbol.name == member) {
                    info = nullptr;
                    break;
                }
        }
        if (info) {
            if (methods.isEmpty())
                methods << info;
            QStringList out;
            // Methods of several types with this name (Array/String indexOf): each with its first lines.
            for (qsizetype k = 0; k < methods.size() && k < 4; ++k) {
                const FunctionInfo *f = methods[k];
                if (k > 0)
                    out << QString();
                for (const QString &signature : f->signatures)
                    out << f->name + signature;
                if (!f->summary.isEmpty())
                    out << f->summary;
            }
            if (methods.size() == 1 && !info->summary.isEmpty())
                out.insert(out.size() - 1, QString()); // one function: a blank line before its summary, as before
            if (methods.size() > 4)
                out << QString() << QStringLiteral("…");
            return HoverInfo{out.join(QLatin1Char('\n'))};
        }
    }
    // A subcommand: git commit.
    for (const CommandSpot &spot : commandSpots(line, tokens)) {
        const CommandInfo *info = command(*ref, spot.name);
        if (!info || info->subcommands.empty())
            continue;
        for (const Argument &a : splitArguments(line.left(spot.end), spot.nameEnd)) {
            if (std::any_of(m_optionPrefixes.begin(), m_optionPrefixes.end(), [&](const QString &p) { return a.text.startsWith(p); }))
                continue;
            const CommandInfo *sub = info->subcommand(a.text);
            if (sub && pos >= a.start && pos < a.start + a.length) {
                QStringList out{sub->syntax.isEmpty() ? QStringLiteral("%1 %2").arg(info->name, sub->name) : sub->syntax};
                if (!sub->summary.isEmpty())
                    out << sub->summary;
                int shown = 0;
                for (const CommandInfo::Parameter &p : sub->parameters) {
                    if (shown++ == 0)
                        out << QString();
                    if (shown > 14) {
                        out << QStringLiteral("  …");
                        break;
                    }
                    out << QStringLiteral("  %1%2  %3").arg(p.name, p.value.isEmpty() ? QString() : QStringLiteral(" <%1>").arg(p.value), p.text);
                }
                return HoverInfo{out.join(QLatin1Char('\n'))};
            }
            break;
        }
    }
    return std::nullopt;
}

} // namespace wplus::languages
