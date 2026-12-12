#include "SchemaLibrary.h"

#include "core/NetworkPath.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTimer>
#include <QUrl>

namespace wplus {

namespace {

const QString kCatalogUrl = QStringLiteral("https://www.schemastore.org/api/json/catalog.json");
constexpr qint64 kMaxDownloadBytes = 16 * 1024 * 1024;
constexpr int kCatalogDays = 7; // the downloaded catalog is fetched again after a week

// SchemaStore's schemas have several addresses: http and https, json.schemastore.org and
// www.schemastore.org.
QString normalized(const QString &uri)
{
    QUrl url(uri);
    url.setFragment(QString());
    if (url.scheme() == QLatin1String("http"))
        url.setScheme(QStringLiteral("https"));
    if (url.host() == QLatin1String("json.schemastore.org") || url.host() == QLatin1String("schemastore.org"))
        url.setHost(QStringLiteral("www.schemastore.org"));
    if (url.host() == QLatin1String("www.schemastore.org") && !url.path().endsWith(QLatin1String(".json")))
        url.setPath(url.path() + QStringLiteral(".json")); // https://json.schemastore.org/package
    return url.toString();
}

bool isRemote(const QString &uri)
{
    return uri.startsWith(QLatin1String("https://")) || uri.startsWith(QLatin1String("http://"));
}

} // namespace

const QStringList SchemaLibrary::kTrustedHosts{QStringLiteral("json.schemastore.org"), QStringLiteral("www.schemastore.org"),
                                               QStringLiteral("schemastore.org"),      QStringLiteral("json-schema.org"),
                                               QStringLiteral("www.w3.org"),           QStringLiteral("hl7.org")};

bool SchemaLibrary::isTrustedSource(const QString &uri) const
{
    const QString url = normalized(uri);
    if (url == kCatalogUrl || m_bundledFiles.contains(url))
        return true;
    for (const std::vector<CatalogEntry> *catalog : {&m_bundledCatalog, &m_onlineCatalog})
        for (const CatalogEntry &entry : *catalog)
            if (entry.url == url)
                return true;
    for (const XsdEntry &entry : m_xsdCatalog)
        if (entry.root == uri)
            return true;
    for (const QString &mapping : m_options.mappings) { // the user's assignments
        const QString schema = mapping.section(QLatin1Char('\t'), 1).trimmed();
        if (schema.isEmpty())
            continue;
        const QString mapped = isRemote(schema) || schema.startsWith(QLatin1String("file:"))
                                   ? normalized(schema)
                                   : QUrl::fromLocalFile(QDir(m_dataDirectory + QStringLiteral("/schemas")).absoluteFilePath(schema)).toString();
        if (mapped == url || mapped == uri)
            return true;
    }
    const QString host = QUrl(url).host().toLower();
    return isRemote(url)
           && (kTrustedHosts.contains(host) || m_options.hosts.contains(host, Qt::CaseInsensitive) || m_sessionHosts.contains(host));
}

bool SchemaLibrary::mayDownload(const QString &uri) const
{
    if (isTrustedSource(uri))
        return true;
    // What a trusted schema refers to ($ref, xs:include) was chosen by its author.
    for (const QHash<QString, QSet<QString>> *waiting : {&m_waiting, &m_xmlWaiting})
        for (const QString &root : waiting->value(uri))
            if (root != uri && isTrustedSource(root))
                return true;
    return false;
}

void SchemaLibrary::allowHost(const QString &host)
{
    m_sessionHosts.insert(host.toLower());
    for (const QString &uri : m_blocked.take(host.toLower()))
        download(uri);
}

void SchemaLibrary::denyHost(const QString &host)
{
    m_askedHosts.insert(host.toLower());
    m_blocked.remove(host.toLower());
}

SchemaLibrary::SchemaLibrary(const QString &dataDirectory, QObject *parent)
    : QObject(parent)
    , m_dataDirectory(dataDirectory)
{
    if (const QString folder = bundledFolder(); !folder.isEmpty())
        readCatalog(folder + QStringLiteral("/catalog.json"), m_bundledCatalog, true);
    readCatalog(cachePath(kCatalogUrl), m_onlineCatalog, false);
}

QString SchemaLibrary::bundledFolder()
{
    if (qEnvironmentVariableIsSet("WPLUS_SCHEMA_DIR")) {
        const QString dir = qEnvironmentVariable("WPLUS_SCHEMA_DIR");
        return dir == QLatin1String("none") ? QString() : dir;
    }
    const QString besideProgram = QCoreApplication::applicationDirPath() + QStringLiteral("/schemas");
#ifdef WPLUS_INSTALLED_SCHEMA_DIR
    const QString installed =
        QDir::cleanPath(QCoreApplication::applicationDirPath() + QLatin1Char('/') + QStringLiteral(WPLUS_INSTALLED_SCHEMA_DIR));
    if (!QFileInfo::exists(besideProgram) && QFileInfo::exists(installed))
        return installed;
#endif
    return besideProgram;
}

void SchemaLibrary::setOptions(const Options &options)
{
    m_options = options;
    // The full catalog: online only, when it is missing or old.
    const QFileInfo cached(cachePath(kCatalogUrl));
    if (m_options.enabled && m_options.catalog && !m_options.offline && !m_catalogRequested
        && (!cached.exists() || cached.lastModified().daysTo(QDateTime::currentDateTime()) >= kCatalogDays)) {
        m_catalogRequested = true;
        // A moment later: opening the first JSON/YAML document stays quick.
        QTimer::singleShot(3000, this, [this] { download(kCatalogUrl); });
    }
}

void SchemaLibrary::readCatalog(const QString &path, std::vector<CatalogEntry> &entries, bool withFiles)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return;
    const QJsonObject catalog = QJsonDocument::fromJson(file.readAll()).object();
    entries.clear();
    for (const QJsonValue &value : catalog.value(QLatin1String("schemas")).toArray()) {
        const QJsonObject o = value.toObject();
        CatalogEntry entry;
        entry.name = o.value(QLatin1String("name")).toString();
        entry.url = normalized(o.value(QLatin1String("url")).toString());
        entry.rootKey = o.value(QLatin1String("rootKey")).toString();
        for (const QJsonValue &pattern : o.value(QLatin1String("fileMatch")).toArray())
            entry.fileMatch << pattern.toString();
        if (!entry.url.isEmpty() && (!entry.fileMatch.isEmpty() || !entry.rootKey.isEmpty()))
            entries.push_back(entry);
    }
    if (withFiles) {
        const QJsonObject files = catalog.value(QLatin1String("files")).toObject();
        for (auto it = files.begin(); it != files.end(); ++it)
            m_bundledFiles.insert(normalized(it.key()), it.value().toString());
        // XML Schemas: the main file in the program's folder.
        const QString folder = QFileInfo(path).absolutePath();
        for (const QJsonValue &value : catalog.value(QLatin1String("xsd")).toArray()) {
            const QJsonObject o = value.toObject();
            XsdEntry entry;
            entry.name = o.value(QLatin1String("name")).toString();
            entry.root = QUrl::fromLocalFile(folder + QLatin1Char('/') + o.value(QLatin1String("file")).toString()).toString();
            entry.anyNamespace = o.value(QLatin1String("anyNamespace")).toBool();
            entry.lenientAttributes = o.value(QLatin1String("lenientAttributes")).toBool();
            entry.rootNamespace = o.value(QLatin1String("namespace")).toString();
            for (const QJsonValue &pattern : o.value(QLatin1String("fileMatch")).toArray())
                entry.fileMatch << pattern.toString();
            m_xsdCatalog.push_back(entry);
        }
    }
}

