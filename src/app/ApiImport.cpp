#include "ApiImport.h"

#include "core/YamlReader.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QUrl>
#include <QUuid>

#include <functional>

namespace wplus {

namespace {

class ImportText
{
    Q_DECLARE_TR_FUNCTIONS(wplus::ApiImport)
};

QString newId()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

QJsonValue parse(const QByteArray &data, QString *error)
{
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(data, &parseError);
    if (!document.isNull())
        return document.isObject() ? QJsonValue(document.object()) : QJsonValue(document.array());
    // Not JSON: YAML (OpenAPI files often are).
    QString yamlError;
    const QJsonValue value = readYaml(data, &yamlError);
    if (!yamlError.isEmpty() && error)
        *error = yamlError;
    return value;
}

int countRequests(const std::vector<ApiNode> &nodes)
{
    int count = 0;
    for (const ApiNode &node : nodes)
        count += node.group ? countRequests(node.children) : 1;
    return count;
}

// "Content-Type" headers move into the content type field (as with cURL).
void takeContentType(ApiDefinition &d)
{
    for (auto it = d.headers.begin(); it != d.headers.end(); ++it) {
        if (it->first.compare(QLatin1String("content-type"), Qt::CaseInsensitive) == 0) {
            d.contentType = it->second;
            d.headers.erase(it);
            return;
        }
    }
}

QString typeFromLanguage(const QString &language)
{
    if (language == QLatin1String("json"))
        return QStringLiteral("application/json");
    if (language == QLatin1String("xml"))
        return QStringLiteral("application/xml");
    if (language == QLatin1String("html"))
        return QStringLiteral("text/html");
    if (language == QLatin1String("javascript"))
        return QStringLiteral("application/javascript");
    return QStringLiteral("text/plain");
}

bool supportedMethod(const QString &method)
{
    return ApiDefinition::methods().contains(method);
}

// ---------------------------------------------------------------- Postman

class PostmanReader
{
public:
    explicit PostmanReader(ApiImportResult &result)
        : m_result(result)
    {
    }

    // Postman keeps values as {key, value} lists.
    static QString valueOf(const QJsonArray &list, const QString &key)
    {
        for (const QJsonValue &item : list)
            if (item.toObject().value(QStringLiteral("key")).toString() == key)
                return item.toObject().value(QStringLiteral("value")).toVariant().toString();
        return {};
    }

    ApiAuth auth(const QJsonValue &value, const QString &ownerId, const QString &where)
    {
        ApiAuth a;
        if (!value.isObject())
            return a; // no "auth": inherited
        const QJsonObject o = value.toObject();
        const QString type = o.value(QStringLiteral("type")).toString();
        const QJsonArray fields = o.value(type).toArray();
        const auto secret = [&](const QString &field, const QString &text) {
            if (!text.isEmpty()) {
                m_result.authSecrets[ownerId].insert(field, text);
                a.storedSecrets << field;
            }
        };
        if (type == QLatin1String("noauth")) {
            a.kind = ApiAuth::Kind::None;
        } else if (type == QLatin1String("inherit")) {
            a.kind = ApiAuth::Kind::Inherit;
        } else if (type == QLatin1String("basic")) {
            a.kind = ApiAuth::Kind::Basic;
            a.user = valueOf(fields, QStringLiteral("username"));
            secret(QStringLiteral("password"), valueOf(fields, QStringLiteral("password")));
        } else if (type == QLatin1String("bearer")) {
            a.kind = ApiAuth::Kind::Bearer;
            secret(QStringLiteral("token"), valueOf(fields, QStringLiteral("token")));
        } else if (type == QLatin1String("apikey")) {
            a.kind = ApiAuth::Kind::ApiKey;
            a.keyName = valueOf(fields, QStringLiteral("key"));
            a.keyInQuery = valueOf(fields, QStringLiteral("in")) == QLatin1String("query");
            secret(QStringLiteral("keyValue"), valueOf(fields, QStringLiteral("value")));
        } else if (type == QLatin1String("oauth2")) {
            a.kind = ApiAuth::Kind::OAuth2;
            const QString grant = valueOf(fields, QStringLiteral("grant_type"));
            a.grant = grant == QLatin1String("password_credentials")      ? ApiAuth::Grant::Password
                      : grant.startsWith(QLatin1String("authorization_code")) ? ApiAuth::Grant::AuthorizationCode
                                                                              : ApiAuth::Grant::ClientCredentials;
            if (grant == QLatin1String("implicit"))
                m_result.warnings << ImportText::tr("%1: the OAuth 2.0 implicit grant is not supported; client credentials are set instead.").arg(where);
            a.tokenUrl = valueOf(fields, QStringLiteral("accessTokenUrl"));
            a.authorizationUrl = valueOf(fields, QStringLiteral("authUrl"));
            a.clientId = valueOf(fields, QStringLiteral("clientId"));
            a.scope = valueOf(fields, QStringLiteral("scope"));
            if (const QString redirect = valueOf(fields, QStringLiteral("redirect_uri")); !redirect.isEmpty()) {
                const QUrl url(redirect);
                if (url.host() == QLatin1String("127.0.0.1") || url.host() == QLatin1String("localhost"))
                    a.redirectUri = redirect;
                else
                    m_result.warnings << ImportText::tr("%1: the redirect URI %2 is no loopback address; w+ uses %3.").arg(where, redirect, a.redirectUri);
            }
            a.user = valueOf(fields, QStringLiteral("username"));
            a.clientSecretInBody = valueOf(fields, QStringLiteral("client_authentication")) == QLatin1String("body");
            secret(QStringLiteral("clientSecret"), valueOf(fields, QStringLiteral("clientSecret")));
            if (a.clientId.isEmpty())
                a.clientId = QStringLiteral("{{clientId}}");
            if (a.grant == ApiAuth::Grant::Password)
                secret(QStringLiteral("password"), valueOf(fields, QStringLiteral("password")));
        } else {
            a.kind = ApiAuth::Kind::None;
            m_result.warnings << ImportText::tr("%1: the authentication \"%2\" is not supported.").arg(where, type);
        }
        return a;
    }

