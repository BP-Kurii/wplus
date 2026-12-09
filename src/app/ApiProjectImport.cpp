#include "ApiProjectImport.h"

#include "core/YamlReader.h"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <QUuid>

#include <algorithm>
#include <functional>

namespace wplus::Api {

namespace {

class ProjectText
{
    Q_DECLARE_TR_FUNCTIONS(wplus::ApiProjectImport)
};

QString newId()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

constexpr int kMaxFiles = 20000;
constexpr qint64 kMaxFileSize = 2 * 1024 * 1024;

// Folders that hold libraries, caches or build output, never the project's own code.
bool skippedFolder(const QString &name)
{
    static const QSet<QString> names{QStringLiteral("vendor"), QStringLiteral("node_modules"), QStringLiteral("var"), QStringLiteral(".git"),
                                     QStringLiteral(".venv"), QStringLiteral("venv"), QStringLiteral("env"), QStringLiteral("__pycache__"),
                                     QStringLiteral("site-packages"), QStringLiteral("build"), QStringLiteral("dist"), QStringLiteral(".idea"),
                                     QStringLiteral(".vscode"), QStringLiteral(".tox"), QStringLiteral("migrations"), QStringLiteral("public")};
    return names.contains(name.toLower());
}

// The project's files with these suffixes (relative paths), without library folders.
QStringList projectFiles(const QString &folder, const QStringList &suffixes)
{
    QStringList files;
    std::function<void(const QString &, int)> walk = [&](const QString &dir, int depth) {
        if (depth > 12 || files.size() >= kMaxFiles)
            return;
        const QFileInfoList entries = QDir(dir).entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
        for (const QFileInfo &info : entries) {
            if (info.isDir()) {
                if (!skippedFolder(info.fileName()) && !info.isSymLink())
                    walk(info.absoluteFilePath(), depth + 1);
            } else if (suffixes.contains(info.suffix().toLower()) && info.size() <= kMaxFileSize) {
                files << info.absoluteFilePath();
            }
        }
    };
    walk(folder, 0);
    return files;
}

QString readText(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > kMaxFileSize)
        return {};
    return QString::fromUtf8(file.readAll());
}

// The text between an opening bracket at `open` and its partner (strings skipped).
qsizetype matching(const QString &text, qsizetype open)
{
    const QChar first = text.at(open);
    const QChar last = first == QLatin1Char('(') ? QLatin1Char(')') : first == QLatin1Char('[') ? QLatin1Char(']') : QLatin1Char('}');
    int depth = 0;
    QChar quote;
    for (qsizetype i = open; i < text.size(); ++i) {
        const QChar c = text.at(i);
        if (!quote.isNull()) {
            if (c == QLatin1Char('\\'))
                ++i;
            else if (c == quote)
                quote = QChar();
            continue;
        }
        if (c == QLatin1Char('\'') || c == QLatin1Char('"')) {
            quote = c;
        } else if (c == QLatin1Char('/') && i + 1 < text.size() && text.at(i + 1) == QLatin1Char('/')) {
            const qsizetype end = text.indexOf(QLatin1Char('\n'), i);
            i = end < 0 ? text.size() : end;
        } else if (c == QLatin1Char('#') && (i + 1 >= text.size() || text.at(i + 1) != QLatin1Char('['))) {
            const qsizetype end = text.indexOf(QLatin1Char('\n'), i);
            i = end < 0 ? text.size() : end;
        } else if (c == QLatin1Char('/') && i + 1 < text.size() && text.at(i + 1) == QLatin1Char('*')) {
            const qsizetype end = text.indexOf(QLatin1String("*/"), i + 2);
            i = end < 0 ? text.size() : end + 1;
        } else if (c == first) {
            ++depth;
        } else if (c == last && --depth == 0) {
            return i;
        }
    }
    return -1;
}

// Arguments of a PHP attribute or call: positional values and name: value pairs.
struct Arguments
{
    QStringList positional;
    QMap<QString, QString> named;
};

QStringList splitTopLevel(const QString &text, QChar separator = QLatin1Char(','))
{
    QStringList parts;
    int depth = 0;
    QChar quote;
    qsizetype start = 0;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar c = text.at(i);
        if (!quote.isNull()) {
            if (c == QLatin1Char('\\'))
                ++i;
            else if (c == quote)
                quote = QChar();
        } else if (c == QLatin1Char('\'') || c == QLatin1Char('"')) {
            quote = c;
        } else if (c == QLatin1Char('(') || c == QLatin1Char('[') || c == QLatin1Char('{')) {
            ++depth;
        } else if (c == QLatin1Char(')') || c == QLatin1Char(']') || c == QLatin1Char('}')) {
            --depth;
        } else if (c == separator && depth == 0) {
            parts << text.mid(start, i - start).trimmed();
            start = i + 1;
        }
    }
    if (!text.mid(start).trimmed().isEmpty())
        parts << text.mid(start).trimmed();
    return parts;
}

Arguments arguments(const QString &inside)
{
    Arguments a;
    static const QRegularExpression named(QStringLiteral("^([A-Za-z_]\\w*)\\s*[:=]\\s*(?!>)(.*)$"), QRegularExpression::DotMatchesEverythingOption);
    for (const QString &part : splitTopLevel(inside)) {
        const QRegularExpressionMatch m = named.match(part);
        if (m.hasMatch() && !part.startsWith(QLatin1Char('\'')) && !part.startsWith(QLatin1Char('"')))
            a.named.insert(m.captured(1), m.captured(2).trimmed());
        else
            a.positional << part;
    }
    return a;
}

QString unquote(QString value)
{
    value = value.trimmed();
    if (value.size() >= 2 && (value.front() == QLatin1Char('\'') || value.front() == QLatin1Char('"')) && value.back() == value.front())
        return value.mid(1, value.size() - 2).replace(QStringLiteral("\\\\"), QStringLiteral("\\"));
    return value;
}

// ['GET', 'POST'], "GET", {"GET","POST"} -> GET, POST
QStringList stringList(QString value)
{
    value = value.trimmed();
    if (value.startsWith(QLatin1Char('[')) || value.startsWith(QLatin1Char('{')))
        value = value.mid(1, value.size() - 2);
    QStringList list;
    for (const QString &part : splitTopLevel(value))
        if (!unquote(part).isEmpty())
            list << unquote(part);
    return list;
}

// ['id' => '\d+'], {"id"="\d+"}, {id: '\d+'} -> id: \d+
QMap<QString, QString> stringMap(QString value)
{
    value = value.trimmed();
    if (value.startsWith(QLatin1Char('[')) || value.startsWith(QLatin1Char('{')))
        value = value.mid(1, value.size() - 2);
    QMap<QString, QString> map;
    for (const QString &part : splitTopLevel(value)) {
        static const QRegularExpression pair(QStringLiteral("^(['\"]?)([\\w.-]+)\\1\\s*(?:=>|=|:)\\s*(.+)$"), QRegularExpression::DotMatchesEverythingOption);
        const QRegularExpressionMatch m = pair.match(part);
        if (m.hasMatch())
            map.insert(m.captured(2), unquote(m.captured(3)));
    }
    return map;
}

ApiParameter::Type typeOf(const QString &phpOrPythonType)
{
    const QString t = phpOrPythonType.toLower().remove(QLatin1Char('?')).trimmed();
    if (t == QLatin1String("int") || t == QLatin1String("integer"))
        return ApiParameter::Type::Integer;
    if (t == QLatin1String("float") || t == QLatin1String("double") || t == QLatin1String("decimal") || t == QLatin1String("number"))
        return ApiParameter::Type::Number;
    if (t == QLatin1String("bool") || t == QLatin1String("boolean"))
        return ApiParameter::Type::Boolean;
    return ApiParameter::Type::Text;
}

// Each parameter once: the first one (from the path, with its type and pattern) wins.
std::vector<ApiParameter> unique(const std::vector<ApiParameter> &parameters)
{
    std::vector<ApiParameter> result;
    QSet<QString> seen;
    for (const ApiParameter &p : parameters)
        if (!seen.contains(p.name)) {
            seen.insert(p.name);
            result.push_back(p);
        }
    return result;
}

// ---------------------------------------------------------------- what a handler reads

// A request as the code shows it: parameters, headers, a body.
struct Found
{
    std::vector<ApiParameter> query; // also form fields (form = true)
    QSet<QString> queryNames;
    std::vector<std::pair<QString, QString>> headers; // name, parameter
    QStringList formFields;
    QStringList files;
    QJsonObject jsonBody;   // keys read from a decoded body
    QString bodyClass;      // a class the body is turned into (fully qualified when known)
    QString bodyClassFile;  // where the class name was written (for its imports)
    bool rawBody = false;   // the body is read (getContent, get_json ...)
    bool page = false;      // renders a template: a page, not an API
    QStringList summary;

    void addQuery(const QString &name, ApiParameter::Type type, bool required, const QString &defaultValue, const QString &description = {})
    {
        if (name.isEmpty() || queryNames.contains(name))
            return;
        queryNames.insert(name);
        query.push_back({name, type, required, {}, defaultValue, description});
    }
    void addHeader(const QString &name)
    {
        static const QSet<QString> common{QStringLiteral("content-type"), QStringLiteral("accept"), QStringLiteral("user-agent"),
                                          QStringLiteral("host"), QStringLiteral("content-length"), QStringLiteral("x-requested-with"),
                                          QStringLiteral("referer"), QStringLiteral("origin")};
        if (name.isEmpty() || common.contains(name.toLower()))
            return;
        for (const auto &h : headers)
            if (h.first.compare(name, Qt::CaseInsensitive) == 0)
                return;
        QString parameter = name;
        parameter.remove(QLatin1Char('-'));
        headers.emplace_back(name, parameter);
    }
    void addJsonPath(const QStringList &path)
    {
        if (path.isEmpty())
            return;
        std::function<void(QJsonObject &, int)> put = [&](QJsonObject &object, int i) {
            if (i + 1 == path.size()) {
                if (!object.contains(path[i]))
                    object.insert(path[i], QString());
                return;
            }
            QJsonObject inner = object.value(path[i]).toObject();
            put(inner, i + 1);
            object.insert(path[i], inner);
        };
        put(jsonBody, 0);
    }
};

