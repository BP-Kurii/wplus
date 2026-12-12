#pragma once

#include "editor/JsonSchema.h"
#include "editor/XmlSchema.h"

#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>

#include <memory>
#include <optional>
#include <vector>

class QNetworkAccessManager;

namespace wplus {

// Where the JSON Schemas of documents come from:
// - the document's own "$schema" (JSON) or "# yaml-language-server: $schema=..." (YAML),
// - the user's assignments (Preferences > Formatting > JSON Schema: file pattern -> schema),
// - the catalog: the one that comes with w+ (<program>/schemas/catalog.json, with the schemas
//   themselves, e.g. composer.json), then the full SchemaStore catalog (online, kept in the cache).
// Schemas are read from the program's schemas folder (by URL, see catalog.json "files"), from
// files, or from the cache <data>/schemas/cache; online they are downloaded when a document needs
// them, never in offline mode. Made when the first JSON/YAML document needs it (start-up time).
class SchemaLibrary : public QObject
{
    Q_OBJECT

public:
    explicit SchemaLibrary(const QString &dataDirectory, QObject *parent = nullptr);

    // <program>/schemas, on Linux after installation <program>/../share/wplus/schemas. The
    // environment variable WPLUS_SCHEMA_DIR replaces it ("none": none; the tests set that).
    static QString bundledFolder();

    struct Options
    {
        bool enabled = true;
        bool catalog = true;   // assign schemas by file name
        QStringList mappings;  // "pattern\tschema" (a path or URL)
        bool offline = false;  // never download
        QStringList hosts;     // servers the user allowed for good (besides kTrustedHosts)
    };
    void setOptions(const Options &options);
    const Options &options() const { return m_options; }

    // The schema URI for a document (a file URL or http(s) URL), or empty. `declared` is what the
    // document names itself ($schema), relative to the document's folder.
    // `rootKeys`: the keys of the document's top-level object (catalog entries with a "rootKey",
    // e.g. FHIR's "resourceType").
    QString schemaFor(const QString &filePath, const QString &declared, const QStringList &rootKeys = {}) const;
    // The schemas for `root` as far as they are there; nullptr while the root is being loaded.
    // Starts loading what is missing; bundleChanged() follows.
    std::shared_ptr<const JsonSchema::Bundle> bundle(const QString &root);
    // A bundle's $refs need these documents (DocumentStructure::schemaDocumentsMissing).
    void loadMissing(const QString &root, const QStringList &uris);
    // Never downloads in offline mode, nor when the environment variable WPLUS_NO_NETWORK is set
    // (the tests). A short name for the status bar, e.g. "composer.json".
    QString displayName(const QString &root) const;

    // XML Schema: the XSD of an XML document (its xsi:schemaLocation or
    // xsi:noNamespaceSchemaLocation, an assignment to a .xsd file, the XSD catalog that comes with
    // w+), and the schema with what it includes; nullptr while it is being loaded.
    // `rootNamespace`: the namespace of the root element (catalog entries with a "namespace").
    QString xmlSchemaFor(const QString &filePath, const QString &declared, const QString &rootNamespace = {}) const;
    std::shared_ptr<const XmlSchema::Bundle> xmlBundle(const QString &root);

    // "# yaml-language-server: $schema=..." in the first lines of a YAML text, or empty.
    static QString yamlModeline(QByteArrayView text);
    // A SchemaStore "fileMatch" pattern ("**/.github/workflows/*.yml", "tsconfig*.json") on a path.
    static bool matchesFilePattern(const QString &pattern, const QString &filePath);

    // A document from elsewhere names its own schema, and fetching it would tell that server
    // that the file was opened (and a file://server schema would hand it the user's Windows
    // sign-in). Downloaded without asking are only: the catalogs' schemas, the user's
    // assignments, what a trusted schema refers to, and schemas on kTrustedHosts or on the
    // servers the user allowed. For any other server hostPermissionNeeded() asks once per run;
    // allowHost() then loads what waited for it. Schema files on another computer are read only
    // for documents that lie on that computer themselves.
    static const QStringList kTrustedHosts;
    void allowHost(const QString &host);
    void denyHost(const QString &host);

signals:
    void bundleChanged(const QString &root);
    void message(const QString &text); // e.g. a download that failed
    void hostPermissionNeeded(const QString &host);

private:
    struct CatalogEntry
    {
        QString name;
        QStringList fileMatch;
        QString url;
        QString rootKey; // the document's top-level object has this key
    };
    void readCatalog(const QString &path, std::vector<CatalogEntry> &entries, bool withFiles);
    struct XsdEntry
    {
        QString name;
        QStringList fileMatch;
        QString root; // URI of the main file
        bool anyNamespace = false;
        bool lenientAttributes = false;
        QString rootNamespace; // the root element is in this namespace
    };
    std::optional<QByteArray> localContent(const QString &uri) const;
    QString assignment(const QString &filePath, bool xsd) const;
    void addXsdIncludes(XmlSchema::Bundle &bundle);
    void xmlDocumentArrived(const QString &uri, const QByteArray &content);
    std::optional<QJsonValue> parse(const QByteArray &content) const;
    void download(const QString &uri);
    bool isTrustedSource(const QString &uri) const;
    bool mayDownload(const QString &uri) const;
    void documentArrived(const QString &uri, const QJsonValue &schema);
    QString cachePath(const QString &uri) const;

    QString m_dataDirectory;
    Options m_options;
    std::vector<CatalogEntry> m_bundledCatalog;
    std::vector<CatalogEntry> m_onlineCatalog;
    QHash<QString, QString> m_bundledFiles; // URL -> file in the program's schemas folder
    std::vector<XsdEntry> m_xsdCatalog;
    QHash<QString, std::shared_ptr<const XmlSchema::Bundle>> m_xmlBundles;
    QHash<QString, QSet<QString>> m_xmlWaiting; // XSD URI -> roots that wait for it
    QHash<QString, std::shared_ptr<const JsonSchema::Bundle>> m_bundles;
    QHash<QString, QSet<QString>> m_waiting; // document URI -> roots that wait for it
    QSet<QString> m_downloading;
    QSet<QString> m_failed;
    bool m_catalogRequested = false;
    QSet<QString> m_sessionHosts;              // allowed for this run
    QSet<QString> m_askedHosts;                // asked (or denied) in this run
    QHash<QString, QStringList> m_blocked;     // host -> URIs that wait for permission
    mutable QSet<QString> m_documentHosts;     // computers that documents lie on
    QNetworkAccessManager *m_network = nullptr;
};

} // namespace wplus