    std::vector<ApiVariable> variables(const QJsonArray &list)
    {
        std::vector<ApiVariable> out;
        for (const QJsonValue &item : list) {
            const QJsonObject o = item.toObject();
            if (o.value(QStringLiteral("disabled")).toBool())
                continue;
            const QString key = o.value(QStringLiteral("key")).toString();
            if (!key.isEmpty())
                out.push_back({key, o.value(QStringLiteral("value")).toVariant().toString(), false, {}});
        }
        return out;
    }

    void scripts(const QJsonObject &item, const QString &where)
    {
        for (const QJsonValue &event : item.value(QStringLiteral("event")).toArray()) {
            const QJsonArray exec = event.toObject().value(QStringLiteral("script")).toObject().value(QStringLiteral("exec")).toArray();
            bool code = false;
            for (const QJsonValue &line : exec)
                code = code || !line.toString().trimmed().isEmpty();
            if (code) {
                m_result.warnings << ImportText::tr("%1: scripts (%2) are not taken over (w+ runs no scripts).")
                                         .arg(where, event.toObject().value(QStringLiteral("listen")).toString());
                return;
            }
        }
    }

    ApiDefinition request(const QJsonObject &item)
    {
        ApiDefinition d;
        d.id = newId();
        d.name = item.value(QStringLiteral("name")).toString().trimmed();
        if (d.name.isEmpty())
            d.name = ImportText::tr("Request");
        const QJsonValue requestValue = item.value(QStringLiteral("request"));
        QJsonObject r = requestValue.toObject();
        if (requestValue.isString())
            r = QJsonObject{{QStringLiteral("url"), requestValue.toString()}};
        d.method = r.value(QStringLiteral("method")).toString(QStringLiteral("GET")).toUpper();
        if (!supportedMethod(d.method)) {
            m_result.warnings << ImportText::tr("%1: the method %2 is not supported; GET is used.").arg(d.name, d.method);
            d.method = QStringLiteral("GET");
        }
        // The URL: a string or {raw, variable: [{key, value}]}; :name path variables become {name}.
        const QJsonValue url = r.value(QStringLiteral("url"));
        QString raw = url.isString() ? url.toString() : url.toObject().value(QStringLiteral("raw")).toString();
        static const QRegularExpression pathVariable(QStringLiteral("(?<=/):([A-Za-z_][A-Za-z0-9_.-]*)"));
        QSet<QString> pathNames;
        for (auto it = pathVariable.globalMatch(raw.section(QLatin1Char('?'), 0, 0)); it.hasNext();)
            pathNames.insert(it.next().captured(1));
        const QString path = raw.section(QLatin1Char('?'), 0, 0);
        QString converted = path;
        converted.replace(pathVariable, QStringLiteral("{\\1}"));
        raw = converted + raw.mid(path.size());
        if (!raw.contains(QLatin1String("://")) && !raw.startsWith(QLatin1String("{{")))
            raw.prepend(QStringLiteral("https://"));
        d.url = raw;
        for (const QJsonValue &v : url.toObject().value(QStringLiteral("variable")).toArray()) {
            const QJsonObject o = v.toObject();
            ApiParameter p;
            p.name = o.value(QStringLiteral("key")).toString();
            p.defaultValue = o.value(QStringLiteral("value")).toVariant().toString();
            p.description = o.value(QStringLiteral("description")).toString();
            pathNames.remove(p.name);
            if (!p.name.isEmpty())
                d.parameters.push_back(p);
        }
        for (const QString &name : std::as_const(pathNames))
            d.parameters.push_back({name, ApiParameter::Type::Text, true, {}, {}, {}});
        for (const QJsonValue &h : r.value(QStringLiteral("header")).toArray()) {
            const QJsonObject o = h.toObject();
            if (!o.value(QStringLiteral("disabled")).toBool())
                d.headers.emplace_back(o.value(QStringLiteral("key")).toString(), o.value(QStringLiteral("value")).toString());
        }
        const QJsonObject body = r.value(QStringLiteral("body")).toObject();
        const QString mode = body.value(QStringLiteral("mode")).toString();
        if (mode == QLatin1String("raw")) {
            d.body = body.value(QStringLiteral("raw")).toString();
            d.contentType = typeFromLanguage(
                body.value(QStringLiteral("options")).toObject().value(QStringLiteral("raw")).toObject().value(QStringLiteral("language")).toString());
        } else if (mode == QLatin1String("urlencoded") || mode == QLatin1String("formdata")) {
            d.bodyKind = mode == QLatin1String("urlencoded") ? ApiDefinition::BodyKind::Form : ApiDefinition::BodyKind::Multipart;
            for (const QJsonValue &f : body.value(mode).toArray()) {
                const QJsonObject o = f.toObject();
                if (o.value(QStringLiteral("disabled")).toBool())
                    continue;
                ApiFormField field;
                field.name = o.value(QStringLiteral("key")).toString();
                field.file = o.value(QStringLiteral("type")).toString() == QLatin1String("file");
                const QJsonValue src = o.value(QStringLiteral("src"));
                field.value = field.file ? (src.isArray() ? src.toArray().first().toString() : src.toString()) : o.value(QStringLiteral("value")).toString();
                field.contentType = o.value(QStringLiteral("contentType")).toString();
                if (field.file && field.value.isEmpty()) { // the path is asked when sending
                    field.value = QStringLiteral("{%1}").arg(field.name);
                    d.parameters.push_back({field.name, ApiParameter::Type::Text, true, {}, {}, ImportText::tr("Path of the file to send")});
                }
                d.formFields.push_back(field);
            }
        } else if (mode == QLatin1String("file")) {
            d.bodyKind = ApiDefinition::BodyKind::Binary;
            d.bodyFile = body.value(QStringLiteral("file")).toObject().value(QStringLiteral("src")).toString();
            if (d.bodyFile.isEmpty()) {
                d.bodyFile = QStringLiteral("{file}");
                d.parameters.push_back({QStringLiteral("file"), ApiParameter::Type::Text, true, {}, {}, ImportText::tr("Path of the file to send")});
            }
            d.contentType.clear();
        } else if (mode == QLatin1String("graphql")) {
            const QJsonObject graphql = body.value(QStringLiteral("graphql")).toObject();
            QJsonObject payload{{QStringLiteral("query"), graphql.value(QStringLiteral("query")).toString()}};
            const QJsonDocument variables = QJsonDocument::fromJson(graphql.value(QStringLiteral("variables")).toString().toUtf8());
            if (variables.isObject())
                payload.insert(QStringLiteral("variables"), variables.object());
            d.body = QString::fromUtf8(QJsonDocument(payload).toJson(QJsonDocument::Indented));
            d.contentType = QStringLiteral("application/json");
        } else if (!mode.isEmpty()) {
            m_result.warnings << ImportText::tr("%1: the body kind \"%2\" is not supported.").arg(d.name, mode);
        }
        takeContentType(d);
        if (!d.hasBody() && (!d.body.isEmpty() || !d.formFields.empty()))
            m_result.warnings << ImportText::tr("%1: %2 sends no body in w+; the body was kept.").arg(d.name, d.method);
        d.auth = auth(r.value(QStringLiteral("auth")), d.id, d.name);
        scripts(item, d.name);
        return d;
    }

