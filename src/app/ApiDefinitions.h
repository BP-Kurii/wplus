#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QHash>
#include <QMap>
#include <QString>
#include <QStringList>

#include <utility>
#include <vector>

namespace wplus {

// A parameter of an API request.
struct ApiParameter
{
    enum class Type { Text, Integer, Number, Boolean };
    QString name;
    Type type = Type::Text;
    bool required = true;
    QString pattern;      // a regular expression the whole value must match (empty: none)
    QString defaultValue;
    QString description;
    bool operator==(const ApiParameter &) const = default;
};

// A {{variable}} of an environment, of the global ones or of a group. A secret
// one has no value here: it is kept in the secret store.
struct ApiVariable
{
    QString name;
    QString value;
    bool secret = false;
    QDateTime expires; // set for values taken from an answer with a lifetime; invalid: none
    bool operator==(const ApiVariable &) const = default;
};

// A value taken out of an answer into a {{variable}}, e.g. the token of
// a login for the requests after it.
struct ApiExtract
{
    enum class Source { JsonPath, XPath, Header, Regex };
    enum class Target { Session, Environment, Global };
    Source source = Source::JsonPath;
    QString expression;  // $.access_token, //token, X-Token, token=(\w+) (the first group)
    QString variable;    // the name, without braces
    Target target = Target::Session; // Environment: the active one (without one: global)
    bool secret = true;  // kept in the secret storage (Session: only in memory)
    // How long the value is valid: seconds, or a JSONPath into the answer such as
    // $.expires_in; empty: no limit.
    QString lifetime;
    bool operator==(const ApiExtract &) const = default;
};

// A field of a form body. In a multipart body a field can be a file:
// then `value` is its path. Names, values and paths may hold {parameters} and {{variables}}.
struct ApiFormField
{
    QString name;
    QString value;
    bool file = false;
    QString contentType; // file fields; empty: guessed from the file
    bool operator==(const ApiFormField &) const = default;
};

// Connection settings of a request or group, inherited from the
// nearest group like the authentication (each part on its own).
struct ApiConnection
{
    enum class Certificates { Inherit, Verify, TrustFirst };
    // TrustFirst: an invalid (e.g. self-signed) server certificate is accepted the first
    // time and remembered (its SHA-256 fingerprint per host and port); a different one is
    // refused later (trust on first use).
    Certificates certificates = Certificates::Inherit;
    QString clientCertificate; // a .p12/.pfx file, or a PEM certificate; empty: inherit / none
    QString clientKey;         // the PEM key of a PEM certificate
    bool passwordStored = false; // its password is in the secret store ("tls/<owner id>/password")
    bool operator==(const ApiConnection &) const = default;
};

// The proxy of an environment or of all.
struct ApiProxy
{
    enum class Kind { Inherit, System, None, Http, Socks5 };
    Kind kind = Kind::Inherit; // an environment: the global setting; the global one: System
    QString host;
    int port = 8080;
    QString user;
    bool passwordStored = false; // "proxy/<environment id or global>/password"
    bool operator==(const ApiProxy &) const = default;
};

// How a request authenticates; set on a request or a group, a request
// inherits from its nearest group. Secret fields (password, token, keyValue, clientSecret)
// are never written to a file: their values live in the secret store under
// "auth/<owner id>/<field>"; `storedSecrets` names the fields that have a stored value.
// All text fields may hold {{variables}}.
struct ApiAuth
{
    enum class Kind { Inherit, None, Basic, Bearer, ApiKey, OAuth2 };
    enum class Grant { ClientCredentials, Password, AuthorizationCode };
    Kind kind = Kind::Inherit;
    QString user;     // Basic; the user of the OAuth2 password grant
    QString password; // secret: Basic, OAuth2 password grant
    QString token;    // secret: Bearer
    QString keyName = QStringLiteral("X-API-Key");
    QString keyValue; // secret
    bool keyInQuery = false; // the API key as a query parameter instead of a header
    Grant grant = Grant::ClientCredentials;
    QString tokenUrl;
    QString authorizationUrl; // authorization code
    QString clientId;
    QString clientSecret; // secret (optional with PKCE)
    QString scope;
    QString redirectUri = QStringLiteral("http://127.0.0.1:8400/callback"); // authorization code: a loopback address
    bool clientSecretInBody = false; // otherwise as a Basic header (RFC 6749 2.3.1)
    QStringList storedSecrets;
    bool operator==(const ApiAuth &) const = default;