QString SchemaLibrary::yamlModeline(QByteArrayView text)
{
    static const QRegularExpression modeline(QStringLiteral("^\\s*#\\s*yaml-language-server:\\s*\\$schema=(\\S+)"));
    int lines = 0;
    for (const QByteArray &line : text.first(std::min<qsizetype>(text.size(), 4096)).toByteArray().split('\n')) {
        if (++lines > 10)
            break;
        const QRegularExpressionMatch m = modeline.match(QString::fromUtf8(line));
        if (m.hasMatch())
            return m.captured(1);
    }
    return {};
}

namespace {

// A glob as in SchemaStore's fileMatch: "*" and "?" stay within a folder, "**" crosses folders,
// "**/" also matches no folder. Case-insensitive. Without regular expressions: the catalog has
// thousands of patterns and documents are matched against all of them.
bool globMatch(QStringView p, QStringView s)
{
    while (!p.isEmpty()) {
        if (p.startsWith(u"**/")) {
            const QStringView rest = p.mid(3);
            if (globMatch(rest, s))
                return true;
            for (qsizetype i = 0; i < s.size(); ++i)
                if (s[i] == u'/' && globMatch(rest, s.mid(i + 1)))
                    return true;
            return false;
        }
        if (p.startsWith(u"**")) {
            const QStringView rest = p.mid(2);
            for (qsizetype i = 0; i <= s.size(); ++i)
                if (globMatch(rest, s.mid(i)))
                    return true;
            return false;
        }
        if (p.front() == u'*') {
            const QStringView rest = p.mid(1);
            for (qsizetype i = 0; i <= s.size(); ++i) {
                if (globMatch(rest, s.mid(i)))
                    return true;
                if (i < s.size() && s[i] == u'/')
                    break;
            }
            return false;
        }
        if (s.isEmpty() || s.front() == u'/' && p.front() != u'/')
            return false;
        if (p.front() != u'?' && p.front().toCaseFolded() != s.front().toCaseFolded())
            return false;
        p = p.mid(1);
        s = s.mid(1);
    }
    return s.isEmpty();
}

} // namespace

