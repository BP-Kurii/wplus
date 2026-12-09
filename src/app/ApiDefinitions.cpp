#include "ApiDefinitions.h"

#include <QCoreApplication>
#include <climits>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMimeDatabase>

#include <optional>
#include <QRandomGenerator>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QUrl>
#include <QUrlQuery>
#include <QUuid>

namespace wplus {

namespace {

constexpr int kFormatVersion = 1;

// Texts of these free functions are translated in the context "wplus::Api".
class ApiText
{
    Q_DECLARE_TR_FUNCTIONS(wplus::Api)
};

const char *typeKey(ApiParameter::Type type)
{
    switch (type) {
    case ApiParameter::Type::Text: return "text";
    case ApiParameter::Type::Integer: return "integer";
    case ApiParameter::Type::Number: return "number";
    case ApiParameter::Type::Boolean: return "boolean";
    }
    return "text";
}

ApiParameter::Type typeFromKey(const QString &key)
{
    if (key == QLatin1String("integer"))
        return ApiParameter::Type::Integer;
    if (key == QLatin1String("number"))
        return ApiParameter::Type::Number;
    if (key == QLatin1String("boolean"))
        return ApiParameter::Type::Boolean;
    return ApiParameter::Type::Text;
}

QString placeholder(const QString &name)
{
    return QLatin1Char('{') + name + QLatin1Char('}');
}

// The value inside a JSON string (without the quotes).
QString jsonEscaped(const QString &value)
{
    const QByteArray quoted = QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact); // ["..."]
    return QString::fromUtf8(quoted.mid(2, quoted.size() - 4));
}

} // namespace

const QStringList &ApiAuth::secretFields()
{
    static const QStringList fields{QStringLiteral("password"), QStringLiteral("token"), QStringLiteral("keyValue"),
                                    QStringLiteral("clientSecret")};
    return fields;
}

QString ApiAuth::secret(const QString &field) const
{
    if (field == QLatin1String("password"))
        return password;
    if (field == QLatin1String("token"))
        return token;
    if (field == QLatin1String("keyValue"))
        return keyValue;
    if (field == QLatin1String("clientSecret"))
        return clientSecret;
    return {};
}

void ApiAuth::setSecret(const QString &field, const QString &value)
{
    if (field == QLatin1String("password"))
        password = value;
    else if (field == QLatin1String("token"))
        token = value;
    else if (field == QLatin1String("keyValue"))
        keyValue = value;
    else if (field == QLatin1String("clientSecret"))
        clientSecret = value;
}

QStringList ApiAuth::usedSecrets() const
{
    switch (kind) {
    case Kind::Basic:
        return {QStringLiteral("password")};
    case Kind::Bearer:
        return {QStringLiteral("token")};
    case Kind::ApiKey:
        return {QStringLiteral("keyValue")};
    case Kind::OAuth2:
        if (grant == Grant::Password)
            return {QStringLiteral("clientSecret"), QStringLiteral("password")};
        return {QStringLiteral("clientSecret")};
    default:
        break;
    }
    return {};
}

std::vector<QString *> ApiAuth::texts()
{
    return {&user, &password, &token, &keyName, &keyValue, &tokenUrl, &authorizationUrl, &clientId, &clientSecret, &scope, &redirectUri};
}

std::vector<const QString *> ApiAuth::texts() const
{
    return {&user, &password, &token, &keyName, &keyValue, &tokenUrl, &authorizationUrl, &clientId, &clientSecret, &scope, &redirectUri};
}

const QStringList &ApiDefinition::methods()
{
    static const QStringList list{QStringLiteral("GET"),   QStringLiteral("POST"),   QStringLiteral("PUT"),
                                  QStringLiteral("PATCH"), QStringLiteral("DELETE"), QStringLiteral("HEAD")};
    return list;
}

bool ApiDefinition::hasBody() const
{
    return method == QLatin1String("POST") || method == QLatin1String("PUT") || method == QLatin1String("PATCH");
}

