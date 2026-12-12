#include "core/Macro.h"

#include "core/ProjectRoot.h"
#include "core/SaveFile.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>

#include <algorithm>

namespace wplus {

namespace {

constexpr int kVersion = 1;

const char *kindKey(MacroStep::Kind kind)
{
    switch (kind) {
    case MacroStep::Kind::Command: return "command";
    case MacroStep::Kind::Key: return "key";
    case MacroStep::Kind::Text: return "text";
    case MacroStep::Kind::Search: return "search";
    case MacroStep::Kind::Run: return "run";
    }
    return "command";
}

const char *searchOpKey(MacroStep::SearchOp op)
{
    switch (op) {
    case MacroStep::SearchOp::FindNext: return "findNext";
    case MacroStep::SearchOp::FindPrevious: return "findPrevious";
    case MacroStep::SearchOp::Replace: return "replace";
    case MacroStep::SearchOp::ReplaceAll: return "replaceAll";
    }
    return "findNext";
}

const char *modeKey(SearchQuery::Mode mode)
{
    switch (mode) {
    case SearchQuery::Mode::Normal: return "normal";
    case SearchQuery::Mode::Extended: return "extended";
    case SearchQuery::Mode::Regex: return "regex";
    case SearchQuery::Mode::Hex: return "hex";
    case SearchQuery::Mode::Structure: return "structure";
    }
    return "normal";
}

QString cleanPath(const QString &path)
{
    return path.isEmpty() ? QString() : QDir::cleanPath(QFileInfo(path).absoluteFilePath());
}

} // namespace

QString macroScopeKey(MacroScope scope)
{
    switch (scope) {
    case MacroScope::Global: return QStringLiteral("global");
    case MacroScope::Project: return QStringLiteral("project");
    case MacroScope::Folder: return QStringLiteral("folder");
    case MacroScope::File: return QStringLiteral("file");
    }
    return QStringLiteral("global");
}

MacroScope macroScopeFromKey(const QString &key)
{
    if (key == QLatin1String("project"))
        return MacroScope::Project;
    if (key == QLatin1String("folder"))
        return MacroScope::Folder;
    if (key == QLatin1String("file"))
        return MacroScope::File;
    return MacroScope::Global;
}

QJsonObject MacroStep::toJson() const
{
    QJsonObject o{{QStringLiteral("kind"), QLatin1String(kindKey(kind))}};
    switch (kind) {
    case Kind::Command:
    case Kind::Key:
        o.insert(QStringLiteral("name"), name);
        break;
    case Kind::Text:
        o.insert(QStringLiteral("text"), text);
        break;
    case Kind::Search:
        o.insert(QStringLiteral("op"), QLatin1String(searchOpKey(searchOp)));
        o.insert(QStringLiteral("pattern"), query.pattern);
        o.insert(QStringLiteral("mode"), QLatin1String(modeKey(query.mode)));
        o.insert(QStringLiteral("matchCase"), query.matchCase);
        o.insert(QStringLiteral("wholeWord"), query.wholeWord);
        o.insert(QStringLiteral("wrapAround"), wrapAround);
        if (searchOp == SearchOp::Replace || searchOp == SearchOp::ReplaceAll)
            o.insert(QStringLiteral("replacement"), replacement);
        break;
    case Kind::Run:
        o.insert(QStringLiteral("command"), text);
        if (!workingDirectory.isEmpty())
            o.insert(QStringLiteral("workingDirectory"), workingDirectory);
        o.insert(QStringLiteral("shell"), shell);
        o.insert(QStringLiteral("saveAll"), saveAll);
        o.insert(QStringLiteral("stopOnError"), stopOnError);
        break;
    }
    return o;
}

std::optional<MacroStep> MacroStep::fromJson(const QJsonObject &o)
{
    MacroStep step;
    const QString kind = o.value(QStringLiteral("kind")).toString();
    if (kind == QLatin1String("command") || kind == QLatin1String("key")) {
        step.kind = kind == QLatin1String("key") ? Kind::Key : Kind::Command;
        step.name = o.value(QStringLiteral("name")).toString();
        if (step.name.isEmpty())
            return std::nullopt;
    } else if (kind == QLatin1String("text")) {
        step.kind = Kind::Text;
        step.text = o.value(QStringLiteral("text")).toString();
    } else if (kind == QLatin1String("search")) {
        step.kind = Kind::Search;
        const QString op = o.value(QStringLiteral("op")).toString();
        for (SearchOp candidate : {SearchOp::FindNext, SearchOp::FindPrevious, SearchOp::Replace, SearchOp::ReplaceAll})
            if (op == QLatin1String(searchOpKey(candidate)))
                step.searchOp = candidate;
        step.query.pattern = o.value(QStringLiteral("pattern")).toString();
        const QString mode = o.value(QStringLiteral("mode")).toString();
        for (SearchQuery::Mode candidate : {SearchQuery::Mode::Normal, SearchQuery::Mode::Extended, SearchQuery::Mode::Regex,
                                            SearchQuery::Mode::Hex, SearchQuery::Mode::Structure})
            if (mode == QLatin1String(modeKey(candidate)))
                step.query.mode = candidate;
        step.query.matchCase = o.value(QStringLiteral("matchCase")).toBool();
        step.query.wholeWord = o.value(QStringLiteral("wholeWord")).toBool();
        step.wrapAround = o.value(QStringLiteral("wrapAround")).toBool(true);
        step.replacement = o.value(QStringLiteral("replacement")).toString();
        if (step.query.pattern.isEmpty())
            return std::nullopt;
    } else if (kind == QLatin1String("run")) {
        step.kind = Kind::Run;
        step.text = o.value(QStringLiteral("command")).toString();
        step.workingDirectory = o.value(QStringLiteral("workingDirectory")).toString();
        step.shell = o.value(QStringLiteral("shell")).toBool();
        step.saveAll = o.value(QStringLiteral("saveAll")).toBool(true);
        step.stopOnError = o.value(QStringLiteral("stopOnError")).toBool(true);
        if (step.text.trimmed().isEmpty())
            return std::nullopt;
    } else {
        return std::nullopt;
    }
    return step;
}

QString Macro::commandId() const
{
    const QString where = scope == MacroScope::Global ? QStringLiteral("global") : QDir::fromNativeSeparators(path);
    return QStringLiteral("macro:") + where + QLatin1Char(':') + name;
}

bool Macro::hasRun() const
{
    return std::any_of(steps.begin(), steps.end(), [](const MacroStep &s) { return s.kind == MacroStep::Kind::Run; });
}

QJsonObject Macro::toJson() const
{
    QJsonArray array;
    for (const MacroStep &step : steps)
        array.append(step.toJson());
    return {{QStringLiteral("name"), name}, {QStringLiteral("scope"), macroScopeKey(scope)}, {QStringLiteral("steps"), array}};
}

std::optional<Macro> Macro::fromJson(const QJsonObject &o)
{
    Macro macro;
    macro.name = o.value(QStringLiteral("name")).toString().trimmed();
    if (macro.name.isEmpty())
        return std::nullopt;
    macro.scope = macroScopeFromKey(o.value(QStringLiteral("scope")).toString());
    for (const QJsonValue &value : o.value(QStringLiteral("steps")).toArray())
        if (auto step = MacroStep::fromJson(value.toObject()))
            macro.steps.push_back(std::move(*step));
    return macro;
}

namespace {

enum class Quote { None, Single, Double };

QString quoted(QString value, MacroQuoting quoting, Quote inside)
{
    switch (quoting) {
    case MacroQuoting::None:
        return value;
    case MacroQuoting::PosixShell:
        if (inside == Quote::Double) {
            QString out;
            for (const QChar c : value) {
                if (c == QLatin1Char('\\') || c == QLatin1Char('"') || c == QLatin1Char('$') || c == QLatin1Char('`'))
                    out += QLatin1Char('\\');
                out += c;
            }
            return out;
        }
        value.replace(QLatin1Char('\''), QLatin1String("'\\''"));
        return inside == Quote::Single ? value : QLatin1Char('\'') + value + QLatin1Char('\'');
    case MacroQuoting::WindowsShell:
        // cmd.exe has no escape for a quote inside quotes; file names cannot hold one anyway.
        value.remove(QLatin1Char('"'));
        value.replace(QLatin1Char('\r'), QLatin1Char(' ')).replace(QLatin1Char('\n'), QLatin1Char(' '));
        return inside == Quote::Double ? value : QLatin1Char('"') + value + QLatin1Char('"');
    case MacroQuoting::Arguments:
        value.replace(QLatin1Char('"'), QLatin1String("\"\"\""));
        return inside == Quote::Double ? value : QLatin1Char('"') + value + QLatin1Char('"');
    }
    return value;
}

} // namespace

QString expandMacroVariables(const QString &text, const QHash<QString, QString> &vars, MacroQuoting quoting)
{
    QString out;
    out.reserve(text.size());
    Quote inside = Quote::None; // the quotes the user wrote around this spot
    for (qsizetype i = 0; i < text.size(); ++i) {
        if (text[i] == QLatin1Char('$') && i + 1 < text.size() && text[i + 1] == QLatin1Char('$')) {
            out += QLatin1Char('$');
            ++i;
            continue;
        }
        if (text[i] == QLatin1Char('$') && i + 1 < text.size() && text[i + 1] == QLatin1Char('(')) {
            const qsizetype close = text.indexOf(QLatin1Char(')'), i + 2);
            if (close > 0) {
                const QString name = text.mid(i + 2, close - i - 2);
                const auto it = vars.constFind(name);
                if (it != vars.constEnd()) {
                    out += quoted(*it, quoting, inside);
                    i = close;
                    continue;
                }
            }
        }
        const QChar c = text[i];
        if (quoting == MacroQuoting::PosixShell) {
            if (c == QLatin1Char('\\') && inside != Quote::Single && i + 1 < text.size()) { // an escaped character
                out += c;
                out += text[++i];
                continue;
            }
            if (c == QLatin1Char('\'') && inside != Quote::Double)
                inside = inside == Quote::Single ? Quote::None : Quote::Single;
            else if (c == QLatin1Char('"') && inside != Quote::Single)
                inside = inside == Quote::Double ? Quote::None : Quote::Double;
        } else if (quoting != MacroQuoting::None && c == QLatin1Char('"')) {
            inside = inside == Quote::Double ? Quote::None : Quote::Double;
        }
        out += c;
    }
    return out;
}

MacroStore::MacroStore(QString folder)
    : m_folder(std::move(folder))
{
}

QString MacroStore::fileNameFor(const QString &path)
{
    QString name = QDir::fromNativeSeparators(cleanPath(path));
    for (QChar &c : name)
        if (!(c.isLetterOrNumber() && c.unicode() < 128) && c != QLatin1Char('.') && c != QLatin1Char('_'))
            c = QLatin1Char('-');
    if (name.size() > 120) // long paths: the end and a hash
        name = name.right(100) + QLatin1Char('-')
             + QString::fromLatin1(QCryptographicHash::hash(path.toUtf8(), QCryptographicHash::Sha1).toHex().left(8));
    return name + QStringLiteral(".json");
}

QString MacroStore::fileFor(const Macro &macro) const
{
    switch (macro.scope) {
    case MacroScope::Global: return m_folder + QStringLiteral("/global.json");
    case MacroScope::File: return m_folder + QStringLiteral("/files/") + fileNameFor(macro.path);
    default: break;
    }
    // A name that another folder already uses (two paths that differ only in signs): add a hash.
    const QString path = cleanPath(macro.path);
    QString file = m_folder + QStringLiteral("/folders/") + fileNameFor(path);
    QString stored;
    if (QFileInfo::exists(file)) {
        readFile(file, &stored);
        if (!stored.isEmpty() && stored != path)
            file.insert(file.size() - 5, QLatin1Char('-') + QString::fromLatin1(QCryptographicHash::hash(path.toUtf8(), QCryptographicHash::Sha1).toHex().left(8)));
    }
    return file;
}

std::vector<Macro> MacroStore::readFile(const QString &file, QString *storedPath) const
{
    std::vector<Macro> macros;
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly))
        return macros;
    const QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
    const QString path = root.value(QStringLiteral("path")).toString();
    if (storedPath)
        *storedPath = path;
    for (const QJsonValue &value : root.value(QStringLiteral("macros")).toArray()) {
        if (auto macro = Macro::fromJson(value.toObject())) {
            if (macro->scope != MacroScope::Global)
                macro->path = path;
            if (macro->scope != MacroScope::Global && path.isEmpty())
                continue;
            macros.push_back(std::move(*macro));
        }
    }
    return macros;
}