// ---------------------------------------------------------------- Symfony

class Symfony
{
public:
    explicit Symfony(const QString &folder)
        : m_folder(folder)
    {
    }

    ApiImportResult run()
    {
        ApiImportResult result;
        result.kind = QStringLiteral("Symfony");
        readAutoload();
        for (const QString &file : projectFiles(m_folder, {QStringLiteral("php")}))
            indexFile(file);
        readRouteFiles();
        readAttributeRoutes();
        if (m_routes.empty()) {
            result.error = ProjectText::tr("No routes were found (attributes, annotations, config/routes.yaml or config/routes.php).");
            return result;
        }
        ApiNode root = ApiNode::makeGroup(QFileInfo(m_folder).fileName() + QStringLiteral(" (Symfony)"));
        root.variables.push_back({QStringLiteral("baseUrl"), baseUrl(), false, {}});
        QMap<QString, std::vector<ApiNode>> groups;
        std::vector<ApiNode> pages;
        std::sort(m_routes.begin(), m_routes.end(), [](const Route &a, const Route &b) { return a.path < b.path; });
        for (Route &route : m_routes) {
            Found found = analyzeRoute(route);
            ApiDefinition d = definition(route, found, result.warnings);
            ApiNode node = ApiNode::request(d);
            if (found.page)
                pages.push_back(node);
            else
                groups[route.group.isEmpty() ? ProjectText::tr("Other routes") : route.group].push_back(node);
        }
        for (auto it = groups.begin(); it != groups.end(); ++it)
            root.children.push_back(ApiNode::makeGroup(it.key(), it.value()));
        if (!pages.empty())
            root.children.push_back(ApiNode::makeGroup(ProjectText::tr("HTML pages"), pages));
        if (!m_foundBaseUrl)
            result.warnings << ProjectText::tr("No URL of the application was found (DEFAULT_URI or APP_URL in .env); check {{baseUrl}} of the group.");
        result.nodes.push_back(root);
        return result;
    }

private:
    struct Route
    {
        QString name;
        QString path;
        QStringList methods;
        QString controller; // fully qualified class
        QString action;     // method name
        QMap<QString, QString> requirements;
        QMap<QString, QString> defaults;
        QString group;      // the controller's short name or an OpenAPI tag
        QString summary;
    };

    struct PhpFile
    {
        QString path;
        QString text;
        QString ns;
        QMap<QString, QString> uses; // short name -> fully qualified
    };

    // composer.json: "autoload": {"psr-4": {"App\\": "src/"}}
    void readAutoload()
    {
        const QJsonObject composer = QJsonDocument::fromJson(readText(m_folder + QStringLiteral("/composer.json")).toUtf8()).object();
        const QJsonObject psr4 = composer.value(QStringLiteral("autoload")).toObject().value(QStringLiteral("psr-4")).toObject();
        for (auto it = psr4.begin(); it != psr4.end(); ++it) {
            const QString dir = it.value().isArray() ? it.value().toArray().first().toString() : it.value().toString();
            m_psr4.emplace_back(it.key(), QDir(m_folder).filePath(dir));
        }
        if (m_psr4.empty())
            m_psr4.emplace_back(QStringLiteral("App\\"), QDir(m_folder).filePath(QStringLiteral("src")));
    }

    void indexFile(const QString &path)
    {
        PhpFile file;
        file.path = path;
        file.text = readText(path);
        static const QRegularExpression ns(QStringLiteral("^\\s*namespace\\s+([\\w\\\\]+)\\s*;"), QRegularExpression::MultilineOption);
        static const QRegularExpression use(QStringLiteral("^\\s*use\\s+([\\w\\\\]+)(?:\\s+as\\s+(\\w+))?\\s*;"), QRegularExpression::MultilineOption);
        static const QRegularExpression cls(QStringLiteral("^\\s*(?:final\\s+|abstract\\s+|readonly\\s+)*(?:class|enum|interface|trait)\\s+(\\w+)"),
                                            QRegularExpression::MultilineOption);
        static const QRegularExpression fn(QStringLiteral("function\\s+(\\w+)\\s*\\("));
        file.ns = ns.match(file.text).captured(1);
        for (QRegularExpressionMatchIterator it = use.globalMatch(file.text); it.hasNext();) {
            const QRegularExpressionMatch m = it.next();
            const QString full = m.captured(1);
            file.uses.insert(m.captured(2).isEmpty() ? full.section(QLatin1Char('\\'), -1) : m.captured(2), full);
        }
        const int index = int(m_files.size());
        for (QRegularExpressionMatchIterator it = cls.globalMatch(file.text); it.hasNext();)
            m_classes.insert((file.ns.isEmpty() ? QString() : file.ns + QLatin1Char('\\')) + it.next().captured(1), index);
        for (QRegularExpressionMatchIterator it = fn.globalMatch(file.text); it.hasNext();)
            m_functions.insert(it.next().captured(1), index);
        m_files.push_back(std::move(file));
    }

    // A class name as written in a file, made fully qualified.
    QString qualify(const QString &name, const PhpFile &file) const
    {
        QString n = name.trimmed();
        n.remove(QLatin1String("::class"));
        if (n.startsWith(QLatin1Char('\\')))
            return n.mid(1);
        const QString first = n.section(QLatin1Char('\\'), 0, 0);
        if (file.uses.contains(first))
            return file.uses.value(first) + n.mid(first.size());
        return file.ns.isEmpty() ? n : file.ns + QLatin1Char('\\') + n;
    }

    const PhpFile *classFile(const QString &fqcn) const
    {
        const auto it = m_classes.constFind(fqcn);
        if (it != m_classes.cend())
            return &m_files[size_t(*it)];
        // By the short name when the namespace is not as expected.
        const QString shortName = fqcn.section(QLatin1Char('\\'), -1);
        for (auto c = m_classes.cbegin(); c != m_classes.cend(); ++c)
            if (c.key().section(QLatin1Char('\\'), -1) == shortName)
                return &m_files[size_t(*c)];
        return nullptr;
    }

    // ------------------------------------------------ routes from config/routes.*

    void readRouteFiles()
    {
        const QDir config(m_folder + QStringLiteral("/config"));
        QStringList yamlFiles{config.filePath(QStringLiteral("routes.yaml")), config.filePath(QStringLiteral("routes.yml"))};
        QStringList phpFiles{config.filePath(QStringLiteral("routes.php"))};
        for (const QString &name : QDir(config.filePath(QStringLiteral("routes"))).entryList(QDir::Files)) {
            const QString path = config.filePath(QStringLiteral("routes/") + name);
            if (name.endsWith(QLatin1String(".yaml")) || name.endsWith(QLatin1String(".yml")))
                yamlFiles << path;
            else if (name.endsWith(QLatin1String(".php")))
                phpFiles << path;
        }
        for (const QString &path : yamlFiles)
            readYamlRoutes(path);
        for (const QString &path : phpFiles)
            readPhpRoutes(path);
    }

    void readYamlRoutes(const QString &path)
    {
        if (!QFileInfo::exists(path))
            return;
        QString error;
        const QJsonObject routes = readYaml(readText(path).toUtf8(), &error).toObject();
        for (auto it = routes.begin(); it != routes.end(); ++it) {
            const QJsonObject r = it.value().toObject();
            if (r.contains(QStringLiteral("resource"))) { // attribute routes of a folder, with a prefix
                const QString prefix = r.value(QStringLiteral("prefix")).toString();
                if (!prefix.isEmpty())
                    m_prefixes.emplace_back(QDir::cleanPath(QFileInfo(path).absolutePath() + QLatin1Char('/') + r.value(QStringLiteral("resource")).toString()),
                                            prefix);
                continue;
            }
            if (!r.contains(QStringLiteral("path")))
                continue;
            Route route;
            route.name = it.key();
            route.path = r.value(QStringLiteral("path")).toString();
            route.methods = r.value(QStringLiteral("methods")).toVariant().toStringList();
            if (route.methods.isEmpty() && r.value(QStringLiteral("methods")).isString())
                route.methods = r.value(QStringLiteral("methods")).toString().split(QLatin1Char('|'));
            setController(route, r.value(QStringLiteral("controller")).toString(r.value(QStringLiteral("defaults")).toObject().value(QStringLiteral("_controller")).toString()));
            const QJsonObject req = r.value(QStringLiteral("requirements")).toObject();
            for (auto q = req.begin(); q != req.end(); ++q)
                route.requirements.insert(q.key(), q.value().toVariant().toString());
            const QJsonObject defaults = r.value(QStringLiteral("defaults")).toObject();
            for (auto q = defaults.begin(); q != defaults.end(); ++q)
                if (!q.key().startsWith(QLatin1Char('_')))
                    route.defaults.insert(q.key(), q.value().toVariant().toString());
            m_routes.push_back(route);
        }
    }

    // $routes->add('name', '/path')->controller('App\Controller\X::y')->methods(['GET']) ...
    void readPhpRoutes(const QString &path)
    {
        const QString text = readText(path);
        if (text.isEmpty())
            return;
        static const QRegularExpression add(QStringLiteral("->add\\(\\s*(['\"])([^'\"]+)\\1\\s*,\\s*(['\"])([^'\"]+)\\3\\s*\\)"));
        static const QRegularExpression import(QStringLiteral("->import\\(\\s*(['\"])([^'\"]+)\\1[^;]*?->prefix\\(\\s*(['\"])([^'\"]+)\\3"));
        static const QRegularExpression call(QStringLiteral("->(controller|methods|requirements|defaults)\\("));
        for (QRegularExpressionMatchIterator it = import.globalMatch(text); it.hasNext();) {
            const QRegularExpressionMatch m = it.next();
            m_prefixes.emplace_back(QDir::cleanPath(QFileInfo(path).absolutePath() + QLatin1Char('/') + m.captured(2)), m.captured(4));
        }
        for (QRegularExpressionMatchIterator it = add.globalMatch(text); it.hasNext();) {
            const QRegularExpressionMatch m = it.next();
            Route route;
            route.name = m.captured(2);
            route.path = m.captured(4);
            const qsizetype end = text.indexOf(QLatin1Char(';'), m.capturedEnd());
            const QString chain = text.mid(m.capturedEnd(), (end < 0 ? text.size() : end) - m.capturedEnd());
            for (QRegularExpressionMatchIterator c = call.globalMatch(chain); c.hasNext();) {
                const QRegularExpressionMatch cm = c.next();
                const qsizetype close = matching(chain, cm.capturedEnd() - 1);
                if (close < 0)
                    break;
                const QString inside = chain.mid(cm.capturedEnd(), close - cm.capturedEnd());
                const QString kind = cm.captured(1);
                if (kind == QLatin1String("controller")) {
                    // 'X::y' or [X::class, 'y']
                    if (inside.trimmed().startsWith(QLatin1Char('['))) {
                        const QStringList parts = stringList(inside);
                        QString cls = inside.section(QLatin1Char('['), 1).section(QLatin1Char(','), 0, 0).trimmed();
                        cls.remove(QLatin1String("::class"));
                        setController(route, cls + QStringLiteral("::") + parts.value(1));
                    } else {
                        setController(route, unquote(inside));
                    }
                } else if (kind == QLatin1String("methods")) {
                    route.methods = stringList(inside);
                } else if (kind == QLatin1String("requirements")) {
                    route.requirements = stringMap(inside);
                } else {
                    route.defaults = stringMap(inside);
                }
            }
            m_routes.push_back(route);
        }
    }