bool SchemaLibrary::matchesFilePattern(const QString &pattern, const QString &filePath)
{
    if (pattern.isEmpty() || pattern.startsWith(QLatin1Char('!')) || filePath.isEmpty())
        return false;
    const QString path = QDir::fromNativeSeparators(filePath);
    if (!pattern.contains(QLatin1Char('/'))) // a file name
        return globMatch(pattern, QStringView(path).mid(path.lastIndexOf(QLatin1Char('/')) + 1));
    // With folders: the pattern matches the end of the path, from the start or after a '/'.
    const QStringView view(path);
    if (globMatch(pattern, view))
        return true;
    for (qsizetype i = 0; i < view.size(); ++i)
        if (view[i] == u'/' && globMatch(pattern, view.mid(i + 1)))
            return true;
    return false;
}

QString SchemaLibrary::schemaFor(const QString &filePath, const QString &declared, const QStringList &rootKeys) const
{
    if (!m_options.enabled)
        return {};
    if (const QString host = networkHost(filePath); !host.isEmpty())
        m_documentHosts.insert(host);
    const auto toUri = [](const QString &value, const QString &folder) -> QString {
        if (isRemote(value) || value.startsWith(QLatin1String("file:")))
            return normalized(value);
        if (folder.isEmpty() && QFileInfo(value).isRelative())
            return {};
        return QUrl::fromLocalFile(QDir(folder).absoluteFilePath(value)).toString();
    };
    if (!declared.isEmpty())
        return toUri(declared, filePath.isEmpty() ? QString() : QFileInfo(filePath).absolutePath());
    if (const QString assigned = assignment(filePath, false); !assigned.isEmpty())
        return assigned;
    if (m_options.catalog) {
        for (const std::vector<CatalogEntry> *catalog : {&m_bundledCatalog, &m_onlineCatalog}) {
            for (const CatalogEntry &entry : *catalog) {
                if (std::any_of(entry.fileMatch.begin(), entry.fileMatch.end(),
                                [&](const QString &pattern) { return matchesFilePattern(pattern, filePath); }))
                    return entry.url;
            }
        }
        // By the content: a key at the top (FHIR's "resourceType"), whatever the file's name.
        for (const CatalogEntry &entry : m_bundledCatalog)
            if (!entry.rootKey.isEmpty() && rootKeys.contains(entry.rootKey))
                return entry.url;
    }
    return {};
}