    ApiNode node(const QJsonObject &item)
    {
        if (!item.contains(QStringLiteral("item")))
            return ApiNode::request(request(item));
        ApiNode group = ApiNode::makeGroup(item.value(QStringLiteral("name")).toString());
        group.api.auth = auth(item.value(QStringLiteral("auth")), group.id(), group.name());
        group.variables = variables(item.value(QStringLiteral("variable")).toArray());
        scripts(item, group.name());
        for (const QJsonValue &child : item.value(QStringLiteral("item")).toArray())
            group.children.push_back(node(child.toObject()));
        return group;
    }

private:
    ApiImportResult &m_result;
};

// ---------------------------------------------------------------- OpenAPI / Swagger

class OpenApiReader
{
public:
    OpenApiReader(const QJsonObject &spec, ApiImportResult &result)
        : m_spec(spec)
        , m_result(result)
        , m_swagger(spec.contains(QStringLiteral("swagger")))
    {
    }

    // Follows local "$ref"s (#/components/schemas/Pet); external ones are not read.
    QJsonValue resolve(const QJsonValue &value, int depth = 0) const
    {
        const QJsonObject o = value.toObject();
        if (!o.contains(QStringLiteral("$ref")) || depth > 20)
            return value;
        const QString ref = o.value(QStringLiteral("$ref")).toString();
        if (!ref.startsWith(QLatin1String("#/"))) {
            m_result.warnings << ImportText::tr("The reference %1 points to another file; it is not read.").arg(ref);
            return QJsonObject();
        }
        QJsonValue current = m_spec;
        for (QString part : ref.mid(2).split(QLatin1Char('/'))) {
            part.replace(QStringLiteral("~1"), QStringLiteral("/")).replace(QStringLiteral("~0"), QStringLiteral("~"));
            current = current.toObject().value(part);
        }
        return resolve(current, depth + 1);
    }