    void setController(Route &route, const QString &controller)
    {
        QString c = controller.trimmed();
        if (c.startsWith(QLatin1Char('\\')))
            c.remove(0, 1);
        route.controller = c.section(QStringLiteral("::"), 0, 0);
        route.action = c.contains(QStringLiteral("::")) ? c.section(QStringLiteral("::"), 1) : QStringLiteral("__invoke");
        route.group = route.controller.section(QLatin1Char('\\'), -1);
        if (route.group.endsWith(QLatin1String("Controller")) && route.group.size() > 10)
            route.group.chop(10);
    }

    // ------------------------------------------------ routes from attributes and annotations

    void readAttributeRoutes()
    {
        static const QRegularExpression classDecl(QStringLiteral("^\\s*(?:final\\s+|abstract\\s+|readonly\\s+)*class\\s+(\\w+)"), QRegularExpression::MultilineOption);
        static const QRegularExpression method(QStringLiteral("\\bfunction\\s+(\\w+)\\s*\\("));
        for (const PhpFile &file : m_files) {
            if (!file.text.contains(QLatin1String("Route")))
                continue;
            const QRegularExpressionMatch cls = classDecl.match(file.text);
            if (!cls.hasMatch())
                continue;
            const QString fqcn = (file.ns.isEmpty() ? QString() : file.ns + QLatin1Char('\\')) + cls.captured(1);
            // The class's own route: a prefix for its methods.
            const std::vector<Route> classRoutes = routesIn(attributesBefore(file.text, file.text.lastIndexOf(QLatin1String("class"), cls.capturedStart(1))), file);
            const QString prefix = classRoutes.empty() ? QString() : classRoutes.front().path;
            const QString namePrefix = classRoutes.empty() ? QString() : classRoutes.front().name;
            QString folderPrefix;
            for (const auto &[dir, p] : m_prefixes)
                if (file.path.startsWith(dir))
                    folderPrefix = p;
            for (QRegularExpressionMatchIterator it = method.globalMatch(file.text, cls.capturedEnd()); it.hasNext();) {
                const QRegularExpressionMatch m = it.next();
                const QString head = attributesBefore(file.text, m.capturedStart());
                for (Route route : routesIn(head, file)) {
                    route.path = joinPath(folderPrefix, joinPath(prefix, route.path));
                    route.name = namePrefix + route.name;
                    if (route.name.isEmpty())
                        route.name = route.path;
                    setController(route, fqcn + QStringLiteral("::") + m.captured(1));
                    for (const Route &existing : m_routes)
                        if (existing.path == route.path && existing.methods == route.methods)
                            goto skip;
                    m_routes.push_back(route);
                skip:;
                }
            }
        }
    }

    static QString joinPath(const QString &a, const QString &b)
    {
        if (a.isEmpty())
            return b;
        if (b.isEmpty())
            return a;
        return (a.endsWith(QLatin1Char('/')) ? a.chopped(1) : a) + (b.startsWith(QLatin1Char('/')) ? b : QLatin1Char('/') + b);
    }

    // The attributes (#[...]) and doc comments right before a declaration at `at` (the
    // "function"/"class" keyword), read backwards over modifiers.
    static QString attributesBefore(const QString &text, qsizetype at)
    {
        static const QStringList modifiers{QStringLiteral("public"), QStringLiteral("protected"), QStringLiteral("private"),
                                           QStringLiteral("static"), QStringLiteral("final"), QStringLiteral("abstract"),
                                           QStringLiteral("readonly")};
        qsizetype i = std::clamp<qsizetype>(at, 0, text.size());
        const auto skipSpace = [&] {
            while (i > 0 && text.at(i - 1).isSpace())
                --i;
        };
        for (;;) {
            skipSpace();
            qsizetype j = i;
            while (j > 0 && text.at(j - 1).isLetter())
                --j;
            if (j < i && modifiers.contains(text.mid(j, i - j))) {
                i = j;
                continue;
            }
            if (i > 0 && text.at(i - 1) == QLatin1Char(']')) { // an attribute: back to its #[
                int depth = 0;
                QChar quote;
                qsizetype k = i - 1;
                for (; k >= 0; --k) {
                    const QChar c = text.at(k);
                    if (!quote.isNull()) {
                        if (c == quote && (k == 0 || text.at(k - 1) != QLatin1Char('\\')))
                            quote = QChar();
                        continue;
                    }
                    if (c == QLatin1Char('\'') || c == QLatin1Char('"'))
                        quote = c;
                    else if (c == QLatin1Char(']'))
                        ++depth;
                    else if (c == QLatin1Char('[') && --depth == 0)
                        break;
                }
                if (k > 0 && text.at(k - 1) == QLatin1Char('#')) {
                    i = k - 1;
                    continue;
                }
                break;
            }
            if (i >= 2 && text.mid(i - 2, 2) == QLatin1String("*/")) { // a doc comment
                const qsizetype start = text.lastIndexOf(QLatin1String("/*"), i - 2);
                if (start < 0)
                    break;
                i = start;
                continue;
            }
            break;
        }
        return text.mid(i, std::max<qsizetype>(0, at - i));
    }

    std::vector<Route> routesIn(const QString &head, const PhpFile &file)
    {
        Q_UNUSED(file);
        std::vector<Route> routes;
        // #[Route('/path', name: 'x', methods: ['GET'])] (also Route\Route and with path:)
        static const QRegularExpression attribute(QStringLiteral("#\\[\\s*(?:\\\\?[\\w\\\\]*\\\\)?Route\\s*\\("));
        for (QRegularExpressionMatchIterator it = attribute.globalMatch(head); it.hasNext();) {
            const QRegularExpressionMatch m = it.next();
            const qsizetype close = matching(head, m.capturedEnd() - 1);
            if (close < 0)
                continue;
            routes.push_back(routeFrom(arguments(head.mid(m.capturedEnd(), close - m.capturedEnd()))));
        }
        // @Route("/path", name="x", methods={"GET"}) in a doc comment
        static const QRegularExpression annotation(QStringLiteral("@Route\\s*\\("));
        for (QRegularExpressionMatchIterator it = annotation.globalMatch(head); it.hasNext();) {
            const QRegularExpressionMatch m = it.next();
            const qsizetype close = matching(head, m.capturedEnd() - 1);
            if (close < 0)
                continue;
            QString inside = head.mid(m.capturedEnd(), close - m.capturedEnd());
            inside.replace(QRegularExpression(QStringLiteral("\\n\\s*\\*")), QStringLiteral(" "));
            routes.push_back(routeFrom(arguments(inside)));
        }
        return routes;
    }

    static Route routeFrom(const Arguments &a)
    {
        Route route;
        route.path = unquote(a.named.value(QStringLiteral("path"), a.positional.value(0)));
        route.name = unquote(a.named.value(QStringLiteral("name")));
        route.methods = stringList(a.named.value(QStringLiteral("methods")));
        route.requirements = stringMap(a.named.value(QStringLiteral("requirements")));
        route.defaults = stringMap(a.named.value(QStringLiteral("defaults")));
        return route;
    }

    // Nelmio / swagger-php: #[OA\Tag(name: 'x')], #[OA\Get(summary: '...')], #[OA\Parameter(...)], #[OA\RequestBody(...)]
    void readOpenApiAttributes(const QString &head, const PhpFile &file, Route &route)
    {
        static const QRegularExpression oa(QStringLiteral("(?:#\\[|@)\\s*OA\\\\(\\w+)\\s*\\("));
        for (QRegularExpressionMatchIterator it = oa.globalMatch(head); it.hasNext();) {
            const QRegularExpressionMatch m = it.next();
            const qsizetype close = matching(head, m.capturedEnd() - 1);
            if (close < 0)
                continue;
            const QString inside = head.mid(m.capturedEnd(), close - m.capturedEnd());
            const Arguments a = arguments(inside);
            const QString kind = m.captured(1);
            if (kind == QLatin1String("Tag")) {
                const QString tag = unquote(a.named.value(QStringLiteral("name"), a.positional.value(0)));
                if (!tag.isEmpty())
                    route.group = tag;
            } else if (QStringList{QStringLiteral("Get"), QStringLiteral("Post"), QStringLiteral("Put"), QStringLiteral("Patch"),
                                   QStringLiteral("Delete")}.contains(kind)) {
                route.summary = unquote(a.named.value(QStringLiteral("summary")));
                if (route.methods.isEmpty())
                    route.methods << kind.toUpper();
            } else if (kind == QLatin1String("Parameter") || kind == QLatin1String("QueryParameter") || kind == QLatin1String("HeaderParameter")) {
                OpenApiParameter p;
                p.name = unquote(a.named.value(QStringLiteral("name")));
                p.in = kind == QLatin1String("QueryParameter") ? QStringLiteral("query")
                       : kind == QLatin1String("HeaderParameter") ? QStringLiteral("header") : unquote(a.named.value(QStringLiteral("in")));
                p.required = a.named.value(QStringLiteral("required")).trimmed() == QLatin1String("true");
                p.description = unquote(a.named.value(QStringLiteral("description")));
                static const QRegularExpression type(QStringLiteral("type\\s*:\\s*['\"](\\w+)['\"]"));
                p.type = typeOf(type.match(a.named.value(QStringLiteral("schema"))).captured(1));
                m_openApiParameters[route.controller + QStringLiteral("::") + route.action].push_back(p);
            } else if (kind == QLatin1String("RequestBody")) {
                static const QRegularExpression model(QStringLiteral("Model\\s*\\(\\s*type\\s*:\\s*([\\\\\\w]+)::class"));
                const QRegularExpressionMatch mm = model.match(inside);
                if (mm.hasMatch())
                    m_openApiBodies[route.controller + QStringLiteral("::") + route.action] = qualify(mm.captured(1), file);
            }
        }
    }