// The user's assignment of a file: to a .xsd for XML, to anything else for JSON and YAML.
QString SchemaLibrary::assignment(const QString &filePath, bool xsd) const
{
    for (const QString &mapping : m_options.mappings) {
        const QString pattern = mapping.section(QLatin1Char('\t'), 0, 0).trimmed();
        const QString schema = mapping.section(QLatin1Char('\t'), 1).trimmed();
        if (schema.isEmpty() || schema.endsWith(QLatin1String(".xsd"), Qt::CaseInsensitive) != xsd || !matchesFilePattern(pattern, filePath))
            continue;
        if (isRemote(schema) || schema.startsWith(QLatin1String("file:")))
            return normalized(schema);
        return QUrl::fromLocalFile(QDir(m_dataDirectory + QStringLiteral("/schemas")).absoluteFilePath(schema)).toString();
    }
    return {};
}

QString SchemaLibrary::xmlSchemaFor(const QString &filePath, const QString &declared, const QString &rootNamespace) const
{
    if (!m_options.enabled)
        return {};
    if (const QString host = networkHost(filePath); !host.isEmpty())
        m_documentHosts.insert(host);
    if (!declared.isEmpty()) {
        if (isRemote(declared) || declared.startsWith(QLatin1String("file:")))
            return normalized(declared);
        if (filePath.isEmpty() && QFileInfo(declared).isRelative())
            return {};
        return QUrl::fromLocalFile(QDir(QFileInfo(filePath).absolutePath()).absoluteFilePath(declared)).toString();
    }
    if (const QString assigned = assignment(filePath, true); !assigned.isEmpty())
        return assigned;
    if (m_options.catalog) {
        for (const XsdEntry &entry : m_xsdCatalog) {
            if (std::any_of(entry.fileMatch.begin(), entry.fileMatch.end(),
                            [&](const QString &pattern) { return matchesFilePattern(pattern, filePath); }))
                return entry.root;
        }
        // By the namespace of the root element (FHIR: http://hl7.org/fhir).
        for (const XsdEntry &entry : m_xsdCatalog)
            if (!entry.rootNamespace.isEmpty() && entry.rootNamespace == rootNamespace)
                return entry.root;
    }
    return {};
}

// What the XSDs of a bundle include or import: local files at once, the others downloaded.
void SchemaLibrary::addXsdIncludes(XmlSchema::Bundle &bundle)
{
    for (int round = 0; round < 32; ++round) {
        bool added = false;
        for (const QString &uri : bundle.missing()) {
            if (const auto content = localContent(uri)) {
                added = bundle.add(uri, *content) || added;
                if (!bundle.contains(uri))
                    bundle.add(uri, "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\"/>"); // broken: never asked again
            } else if (isRemote(uri) && !m_failed.contains(normalized(uri))) {
                m_xmlWaiting[uri].insert(bundle.root);
                download(uri);
            } else {
                bundle.add(uri, "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\"/>"); // a file that does not exist
            }
        }
        if (!added)
            return;
    }
}

std::shared_ptr<const XmlSchema::Bundle> SchemaLibrary::xmlBundle(const QString &root)
{
    if (root.isEmpty() || !m_options.enabled)
        return nullptr;
    if (const auto it = m_xmlBundles.find(root); it != m_xmlBundles.end())
        return it.value();
    const auto content = localContent(root);
    if (!content) {
        if (isRemote(root)) {
            m_xmlWaiting[root].insert(root);
            download(root);
        }
        return nullptr;
    }
    auto bundle = std::make_shared<XmlSchema::Bundle>();
    bundle->root = root;
    bundle->name = displayName(root);
    for (const XsdEntry &entry : m_xsdCatalog) {
        if (entry.root == root) {
            bundle->anyNamespace = entry.anyNamespace;
            bundle->lenientAttributes = entry.lenientAttributes;
        }
    }
    QString error;
    if (!bundle->add(root, *content, &error)) {
        emit message(tr("The schema %1 is no valid XML Schema: %2").arg(root, error));
        m_failed.insert(root);
        return nullptr;
    }
    addXsdIncludes(*bundle);
    m_xmlBundles.insert(root, bundle);
    return bundle;
}

