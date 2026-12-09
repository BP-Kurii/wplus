#include "ApiVariables.h"

#include "SecretStore.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>

namespace wplus {

namespace {

class VariableText
{
    Q_DECLARE_TR_FUNCTIONS(wplus::Api)
};

const QRegularExpression &variablePattern()
{
    static const QRegularExpression pattern(QStringLiteral("\\{\\{\\s*([A-Za-z_][A-Za-z0-9_.-]*)\\s*\\}\\}"));
    return pattern;
}

} // namespace

const ApiEnvironment *ApiEnvironments::find(const QString &id) const
{
    for (const ApiEnvironment &e : environments)
        if (e.id == id)
            return &e;
    return nullptr;
}

const ApiEnvironment *ApiEnvironments::active() const
{
    return activeId.isEmpty() ? nullptr : find(activeId);
}

ApiProxy ApiEnvironments::effectiveProxy(QString *owner) const
{
    if (const ApiEnvironment *environment = active(); environment && environment->proxy.kind != ApiProxy::Kind::Inherit) {
        if (owner)
            *owner = environment->id;
        return environment->proxy;
    }
    if (owner)
        *owner = QStringLiteral("global");
    ApiProxy global = proxy;
    if (global.kind == ApiProxy::Kind::Inherit)
        global.kind = ApiProxy::Kind::System;
    return global;
}

QByteArray ApiEnvironments::toJson() const
{
    QJsonArray list;
    for (const ApiEnvironment &e : environments) {
        QJsonObject o{{QStringLiteral("id"), e.id},
                      {QStringLiteral("name"), e.name},
                      {QStringLiteral("variables"), Api::variablesToJson(e.variables)}};
        if (const QJsonObject p = Api::proxyToJson(e.proxy); !p.isEmpty())
            o.insert(QStringLiteral("proxy"), p);
        list.append(o);
    }
    const QJsonObject root{{QStringLiteral("format"), QStringLiteral("wplus-api-environments")},
                           {QStringLiteral("version"), 1},
                           {QStringLiteral("active"), activeId},
                           {QStringLiteral("globals"), Api::variablesToJson(globals)},
                           {QStringLiteral("environments"), list},
                           {QStringLiteral("proxy"), Api::proxyToJson(proxy)}};
    return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

ApiEnvironments ApiEnvironments::fromJson(const QByteArray &json, QString *error)
{
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(json, &parseError);
    if (!document.isObject()) {
        if (error)
            *error = parseError.error != QJsonParseError::NoError ? parseError.errorString()
                                                                  : VariableText::tr("The file holds no environments.");
        return {};
    }
    const QJsonObject root = document.object();
    ApiEnvironments result;
    result.globals = Api::variablesFromJson(root.value(QStringLiteral("globals")).toArray());
    for (const QJsonValue &item : root.value(QStringLiteral("environments")).toArray()) {
        const QJsonObject o = item.toObject();
        ApiEnvironment e;
        e.id = o.value(QStringLiteral("id")).toString();
        e.name = o.value(QStringLiteral("name")).toString();
        e.variables = Api::variablesFromJson(o.value(QStringLiteral("variables")).toArray());
        e.proxy = Api::proxyFromJson(o.value(QStringLiteral("proxy")).toObject());
        if (!e.id.isEmpty())
            result.environments.push_back(e);
    }
    result.activeId = root.value(QStringLiteral("active")).toString();
    result.proxy = Api::proxyFromJson(root.value(QStringLiteral("proxy")).toObject());
    if (!result.find(result.activeId))
        result.activeId.clear();
    return result;
}

ApiEnvironments ApiEnvironments::load(const QString &path, QString *error)
{
    QFile file(path);
    if (!file.exists())
        return {};
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = file.errorString();
        return {};
    }
    return fromJson(file.readAll(), error);
}

bool ApiEnvironments::save(const QString &path, QString *error) const
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(toJson()) < 0 || !file.commit()) {
        if (error)
            *error = file.errorString();
        return false;
    }
    return true;
}