bool MacroStore::writeFile(const QString &file, const QString &path, const std::vector<Macro> &macros, QString *error) const
{
    if (macros.empty()) {
        if (QFile::exists(file) && !QFile::remove(file)) {
            if (error)
                *error = QStringLiteral("%1 could not be removed.").arg(QDir::toNativeSeparators(file));
            return false;
        }
        return true;
    }
    QJsonArray array;
    for (const Macro &macro : macros)
        array.append(macro.toJson());
    QJsonObject root{{QStringLiteral("version"), kVersion}, {QStringLiteral("macros"), array}};
    if (!path.isEmpty())
        root.insert(QStringLiteral("path"), path);
    return writeFileReplacing(file, QJsonDocument(root).toJson(), error);
}

std::vector<Macro> MacroStore::all() const
{
    std::vector<Macro> macros = readFile(m_folder + QStringLiteral("/global.json"));
    for (const char *sub : {"/folders", "/files"}) {
        const QDir dir(m_folder + QLatin1String(sub));
        for (const QString &name : dir.entryList({QStringLiteral("*.json")}, QDir::Files, QDir::Name)) {
            std::vector<Macro> part = readFile(dir.filePath(name));
            std::move(part.begin(), part.end(), std::back_inserter(macros));
        }
    }
    return macros;
}