void SchemaLibrary::xmlDocumentArrived(const QString &uri, const QByteArray &content)
{
    const QSet<QString> roots = m_xmlWaiting.take(uri);
    for (const QString &root : roots) {
        std::shared_ptr<XmlSchema::Bundle> bundle;
        if (const auto it = m_xmlBundles.find(root); it != m_xmlBundles.end()) {
            bundle = std::make_shared<XmlSchema::Bundle>(*it.value());
            if (!bundle->add(uri, content))
                bundle->add(uri, "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\"/>");
        } else {
            m_xmlBundles.remove(root);
            m_failed.remove(root);
            if (!xmlBundle(root)) // the main file is in the cache now
                continue;
            bundle = std::make_shared<XmlSchema::Bundle>(*m_xmlBundles.value(root));
        }
        addXsdIncludes(*bundle);
        m_xmlBundles.insert(root, bundle);
        emit bundleChanged(root);
    }
}

QString SchemaLibrary::displayName(const QString &root) const
{
    for (const XsdEntry &entry : m_xsdCatalog) {
        if (entry.root == root)
            return entry.name;
    }
    for (const std::vector<CatalogEntry> *catalog : {&m_bundledCatalog, &m_onlineCatalog}) {
        for (const CatalogEntry &entry : *catalog) {
            if (entry.url == root)
                return entry.name;
        }
    }
    return QFileInfo(QUrl(root).path()).fileName();
}

QString SchemaLibrary::cachePath(const QString &uri) const
{
    const QByteArray hash = QCryptographicHash::hash(normalized(uri).toUtf8(), QCryptographicHash::Sha1).toHex();
    return m_dataDirectory + QStringLiteral("/schemas/cache/") + QString::fromLatin1(hash) + QStringLiteral(".json");
}

std::optional<QByteArray> SchemaLibrary::localContent(const QString &uri) const
{
    QString path;
    if (const auto it = m_bundledFiles.find(normalized(uri)); it != m_bundledFiles.end() && !bundledFolder().isEmpty())
        path = bundledFolder() + QLatin1Char('/') + it.value();
    else if (uri.startsWith(QLatin1String("file:")))
        path = QUrl(uri).toLocalFile();
    else if (isRemote(uri))
        path = cachePath(uri);
    // Another computer only where a document lies, or by the user's own assignment.
    if (const QString host = networkHost(path); !host.isEmpty() && !m_documentHosts.contains(host) && !isTrustedSource(uri))
        return std::nullopt;
    QFile file(path);
    if (path.isEmpty() || !file.open(QIODevice::ReadOnly))
        return std::nullopt;
    return file.readAll();
}

std::optional<QJsonValue> SchemaLibrary::parse(const QByteArray &content) const
{
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(content.startsWith("\xEF\xBB\xBF") ? content.mid(3) : content, &error);
    if (document.isNull())
        return std::nullopt;
    return document.isObject() ? QJsonValue(document.object()) : QJsonValue(document.array());
}

std::shared_ptr<const JsonSchema::Bundle> SchemaLibrary::bundle(const QString &root)
{
    if (root.isEmpty() || !m_options.enabled)
        return nullptr;
    if (const auto it = m_bundles.find(root); it != m_bundles.end())
        return it.value();
    if (const auto content = localContent(root)) {
        if (const auto schema = parse(*content)) {
            auto bundle = std::make_shared<JsonSchema::Bundle>();
            bundle->root = root;
            bundle->name = displayName(root);
            bundle->add(root, *schema);
            m_bundles.insert(root, bundle);
            return bundle;
        }
        emit message(tr("The schema %1 is no valid JSON.").arg(root));
        m_failed.insert(root);
        return nullptr;
    }
    if (isRemote(root)) {
        m_waiting[root].insert(root);
        download(root);
    }
    return nullptr;
}