namespace Api {

QString globalSecretPrefix()
{
    return QStringLiteral("global/");
}

QString environmentSecretPrefix(const QString &environmentId)
{
    return QStringLiteral("env/%1/").arg(environmentId);
}

QString groupSecretPrefix(const QString &groupId)
{
    return QStringLiteral("group/%1/").arg(groupId);
}

QString proxyPasswordKey(const QString &owner)
{
    return QStringLiteral("proxy/%1/password").arg(owner);
}

QStringList variableNames(const QString &text)
{
    QStringList names;
    for (auto it = variablePattern().globalMatch(text); it.hasNext();) {
        const QString name = it.next().captured(1);
        if (!names.contains(name))
            names << name;
    }
    return names;
}

QStringList variableNames(const ApiDefinition &d)
{
    QStringList names;
    const auto add = [&names](const QString &text) {
        for (const QString &name : variableNames(text))
            if (!names.contains(name))
                names << name;
    };
    add(d.url);
    for (const auto &[name, value] : d.headers) {
        add(name);
        add(value);
    }
    if (d.hasBody()) {
        add(d.body);
        for (const ApiFormField &f : d.formFields) {
            add(f.name);
            add(f.value);
        }
        add(d.bodyFile);
    }
    for (const QString *text : d.auth.texts()) // the authentication's fields
        add(*text);
    return names;
}

std::vector<ApiVariableLayer> layersFor(const std::vector<const ApiNode *> &groups, const ApiEnvironments &environments,
                                        const std::vector<ApiVariable> *session)
{
    std::vector<ApiVariableLayer> layers;
    if (session)
        layers.push_back({QString(), session, true});
    for (const ApiNode *group : groups)
        layers.push_back({groupSecretPrefix(group->id()), &group->variables});
    if (const ApiEnvironment *active = environments.active())
        layers.push_back({environmentSecretPrefix(active->id), &active->variables});
    layers.push_back({globalSecretPrefix(), &environments.globals});
    return layers;
}

const ApiVariable *lookup(const std::vector<ApiVariableLayer> &layers, const QString &name, QString *secretKey,
                          const ApiVariableLayer **found)
{
    for (const ApiVariableLayer &layer : layers) {
        if (!layer.variables)
            continue;
        for (const ApiVariable &v : *layer.variables) {
            if (v.name == name) {
                if (secretKey)
                    *secretKey = layer.secretPrefix + name;
                if (found)
                    *found = &layer;
                return &v;
            }
        }
    }
    return nullptr;
}

bool isStale(const std::vector<ApiVariableLayer> &layers, const QString &name, const SecretStore *secrets, const QDateTime &now)
{
    QString key;
    const ApiVariableLayer *layer = nullptr;
    const ApiVariable *v = lookup(layers, name, &key, &layer);
    if (!v)
        return true;
    if (v->expires.isValid() && v->expires <= now)
        return true;
    if (!v->secret || layer->inlineValues)
        return v->value.isEmpty();
    // A secret: is it stored? (A locked store counts as stored: asking comes later.)
    if (!secrets || !secrets->isOpen())
        return false;
    const std::optional<QString> value = secrets->read(key);
    return !value || value->isEmpty();
}

bool usesSecrets(const ApiDefinition &definition, const std::vector<ApiVariableLayer> &layers)
{
    for (const QString &name : variableNames(definition)) {
        const ApiVariableLayer *layer = nullptr;
        if (const ApiVariable *v = lookup(layers, name, nullptr, &layer); v && v->secret && !layer->inlineValues)
            return true;
    }
    return false;
}

Resolved resolve(const ApiDefinition &definition, const std::vector<ApiVariableLayer> &layers, const SecretStore *secrets)
{
    Resolved result;
    result.definition = definition;
    QHash<QString, std::optional<QString>> values; // per name: its value, or nullopt (missing)
    for (const QString &name : variableNames(definition)) {
        QString key;
        const ApiVariableLayer *layer = nullptr;
        const ApiVariable *v = lookup(layers, name, &key, &layer);
        std::optional<QString> value;
        if (v && (!v->secret || layer->inlineValues))
            value = v->value;
        else if (v && secrets && secrets->isOpen())
            value = secrets->read(key);
        if (!value)
            result.missing << name;
        else if (v->secret && !value->isEmpty() && !result.secretValues.contains(*value)) {
            result.secretValues << *value;
            result.secretNames.insert(*value, QStringLiteral("{{%1}}").arg(name));
        }
        values.insert(name, value);
    }
    const auto fill = [&values](const QString &text) {
        QString out;
        qsizetype last = 0;
        for (auto it = variablePattern().globalMatch(text); it.hasNext();) {
            const QRegularExpressionMatch match = it.next();
            const std::optional<QString> value = values.value(match.captured(1));
            out += text.mid(last, match.capturedStart() - last);
            out += value ? *value : match.captured(0); // a missing one stays visible
            last = match.capturedEnd();
        }
        return out + text.mid(last);
    };
    ApiDefinition &d = result.definition;
    d.url = fill(d.url);
    for (auto &[name, value] : d.headers) {
        name = fill(name);
        value = fill(value);
    }
    d.body = fill(d.body);
    for (ApiFormField &f : d.formFields) {
        f.name = fill(f.name);
        f.value = fill(f.value);
    }
    d.bodyFile = fill(d.bodyFile);
    for (QString *text : d.auth.texts())
        *text = fill(*text);
    return result;
}

QStringList validateVariables(const std::vector<ApiVariable> &variables)
{
    static const QRegularExpression identifier(QStringLiteral("^[A-Za-z_][A-Za-z0-9_.-]*$"));
    QStringList problems;
    QSet<QString> seen;
    for (const ApiVariable &v : variables) {
        if (!identifier.match(v.name).hasMatch())
            problems << VariableText::tr("\"%1\" is not a valid variable name (letters, digits, _ . -).").arg(v.name);
        else if (seen.contains(v.name))
            problems << VariableText::tr("The variable \"%1\" is defined twice.").arg(v.name);
        seen.insert(v.name);
    }
    return problems;
}

} // namespace Api

} // namespace wplus