std::vector<Macro> MacroStore::availableFor(const QString &filePath) const
{
    std::vector<Macro> file, folders, global = readFile(m_folder + QStringLiteral("/global.json"));
    const QString path = cleanPath(filePath);
    if (!path.isEmpty()) {
        file = readFile(m_folder + QStringLiteral("/files/") + fileNameFor(path));
        const QDir dir(m_folder + QStringLiteral("/folders"));
        for (const QString &name : dir.entryList({QStringLiteral("*.json")}, QDir::Files)) {
            QString stored;
            std::vector<Macro> part = readFile(dir.filePath(name), &stored);
            if (!folderContains(stored, path))
                continue;
            std::move(part.begin(), part.end(), std::back_inserter(folders));
        }
        // The nearer folder first.
        std::stable_sort(folders.begin(), folders.end(), [](const Macro &a, const Macro &b) { return a.path.size() > b.path.size(); });
    }
    std::vector<Macro> result;
    QStringList names;
    for (std::vector<Macro> *group : {&file, &folders, &global}) {
        for (Macro &macro : *group) {
            if (names.contains(macro.name, Qt::CaseInsensitive))
                continue;
            names << macro.name;
            result.push_back(std::move(macro));
        }
    }
    return result;
}

bool MacroStore::save(const Macro &macro, QString *error, const Macro *previous)
{
    Macro stored = macro;
    stored.path = macro.scope == MacroScope::Global ? QString() : cleanPath(macro.path);
    if (stored.name.trimmed().isEmpty() || (stored.scope != MacroScope::Global && stored.path.isEmpty())) {
        if (error)
            *error = QStringLiteral("A macro needs a name and, unless it is global, a folder or file.");
        return false;
    }
    if (previous && !remove(*previous, error))
        return false;
    const QString file = fileFor(stored);
    std::vector<Macro> macros = readFile(file);
    const auto same = [&](const Macro &m) { return m.name.compare(stored.name, Qt::CaseInsensitive) == 0; };
    macros.erase(std::remove_if(macros.begin(), macros.end(), same), macros.end());
    macros.push_back(stored);
    return writeFile(file, stored.path, macros, error);
}

bool MacroStore::remove(const Macro &macro, QString *error)
{
    Macro key = macro;
    key.path = macro.scope == MacroScope::Global ? QString() : cleanPath(macro.path);
    const QString file = fileFor(key);
    std::vector<Macro> macros = readFile(file);
    const auto size = macros.size();
    macros.erase(std::remove_if(macros.begin(), macros.end(),
                                [&](const Macro &m) { return m.name.compare(key.name, Qt::CaseInsensitive) == 0; }),
                 macros.end());
    if (macros.size() == size)
        return true;
    return writeFile(file, key.path, macros, error);
}

} // namespace wplus