namespace Api {

QByteArray toJson(const std::vector<ApiDefinition> &definitions)
{
    QJsonArray list;
    for (const ApiDefinition &d : definitions) {
        QJsonArray headers;
        for (const auto &[name, value] : d.headers)
            headers.append(QJsonObject{{QStringLiteral("name"), name}, {QStringLiteral("value"), value}});
        QJsonArray parameters;
        for (const ApiParameter &p : d.parameters) {
            parameters.append(QJsonObject{{QStringLiteral("name"), p.name},
                                          {QStringLiteral("type"), QLatin1String(typeKey(p.type))},
                                          {QStringLiteral("required"), p.required},
                                          {QStringLiteral("pattern"), p.pattern},
                                          {QStringLiteral("default"), p.defaultValue},
                                          {QStringLiteral("description"), p.description}});
        }
        list.append(QJsonObject{{QStringLiteral("id"), d.id},
                                {QStringLiteral("name"), d.name},
                                {QStringLiteral("method"), d.method},
                                {QStringLiteral("url"), d.url},
                                {QStringLiteral("headers"), headers},
                                {QStringLiteral("contentType"), d.contentType},
                                {QStringLiteral("body"), d.body},
                                {QStringLiteral("timeoutSeconds"), d.timeoutSeconds},
                                {QStringLiteral("parameters"), parameters}});
    }
    const QJsonObject root{{QStringLiteral("format"), QStringLiteral("wplus-apis")},
                           {QStringLiteral("version"), kFormatVersion},
                           {QStringLiteral("apis"), list}};
    return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

std::vector<ApiDefinition> fromJson(const QByteArray &json, QString *error)
{
    std::vector<ApiDefinition> definitions;
    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        if (error)
            *error = ApiText::tr("Not a valid JSON file: %1").arg(parseError.errorString());
        return definitions;
    }
    const QJsonObject root = document.object();
    if (root.value(QStringLiteral("format")).toString() != QLatin1String("wplus-apis")) {
        if (error)
            *error = ApiText::tr("The file holds no API definitions of w+.");
        return definitions;
    }
    for (const QJsonValue &value : root.value(QStringLiteral("apis")).toArray()) {
        const QJsonObject o = value.toObject();
        ApiDefinition d;
        d.id = o.value(QStringLiteral("id")).toString();
        d.name = o.value(QStringLiteral("name")).toString();
        d.method = o.value(QStringLiteral("method")).toString(QStringLiteral("GET")).toUpper();
        d.url = o.value(QStringLiteral("url")).toString();
        for (const QJsonValue &h : o.value(QStringLiteral("headers")).toArray())
            d.headers.emplace_back(h.toObject().value(QStringLiteral("name")).toString(),
                                   h.toObject().value(QStringLiteral("value")).toString());
        d.contentType = o.value(QStringLiteral("contentType")).toString(QStringLiteral("application/json"));
        d.body = o.value(QStringLiteral("body")).toString();
        d.timeoutSeconds = std::clamp(o.value(QStringLiteral("timeoutSeconds")).toInt(30), 1, 3600);
        for (const QJsonValue &pv : o.value(QStringLiteral("parameters")).toArray()) {
            const QJsonObject p = pv.toObject();
            ApiParameter parameter;
            parameter.name = p.value(QStringLiteral("name")).toString();
            parameter.type = typeFromKey(p.value(QStringLiteral("type")).toString());
            parameter.required = p.value(QStringLiteral("required")).toBool(true);
            parameter.pattern = p.value(QStringLiteral("pattern")).toString();
            parameter.defaultValue = p.value(QStringLiteral("default")).toString();
            parameter.description = p.value(QStringLiteral("description")).toString();
            d.parameters.push_back(parameter);
        }
        if (d.id.isEmpty())
            d.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        definitions.push_back(d);
    }
    return definitions;
}

QStringList validate(const ApiDefinition &d)
{
    QStringList problems;
    if (d.name.trimmed().isEmpty())
        problems << ApiText::tr("The API needs a name.");
    if (!ApiDefinition::methods().contains(d.method))
        problems << ApiText::tr("Unknown method %1.").arg(d.method);
    const QString url = d.url.trimmed();
    // A {{variable}} at the start (e.g. {{base}}/users) is checked when sending.
    if (!url.startsWith(QLatin1String("http://"), Qt::CaseInsensitive) && !url.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)
        && !url.startsWith(QLatin1String("{{")))
        problems << ApiText::tr("The URL must start with http:// or https://.");
    if (d.hasBody() && d.bodyKind == ApiDefinition::BodyKind::Binary && d.bodyFile.trimmed().isEmpty())
        problems << ApiText::tr("Choose the file to send as the body.");
    for (const ApiFormField &f : d.formFields)
        if (d.hasBody() && f.file && f.value.trimmed().isEmpty())
            problems << ApiText::tr("The file field \"%1\" has no file.").arg(f.name);
    QSet<QString> names;
    static const QRegularExpression identifier(QStringLiteral("^[A-Za-z_][A-Za-z0-9_.-]*$"));
    for (const ApiParameter &p : d.parameters) {
        if (!identifier.match(p.name).hasMatch())
            problems << ApiText::tr("\"%1\" is no valid parameter name (letters, digits, _ . -).").arg(p.name);
        else if (names.contains(p.name))
            problems << ApiText::tr("The parameter \"%1\" exists twice.").arg(p.name);
        names.insert(p.name);
        if (!p.pattern.isEmpty() && !QRegularExpression(p.pattern).isValid())
            problems << ApiText::tr("The pattern of \"%1\" is no valid regular expression.").arg(p.name);
        if (!p.defaultValue.isEmpty())
            if (const QString why = checkValue(p, p.defaultValue); !why.isEmpty())
                problems << ApiText::tr("The default of \"%1\": %2").arg(p.name, why);
    }
    for (const auto &[name, value] : d.headers) {
        if (name.trimmed().isEmpty() || name.contains(QLatin1Char(':')) || name.contains(QLatin1Char(' ')))
            problems << ApiText::tr("\"%1\" is no valid header name.").arg(name);
    }
    return problems;
}

QString checkValue(const ApiParameter &p, const QString &value)
{
    if (value.isEmpty())
        return p.required ? ApiText::tr("A value is required.") : QString();
    switch (p.type) {
    case ApiParameter::Type::Integer: {
        static const QRegularExpression integer(QStringLiteral("^[+-]?\\d+$"));
        if (!integer.match(value).hasMatch())
            return ApiText::tr("A whole number is expected.");
        break;
    }
    case ApiParameter::Type::Number: {
        bool ok = false;
        value.toDouble(&ok);
        if (!ok)
            return ApiText::tr("A number is expected (with a point as decimal separator).");
        break;
    }
    case ApiParameter::Type::Boolean:
        if (value != QLatin1String("true") && value != QLatin1String("false"))
            return ApiText::tr("true or false is expected.");
        break;
    case ApiParameter::Type::Text:
        break;
    }
    if (!p.pattern.isEmpty()) {
        const QRegularExpression pattern(QRegularExpression::anchoredPattern(p.pattern));
        if (pattern.isValid() && !pattern.match(value).hasMatch())
            return ApiText::tr("The value does not match the pattern %1.").arg(p.pattern);
    }
    return {};
}