    // ------------------------------------------------ controllers

    struct Function
    {
        const PhpFile *file = nullptr;
        QString parameters; // inside the brackets
        QString body;
        qsizetype start = -1; // the "function" keyword
    };

    Function findFunction(const PhpFile &file, const QString &name, qsizetype from = 0) const
    {
        const QRegularExpression fn(QStringLiteral("\\bfunction\\s+%1\\s*\\(").arg(QRegularExpression::escape(name)));
        const QRegularExpressionMatch m = fn.match(file.text, from);
        if (!m.hasMatch())
            return {};
        const qsizetype close = matching(file.text, m.capturedEnd() - 1);
        const qsizetype open = close < 0 ? -1 : file.text.indexOf(QLatin1Char('{'), close);
        const qsizetype semicolon = close < 0 ? -1 : file.text.indexOf(QLatin1Char(';'), close);
        if (open < 0 || (semicolon >= 0 && semicolon < open)) // abstract or interface
            return {&file, close < 0 ? QString() : file.text.mid(m.capturedEnd(), close - m.capturedEnd()), {}, m.capturedStart()};
        const qsizetype end = matching(file.text, open);
        return {&file, file.text.mid(m.capturedEnd(), close - m.capturedEnd()), file.text.mid(open, (end < 0 ? file.text.size() : end) - open),
                m.capturedStart()};
    }

    Found analyzeRoute(Route &route)
    {
        Found found;
        const PhpFile *file = classFile(route.controller);
        if (!file)
            return found;
        const Function fn = findFunction(*file, route.action);
        if (fn.start >= 0) // OpenAPI attributes of the action (also for routes from config files)
            readOpenApiAttributes(attributesBefore(file->text, fn.start), *file, route);
        // Parameters of the action: path values, mapped query values and payloads.
        static const QRegularExpression param(QStringLiteral("((?:#\\[[^\\]]*\\]\\s*)*)(?:readonly\\s+)?(\\??[\\\\\\w|]+)?\\s*&?\\$(\\w+)\\s*(?:=\\s*(.+))?$"),
                                              QRegularExpression::DotMatchesEverythingOption);
        QSet<QString> requestVars;
        for (const QString &part : splitTopLevel(fn.parameters)) {
            const QRegularExpressionMatch m = param.match(part.trimmed());
            if (!m.hasMatch())
                continue;
            const QString attrs = m.captured(1);
            const QString type = m.captured(2);
            const QString name = m.captured(3);
            const QString def = unquote(m.captured(4));
            if (type.endsWith(QLatin1String("Request")) && !attrs.contains(QLatin1String("Map")))
                requestVars.insert(name);
            if (attrs.contains(QLatin1String("MapQueryParameter")))
                found.addQuery(name, typeOf(type), m.captured(4).isEmpty() && !type.startsWith(QLatin1Char('?')), def);
            else if (attrs.contains(QLatin1String("MapRequestPayload"))) {
                found.bodyClass = qualify(type, *file);
                found.rawBody = true;
            } else if (attrs.contains(QLatin1String("MapQueryString")))
                for (const auto &[field, fieldType] : classFields(qualify(type, *file)))
                    found.addQuery(field, typeOf(fieldType), false, {});
            else
                m_signatureTypes.insert(name, type);
        }
        if (const auto body = m_openApiBodies.constFind(route.controller + QStringLiteral("::") + route.action); body != m_openApiBodies.cend())
            found.bodyClass = *body;
        analyzeBody(fn, requestVars, found, 0);
        return found;
    }

    // What a function body reads from the request; calls that pass the request on are followed.
    void analyzeBody(const Function &fn, QSet<QString> requestVars, Found &found, int depth)
    {
        if (!fn.file || fn.body.isEmpty() || depth > 2)
            return;
        const QString &body = fn.body;
        static const QRegularExpression current(QStringLiteral("\\$(\\w+)\\s*=\\s*\\$[\\w>-]*?getCurrentRequest\\(\\)"));
        for (QRegularExpressionMatchIterator it = current.globalMatch(body); it.hasNext();)
            requestVars.insert(it.next().captured(1));
        // Parameters typed Request in followed functions.
        static const QRegularExpression typedRequest(QStringLiteral("Request\\s+\\$(\\w+)"));
        for (QRegularExpressionMatchIterator it = typedRequest.globalMatch(fn.parameters); it.hasNext();)
            requestVars.insert(it.next().captured(1));
        if (body.contains(QLatin1String("->render(")) || body.contains(QLatin1String("renderView(")) || body.contains(QLatin1String("->renderForm(")))
            found.page = true;
        QSet<QString> contentVars; // hold the raw body
        QSet<QString> dataVars;    // hold the decoded body
        for (const QString &r : std::as_const(requestVars)) {
            const QString v = QRegularExpression::escape(r);
            const auto each = [&](const QString &pattern, const std::function<void(const QRegularExpressionMatch &)> &f) {
                const QRegularExpression re(pattern);
                for (QRegularExpressionMatchIterator it = re.globalMatch(body); it.hasNext();)
                    f(it.next());
            };
            each(QStringLiteral("\\$%1->query->(get|getInt|getBoolean|getAlpha|getAlnum|getDigits|getString|has|all)\\(\\s*['\"]([^'\"]+)['\"]\\s*(?:,\\s*([^)]+))?\\)").arg(v),
                 [&](const QRegularExpressionMatch &m) {
                     const QString getter = m.captured(1);
                     const ApiParameter::Type type = getter == QLatin1String("getInt") || getter == QLatin1String("getDigits") ? ApiParameter::Type::Integer
                                                     : getter == QLatin1String("getBoolean") ? ApiParameter::Type::Boolean
                                                                                             : ApiParameter::Type::Text;
                     found.addQuery(m.captured(2), type, m.captured(3).isEmpty() && getter != QLatin1String("has"), unquote(m.captured(3)));
                 });
            each(QStringLiteral("\\$%1->get\\(\\s*['\"]([^'\"]+)['\"]\\s*(?:,\\s*([^)]+))?\\)").arg(v), [&](const QRegularExpressionMatch &m) {
                found.addQuery(m.captured(1), ApiParameter::Type::Text, m.captured(2).isEmpty(), unquote(m.captured(2)));
            });
            each(QStringLiteral("\\$%1->request->(?:get|getInt|getBoolean|getString|has)\\(\\s*['\"]([^'\"]+)['\"]").arg(v), [&](const QRegularExpressionMatch &m) {
                if (!found.formFields.contains(m.captured(1)))
                    found.formFields << m.captured(1);
            });
            each(QStringLiteral("\\$%1->headers->(?:get|has)\\(\\s*['\"]([^'\"]+)['\"]").arg(v),
                 [&](const QRegularExpressionMatch &m) { found.addHeader(m.captured(1)); });
            each(QStringLiteral("\\$%1->files->get\\(\\s*['\"]([^'\"]+)['\"]").arg(v), [&](const QRegularExpressionMatch &m) {
                if (!found.files.contains(m.captured(1)))
                    found.files << m.captured(1);
            });
            each(QStringLiteral("\\$%1->getPayload\\(\\)->(?:get|getInt|getBoolean|getString|has|all)\\(\\s*['\"]([^'\"]+)['\"]").arg(v),
                 [&](const QRegularExpressionMatch &m) {
                     found.rawBody = true;
                     found.addJsonPath({m.captured(1)});
                 });
            each(QStringLiteral("\\$(\\w+)\\s*=\\s*\\$%1->(?:toArray|getPayload)\\(\\)").arg(v), [&](const QRegularExpressionMatch &m) {
                dataVars.insert(m.captured(1));
                found.rawBody = true;
            });
            each(QStringLiteral("\\$(\\w+)\\s*=\\s*(?:\\(string\\)\\s*)?\\$%1->getContent\\(\\)").arg(v), [&](const QRegularExpressionMatch &m) {
                contentVars.insert(m.captured(1));
                found.rawBody = true;
            });
            if (body.contains(QStringLiteral("$%1->getContent()").arg(r)))
                found.rawBody = true;
        }
        for (const QString &c : std::as_const(contentVars)) {
            const QRegularExpression decode(QStringLiteral("\\$(\\w+)\\s*=\\s*json_decode\\(\\s*\\$%1\\b").arg(QRegularExpression::escape(c)));
            for (QRegularExpressionMatchIterator it = decode.globalMatch(body); it.hasNext();)
                dataVars.insert(it.next().captured(1));
        }
        static const QRegularExpression decodeDirect(QStringLiteral("\\$(\\w+)\\s*=\\s*json_decode\\(\\s*\\$\\w+->getContent\\(\\)"));
        for (QRegularExpressionMatchIterator it = decodeDirect.globalMatch(body); it.hasNext();) {
            dataVars.insert(it.next().captured(1));
            found.rawBody = true;
        }
        // $data['a']['b'], $data->a->b
        for (const QString &d : std::as_const(dataVars)) {
            const QRegularExpression keys(QStringLiteral("\\$%1((?:\\[\\s*['\"][^'\"]+['\"]\\s*\\]|->\\w+)+)").arg(QRegularExpression::escape(d)));
            static const QRegularExpression part(QStringLiteral("\\[\\s*['\"]([^'\"]+)['\"]\\s*\\]|->(\\w+)"));
            for (QRegularExpressionMatchIterator it = keys.globalMatch(body); it.hasNext();) {
                QStringList path;
                const QString chain = it.next().captured(1);
                for (QRegularExpressionMatchIterator p = part.globalMatch(chain); p.hasNext();) {
                    const QRegularExpressionMatch pm = p.next();
                    path << (pm.captured(1).isEmpty() ? pm.captured(2) : pm.captured(1));
                }
                found.addJsonPath(path);
            }
        }
        // deserialize($content, X::class, 'json')
        static const QRegularExpression deserialize(QStringLiteral("->deserialize\\(\\s*([^,]+),\\s*([\\\\\\w]+)::class"));
        for (QRegularExpressionMatchIterator it = deserialize.globalMatch(body); it.hasNext();) {
            const QRegularExpressionMatch m = it.next();
            const QString source = m.captured(1);
            bool fromRequest = source.contains(QLatin1String("getContent()"));
            for (const QString &c : std::as_const(contentVars))
                fromRequest = fromRequest || source.contains(QLatin1Char('$') + c);
            if (fromRequest || found.rawBody) {
                found.bodyClass = qualify(m.captured(2), *fn.file);
                found.rawBody = true;
            }
        }
        // Calls that pass the request (or the body) on: ->name($request ...) and name($request ...)
        static const QRegularExpression call(QStringLiteral("(?:->|::|\\b)(\\w+)\\(([^()]*)\\)"));
        QSet<QString> passed = requestVars;
        passed.unite(contentVars);
        for (QRegularExpressionMatchIterator it = call.globalMatch(body); it.hasNext();) {
            const QRegularExpressionMatch m = it.next();
            const QStringList args = splitTopLevel(m.captured(2));
            int position = -1;
            for (int i = 0; i < args.size(); ++i)
                for (const QString &p : std::as_const(passed))
                    if (args[i].trimmed() == QLatin1Char('$') + p)
                        position = i;
            if (position < 0)
                continue;
            for (auto f = m_functions.constFind(m.captured(1)); f != m_functions.cend() && f.key() == m.captured(1); ++f) {
                const PhpFile &target = m_files[size_t(*f)];
                Function callee = findFunction(target, m.captured(1));
                if (callee.body.isEmpty() || callee.body == fn.body)
                    continue;
                // The callee's parameter at that position is the request.
                QSet<QString> calleeVars;
                const QStringList params = splitTopLevel(callee.parameters);
                static const QRegularExpression name(QStringLiteral("\\$(\\w+)"));
                if (position < params.size())
                    calleeVars.insert(name.match(params[position]).captured(1));
                analyzeBody(callee, calleeVars, found, depth + 1);
            }
        }
    }