void SchemaLibrary::loadMissing(const QString &root, const QStringList &uris)
{
    const auto it = m_bundles.find(root);
    if (it == m_bundles.end())
        return;
    auto bundle = std::make_shared<JsonSchema::Bundle>(*it.value());
    bool added = false;
    for (const QString &uri : uris) {
        if (bundle->contains(uri))
            continue;
        const auto content = localContent(uri);
        if (const auto schema = content ? parse(*content) : std::nullopt) {
            bundle->add(uri, *schema);
            added = true;
        } else if (isRemote(uri) && !m_failed.contains(normalized(uri))) {
            m_waiting[uri].insert(root);
            download(uri);
        } else if (!isRemote(uri)) {
            bundle->add(uri, QJsonValue(true)); // a file that does not exist: allows everything, asked only once
            added = true;
        }
    }
    if (added) {
        m_bundles.insert(root, bundle);
        emit bundleChanged(root);
    }
}

void SchemaLibrary::download(const QString &uri)
{
    const QString url = normalized(uri);
    // WPLUS_NO_NETWORK: the tests never go to the Internet.
    if (m_options.offline || m_downloading.contains(url) || m_failed.contains(url))
        return;
    if (!mayDownload(uri)) {
        const QString host = QUrl(url).host().toLower();
        if (host.isEmpty() || m_askedHosts.contains(host))
            return;
        QStringList &blocked = m_blocked[host];
        if (!blocked.contains(uri))
            blocked << uri;
        if (blocked.size() == 1)
            emit hostPermissionNeeded(host);
        return;
    }
    if (qEnvironmentVariableIsSet("WPLUS_NO_NETWORK"))
        return;
    m_downloading.insert(url);
    if (!m_network)
        m_network = new QNetworkAccessManager(this);
    QNetworkRequest request{QUrl(url)};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(30000);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("wplus"));
    QNetworkReply *reply = m_network->get(request);
    connect(reply, &QNetworkReply::downloadProgress, reply, [reply](qint64 received, qint64) {
        if (received > kMaxDownloadBytes)
            reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, url, uri] {
        reply->deleteLater();
        m_downloading.remove(url);
        const QByteArray content = reply->readAll();
        const bool xml = m_xmlWaiting.contains(uri);
        const auto schema = reply->error() == QNetworkReply::NoError && !xml ? parse(content) : std::nullopt;
        if (reply->error() != QNetworkReply::NoError || (!xml && !schema)) {
            m_failed.insert(url);
            m_waiting.remove(uri);
            m_xmlWaiting.remove(uri);
            if (url != kCatalogUrl)
                emit message(tr("The schema %1 could not be loaded: %2")
                                 .arg(url, reply->error() == QNetworkReply::NoError ? tr("no valid JSON") : reply->errorString()));
            return;
        }
        QDir().mkpath(QFileInfo(cachePath(url)).absolutePath());
        QSaveFile file(cachePath(url));
        if (file.open(QIODevice::WriteOnly)) {
            file.write(content);
            file.commit();
        }
        if (url == kCatalogUrl) {
            readCatalog(cachePath(url), m_onlineCatalog, false);
            emit bundleChanged(QString()); // every document: maybe it has a schema now
            return;
        }
        if (xml)
            xmlDocumentArrived(uri, content);
        else
            documentArrived(uri, *schema);
    });
}

void SchemaLibrary::documentArrived(const QString &uri, const QJsonValue &schema)
{
    const QSet<QString> roots = m_waiting.take(uri);
    for (const QString &root : roots) {
        std::shared_ptr<JsonSchema::Bundle> bundle;
        if (const auto it = m_bundles.find(root); it != m_bundles.end()) {
            bundle = std::make_shared<JsonSchema::Bundle>(*it.value());
        } else {
            bundle = std::make_shared<JsonSchema::Bundle>();
            bundle->root = root;
            bundle->name = displayName(root);
        }
        bundle->add(uri, schema);
        m_bundles.insert(root, bundle);
        emit bundleChanged(root);
    }
}

} // namespace wplus