namespace {

class BodyText
{
    Q_DECLARE_TR_FUNCTIONS(wplus::Api)
};

// The bytes of a body file, or an error.
std::optional<QByteArray> readBodyFile(const QString &path, QString *error)
{
    QFile file(path);
    if (path.trimmed().isEmpty()) {
        if (error)
            *error = BodyText::tr("No file is chosen for the body.");
        return std::nullopt;
    }
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = BodyText::tr("The file %1 cannot be read: %2").arg(QDir::toNativeSeparators(path), file.errorString());
        return std::nullopt;
    }
    if (file.size() > kMaxBodyFileBytes) {
        if (error)
            *error = BodyText::tr("The file %1 is larger than %2 MB.").arg(QDir::toNativeSeparators(path)).arg(kMaxBodyFileBytes / (1024 * 1024));
        return std::nullopt;
    }
    return file.readAll();
}

QByteArray guessedType(const QString &path)
{
    return QMimeDatabase().mimeTypeForFile(path).name().toUtf8();
}

// A name in a Content-Disposition header (quotes and line breaks escaped as browsers do).
QByteArray dispositionName(const QString &name)
{
    QByteArray bytes = name.toUtf8();
    bytes.replace('"', "%22").replace('\r', "%0D").replace('\n', "%0A");
    return bytes;
}

} // namespace

QByteArray multipartBody(const std::vector<ApiFormField> &fields, const QByteArray &boundary, QString *error)
{
    QByteArray body;
    for (const ApiFormField &f : fields) {
        if (f.name.isEmpty())
            continue;
        body += "--" + boundary + "\r\nContent-Disposition: form-data; name=\"" + dispositionName(f.name) + '"';
        if (f.file) {
            const std::optional<QByteArray> data = readBodyFile(f.value, error);
            if (!data)
                return {};
            body += "; filename=\"" + dispositionName(QFileInfo(f.value).fileName()) + "\"\r\nContent-Type: "
                    + (f.contentType.isEmpty() ? guessedType(f.value) : f.contentType.toUtf8()) + "\r\n\r\n" + *data + "\r\n";
        } else {
            body += "\r\n\r\n" + f.value.toUtf8() + "\r\n";
        }
    }
    return body + "--" + boundary + "--\r\n";
}

ApiRequest build(const ApiDefinition &d, const QMap<QString, QString> &values)
{
    ApiRequest request;
    request.method = d.method;
    const bool json = d.contentType.contains(QLatin1String("json"), Qt::CaseInsensitive);
    QString url = d.url.trimmed();
    QString body = d.hasBody() ? d.body : QString();
    std::vector<ApiFormField> fields = d.hasBody() ? d.formFields : std::vector<ApiFormField>{};
    QString bodyFile = d.hasBody() ? d.bodyFile : QString();
    std::vector<std::pair<QString, QString>> headers = d.headers;
    QUrlQuery extra;
    for (const ApiParameter &p : d.parameters) {
        const QString value = values.value(p.name, p.defaultValue);
        const QString key = placeholder(p.name);
        bool used = false;
        for (ApiFormField &f : fields) {
            for (QString *text : {&f.name, &f.value}) {
                if (text->contains(key)) {
                    text->replace(key, value);
                    used = true;
                }
            }
        }
        if (bodyFile.contains(key)) {
            bodyFile.replace(key, value);
            used = true;
        }
        if (url.contains(key)) {
            url.replace(key, QString::fromUtf8(QUrl::toPercentEncoding(value)));
            used = true;
        }
        for (auto &[name, headerValue] : headers) {
            if (headerValue.contains(key)) {
                headerValue.replace(key, value);
                used = true;
            }
        }
        if (d.bodyKind == ApiDefinition::BodyKind::Raw && body.contains(key)) {
            body.replace(key, json && p.type == ApiParameter::Type::Text ? jsonEscaped(value) : value);
            used = true;
        }
        if (!used && !value.isEmpty())
            extra.addQueryItem(p.name, value);
    }
    if (!extra.isEmpty()) {
        const QString items = extra.toString(QUrl::FullyEncoded);
        const qsizetype fragment = url.indexOf(QLatin1Char('#'));
        const QString base = fragment >= 0 ? url.left(fragment) : url;
        url = base + (base.contains(QLatin1Char('?')) ? QLatin1String("&") : QLatin1String("?")) + items
              + (fragment >= 0 ? url.mid(fragment) : QString());
    }
    request.url = url;
    for (const auto &[name, value] : headers) {
        if (!name.trimmed().isEmpty())
            request.headers.emplace_back(name.trimmed().toUtf8(), value.toUtf8());
    }
    if (d.hasBody()) {
        QByteArray type = d.contentType.toUtf8();
        switch (d.bodyKind) {
        case ApiDefinition::BodyKind::Raw:
            request.body = body.toUtf8();
            break;
        case ApiDefinition::BodyKind::Form: {
            std::vector<std::pair<QString, QString>> pairs;
            for (const ApiFormField &f : fields)
                if (!f.name.isEmpty())
                    pairs.emplace_back(f.name, f.value);
            QByteArray encoded;
            for (const auto &[name, value] : pairs)
                encoded += (encoded.isEmpty() ? "" : "&") + QUrl::toPercentEncoding(name) + '=' + QUrl::toPercentEncoding(value);
            request.body = encoded;
            type = "application/x-www-form-urlencoded";
            break;
        }
        case ApiDefinition::BodyKind::Multipart: {
            // The boundary must not occur in the data: random, long enough.
            const QByteArray boundary = "----wplus" + QByteArray::number(QRandomGenerator::system()->generate64(), 36)
                                        + QByteArray::number(QRandomGenerator::system()->generate64(), 36);
            request.body = multipartBody(fields, boundary, &request.error);
            type = "multipart/form-data; boundary=" + boundary;
            // Its boundary is part of the type: a Content-Type header of the request cannot fit.
            std::erase_if(request.headers, [](const auto &h) { return h.first.compare("content-type", Qt::CaseInsensitive) == 0; });
            break;
        }
        case ApiDefinition::BodyKind::Binary:
            if (const std::optional<QByteArray> data = readBodyFile(bodyFile, &request.error))
                request.body = *data;
            if (type.isEmpty())
                type = guessedType(bodyFile);
            break;
        }
        bool hasType = false;
        for (const auto &[name, value] : request.headers)
            hasType = hasType || name.compare("content-type", Qt::CaseInsensitive) == 0;
        if (!hasType && !type.isEmpty())
            request.headers.emplace_back("Content-Type", type);
    }
    return request;
}