    // An example body from a schema: its example, else its properties with examples,
    // defaults or a value of their type.
    QJsonValue sample(const QJsonValue &schemaValue, int depth = 0) const
    {
        const QJsonObject schema = resolve(schemaValue).toObject();
        if (schema.contains(QStringLiteral("example")))
            return schema.value(QStringLiteral("example"));
        if (schema.contains(QStringLiteral("default")))
            return schema.value(QStringLiteral("default"));
        if (depth > 6)
            return QJsonValue(QJsonValue::Null);
        if (schema.contains(QStringLiteral("enum")))
            return schema.value(QStringLiteral("enum")).toArray().first();
        for (const char *combined : {"allOf", "oneOf", "anyOf"}) {
            const QJsonArray parts = schema.value(QLatin1String(combined)).toArray();
            if (parts.isEmpty())
                continue;
            if (QLatin1String(combined) != QLatin1String("allOf"))
                return sample(parts.first(), depth + 1);
            QJsonObject merged;
            for (const QJsonValue &part : parts) {
                const QJsonObject piece = sample(part, depth + 1).toObject();
                for (auto it = piece.begin(); it != piece.end(); ++it)
                    merged.insert(it.key(), it.value());
            }
            return merged;
        }
        const QString type = schema.value(QStringLiteral("type")).toString();
        if (type == QLatin1String("object") || schema.contains(QStringLiteral("properties"))) {
            QJsonObject object;
            const QJsonObject properties = schema.value(QStringLiteral("properties")).toObject();
            for (auto it = properties.begin(); it != properties.end(); ++it)
                if (!resolve(it.value()).toObject().value(QStringLiteral("readOnly")).toBool())
                    object.insert(it.key(), sample(it.value(), depth + 1));
            return object;
        }
        if (type == QLatin1String("array"))
            return QJsonArray{sample(schema.value(QStringLiteral("items")), depth + 1)};
        if (type == QLatin1String("integer") || type == QLatin1String("number"))
            return 0;
        if (type == QLatin1String("boolean"))
            return false;
        if (type == QLatin1String("string"))
            return schema.value(QStringLiteral("format")).toString() == QLatin1String("date-time") ? QStringLiteral("2026-01-01T00:00:00Z")
                                                                                                    : QStringLiteral("string");
        return QJsonValue(QJsonValue::Null);
    }

    static ApiParameter::Type parameterType(const QString &type)
    {
        if (type == QLatin1String("integer"))
            return ApiParameter::Type::Integer;
        if (type == QLatin1String("number"))
            return ApiParameter::Type::Number;
        if (type == QLatin1String("boolean"))
            return ApiParameter::Type::Boolean;
        return ApiParameter::Type::Text;
    }

    static QString text(const QJsonValue &value)
    {
        if (value.isString())
            return value.toString();
        if (value.isDouble() || value.isBool())
            return value.toVariant().toString();
        return {};
    }