    // ------------------------------------------------ classes as JSON

    // The serialized properties of a class: name -> type (as written).
    std::vector<std::pair<QString, QString>> classFields(const QString &fqcn) const
    {
        std::vector<std::pair<QString, QString>> fields;
        const PhpFile *file = classFile(fqcn);
        if (!file)
            return fields;
        const QString shortName = fqcn.section(QLatin1Char('\\'), -1);
        const QRegularExpression decl(QStringLiteral("\\b(?:class|enum)\\s+%1\\b[^{]*\\{").arg(QRegularExpression::escape(shortName)));
        const QRegularExpressionMatch dm = decl.match(file->text);
        if (!dm.hasMatch())
            return fields;
        const qsizetype end = matching(file->text, dm.capturedEnd() - 1);
        const QString body = file->text.mid(dm.capturedEnd(), (end < 0 ? file->text.size() : end) - dm.capturedEnd());
        // Properties (not static), with the doc comment and attributes before them.
        static const QRegularExpression property(QStringLiteral("((?:/\\*\\*(?:[^*]|\\*(?!/))*\\*/\\s*)?(?:#\\[[^\\]]*\\]\\s*)*)(?:public|protected|private)\\s+(?!function\\b|const\\b|static\\b)(?:readonly\\s+)?(\\??[\\\\\\w|]+\\s+)?\\$(\\w+)"));
        static const QRegularExpression varTag(QStringLiteral("@var\\s+([\\\\\\w|\\[\\]<>,? ]+)"));
        static const QRegularExpression serializedName(QStringLiteral("SerializedName\\s*\\(\\s*['\"]([^'\"]+)['\"]"));
        QMap<QString, QString> adders; // property -> element type, from add<Name>(Type $x)
        static const QRegularExpression adder(QStringLiteral("function\\s+add(\\w+)\\s*\\(\\s*(\\??[\\\\\\w]+)\\s+\\$"));
        for (QRegularExpressionMatchIterator it = adder.globalMatch(body); it.hasNext();) {
            const QRegularExpressionMatch m = it.next();
            QString name = m.captured(1);
            name[0] = name[0].toLower();
            // addTag() fills $tag, $tags; addEntry() $entries; addBox() $boxes (like the serializer's singular/plural)
            const QString element = m.captured(2) + QStringLiteral("[]");
            for (const QString &form : {name, name + QLatin1Char('s'), name + QStringLiteral("es"), name.endsWith(QLatin1Char('y')) ? name.chopped(1) + QStringLiteral("ies") : QString()})
                if (!form.isEmpty())
                    adders.insert(form, element);
        }
        // Validator metadata: addPropertyConstraint('p', new Assert\Type(X::class)) / All(new Assert\Type(X::class))
        QMap<QString, QString> constraints;
        static const QRegularExpression constraint(QStringLiteral("addPropertyConstraint\\(\\s*['\"](\\w+)['\"]\\s*,\\s*new\\s+[\\w\\\\]*?(All\\s*\\(\\s*new\\s+[\\w\\\\]*?)?Type\\s*\\(\\s*(?:type\\s*:\\s*)?['\"]?([\\\\\\w]+?)(?:::class)?['\"]?\\s*\\)"));
        for (QRegularExpressionMatchIterator it = constraint.globalMatch(body); it.hasNext();) {
            const QRegularExpressionMatch m = it.next();
            constraints.insert(m.captured(1), m.captured(3) + (m.captured(2).isEmpty() ? QString() : QStringLiteral("[]")));
        }
        const auto add = [&](const QString &name, QString type) {
            for (const auto &f : fields)
                if (f.first == name)
                    return;
            fields.emplace_back(name, type.trimmed());
        };
        for (QRegularExpressionMatchIterator it = property.globalMatch(body); it.hasNext();) {
            const QRegularExpressionMatch m = it.next();
            const QString before = m.captured(1);
            if (before.contains(QLatin1String("Ignore")))
                continue;
            QString type = m.captured(2).trimmed();
            const QRegularExpressionMatch var = varTag.match(before);
            if (var.hasMatch() && (type.isEmpty() || type == QLatin1String("array") || type == QLatin1String("?array")))
                type = var.captured(1).trimmed();
            const QString name = m.captured(3);
            if (type.isEmpty() || type == QLatin1String("array") || type == QLatin1String("?array"))
                type = adders.value(name, constraints.value(name, type));
            const QRegularExpressionMatch sn = serializedName.match(before);
            add(sn.hasMatch() ? sn.captured(1) : name, type);
        }
        // Promoted constructor parameters: function __construct(public string $name, ...)
        const QRegularExpressionMatch ctor = QRegularExpression(QStringLiteral("function\\s+__construct\\s*\\(")).match(body);
        if (ctor.hasMatch()) {
            const qsizetype close = matching(body, ctor.capturedEnd() - 1);
            static const QRegularExpression promoted(QStringLiteral("(?:public|protected|private)\\s+(?:readonly\\s+)?(\\??[\\\\\\w|]+)?\\s*\\$(\\w+)"));
            for (const QString &part : splitTopLevel(body.mid(ctor.capturedEnd(), close - ctor.capturedEnd()))) {
                const QRegularExpressionMatch m = promoted.match(part);
                if (m.hasMatch())
                    add(m.captured(2), m.captured(1));
            }
        }
        return fields;
    }

    // A JSON value that fits a PHP type: "" for strings, 0, false, [] and objects of classes.
    QJsonValue sample(QString type, const PhpFile &context, QSet<QString> &visiting, int depth) const
    {
        type = type.trimmed();
        if (type.startsWith(QLatin1Char('?')))
            type.remove(0, 1);
        if (type.contains(QLatin1Char('|')))
            type = type.section(QLatin1Char('|'), 0, 0) == QLatin1String("null") ? type.section(QLatin1Char('|'), 1, 1) : type.section(QLatin1Char('|'), 0, 0);
        static const QRegularExpression generic(QStringLiteral("^(?:array|list|iterable|Collection)<(?:[^,>]+,\\s*)?([^>]+)>$"));
        if (const QRegularExpressionMatch g = generic.match(type); g.hasMatch())
            type = g.captured(1) + QStringLiteral("[]");
        if (type.endsWith(QLatin1String("[]"))) {
            QJsonArray list;
            list.append(sample(type.chopped(2), context, visiting, depth + 1));
            return list;
        }
        const QString lower = type.toLower();
        if (lower == QLatin1String("int") || lower == QLatin1String("integer"))
            return 0;
        if (lower == QLatin1String("float") || lower == QLatin1String("double"))
            return 0.0;
        if (lower == QLatin1String("bool") || lower == QLatin1String("boolean"))
            return false;
        if (lower == QLatin1String("array") || lower == QLatin1String("iterable"))
            return QJsonArray();
        if (lower.isEmpty() || lower == QLatin1String("string") || lower == QLatin1String("mixed"))
            return QString();
        if (lower.endsWith(QLatin1String("datetime")) || lower.endsWith(QLatin1String("datetimeinterface")) || lower.endsWith(QLatin1String("datetimeimmutable")))
            return QStringLiteral("2025-01-01T00:00:00+00:00");
        const QString fqcn = qualify(type, context);
        const PhpFile *file = classFile(fqcn);
        if (!file || depth > 8 || visiting.contains(fqcn))
            return QJsonObject();
        // A backed enum: its first case.
        const QRegularExpression enumDecl(QStringLiteral("enum\\s+%1\\s*:\\s*(\\w+)").arg(QRegularExpression::escape(fqcn.section(QLatin1Char('\\'), -1))));
        if (const QRegularExpressionMatch e = enumDecl.match(file->text); e.hasMatch()) {
            const QRegularExpressionMatch c = QRegularExpression(QStringLiteral("case\\s+\\w+\\s*=\\s*([^;]+);")).match(file->text, e.capturedEnd());
            const QString value = unquote(c.captured(1));
            bool number = false;
            const int n = value.toInt(&number);
            return number ? QJsonValue(n) : QJsonValue(value);
        }
        visiting.insert(fqcn);
        QJsonObject object;
        for (const auto &[name, fieldType] : classFields(fqcn))
            object.insert(name, sample(fieldType, *file, visiting, depth + 1));
        visiting.remove(fqcn);
        return object;
    }