namespace {

const std::pair<ApiAuth::Kind, const char *> kAuthKinds[] = {{ApiAuth::Kind::None, "none"},     {ApiAuth::Kind::Basic, "basic"},
                                                             {ApiAuth::Kind::Bearer, "bearer"}, {ApiAuth::Kind::ApiKey, "apiKey"},
                                                             {ApiAuth::Kind::OAuth2, "oauth2"}};
const std::pair<ApiAuth::Grant, const char *> kGrants[] = {{ApiAuth::Grant::ClientCredentials, "clientCredentials"},
                                                           {ApiAuth::Grant::Password, "password"},
                                                           {ApiAuth::Grant::AuthorizationCode, "authorizationCode"}};

} // namespace

QJsonObject connectionToJson(const ApiConnection &c)
{
    QJsonObject o;
    if (c.certificates == ApiConnection::Certificates::Verify)
        o.insert(QStringLiteral("certificates"), QStringLiteral("verify"));
    else if (c.certificates == ApiConnection::Certificates::TrustFirst)
        o.insert(QStringLiteral("certificates"), QStringLiteral("trustFirst"));
    if (!c.clientCertificate.isEmpty())
        o.insert(QStringLiteral("clientCertificate"), c.clientCertificate);
    if (!c.clientKey.isEmpty())
        o.insert(QStringLiteral("clientKey"), c.clientKey);
    if (c.passwordStored && !c.clientCertificate.isEmpty())
        o.insert(QStringLiteral("passwordStored"), true);
    return o;
}

ApiConnection connectionFromJson(const QJsonObject &o)
{
    ApiConnection c;
    const QString certificates = o.value(QStringLiteral("certificates")).toString();
    if (certificates == QLatin1String("verify"))
        c.certificates = ApiConnection::Certificates::Verify;
    else if (certificates == QLatin1String("trustFirst"))
        c.certificates = ApiConnection::Certificates::TrustFirst;
    c.clientCertificate = o.value(QStringLiteral("clientCertificate")).toString();
    c.clientKey = o.value(QStringLiteral("clientKey")).toString();
    c.passwordStored = o.value(QStringLiteral("passwordStored")).toBool();
    return c;
}

QJsonObject proxyToJson(const ApiProxy &p)
{
    static const char *const kinds[] = {"inherit", "system", "none", "http", "socks5"};
    if (p.kind == ApiProxy::Kind::Inherit)
        return {};
    QJsonObject o{{QStringLiteral("kind"), QLatin1String(kinds[int(p.kind)])}};
    if (p.kind == ApiProxy::Kind::Http || p.kind == ApiProxy::Kind::Socks5) {
        o.insert(QStringLiteral("host"), p.host);
        o.insert(QStringLiteral("port"), p.port);
        if (!p.user.isEmpty())
            o.insert(QStringLiteral("user"), p.user);
        if (p.passwordStored)
            o.insert(QStringLiteral("passwordStored"), true);
    }
    return o;
}

ApiProxy proxyFromJson(const QJsonObject &o)
{
    ApiProxy p;
    const QString kind = o.value(QStringLiteral("kind")).toString();
    p.kind = kind == QLatin1String("system") ? ApiProxy::Kind::System
             : kind == QLatin1String("none") ? ApiProxy::Kind::None
             : kind == QLatin1String("http") ? ApiProxy::Kind::Http
             : kind == QLatin1String("socks5") ? ApiProxy::Kind::Socks5
                                               : ApiProxy::Kind::Inherit;
    p.host = o.value(QStringLiteral("host")).toString();
    p.port = std::clamp(o.value(QStringLiteral("port")).toInt(8080), 1, 65535);
    p.user = o.value(QStringLiteral("user")).toString();
    p.passwordStored = o.value(QStringLiteral("passwordStored")).toBool();
    return p;
}

QJsonObject authToJson(const ApiAuth &a)
{
    QJsonObject o;
    for (const auto &[kind, key] : kAuthKinds)
        if (kind == a.kind)
            o.insert(QStringLiteral("type"), QLatin1String(key));
    if (o.isEmpty()) // Inherit
        return o;
    const auto text = [&o](const char *key, const QString &value) {
        if (!value.isEmpty())
            o.insert(QLatin1String(key), value);
    };
    switch (a.kind) {
    case ApiAuth::Kind::Basic:
        text("user", a.user);
        break;
    case ApiAuth::Kind::ApiKey:
        text("keyName", a.keyName);
        o.insert(QStringLiteral("keyInQuery"), a.keyInQuery);
        break;
    case ApiAuth::Kind::OAuth2:
        for (const auto &[grant, key] : kGrants)
            if (grant == a.grant)
                o.insert(QStringLiteral("grant"), QLatin1String(key));
        text("tokenUrl", a.tokenUrl);
        text("authorizationUrl", a.authorizationUrl);
        text("clientId", a.clientId);
        text("scope", a.scope);
        text("user", a.user);
        text("redirectUri", a.redirectUri);
        o.insert(QStringLiteral("clientSecretInBody"), a.clientSecretInBody);
        break;
    default:
        break;
    }
    // Only which secrets are stored, never their values.
    QStringList stored;
    for (const QString &field : a.storedSecrets)
        if (a.usedSecrets().contains(field))
            stored << field;
    if (!stored.isEmpty())
        o.insert(QStringLiteral("secrets"), QJsonArray::fromStringList(stored));
    return o;
}