    // Security schemes as authentications.
    ApiAuth authFor(const QJsonValue &requirementsValue, const QString &where) const
    {
        ApiAuth a;
        if (requirementsValue.isUndefined())
            return a; // inherited
        const QJsonArray requirements = requirementsValue.toArray();
        if (requirements.isEmpty() || requirements.first().toObject().isEmpty()) {
            a.kind = ApiAuth::Kind::None;
            return a;
        }
        const QJsonObject requirement = requirements.first().toObject();
        const QString name = requirement.begin().key();
        QStringList scopes;
        for (const QJsonValue &s : requirement.begin().value().toArray())
            scopes << s.toString();
        const QJsonObject schemes = m_swagger ? m_spec.value(QStringLiteral("securityDefinitions")).toObject()
                                              : m_spec.value(QStringLiteral("components")).toObject().value(QStringLiteral("securitySchemes")).toObject();
        const QJsonObject scheme = resolve(schemes.value(name)).toObject();
        const QString type = scheme.value(QStringLiteral("type")).toString();
        if (type == QLatin1String("basic") || (type == QLatin1String("http") && scheme.value(QStringLiteral("scheme")).toString().compare(QLatin1String("basic"), Qt::CaseInsensitive) == 0)) {
            a.kind = ApiAuth::Kind::Basic;
        } else if (type == QLatin1String("http") && scheme.value(QStringLiteral("scheme")).toString().compare(QLatin1String("bearer"), Qt::CaseInsensitive) == 0) {
            a.kind = ApiAuth::Kind::Bearer;
        } else if (type == QLatin1String("apiKey")) {
            const QString in = scheme.value(QStringLiteral("in")).toString();
            a.kind = ApiAuth::Kind::ApiKey;
            a.keyName = scheme.value(QStringLiteral("name")).toString();
            a.keyInQuery = in == QLatin1String("query");
            if (in == QLatin1String("cookie"))
                m_result.warnings << ImportText::tr("%1: an API key in a cookie is sent as a header instead.").arg(where);
        } else if (type == QLatin1String("oauth2")) {
            a.kind = ApiAuth::Kind::OAuth2;
            a.scope = scopes.join(QLatin1Char(' '));
            QJsonObject flow;
            QString flowName;
            if (m_swagger) {
                flow = scheme;
                flowName = scheme.value(QStringLiteral("flow")).toString();
            } else {
                const QJsonObject flows = scheme.value(QStringLiteral("flows")).toObject();
                for (const char *preferred : {"clientCredentials", "authorizationCode", "password", "implicit"}) {
                    if (flows.contains(QLatin1String(preferred))) {
                        flowName = QLatin1String(preferred);
                        flow = flows.value(flowName).toObject();
                        break;
                    }
                }
            }
            a.tokenUrl = flow.value(QStringLiteral("tokenUrl")).toString();
            a.authorizationUrl = flow.value(QStringLiteral("authorizationUrl")).toString();
            // The description names no client: a variable to fill in.
            a.clientId = QStringLiteral("{{clientId}}");
            if (!m_clientIdNoted) {
                m_result.warnings << ImportText::tr("OAuth 2.0: fill in the variable {{clientId}} (and the client secret under Authorization).");
                m_clientIdNoted = true;
            }
            if (flowName == QLatin1String("authorizationCode") || flowName == QLatin1String("accessCode"))
                a.grant = ApiAuth::Grant::AuthorizationCode;
            else if (flowName == QLatin1String("password"))
                a.grant = ApiAuth::Grant::Password;
            else if (flowName == QLatin1String("implicit"))
                m_result.warnings << ImportText::tr("%1: the OAuth 2.0 implicit flow is not supported; fill in another grant.").arg(where);
        } else {
            m_result.warnings << ImportText::tr("%1: the security scheme \"%2\" (%3) is not supported.").arg(where, name, type);
            a.kind = ApiAuth::Kind::None;
        }
        return a;
    }