    // ------------------------------------------------ the request

    ApiDefinition definition(const Route &route, Found &found, QStringList &warnings)
    {
        ApiDefinition d;
        d.id = newId();
        d.name = !route.summary.isEmpty() ? route.summary : route.name;
        // Path parameters: {id}, {id<\d+>}, {page?1}
        static const QRegularExpression placeholder(QStringLiteral("\\{(\\w+)(?:<([^>]+)>)?(?:\\?([^}]*))?\\}"));
        QString path = route.path;
        std::vector<ApiParameter> parameters;
        for (QRegularExpressionMatchIterator it = placeholder.globalMatch(route.path); it.hasNext();) {
            const QRegularExpressionMatch m = it.next();
            const QString name = m.captured(1);
            ApiParameter p;
            p.name = name;
            p.type = typeOf(m_signatureTypes.value(name));
            p.pattern = !m.captured(2).isEmpty() ? m.captured(2) : route.requirements.value(name);
            p.defaultValue = !m.captured(3).isEmpty() ? m.captured(3) : route.defaults.value(name);
            p.required = m.captured(0).indexOf(QLatin1Char('?')) < 0 && !route.defaults.contains(name);
            if (p.pattern == QLatin1String("\\d+"))
                p.type = ApiParameter::Type::Integer;
            parameters.push_back(p);
            path.replace(m.captured(0), QStringLiteral("{%1}").arg(name));
        }
        m_signatureTypes.clear();
        d.url = QStringLiteral("{{baseUrl}}") + path;
        for (const ApiParameter &q : found.query)
            parameters.push_back(q);
        for (const OpenApiParameter &p : m_openApiParameters.value(route.controller + QStringLiteral("::") + route.action)) {
            if (p.in == QLatin1String("header")) {
                found.addHeader(p.name);
                continue;
            }
            if (p.in != QLatin1String("query") || found.queryNames.contains(p.name))
                continue;
            parameters.push_back({p.name, p.type, p.required, {}, {}, p.description});
        }
        for (const auto &[header, parameter] : found.headers) {
            d.headers.emplace_back(header, QStringLiteral("{%1}").arg(parameter));
            parameters.push_back({parameter, ApiParameter::Type::Text, true, {}, {}, ProjectText::tr("Header %1").arg(header)});
        }
        // The body: a class, keys read from the decoded JSON, form fields or files.
        const bool hasBody = found.rawBody || !found.formFields.isEmpty() || !found.files.isEmpty() || !found.bodyClass.isEmpty();
        QStringList methods = route.methods;
        if (methods.isEmpty())
            methods << (hasBody ? QStringLiteral("POST") : QStringLiteral("GET"));
        d.method = methods.first().toUpper();
        if (methods.size() > 1)
            d.name += QStringLiteral(" (%1)").arg(methods.join(QLatin1Char('/')).toUpper());
        if (!found.files.isEmpty()) {
            d.bodyKind = ApiDefinition::BodyKind::Multipart;
            for (const QString &field : std::as_const(found.formFields))
                d.formFields.push_back({field, QStringLiteral("{%1}").arg(field), false});
            for (const QString &f : std::as_const(found.files)) {
                d.formFields.push_back({f, QStringLiteral("{%1}").arg(f), true});
                parameters.push_back({f, ApiParameter::Type::Text, true, {}, {}, ProjectText::tr("Path of the file to send")});
            }
            for (const QString &field : std::as_const(found.formFields))
                parameters.push_back({field, ApiParameter::Type::Text, true, {}, {}, {}});
        } else if (!found.formFields.isEmpty()) {
            d.bodyKind = ApiDefinition::BodyKind::Form;
            d.contentType = QStringLiteral("application/x-www-form-urlencoded");
            for (const QString &field : std::as_const(found.formFields)) {
                d.formFields.push_back({field, QStringLiteral("{%1}").arg(field), false});
                parameters.push_back({field, ApiParameter::Type::Text, true, {}, {}, {}});
            }
        } else if (!found.bodyClass.isEmpty()) {
            const PhpFile *file = classFile(found.bodyClass);
            QSet<QString> visiting;
            const QJsonValue value = file ? sample(found.bodyClass, *file, visiting, 0) : QJsonValue(QJsonObject());
            d.body = QString::fromUtf8(QJsonDocument(value.toObject()).toJson(QJsonDocument::Indented)).trimmed();
            if (!file)
                warnings << ProjectText::tr("%1: the class %2 of the body was not found.").arg(d.name, found.bodyClass);
        } else if (!found.jsonBody.isEmpty()) {
            d.body = QString::fromUtf8(QJsonDocument(found.jsonBody).toJson(QJsonDocument::Indented)).trimmed();
        } else if (found.rawBody) {
            d.body = QStringLiteral("{\n}");
            warnings << ProjectText::tr("%1: reads a body whose fields could not be found; fill it in.").arg(d.name);
        }
        // A body needs a method that sends one: the route's first such method, else POST.
        if ((!d.body.isEmpty() || d.bodyKind != ApiDefinition::BodyKind::Raw) && d.method == QLatin1String("GET")) {
            d.method = QStringLiteral("POST");
            for (const QString &m : std::as_const(methods))
                if (m.toUpper() != QLatin1String("GET") && m.toUpper() != QLatin1String("HEAD")) {
                    d.method = m.toUpper();
                    break;
                }
        }
        d.parameters = unique(parameters);
        return d;
    }

    QString baseUrl()
    {
        for (const QString &name : {QStringLiteral(".env.local"), QStringLiteral(".env")}) {
            const QString env = readText(QDir(m_folder).filePath(name));
            static const QRegularExpression uri(QStringLiteral("^\\s*(?:DEFAULT_URI|APP_URL|SITE_URL|BASE_URL)\\s*=\\s*['\"]?([^'\"\\s#]+)"),
                                                QRegularExpression::MultilineOption);
            const QRegularExpressionMatch m = uri.match(env);
            if (m.hasMatch() && m.captured(1).contains(QLatin1String("://"))) {
                m_foundBaseUrl = true;
                QString url = m.captured(1);
                if (url.endsWith(QLatin1Char('/')))
                    url.chop(1);
                return url;
            }
        }
        return QStringLiteral("http://localhost:8000");
    }

    struct OpenApiParameter
    {
        QString name;
        QString in;
        bool required = false;
        QString description;
        ApiParameter::Type type = ApiParameter::Type::Text;
    };

    QString m_folder;
    std::vector<std::pair<QString, QString>> m_psr4;
    std::vector<PhpFile> m_files;
    QHash<QString, int> m_classes;      // fully qualified name -> file
    QMultiHash<QString, int> m_functions; // function name -> file
    std::vector<Route> m_routes;
    std::vector<std::pair<QString, QString>> m_prefixes; // folder of attribute routes -> prefix
    QHash<QString, std::vector<OpenApiParameter>> m_openApiParameters; // Class::action
    QHash<QString, QString> m_openApiBodies;
    QHash<QString, QString> m_signatureTypes; // of the current action's parameters
    bool m_foundBaseUrl = false;
};

// ---------------------------------------------------------------- Flask and FastAPI

class Python
{
public:
    Python(const QString &folder, bool fastApi)
        : m_folder(folder)
        , m_fastApi(fastApi)
    {
    }

    ApiImportResult run()
    {
        ApiImportResult result;
        result.kind = m_fastApi ? QStringLiteral("FastAPI") : QStringLiteral("Flask");
        const QStringList files = projectFiles(m_folder, {QStringLiteral("py")});
        for (const QString &path : files)
            m_texts.insert(path, readText(path));
        readPrefixes();
        readModels();
        for (auto it = m_texts.cbegin(); it != m_texts.cend(); ++it)
            readRoutes(it.key(), it.value());
        if (m_requests.empty()) {
            result.error = ProjectText::tr("No routes were found (@app.route, @blueprint.get, @router.post ...).");
            return result;
        }
        ApiNode root = ApiNode::makeGroup(QFileInfo(m_folder).fileName() + QStringLiteral(" (%1)").arg(result.kind));
        root.variables.push_back({QStringLiteral("baseUrl"), m_fastApi ? QStringLiteral("http://localhost:8000") : QStringLiteral("http://localhost:5000"),
                                  false, {}});
        for (auto it = m_requests.begin(); it != m_requests.end(); ++it) {
            std::sort(it.value().begin(), it.value().end(), [](const ApiNode &a, const ApiNode &b) { return a.api.url < b.api.url; });
            root.children.push_back(ApiNode::makeGroup(it.key(), it.value()));
        }
        if (!m_pages.empty())
            root.children.push_back(ApiNode::makeGroup(ProjectText::tr("HTML pages"), m_pages));
        result.warnings << ProjectText::tr("Check {{baseUrl}} of the group (the address the application runs at).");
        result.nodes.push_back(root);
        return result;
    }

private:
    // Blueprint('name', __name__, url_prefix='/api'), APIRouter(prefix='/api'), and the
    // prefixes given when registering them.
    void readPrefixes()
    {
        static const QRegularExpression blueprint(QStringLiteral("(\\w+)\\s*=\\s*(?:flask\\.)?Blueprint\\(([^)]*)\\)"));
        static const QRegularExpression router(QStringLiteral("(\\w+)\\s*=\\s*(?:fastapi\\.)?APIRouter\\(([^)]*)\\)"));
        static const QRegularExpression prefix(QStringLiteral("(?:url_prefix|prefix)\\s*=\\s*['\"]([^'\"]*)['\"]"));
        static const QRegularExpression registration(QStringLiteral("\\.(?:register_blueprint|include_router)\\(\\s*([\\w.]+)([^)]*)\\)"));
        static const QRegularExpression alias(QStringLiteral("import\\s+(\\w+)\\s+as\\s+(\\w+)"));
        for (auto it = m_texts.cbegin(); it != m_texts.cend(); ++it) {
            for (QRegularExpressionMatchIterator m = blueprint.globalMatch(it.value()); m.hasNext();) {
                const QRegularExpressionMatch b = m.next();
                m_prefix.insert(b.captured(1), prefix.match(b.captured(2)).captured(1));
            }
            for (QRegularExpressionMatchIterator m = router.globalMatch(it.value()); m.hasNext();) {
                const QRegularExpressionMatch r = m.next();
                m_prefix.insert(r.captured(1), prefix.match(r.captured(2)).captured(1));
            }
            for (QRegularExpressionMatchIterator m = alias.globalMatch(it.value()); m.hasNext();) {
                const QRegularExpressionMatch a = m.next();
                m_aliases.insert(a.captured(2), a.captured(1));
            }
        }
        for (auto it = m_texts.cbegin(); it != m_texts.cend(); ++it) {
            for (QRegularExpressionMatchIterator m = registration.globalMatch(it.value()); m.hasNext();) {
                const QRegularExpressionMatch r = m.next();
                QString name = r.captured(1).section(QLatin1Char('.'), -1);
                name = m_aliases.value(name, name);
                const QString extra = prefix.match(r.captured(2)).captured(1);
                if (!extra.isEmpty())
                    m_outerPrefix.insert(name, extra);
            }
        }
    }