    static const QStringList &secretFields(); // "password", "token", "keyValue", "clientSecret"
    QString secret(const QString &field) const;
    void setSecret(const QString &field, const QString &value);
    // The secret fields this kind (and grant) uses.
    QStringList usedSecrets() const;
    // The text fields, for filling in {{variables}}.
    std::vector<QString *> texts();
    std::vector<const QString *> texts() const;
};

// A REST request the user defined under API → Manage APIs.
struct ApiDefinition
{
    QString id; // stable, e.g. a UUID
    QString name;
    QString method = QStringLiteral("GET"); // GET, POST, PUT, PATCH, DELETE, HEAD
    QString url;                            // may hold {placeholders}
    std::vector<std::pair<QString, QString>> headers; // name, value (may hold placeholders)
    QString contentType = QStringLiteral("application/json");
    QString body; // POST/PUT/PATCH; may hold placeholders
    // The kind of body: raw text with `contentType` (JSON, XML, ...), a form
    // (application/x-www-form-urlencoded), multipart/form-data with text and file fields,
    // or the bytes of a file (`bodyFile`, sent with `contentType`).
    enum class BodyKind { Raw, Form, Multipart, Binary };
    BodyKind bodyKind = BodyKind::Raw;
    std::vector<ApiFormField> formFields; // Form, Multipart
    QString bodyFile;                     // Binary
    int timeoutSeconds = 30;
    std::vector<ApiParameter> parameters;
    ApiAuth auth; // for a group node: the group's authentication
    ApiConnection connection; // also for groups
    std::vector<ApiExtract> extracts; // values taken from the answer
    // The id of a request to run first when a variable it fills (by its extracts) is
    // missing or expired, e.g. a login.
    QString needs;
    bool operator==(const ApiDefinition &) const = default;

    static const QStringList &methods();
    bool hasBody() const;
};

// What is actually sent.
struct ApiRequest
{
    QString method;
    QString url;
    std::vector<std::pair<QByteArray, QByteArray>> headers;
    QByteArray body;
    QStringList secrets; // values of secret variables: masked wherever the request is shown
    QHash<QString, QString> placeholders; // secret value -> its placeholder ("{{token}}") in call documents
    QString error;       // the request cannot be built (e.g. a file of the body is missing)
    // How it travels, filled in by the API menu.
    bool trustFirstCertificate = false;
    QString pinnedCertificate; // SHA-256 hex of the remembered certificate (with trustFirstCertificate)
    QString clientCertificate;
    QString clientKey;
    QString clientPassword;
    ApiProxy proxy; // Inherit: as System
    QString proxyPassword;
};

namespace Api {

// The definitions in a file (JSON, also the import/export format).
QByteArray toJson(const std::vector<ApiDefinition> &definitions);
// nullopt-like: empty list and `error` set when the data is not a valid file.
std::vector<ApiDefinition> fromJson(const QByteArray &json, QString *error = nullptr);

// Problems of a definition (empty: fine), e.g. "the URL must start with http:// or https://".
QStringList validate(const ApiDefinition &definition);
// Why a value does not fit its parameter (empty: it fits).
QString checkValue(const ApiParameter &parameter, const QString &value);

// Fills in the parameter values: {name} in URL (percent-encoded), headers (as they are) and
// body (JSON-escaped when the content type is JSON; as they are in form fields and file
// paths); values of parameters without a placeholder become query items. Empty optional
// values are left out. Form and multipart bodies are encoded, files read (at most
// kMaxBodyFileBytes; otherwise `error` is set).
ApiRequest build(const ApiDefinition &definition, const QMap<QString, QString> &values);
constexpr qint64 kMaxBodyFileBytes = 100LL * 1024 * 1024;
// multipart/form-data with this boundary (random when empty).
QByteArray multipartBody(const std::vector<ApiFormField> &fields, const QByteArray &boundary, QString *error = nullptr);

// The format to show a response in: "json", "xml", "html", "yaml" or "" (detect).
QString formatOf(const QByteArray &contentType, const QByteArray &body);

// Connection and proxy settings in files; empty when nothing is set.
QJsonObject connectionToJson(const ApiConnection &connection);
ApiConnection connectionFromJson(const QJsonObject &object);
QJsonObject proxyToJson(const ApiProxy &proxy);
ApiProxy proxyFromJson(const QJsonObject &object);

// Authentication in files: {"type", ...}; empty for Inherit. Secret values are left out.
QJsonObject authToJson(const ApiAuth &auth);
ApiAuth authFromJson(const QJsonObject &object);

// Extract rules in files.
QJsonArray extractsToJson(const std::vector<ApiExtract> &extracts);
std::vector<ApiExtract> extractsFromJson(const QJsonArray &array);

// Variables in files: [{"name", "value", "secret"}]; a secret one without its value.
QJsonArray variablesToJson(const std::vector<ApiVariable> &variables);
std::vector<ApiVariable> variablesFromJson(const QJsonArray &array);

} // namespace Api

// A node of the API tree: a group with children, or a request.
struct ApiNode
{
    bool group = false;
    ApiDefinition api;            // a request; for a group only `id` and `name` are used
    std::vector<ApiNode> children; // groups only
    std::vector<ApiVariable> variables; // groups only
    bool operator==(const ApiNode &) const = default;