ApiAuth authFromJson(const QJsonObject &o)
{
    ApiAuth a;
    const QString type = o.value(QStringLiteral("type")).toString();
    for (const auto &[kind, key] : kAuthKinds)
        if (type == QLatin1String(key))
            a.kind = kind;
    if (a.kind == ApiAuth::Kind::Inherit)
        return a;
    const QString grant = o.value(QStringLiteral("grant")).toString();
    for (const auto &[g, key] : kGrants)
        if (grant == QLatin1String(key))
            a.grant = g;
    a.user = o.value(QStringLiteral("user")).toString();
    a.keyName = o.value(QStringLiteral("keyName")).toString(a.keyName);
    a.keyInQuery = o.value(QStringLiteral("keyInQuery")).toBool();
    a.tokenUrl = o.value(QStringLiteral("tokenUrl")).toString();
    a.authorizationUrl = o.value(QStringLiteral("authorizationUrl")).toString();
    a.clientId = o.value(QStringLiteral("clientId")).toString();
    a.scope = o.value(QStringLiteral("scope")).toString();
    a.redirectUri = o.value(QStringLiteral("redirectUri")).toString(a.redirectUri);
    a.clientSecretInBody = o.value(QStringLiteral("clientSecretInBody")).toBool();
    for (const QJsonValue &field : o.value(QStringLiteral("secrets")).toArray())
        if (ApiAuth::secretFields().contains(field.toString()))
            a.storedSecrets << field.toString();
    return a;
}

QJsonArray extractsToJson(const std::vector<ApiExtract> &extracts)
{
    static const char *const sources[] = {"jsonPath", "xPath", "header", "regex"};
    static const char *const targets[] = {"session", "environment", "global"};
    QJsonArray array;
    for (const ApiExtract &e : extracts) {
        QJsonObject o{{QStringLiteral("source"), QLatin1String(sources[int(e.source)])},
                      {QStringLiteral("expression"), e.expression},
                      {QStringLiteral("variable"), e.variable},
                      {QStringLiteral("target"), QLatin1String(targets[int(e.target)])},
                      {QStringLiteral("secret"), e.secret}};
        if (!e.lifetime.isEmpty())
            o.insert(QStringLiteral("lifetime"), e.lifetime);
        array.append(o);
    }
    return array;
}

std::vector<ApiExtract> extractsFromJson(const QJsonArray &array)
{
    std::vector<ApiExtract> extracts;
    for (const QJsonValue &item : array) {
        const QJsonObject o = item.toObject();
        ApiExtract e;
        const QString source = o.value(QStringLiteral("source")).toString();
        e.source = source == QLatin1String("xPath")    ? ApiExtract::Source::XPath
                   : source == QLatin1String("header") ? ApiExtract::Source::Header
                   : source == QLatin1String("regex")  ? ApiExtract::Source::Regex
                                                       : ApiExtract::Source::JsonPath;
        const QString target = o.value(QStringLiteral("target")).toString();
        e.target = target == QLatin1String("environment") ? ApiExtract::Target::Environment
                   : target == QLatin1String("global")    ? ApiExtract::Target::Global
                                                          : ApiExtract::Target::Session;
        e.expression = o.value(QStringLiteral("expression")).toString();
        e.variable = o.value(QStringLiteral("variable")).toString();
        e.secret = o.value(QStringLiteral("secret")).toBool(true);
        e.lifetime = o.value(QStringLiteral("lifetime")).toString();
        if (!e.variable.isEmpty())
            extracts.push_back(e);
    }
    return extracts;
}

QJsonArray variablesToJson(const std::vector<ApiVariable> &variables)
{
    QJsonArray array;
    for (const ApiVariable &v : variables) {
        QJsonObject o{{QStringLiteral("name"), v.name}};
        if (v.expires.isValid())
            o.insert(QStringLiteral("expires"), v.expires.toUTC().toString(Qt::ISODate));
        if (v.secret)
            o.insert(QStringLiteral("secret"), true); // the value is in the secret store
        else
            o.insert(QStringLiteral("value"), v.value);
        array.append(o);
    }
    return array;
}

std::vector<ApiVariable> variablesFromJson(const QJsonArray &array)
{
    std::vector<ApiVariable> variables;
    for (const QJsonValue &item : array) {
        const QJsonObject o = item.toObject();
        ApiVariable v;
        v.name = o.value(QStringLiteral("name")).toString();
        v.secret = o.value(QStringLiteral("secret")).toBool();
        v.expires = QDateTime::fromString(o.value(QStringLiteral("expires")).toString(), Qt::ISODate);
        if (!v.secret) // a value next to "secret" (written by hand) is not taken
            v.value = o.value(QStringLiteral("value")).toString();
        if (!v.name.isEmpty())
            variables.push_back(v);
    }
    return variables;
}

QString formatOf(const QByteArray &contentType, const QByteArray &body)
{
    const QByteArray type = contentType.toLower();
    if (type.contains("json"))
        return QStringLiteral("json");
    if (type.contains("html"))
        return QStringLiteral("html");
    if (type.contains("xml"))
        return QStringLiteral("xml");
    if (type.contains("yaml"))
        return QStringLiteral("yaml");
    // By the content: the first character that is not a space.
    for (const char c : body) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
            continue;
        if (c == '{' || c == '[')
            return QStringLiteral("json");
        if (c == '<')
            return body.left(512).toLower().contains("<html") || body.left(512).toLower().contains("<!doctype html")
                       ? QStringLiteral("html")
                       : QStringLiteral("xml");
        break;
    }
    return {};
}

} // namespace Api

// ---------------------------------------------------------------- tree