    // Pydantic models (FastAPI bodies): class X(BaseModel): name: type = default
    void readModels()
    {
        static const QRegularExpression model(QStringLiteral("^class\\s+(\\w+)\\s*\\(([^)]*)\\)\\s*:"), QRegularExpression::MultilineOption);
        static const QRegularExpression field(QStringLiteral("^\\s+(\\w+)\\s*:\\s*([^=#]+)"));
        // Twice: a model may build on one defined later in another file.
        for (int pass = 0; pass < 2; ++pass) {
            for (auto it = m_texts.cbegin(); it != m_texts.cend(); ++it) {
                const QString &text = it.value();
                for (QRegularExpressionMatchIterator m = model.globalMatch(text); m.hasNext();) {
                    const QRegularExpressionMatch c = m.next();
                    const QString base = c.captured(2).trimmed();
                    if (!base.contains(QLatin1String("BaseModel")) && !m_models.contains(base))
                        continue;
                    std::vector<std::pair<QString, QString>> fields;
                    if (const auto parent = m_models.constFind(base); parent != m_models.cend())
                        fields = *parent;
                    for (const QString &line : block(text, c.capturedEnd())) {
                        const QRegularExpressionMatch f = field.match(line);
                        if (f.hasMatch() && f.captured(1) != QLatin1String("model_config"))
                            fields.emplace_back(f.captured(1), f.captured(2).trimmed());
                    }
                    m_models.insert(c.captured(1), fields);
                }
            }
        }
    }

    // The indented lines after `from` (a function's or class's body).
    static QStringList block(const QString &text, qsizetype from)
    {
        QStringList lines;
        if (from < 0)
            return lines;
        const QStringList all = text.mid(from).split(QLatin1Char('\n'));
        int indent = -1;
        for (qsizetype i = 1; i < all.size(); ++i) {
            const QString &line = all[i];
            if (line.trimmed().isEmpty() || line.trimmed().startsWith(QLatin1Char('#'))) {
                lines << line;
                continue;
            }
            int spaces = 0;
            while (spaces < line.size() && line.at(spaces).isSpace())
                ++spaces;
            if (indent < 0)
                indent = spaces;
            if (spaces < indent || spaces == 0)
                break;
            lines << line;
        }
        return lines;
    }

    QJsonValue sample(QString type, int depth = 0) const
    {
        type = type.trimmed();
        static const QRegularExpression optional(QStringLiteral("^(?:Optional|typing\\.Optional)\\[(.+)\\]$"));
        if (const QRegularExpressionMatch o = optional.match(type); o.hasMatch())
            type = o.captured(1);
        if (type.contains(QLatin1Char('|'))) {
            const QString first = type.section(QLatin1Char('|'), 0, 0).trimmed();
            type = first == QLatin1String("None") ? type.section(QLatin1Char('|'), 1, 1).trimmed() : first;
        }
        static const QRegularExpression list(QStringLiteral("^(?:List|list|Set|set|Sequence)\\[(.+)\\]$"));
        if (const QRegularExpressionMatch l = list.match(type); l.hasMatch()) {
            QJsonArray a;
            a.append(sample(l.captured(1), depth + 1));
            return a;
        }
        if (type == QLatin1String("int"))
            return 0;
        if (type == QLatin1String("float"))
            return 0.0;
        if (type == QLatin1String("bool"))
            return false;
        if (type.startsWith(QLatin1String("dict")) || type.startsWith(QLatin1String("Dict")))
            return QJsonObject();
        if (const auto model = m_models.constFind(type); model != m_models.cend() && depth < 8) {
            QJsonObject object;
            for (const auto &[name, fieldType] : *model)
                object.insert(name, sample(fieldType, depth + 1));
            return object;
        }
        return QString();
    }

    void readRoutes(const QString &path, const QString &text)
    {
        // @app.route('/x', methods=['GET', 'POST']), @bp.get('/x'), @router.post("/x", ...)
        static const QRegularExpression decorator(QStringLiteral("^\\s*@(\\w+)\\.(route|get|post|put|delete|patch|api_route)\\s*\\("),
                                                  QRegularExpression::MultilineOption);
        static const QRegularExpression def(QStringLiteral("^\\s*(?:async\\s+)?def\\s+(\\w+)\\s*\\("), QRegularExpression::MultilineOption);
        static const QRegularExpression methods(QStringLiteral("methods\\s*=\\s*\\[([^\\]]*)\\]"));
        for (QRegularExpressionMatchIterator it = decorator.globalMatch(text); it.hasNext();) {
            const QRegularExpressionMatch m = it.next();
            const qsizetype close = matching(text, m.capturedEnd() - 1);
            if (close < 0)
                continue;
            const QString inside = text.mid(m.capturedEnd(), close - m.capturedEnd());
            const Arguments a = arguments(inside);
            const QString object = m.captured(1);
            const QString kind = m.captured(2);
            QString routePath = unquote(a.named.value(QStringLiteral("path"), a.positional.value(0)));
            routePath = joinPath(m_outerPrefix.value(object), joinPath(m_prefix.value(object), routePath));
            QStringList verbs;
            if (kind == QLatin1String("route") || kind == QLatin1String("api_route"))
                verbs = stringList(methods.match(inside).captured(1));
            else
                verbs << kind.toUpper();
            if (verbs.isEmpty())
                verbs << QStringLiteral("GET");
            const QRegularExpressionMatch fn = def.match(text, close);
            if (!fn.hasMatch())
                continue;
            const qsizetype paramsClose = matching(text, fn.capturedEnd() - 1);
            if (paramsClose < 0)
                continue;
            const QString params = text.mid(fn.capturedEnd(), paramsClose - fn.capturedEnd());
            const QStringList body = block(text, text.indexOf(QLatin1Char(':'), paramsClose));
            bool page = false;
            ApiDefinition d = definition(routePath, verbs, fn.captured(1), params, body.join(QLatin1Char('\n')), page);
            if (page) {
                m_pages.push_back(ApiNode::request(d));
                continue;
            }
            const QString group = m_prefix.contains(object) ? object : QFileInfo(path).completeBaseName();
            m_requests[group].push_back(ApiNode::request(d));
        }
    }

    static QString joinPath(const QString &a, const QString &b)
    {
        if (a.isEmpty())
            return b;
        if (b.isEmpty())
            return a;
        return (a.endsWith(QLatin1Char('/')) ? a.chopped(1) : a) + (b.startsWith(QLatin1Char('/')) ? b : QLatin1Char('/') + b);
    }