    ApiDefinition operation(const QString &path, const QString &method, const QJsonObject &op, const QJsonArray &pathParameters,
                            const ApiAuth &rootAuth)
    {
        ApiDefinition d;
        d.id = newId();
        d.method = method.toUpper();
        d.name = op.value(QStringLiteral("summary")).toString().trimmed();
        if (d.name.isEmpty())
            d.name = op.value(QStringLiteral("operationId")).toString();
        if (d.name.isEmpty())
            d.name = QStringLiteral("%1 %2").arg(d.method, path);
        d.url = QStringLiteral("{{baseUrl}}") + path;
        // Parameters of the path, overridden by those of the operation (name and place).
        QMap<QString, QJsonObject> parameters;
        QStringList order;
        for (const QJsonArray &list : {pathParameters, op.value(QStringLiteral("parameters")).toArray()}) {
            for (const QJsonValue &item : list) {
                const QJsonObject p = resolve(item).toObject();
                const QString key = p.value(QStringLiteral("in")).toString() + QLatin1Char(':') + p.value(QStringLiteral("name")).toString();
                if (!parameters.contains(key))
                    order << key;
                parameters.insert(key, p);
            }
        }
        QJsonObject swaggerBody;
        QJsonArray formData;
        for (const QString &key : std::as_const(order)) {
            const QJsonObject p = parameters.value(key);
            const QString in = p.value(QStringLiteral("in")).toString();
            const QString name = p.value(QStringLiteral("name")).toString();
            if (in == QLatin1String("body")) {
                swaggerBody = p;
                continue;
            }
            if (in == QLatin1String("formData")) {
                formData.append(p);
                continue;
            }
            const QJsonObject schema = m_swagger ? p : resolve(p.value(QStringLiteral("schema"))).toObject();
            ApiParameter parameter;
            parameter.name = name;
            parameter.type = parameterType(schema.value(QStringLiteral("type")).toString());
            parameter.required = p.value(QStringLiteral("required")).toBool() || in == QLatin1String("path");
            parameter.pattern = schema.value(QStringLiteral("pattern")).toString();
            parameter.defaultValue = text(schema.value(QStringLiteral("default")));
            if (parameter.defaultValue.isEmpty())
                parameter.defaultValue = text(p.value(QStringLiteral("example")));
            parameter.description = p.value(QStringLiteral("description")).toString();
            const QJsonArray values = schema.value(QStringLiteral("enum")).toArray();
            if (!values.isEmpty()) {
                QStringList list;
                for (const QJsonValue &v : values)
                    list << text(v);
                parameter.description = (parameter.description + QLatin1Char(' ') + ImportText::tr("(one of: %1)").arg(list.join(QStringLiteral(", ")))).trimmed();
            }
            if (in == QLatin1String("header")) {
                d.headers.emplace_back(name, QStringLiteral("{%1}").arg(name));
            } else if (in == QLatin1String("cookie")) {
                d.headers.emplace_back(QStringLiteral("Cookie"), QStringLiteral("%1={%1}").arg(name));
            }
            d.parameters.push_back(parameter);
        }
        // The body.
        if (m_swagger) {
            const QStringList consumes = op.value(QStringLiteral("consumes")).toVariant().toStringList() + m_spec.value(QStringLiteral("consumes")).toVariant().toStringList();
            if (!swaggerBody.isEmpty()) {
                d.contentType = consumes.value(0, QStringLiteral("application/json"));
                d.body = QString::fromUtf8(QJsonDocument::fromVariant(sample(swaggerBody.value(QStringLiteral("schema"))).toVariant()).toJson(QJsonDocument::Indented));
            } else if (!formData.isEmpty()) {
                bool files = false;
                for (const QJsonValue &f : formData)
                    files = files || f.toObject().value(QStringLiteral("type")).toString() == QLatin1String("file");
                d.bodyKind = files || consumes.contains(QStringLiteral("multipart/form-data")) ? ApiDefinition::BodyKind::Multipart
                                                                                               : ApiDefinition::BodyKind::Form;
                for (const QJsonValue &f : formData)
                    addFormField(d, f.toObject().value(QStringLiteral("name")).toString(),
                                 f.toObject().value(QStringLiteral("type")).toString() == QLatin1String("file"), {});
            }
        } else if (const QJsonObject body = resolve(op.value(QStringLiteral("requestBody"))).toObject(); !body.isEmpty()) {
            const QJsonObject content = body.value(QStringLiteral("content")).toObject();
            QString type;
            for (const QString &candidate : content.keys())
                if (candidate.contains(QLatin1String("json")))
                    type = candidate;
            if (type.isEmpty())
                type = content.keys().value(0);
            const QJsonObject media = content.value(type).toObject();
            if (type == QLatin1String("application/x-www-form-urlencoded") || type == QLatin1String("multipart/form-data")) {
                d.bodyKind = type.startsWith(QLatin1String("multipart")) ? ApiDefinition::BodyKind::Multipart : ApiDefinition::BodyKind::Form;
                const QJsonObject properties = resolve(media.value(QStringLiteral("schema"))).toObject().value(QStringLiteral("properties")).toObject();
                for (auto it = properties.begin(); it != properties.end(); ++it) {
                    const QJsonObject property = resolve(it.value()).toObject();
                    const bool file = property.value(QStringLiteral("format")).toString() == QLatin1String("binary");
                    addFormField(d, it.key(), file && d.bodyKind == ApiDefinition::BodyKind::Multipart, text(sample(property)));
                }
            } else if (type == QLatin1String("application/octet-stream") || type.startsWith(QLatin1String("image/"))) {
                d.bodyKind = ApiDefinition::BodyKind::Binary;
                d.contentType = type;
                d.bodyFile = QStringLiteral("{file}");
                d.parameters.push_back({QStringLiteral("file"), ApiParameter::Type::Text, true, {}, {}, ImportText::tr("Path of the file to send")});
            } else {
                d.contentType = type;
                QJsonValue example = media.value(QStringLiteral("example"));
                if (example.isUndefined()) {
                    const QJsonObject examples = media.value(QStringLiteral("examples")).toObject();
                    if (!examples.isEmpty())
                        example = resolve(examples.begin().value()).toObject().value(QStringLiteral("value"));
                }
                if (example.isUndefined())
                    example = sample(media.value(QStringLiteral("schema")));
                d.body = example.isString() ? example.toString()
                                            : QString::fromUtf8(QJsonDocument::fromVariant(example.toVariant()).toJson(QJsonDocument::Indented));
            }
        }
        const ApiAuth own = authFor(op.value(QStringLiteral("security")), d.name);
        if (own.kind != ApiAuth::Kind::Inherit && !(own == rootAuth))
            d.auth = own;
        return d;
    }