namespace {

QJsonObject requestToJson(const ApiDefinition &d)
{
    QJsonArray headers;
    for (const auto &[name, value] : d.headers)
        headers.append(QJsonObject{{QStringLiteral("name"), name}, {QStringLiteral("value"), value}});
    QJsonArray parameters;
    for (const ApiParameter &p : d.parameters) {
        parameters.append(QJsonObject{{QStringLiteral("name"), p.name},
                                      {QStringLiteral("type"), QLatin1String(typeKey(p.type))},
                                      {QStringLiteral("required"), p.required},
                                      {QStringLiteral("pattern"), p.pattern},
                                      {QStringLiteral("default"), p.defaultValue},
                                      {QStringLiteral("description"), p.description}});
    }
    QJsonObject request{{QStringLiteral("type"), QStringLiteral("request")},
                        {QStringLiteral("id"), d.id},
                        {QStringLiteral("name"), d.name},
                        {QStringLiteral("method"), d.method},
                        {QStringLiteral("url"), d.url},
                        {QStringLiteral("headers"), headers},
                        {QStringLiteral("contentType"), d.contentType},
                        {QStringLiteral("body"), d.body},
                        {QStringLiteral("timeoutSeconds"), d.timeoutSeconds},
                        {QStringLiteral("parameters"), parameters}};
    if (const QJsonObject auth = Api::authToJson(d.auth); !auth.isEmpty())
        request.insert(QStringLiteral("auth"), auth);
    if (const QJsonObject connection = Api::connectionToJson(d.connection); !connection.isEmpty())
        request.insert(QStringLiteral("connection"), connection);
    if (!d.extracts.empty())
        request.insert(QStringLiteral("extracts"), Api::extractsToJson(d.extracts));
    if (!d.needs.isEmpty())
        request.insert(QStringLiteral("needs"), d.needs);
    static const char *const kinds[] = {"raw", "form", "multipart", "binary"};
    if (d.bodyKind != ApiDefinition::BodyKind::Raw)
        request.insert(QStringLiteral("bodyKind"), QLatin1String(kinds[int(d.bodyKind)]));
    if (!d.formFields.empty()) {
        QJsonArray form;
        for (const ApiFormField &f : d.formFields) {
            QJsonObject o{{QStringLiteral("name"), f.name}, {QStringLiteral("value"), f.value}};
            if (f.file)
                o.insert(QStringLiteral("file"), true);
            if (!f.contentType.isEmpty())
                o.insert(QStringLiteral("contentType"), f.contentType);
            form.append(o);
        }
        request.insert(QStringLiteral("form"), form);
    }
    if (!d.bodyFile.isEmpty())
        request.insert(QStringLiteral("bodyFile"), d.bodyFile);
    return request;
}

ApiDefinition requestFromJson(const QJsonObject &o)
{
    ApiDefinition d;
    d.id = o.value(QStringLiteral("id")).toString();
    d.name = o.value(QStringLiteral("name")).toString();
    d.method = o.value(QStringLiteral("method")).toString(QStringLiteral("GET")).toUpper();
    d.url = o.value(QStringLiteral("url")).toString();
    for (const QJsonValue &h : o.value(QStringLiteral("headers")).toArray())
        d.headers.emplace_back(h.toObject().value(QStringLiteral("name")).toString(),
                               h.toObject().value(QStringLiteral("value")).toString());
    d.contentType = o.value(QStringLiteral("contentType")).toString(QStringLiteral("application/json"));
    d.body = o.value(QStringLiteral("body")).toString();
    d.timeoutSeconds = std::clamp(o.value(QStringLiteral("timeoutSeconds")).toInt(30), 1, 3600);
    for (const QJsonValue &pv : o.value(QStringLiteral("parameters")).toArray()) {
        const QJsonObject p = pv.toObject();
        ApiParameter parameter;
        parameter.name = p.value(QStringLiteral("name")).toString();
        parameter.type = typeFromKey(p.value(QStringLiteral("type")).toString());
        parameter.required = p.value(QStringLiteral("required")).toBool(true);
        parameter.pattern = p.value(QStringLiteral("pattern")).toString();
        parameter.defaultValue = p.value(QStringLiteral("default")).toString();
        parameter.description = p.value(QStringLiteral("description")).toString();
        d.parameters.push_back(parameter);
    }
    d.auth = Api::authFromJson(o.value(QStringLiteral("auth")).toObject());
    d.connection = Api::connectionFromJson(o.value(QStringLiteral("connection")).toObject());
    d.extracts = Api::extractsFromJson(o.value(QStringLiteral("extracts")).toArray());
    d.needs = o.value(QStringLiteral("needs")).toString();
    const QString kind = o.value(QStringLiteral("bodyKind")).toString();
    d.bodyKind = kind == QLatin1String("form")        ? ApiDefinition::BodyKind::Form
                 : kind == QLatin1String("multipart") ? ApiDefinition::BodyKind::Multipart
                 : kind == QLatin1String("binary")    ? ApiDefinition::BodyKind::Binary
                                                      : ApiDefinition::BodyKind::Raw;
    for (const QJsonValue &item : o.value(QStringLiteral("form")).toArray()) {
        const QJsonObject f = item.toObject();
        d.formFields.push_back({f.value(QStringLiteral("name")).toString(), f.value(QStringLiteral("value")).toString(),
                                f.value(QStringLiteral("file")).toBool(), f.value(QStringLiteral("contentType")).toString()});
    }
    d.bodyFile = o.value(QStringLiteral("bodyFile")).toString();
    if (d.id.isEmpty())
        d.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    return d;
}

QJsonObject nodeToJson(const ApiNode &node)
{
    if (!node.group)
        return requestToJson(node.api);
    QJsonArray items;
    for (const ApiNode &child : node.children)
        items.append(nodeToJson(child));
    QJsonObject group{{QStringLiteral("type"), QStringLiteral("group")},
                      {QStringLiteral("id"), node.id()},
                      {QStringLiteral("name"), node.name()},
                      {QStringLiteral("items"), items}};
    if (!node.variables.empty())
        group.insert(QStringLiteral("variables"), Api::variablesToJson(node.variables));
    if (const QJsonObject auth = Api::authToJson(node.api.auth); !auth.isEmpty())
        group.insert(QStringLiteral("auth"), auth);
    if (const QJsonObject connection = Api::connectionToJson(node.api.connection); !connection.isEmpty())
        group.insert(QStringLiteral("connection"), connection);
    return group;
}

ApiNode nodeFromJson(const QJsonObject &o)
{
    if (o.value(QStringLiteral("type")).toString() != QLatin1String("group"))
        return ApiNode::request(requestFromJson(o));
    std::vector<ApiNode> children;
    for (const QJsonValue &item : o.value(QStringLiteral("items")).toArray())
        children.push_back(nodeFromJson(item.toObject()));
    ApiNode group = ApiNode::makeGroup(o.value(QStringLiteral("name")).toString(), std::move(children),
                                       o.value(QStringLiteral("id")).toString());
    group.variables = Api::variablesFromJson(o.value(QStringLiteral("variables")).toArray());
    group.api.auth = Api::authFromJson(o.value(QStringLiteral("auth")).toObject());
    group.api.connection = Api::connectionFromJson(o.value(QStringLiteral("connection")).toObject());
    return group;
}

void collectRequests(const ApiNode &node, std::vector<ApiDefinition> &out)
{
    if (!node.group)
        out.push_back(node.api);
    for (const ApiNode &child : node.children)
        collectRequests(child, out);
}

const ApiDefinition *findIn(const std::vector<ApiNode> &nodes, const QString &id)
{
    for (const ApiNode &node : nodes) {
        if (!node.group && node.id() == id)
            return &node.api;
        if (const ApiDefinition *found = findIn(node.children, id))
            return found;
    }
    return nullptr;
}

bool groupsIn(const std::vector<ApiNode> &nodes, const QString &id, std::vector<const ApiNode *> &path)
{
    for (const ApiNode &node : nodes) {
        if (!node.group) {
            if (node.id() == id)
                return true;
            continue;
        }
        path.push_back(&node);
        if (groupsIn(node.children, id, path))
            return true;
        path.pop_back();
    }
    return false;
}

void collectIds(const ApiNode &node, QSet<QString> &ids)
{
    ids.insert(node.id());
    for (const ApiNode &child : node.children)
        collectIds(child, ids);
}

void renewClashingIds(ApiNode &node, QSet<QString> &ids)
{
    if (node.api.id.isEmpty() || ids.contains(node.api.id))
        node.api.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    ids.insert(node.api.id);
    for (ApiNode &child : node.children)
        renewClashingIds(child, ids);
}

} // namespace