    ApiDefinition definition(QString routePath, const QStringList &verbs, const QString &function, const QString &params, const QString &body,
                             bool &page)
    {
        ApiDefinition d;
        d.id = newId();
        d.name = function;
        d.method = verbs.first();
        if (verbs.size() > 1)
            d.name += QStringLiteral(" (%1)").arg(verbs.join(QLatin1Char('/')));
        Found found;
        std::vector<ApiParameter> parameters;
        // Flask: <int:id>, <path:p>, <name>
        static const QRegularExpression flaskParam(QStringLiteral("<(?:(\\w+):)?(\\w+)>"));
        for (QRegularExpressionMatchIterator it = flaskParam.globalMatch(routePath); it.hasNext();) {
            const QRegularExpressionMatch m = it.next();
            const QString converter = m.captured(1);
            parameters.push_back({m.captured(2),
                                  converter == QLatin1String("int")     ? ApiParameter::Type::Integer
                                  : converter == QLatin1String("float") ? ApiParameter::Type::Number
                                                                        : ApiParameter::Type::Text,
                                  true, converter == QLatin1String("uuid") ? QStringLiteral("[0-9a-fA-F-]{36}") : QString(), {}, {}});
            routePath.replace(m.captured(0), QStringLiteral("{%1}").arg(m.captured(2)));
        }
        // FastAPI: {id}, {p:path}
        static const QRegularExpression fastParam(QStringLiteral("\\{(\\w+)(?::\\w+)?\\}"));
        QSet<QString> pathNames;
        for (QRegularExpressionMatchIterator it = fastParam.globalMatch(routePath); it.hasNext();) {
            const QRegularExpressionMatch m = it.next();
            pathNames.insert(m.captured(1));
            routePath.replace(m.captured(0), QStringLiteral("{%1}").arg(m.captured(1)));
        }
        // FastAPI: the function's typed parameters say what comes from where.
        static const QRegularExpression param(QStringLiteral("^\\*?(\\w+)\\s*(?::\\s*([^=]+))?(?:=\\s*(.+))?$"), QRegularExpression::DotMatchesEverythingOption);
        static const QRegularExpression annotated(QStringLiteral("^Annotated\\[([^,]+),\\s*(\\w+)"));
        static const QRegularExpression queryDefault(QStringLiteral("^Query\\(\\s*([^,)]*)"));
        for (const QString &part : splitTopLevel(params)) {
            const QRegularExpressionMatch m = param.match(part.trimmed());
            if (!m.hasMatch() || m.captured(1) == QLatin1String("self") || m.captured(1) == QLatin1String("request"))
                continue;
            const QString name = m.captured(1);
            QString type = m.captured(2).trimmed();
            const QString def = m.captured(3).trimmed();
            if (type.contains(QLatin1String("Request")) || type.contains(QLatin1String("Session")) || def.startsWith(QLatin1String("Depends")))
                continue;
            QString source;
            if (const QRegularExpressionMatch an = annotated.match(type); an.hasMatch()) {
                type = an.captured(1).trimmed();
                source = an.captured(2);
            }
            if (def.startsWith(QLatin1String("Header")) || source == QLatin1String("Header")) {
                QString header = name;
                header.replace(QLatin1Char('_'), QLatin1Char('-'));
                found.addHeader(header);
                continue;
            }
            if (pathNames.contains(name)) {
                parameters.push_back({name, typeOf(type), true, {}, {}, {}});
                continue;
            }
            if (!m_fastApi)
                continue;
            if (m_models.contains(type) || def.startsWith(QLatin1String("Body")) || source == QLatin1String("Body")) {
                found.rawBody = true;
                const QJsonValue value = sample(type);
                if (value.isObject()) {
                    const QJsonObject object = value.toObject();
                    for (auto it = object.begin(); it != object.end(); ++it)
                        found.jsonBody.insert(it.key(), it.value());
                } else {
                    found.jsonBody.insert(name, value);
                }
                continue;
            }
            QString value = def;
            if (const QRegularExpressionMatch q = queryDefault.match(def); q.hasMatch())
                value = q.captured(1).trimmed();
            const bool required = def.isEmpty() || value == QLatin1String("...");
            QString simple = type;
            simple.remove(QStringLiteral("Optional[")).remove(QLatin1Char(']'));
            found.addQuery(name, typeOf(simple.section(QLatin1Char('|'), 0, 0)), required,
                           value == QLatin1String("None") || value == QLatin1String("...") ? QString() : unquote(value));
        }
        // Flask: request.args / form / files / headers / get_json()
        static const QRegularExpression args(QStringLiteral("request\\.args(?:\\.get|\\.getlist)?\\s*[\\[(]\\s*['\"]([^'\"]+)['\"]\\s*(?:,\\s*([^,)]+))?(?:,\\s*type\\s*=\\s*(\\w+))?"));
        for (QRegularExpressionMatchIterator it = args.globalMatch(body); it.hasNext();) {
            const QRegularExpressionMatch m = it.next();
            const bool getter = m.captured(0).contains(QLatin1String(".get"));
            QString defaultValue = getter ? unquote(m.captured(2)) : QString();
            if (defaultValue.startsWith(QLatin1String("type")))
                defaultValue.clear();
            found.addQuery(m.captured(1), typeOf(m.captured(3)), !getter, defaultValue == QLatin1String("None") ? QString() : defaultValue);
        }
        static const QRegularExpression form(QStringLiteral("request\\.form(?:\\.get)?\\s*[\\[(]\\s*['\"]([^'\"]+)['\"]"));
        for (QRegularExpressionMatchIterator it = form.globalMatch(body); it.hasNext();) {
            const QString name = it.next().captured(1);
            if (!found.formFields.contains(name))
                found.formFields << name;
        }
        static const QRegularExpression files(QStringLiteral("request\\.files(?:\\.get)?\\s*[\\[(]\\s*['\"]([^'\"]+)['\"]"));
        for (QRegularExpressionMatchIterator it = files.globalMatch(body); it.hasNext();) {
            const QString name = it.next().captured(1);
            if (!found.files.contains(name))
                found.files << name;
        }
        static const QRegularExpression headers(QStringLiteral("request\\.headers(?:\\.get)?\\s*[\\[(]\\s*['\"]([^'\"]+)['\"]"));
        for (QRegularExpressionMatchIterator it = headers.globalMatch(body); it.hasNext();)
            found.addHeader(it.next().captured(1));
        static const QRegularExpression json(QStringLiteral("(\\w+)\\s*=\\s*request\\.(?:get_json\\([^)]*\\)|json)"));
        static const QRegularExpression part(QStringLiteral("\\[\\s*['\"]([^'\"]+)['\"]\\s*\\]|\\.get\\(\\s*['\"]([^'\"]+)['\"]"));
        for (QRegularExpressionMatchIterator it = json.globalMatch(body); it.hasNext();) {
            const QString var = it.next().captured(1);
            found.rawBody = true;
            const QRegularExpression keys(QStringLiteral("\\b%1((?:\\[\\s*['\"][^'\"]+['\"]\\s*\\]|\\.get\\(\\s*['\"][^'\"]+['\"][^)]*\\))+)")
                                              .arg(QRegularExpression::escape(var)));
            for (QRegularExpressionMatchIterator k = keys.globalMatch(body); k.hasNext();) {
                QStringList path;
                const QString chain = k.next().captured(1);
                for (QRegularExpressionMatchIterator p = part.globalMatch(chain); p.hasNext();) {
                    const QRegularExpressionMatch pm = p.next();
                    path << (pm.captured(1).isEmpty() ? pm.captured(2) : pm.captured(1));
                }
                found.addJsonPath(path);
            }
        }
        if (body.contains(QLatin1String("request.get_json(")) || body.contains(QLatin1String("request.json")))
            found.rawBody = true;
        page = body.contains(QLatin1String("render_template("));

        d.url = QStringLiteral("{{baseUrl}}") + routePath;
        for (const ApiParameter &q : found.query)
            parameters.push_back(q);
        for (const auto &[header, parameter] : found.headers) {
            d.headers.emplace_back(header, QStringLiteral("{%1}").arg(parameter));
            parameters.push_back({parameter, ApiParameter::Type::Text, true, {}, {}, ProjectText::tr("Header %1").arg(header)});
        }
        if (!found.files.isEmpty() || !found.formFields.isEmpty()) {
            d.bodyKind = found.files.isEmpty() ? ApiDefinition::BodyKind::Form : ApiDefinition::BodyKind::Multipart;
            if (found.files.isEmpty())
                d.contentType = QStringLiteral("application/x-www-form-urlencoded");
            for (const QString &field : std::as_const(found.formFields)) {
                d.formFields.push_back({field, QStringLiteral("{%1}").arg(field), false, {}});
                parameters.push_back({field, ApiParameter::Type::Text, true, {}, {}, {}});
            }
            for (const QString &f : std::as_const(found.files)) {
                d.formFields.push_back({f, QStringLiteral("{%1}").arg(f), true, {}});
                parameters.push_back({f, ApiParameter::Type::Text, true, {}, {}, ProjectText::tr("Path of the file to send")});
            }
        } else if (!found.jsonBody.isEmpty()) {
            d.body = QString::fromUtf8(QJsonDocument(found.jsonBody).toJson(QJsonDocument::Indented)).trimmed();
        } else if (found.rawBody) {
            d.body = QStringLiteral("{\n}");
        }
        if ((!d.body.isEmpty() || d.bodyKind != ApiDefinition::BodyKind::Raw) && d.method == QLatin1String("GET")) {
            d.method = QStringLiteral("POST");
            for (const QString &m : verbs)
                if (m.toUpper() != QLatin1String("GET") && m.toUpper() != QLatin1String("HEAD")) {
                    d.method = m.toUpper();
                    break;
                }
        }
        d.parameters = unique(parameters);
        return d;
    }

    QString m_folder;
    bool m_fastApi;
    QHash<QString, QString> m_texts;
    QHash<QString, QString> m_prefix;      // blueprint/router variable -> its prefix
    QHash<QString, QString> m_outerPrefix; // ... and the prefix it is registered with
    QHash<QString, QString> m_aliases;     // import x as y
    QHash<QString, std::vector<std::pair<QString, QString>>> m_models;
    QMap<QString, std::vector<ApiNode>> m_requests; // group -> requests
    std::vector<ApiNode> m_pages;
};

// An OpenAPI/Swagger file of the project (written by hand or generated): imported as it is.
QString openApiFile(const QString &folder)
{
    static const QRegularExpression name(QStringLiteral("^(?:openapi|swagger|api-docs|api_doc|apidoc)[\\w.-]*\\.(?:json|ya?ml)$"),
                                         QRegularExpression::CaseInsensitiveOption);
    const QStringList candidates = projectFiles(folder, {QStringLiteral("json"), QStringLiteral("yaml"), QStringLiteral("yml")});
    for (const QString &path : candidates) {
        if (!name.match(QFileInfo(path).fileName()).hasMatch())
            continue;
        QFile file(path);
        if (file.open(QIODevice::ReadOnly) && isForeignApiFile(file.read(kMaxFileSize)))
            return path;
    }
    return {};
}

} // namespace

QString projectFramework(const QString &folder)
{
    const QString composer = readText(QDir(folder).filePath(QStringLiteral("composer.json")));
    if (composer.contains(QLatin1String("symfony/")))
        return QStringLiteral("Symfony");
    bool flask = false;
    for (const QString &path : projectFiles(folder, {QStringLiteral("py")})) {
        const QString text = readText(path);
        if (text.contains(QLatin1String("FastAPI(")) || text.contains(QLatin1String("APIRouter(")))
            return QStringLiteral("FastAPI");
        flask = flask || text.contains(QLatin1String("Flask(")) || text.contains(QLatin1String("Blueprint("));
    }
    if (flask)
        return QStringLiteral("Flask");
    return {};
}

ApiImportResult importProject(const QString &folder)
{
    ApiImportResult result;
    if (const QString spec = openApiFile(folder); !spec.isEmpty()) {
        QFile file(spec);
        if (file.open(QIODevice::ReadOnly)) {
            result = importData(file.readAll());
            if (result.error.isEmpty()) {
                result.kind = ProjectText::tr("%1 from %2").arg(result.kind, QDir(folder).relativeFilePath(spec));
                return result;
            }
        }
    }
    const QString framework = projectFramework(folder);
    if (framework == QLatin1String("Symfony"))
        return Symfony(folder).run();
    if (framework == QLatin1String("Flask") || framework == QLatin1String("FastAPI"))
        return Python(folder, framework == QLatin1String("FastAPI")).run();
    result = ApiImportResult();
    result.error = ProjectText::tr("The folder is no Symfony, Flask or FastAPI project (and holds no OpenAPI file).");
    return result;
}

} // namespace wplus::Api