    void addFormField(ApiDefinition &d, const QString &name, bool file, const QString &value)
    {
        ApiFormField field{name, value, file, {}};
        if (file) { // the path is asked when sending
            field.value = QStringLiteral("{%1}").arg(name);
            d.parameters.push_back({name, ApiParameter::Type::Text, true, {}, {}, ImportText::tr("Path of the file to send")});
        }
        d.formFields.push_back(field);
    }

    void read()
    {
        const QJsonObject info = m_spec.value(QStringLiteral("info")).toObject();
        ApiNode root = ApiNode::makeGroup(info.value(QStringLiteral("title")).toString(ImportText::tr("Imported API")));
        // The servers: one is the group's {{baseUrl}}; several become environments.
        QStringList bases;
        QStringList descriptions;
        if (m_swagger) {
            const QString host = m_spec.value(QStringLiteral("host")).toString();
            const QString basePath = m_spec.value(QStringLiteral("basePath")).toString();
            QStringList schemes = m_spec.value(QStringLiteral("schemes")).toVariant().toStringList();
            if (schemes.isEmpty())
                schemes << QStringLiteral("https");
            if (host.isEmpty())
                m_result.warnings << ImportText::tr("The description names no host; fill in {{baseUrl}}.");
            else
                for (const QString &scheme : std::as_const(schemes)) {
                    bases << QStringLiteral("%1://%2%3").arg(scheme, host, basePath);
                    descriptions << scheme.toUpper();
                }
        } else {
            for (const QJsonValue &item : m_spec.value(QStringLiteral("servers")).toArray()) {
                const QJsonObject server = item.toObject();
                QString url = server.value(QStringLiteral("url")).toString();
                const QJsonObject variables = server.value(QStringLiteral("variables")).toObject();
                for (auto it = variables.begin(); it != variables.end(); ++it)
                    url.replace(QLatin1Char('{') + it.key() + QLatin1Char('}'), text(it.value().toObject().value(QStringLiteral("default"))));
                if (url.endsWith(QLatin1Char('/')))
                    url.chop(1);
                if (!url.contains(QLatin1String("://")))
                    m_result.warnings << ImportText::tr("The server %1 has no host; complete {{baseUrl}}.").arg(url.isEmpty() ? QStringLiteral("/") : url);
                bases << url;
                descriptions << server.value(QStringLiteral("description")).toString(url);
            }
            if (bases.isEmpty())
                m_result.warnings << ImportText::tr("The description names no server; fill in {{baseUrl}}.");
        }
        if (bases.size() == 1) {
            root.variables.push_back({QStringLiteral("baseUrl"), bases.first(), false, {}});
        } else if (bases.isEmpty()) {
            root.variables.push_back({QStringLiteral("baseUrl"), QString(), false, {}});
        } else {
            for (qsizetype i = 0; i < bases.size(); ++i)
                m_result.environments.push_back({newId(), QStringLiteral("%1: %2").arg(root.name(), descriptions[i]),
                                                 {{QStringLiteral("baseUrl"), bases[i], false, {}}}, {}});
        }
        root.api.auth = authFor(m_spec.value(QStringLiteral("security")), root.name());
        // Operations, grouped by their first tag (in the order of the tag list).
        QStringList tagOrder;
        for (const QJsonValue &tag : m_spec.value(QStringLiteral("tags")).toArray())
            tagOrder << tag.toObject().value(QStringLiteral("name")).toString();
        QMap<QString, std::vector<ApiNode>> byTag;
        std::vector<ApiNode> untagged;
        const QJsonObject paths = m_spec.value(QStringLiteral("paths")).toObject();
        for (auto it = paths.begin(); it != paths.end(); ++it) {
            const QJsonObject item = resolve(it.value()).toObject();
            const QJsonArray pathParameters = item.value(QStringLiteral("parameters")).toArray();
            for (const char *method : {"get", "post", "put", "patch", "delete", "head", "options", "trace"}) {
                if (!item.contains(QLatin1String(method)))
                    continue;
                if (!supportedMethod(QString::fromLatin1(method).toUpper())) {
                    m_result.warnings << ImportText::tr("%1 %2: the method is not supported.").arg(QString::fromLatin1(method).toUpper(), it.key());
                    continue;
                }
                const QJsonObject op = item.value(QLatin1String(method)).toObject();
                const ApiNode node = ApiNode::request(operation(it.key(), QLatin1String(method), op, pathParameters, root.api.auth));
                const QString tag = op.value(QStringLiteral("tags")).toArray().first().toString();
                if (tag.isEmpty()) {
                    untagged.push_back(node);
                } else {
                    if (!tagOrder.contains(tag))
                        tagOrder << tag;
                    byTag[tag].push_back(node);
                }
            }
        }
        for (const QString &tag : std::as_const(tagOrder))
            if (byTag.contains(tag))
                root.children.push_back(ApiNode::makeGroup(tag, byTag.value(tag)));
        root.children.insert(root.children.end(), untagged.begin(), untagged.end());
        m_result.nodes.push_back(root);
    }

private:
    QJsonObject m_spec;
    ApiImportResult &m_result;
    bool m_swagger;
    mutable bool m_clientIdNoted = false;
};

} // namespace

int ApiImportResult::requestCount() const
{
    return countRequests(nodes);
}

namespace Api {

ApiImportResult importPostman(const QJsonObject &collection)
{
    ApiImportResult result;
    result.kind = QStringLiteral("Postman");
    PostmanReader reader(result);
    const QJsonObject info = collection.value(QStringLiteral("info")).toObject();
    ApiNode root = ApiNode::makeGroup(info.value(QStringLiteral("name")).toString(ImportText::tr("Postman collection")));
    root.api.auth = reader.auth(collection.value(QStringLiteral("auth")), root.id(), root.name());
    root.variables = reader.variables(collection.value(QStringLiteral("variable")).toArray());
    reader.scripts(collection, root.name());
    for (const QJsonValue &item : collection.value(QStringLiteral("item")).toArray())
        root.children.push_back(reader.node(item.toObject()));
    result.nodes.push_back(root);
    return result;
}

ApiImportResult importPostmanEnvironment(const QJsonObject &environment)
{
    ApiImportResult result;
    result.kind = QStringLiteral("Postman environment");
    ApiEnvironment e;
    e.id = newId();
    e.name = environment.value(QStringLiteral("name")).toString(ImportText::tr("Imported environment"));
    for (const QJsonValue &item : environment.value(QStringLiteral("values")).toArray()) {
        const QJsonObject o = item.toObject();
        if (!o.value(QStringLiteral("enabled")).toBool(true))
            continue;
        ApiVariable v;
        v.name = o.value(QStringLiteral("key")).toString();
        const QString value = o.value(QStringLiteral("value")).toVariant().toString();
        v.secret = o.value(QStringLiteral("type")).toString() == QLatin1String("secret");
        if (v.secret)
            result.environmentSecrets.insert(environmentSecretPrefix(e.id) + v.name, value);
        else
            v.value = value;
        if (!v.name.isEmpty())
            e.variables.push_back(v);
    }
    result.environments.push_back(e);
    return result;
}

ApiImportResult importOpenApi(const QJsonObject &spec)
{
    ApiImportResult result;
    result.kind = spec.contains(QStringLiteral("swagger")) ? QStringLiteral("Swagger %1").arg(spec.value(QStringLiteral("swagger")).toVariant().toString())
                                                           : QStringLiteral("OpenAPI %1").arg(spec.value(QStringLiteral("openapi")).toString());
    OpenApiReader(spec, result).read();
    return result;
}

bool isForeignApiFile(const QByteArray &data)
{
    QString error;
    const QJsonObject o = parse(data, &error).toObject();
    return o.contains(QStringLiteral("openapi")) || o.contains(QStringLiteral("swagger"))
           || o.value(QStringLiteral("info")).toObject().value(QStringLiteral("schema")).toString().contains(QLatin1String("getpostman"))
           || o.contains(QStringLiteral("_postman_variable_scope"));
}

ApiImportResult importData(const QByteArray &data)
{
    QString error;
    const QJsonValue value = parse(data, &error);
    const QJsonObject o = value.toObject();
    if (o.contains(QStringLiteral("openapi")) || o.contains(QStringLiteral("swagger")))
        return importOpenApi(o);
    if (o.value(QStringLiteral("info")).toObject().value(QStringLiteral("schema")).toString().contains(QLatin1String("getpostman"))
        || (o.contains(QStringLiteral("info")) && o.contains(QStringLiteral("item"))))
        return importPostman(o);
    if (o.contains(QStringLiteral("_postman_variable_scope")) || (o.contains(QStringLiteral("values")) && o.contains(QStringLiteral("name"))))
        return importPostmanEnvironment(o);
    ApiImportResult result;
    result.error = !error.isEmpty() ? error : ImportText::tr("The file is no Postman collection or environment and no OpenAPI or Swagger description.");
    return result;
}

} // namespace Api

} // namespace wplus