ApiNode ApiNode::request(const ApiDefinition &definition)
{
    ApiNode node;
    node.api = definition;
    return node;
}

ApiNode ApiNode::makeGroup(const QString &name, std::vector<ApiNode> children, const QString &id)
{
    ApiNode node;
    node.group = true;
    node.api.id = id.isEmpty() ? QUuid::createUuid().toString(QUuid::WithoutBraces) : id;
    node.api.name = name;
    node.children = std::move(children);
    return node;
}

// ---------------------------------------------------------------- store

ApiStore::ApiStore(QString folder, QString legacyFile)
    : m_folder(std::move(folder))
    , m_legacy(std::move(legacyFile))
{
}

QString ApiStore::fileNameFor(const QString &name, const QStringList &taken)
{
    QString base = name.trimmed().toLower();
    base.replace(QStringLiteral("ä"), QStringLiteral("ae")).replace(QStringLiteral("ö"), QStringLiteral("oe"));
    base.replace(QStringLiteral("ü"), QStringLiteral("ue")).replace(QStringLiteral("ß"), QStringLiteral("ss"));
    static const QRegularExpression unsafe(QStringLiteral("[^a-z0-9._-]+"));
    base.replace(unsafe, QStringLiteral("-"));
    static const QRegularExpression dashes(QStringLiteral("-{2,}"));
    base.replace(dashes, QStringLiteral("-"));
    while (base.startsWith(QLatin1Char('-')) || base.startsWith(QLatin1Char('.')))
        base.remove(0, 1);
    while (base.endsWith(QLatin1Char('-')) || base.endsWith(QLatin1Char('.')))
        base.chop(1);
    if (base.isEmpty())
        base = QStringLiteral("api");
    base = base.left(80);
    QString file = base + QStringLiteral(".json");
    for (int n = 2; taken.contains(file, Qt::CaseInsensitive); ++n)
        file = QStringLiteral("%1-%2.json").arg(base).arg(n);
    return file;
}

QByteArray ApiStore::toFile(const ApiNode &node, int order)
{
    const QJsonObject root{{QStringLiteral("format"), QStringLiteral("wplus-api")},
                           {QStringLiteral("version"), 2},
                           {QStringLiteral("order"), order},
                           {QStringLiteral("item"), nodeToJson(node)}};
    return QJsonDocument(root).toJson(QJsonDocument::Indented); // keys sorted: readable diffs
}

void ApiStore::migrate() const
{
    // The first version kept every API in one file: each becomes a top-level request file.
    if (m_legacy.isEmpty() || !QFileInfo::exists(m_legacy) || QFileInfo::exists(m_folder))
        return;
    QFile legacy(m_legacy);
    if (!legacy.open(QIODevice::ReadOnly))
        return;
    QString error;
    const std::vector<ApiDefinition> old = Api::fromJson(legacy.readAll(), &error);
    legacy.close();
    if (!error.isEmpty())
        return; // left alone; nothing is lost
    std::vector<ApiNode> roots;
    for (const ApiDefinition &d : old)
        roots.push_back(ApiNode::request(d));
    ApiStore target(m_folder);
    if (target.save(roots)) {
        QFile::remove(m_legacy + QStringLiteral(".bak"));
        QFile::rename(m_legacy, m_legacy + QStringLiteral(".bak"));
    }
}