    static ApiNode request(const ApiDefinition &definition);
    static ApiNode makeGroup(const QString &name, std::vector<ApiNode> children = {}, const QString &id = {});
    const QString &id() const { return api.id; }
    const QString &name() const { return api.name; }
};

// The user's API definitions: one JSON file per top-level entry in a folder
// (<data directory>/apis). A top-level entry is a group with everything below it, or a
// single request. Read when first needed, so starting w+ costs nothing.
class ApiStore
{
public:
    // `legacyFile`: the apis.json of the first version; split into the folder once and
    // kept as apis.json.bak.
    explicit ApiStore(QString folder, QString legacyFile = {});

    // The top-level entries in menu order.
    const std::vector<ApiNode> &roots() const;
    // All requests, depth first (for lookups and tests).
    std::vector<ApiDefinition> requests() const;
    const ApiDefinition *find(const QString &id) const;
    // The groups that contain a request, the nearest first (empty for a top-level one).
    std::vector<const ApiNode *> groupsOf(const QString &id) const;
    // Files that could not be read ("file: reason"); they are left alone.
    QStringList problems() const;
    // Replaces everything: one file per top-level entry, named after it; files of entries
    // that are gone are removed (only files this store wrote or read successfully).
    bool save(const std::vector<ApiNode> &roots, QString *error = nullptr);
    QString folder() const { return m_folder; }

    // A file name for a top-level entry: "api-gruppe1.json".
    static QString fileNameFor(const QString &name, const QStringList &taken);
    // One entry in the file format (also the export format).
    static QByteArray toFile(const ApiNode &node, int order);
    // The entries of a file: the format of one entry, or the list of the first version.
    // Ids that clash with `existing` get new ones.
    static std::vector<ApiNode> importFrom(const QString &file, const std::vector<ApiNode> &existing, QString *error = nullptr);
    static bool exportTo(const QString &file, const ApiNode &node, QString *error = nullptr);

private:
    void load() const;
    void migrate() const;

    QString m_folder;
    QString m_legacy;
    mutable bool m_loaded = false;
    mutable std::vector<ApiNode> m_roots;
    mutable QStringList m_problems;
    mutable QHash<QString, QString> m_files; // root id -> its file name
};

} // namespace wplus