void ApiStore::load() const
{
    if (m_loaded)
        return;
    m_loaded = true;
    migrate();
    struct Entry
    {
        int order;
        ApiNode node;
        QString file;
    };
    std::vector<Entry> entries;
    const QDir dir(m_folder);
    for (const QString &name : dir.entryList({QStringLiteral("*.json")}, QDir::Files, QDir::Name)) {
        QFile file(dir.filePath(name));
        if (!file.open(QIODevice::ReadOnly)) {
            m_problems << QStringLiteral("%1: %2").arg(name, file.errorString());
            continue;
        }
        QJsonParseError parseError{};
        const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
        const QJsonObject root = document.object();
        if (parseError.error != QJsonParseError::NoError || root.value(QStringLiteral("format")).toString() != QLatin1String("wplus-api")) {
            m_problems << QStringLiteral("%1: %2").arg(name, parseError.error != QJsonParseError::NoError
                                                                ? parseError.errorString()
                                                                : ApiText::tr("not an API file of w+"));
            continue;
        }
        entries.push_back({root.value(QStringLiteral("order")).toInt(INT_MAX), nodeFromJson(root.value(QStringLiteral("item")).toObject()), name});
    }
    std::stable_sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b) {
        return a.order != b.order ? a.order < b.order : QString::compare(a.node.name(), b.node.name(), Qt::CaseInsensitive) < 0;
    });
    QSet<QString> ids;
    for (Entry &entry : entries) {
        renewClashingIds(entry.node, ids); // a copied file keeps its ids: they must stay unique
        m_files.insert(entry.node.id(), entry.file);
        m_roots.push_back(std::move(entry.node));
    }
}

const std::vector<ApiNode> &ApiStore::roots() const
{
    load();
    return m_roots;
}

std::vector<ApiDefinition> ApiStore::requests() const
{
    std::vector<ApiDefinition> all;
    for (const ApiNode &node : roots())
        collectRequests(node, all);
    return all;
}

const ApiDefinition *ApiStore::find(const QString &id) const
{
    return findIn(roots(), id);
}

std::vector<const ApiNode *> ApiStore::groupsOf(const QString &id) const
{
    std::vector<const ApiNode *> path;
    if (!groupsIn(roots(), id, path))
        return {};
    return {path.rbegin(), path.rend()};
}

QStringList ApiStore::problems() const
{
    load();
    return m_problems;
}

bool ApiStore::save(const std::vector<ApiNode> &roots, QString *error)
{
    load();
    if (!QDir().mkpath(m_folder)) {
        if (error)
            *error = ApiText::tr("The folder %1 cannot be created.").arg(QDir::toNativeSeparators(m_folder));
        return false;
    }
    const QDir dir(m_folder);
    // Files of broken entries are taken: they are never overwritten.
    QStringList taken;
    for (const QString &problem : std::as_const(m_problems))
        taken << problem.section(QStringLiteral(": "), 0, 0);
    QHash<QString, QString> files;
    for (int i = 0; i < int(roots.size()); ++i) {
        const ApiNode &node = roots[size_t(i)];
        // An entry keeps its file while the file still fits its name ("api5.json" or
        // "api5-2.json"); a new name gets a new file (the old one is removed below).
        const QString preferred = fileNameFor(node.name(), {});
        const QRegularExpression numbered(QStringLiteral("^%1-\\d+\\.json$").arg(QRegularExpression::escape(preferred.chopped(5))),
                                          QRegularExpression::CaseInsensitiveOption);
        QString name = m_files.value(node.id());
        const bool fits = !name.isEmpty() && (name.compare(preferred, Qt::CaseInsensitive) == 0 || numbered.match(name).hasMatch());
        if (!fits || taken.contains(name, Qt::CaseInsensitive))
            name = fileNameFor(node.name(), taken);
        taken << name;
        QSaveFile file(dir.filePath(name));
        if (!file.open(QIODevice::WriteOnly) || file.write(toFile(node, i)) < 0 || !file.commit()) {
            if (error)
                *error = file.errorString();
            return false;
        }
        files.insert(node.id(), name);
    }
    // Files of entries that are gone (deleted or renamed).
    for (auto it = m_files.cbegin(); it != m_files.cend(); ++it) {
        if (!taken.contains(it.value(), Qt::CaseInsensitive))
            QFile::remove(dir.filePath(it.value()));
    }
    m_files = files;
    m_roots = roots;
    return true;
}

std::vector<ApiNode> ApiStore::importFrom(const QString &path, const std::vector<ApiNode> &existing, QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = file.errorString();
        return {};
    }
    const QByteArray data = file.readAll();
    std::vector<ApiNode> imported;
    const QJsonObject root = QJsonDocument::fromJson(data).object();
    if (root.value(QStringLiteral("format")).toString() == QLatin1String("wplus-api")) {
        imported.push_back(nodeFromJson(root.value(QStringLiteral("item")).toObject()));
    } else {
        for (const ApiDefinition &d : Api::fromJson(data, error)) // the list of the first version
            imported.push_back(ApiNode::request(d));
    }
    QSet<QString> ids;
    for (const ApiNode &node : existing)
        collectIds(node, ids);
    for (ApiNode &node : imported)
        renewClashingIds(node, ids);
    return imported;
}

bool ApiStore::exportTo(const QString &path, const ApiNode &node, QString *error)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(toFile(node, 0)) < 0 || !file.commit()) {
        if (error)
            *error = file.errorString();
        return false;
    }
    return true;
}

} // namespace wplus
