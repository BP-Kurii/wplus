#pragma once

#include "ApiDefinitions.h"

#include <QByteArray>
#include <QString>
#include <QStringList>

#include <functional>
#include <optional>
#include <vector>

namespace wplus {

class SecretStore;

// Environments and {{variables}} of the API menu. A secret variable's
// value is never in a file: it lives in the SecretStore under "<scope prefix><name>".
// Variables are defined as part of ApiNode (groups) and ApiEnvironments.

// One set of variables and where its secrets are kept.
struct ApiVariableLayer
{
    QString secretPrefix; // "group/<id>/", "env/<id>/", "global/"
    const std::vector<ApiVariable> *variables = nullptr;
    bool inlineValues = false; // secret ones carry their value (the session's, phase 8)
};

struct ApiEnvironment
{
    QString id;
    QString name;
    std::vector<ApiVariable> variables;
    ApiProxy proxy; // Inherit: the global proxy
    bool operator==(const ApiEnvironment &) const = default;
};

// The environments and the global variables (<data directory>/api-environments.json).
struct ApiEnvironments
{
    std::vector<ApiVariable> globals;
    std::vector<ApiEnvironment> environments;
    QString activeId; // empty: no environment
    ApiProxy proxy;   // for all environments (Inherit: the system's settings)
    // The proxy in effect: the active environment's, else the global one; `owner` is the
    // secret scope of its password ("global" or the environment id).
    ApiProxy effectiveProxy(QString *owner = nullptr) const;

    const ApiEnvironment *active() const;
    const ApiEnvironment *find(const QString &id) const;
    bool operator==(const ApiEnvironments &) const = default;

    // Secret values are left out.
    QByteArray toJson() const;
    // Empty with `error` set when the data cannot be read.
    static ApiEnvironments fromJson(const QByteArray &json, QString *error = nullptr);
    // A missing file is empty, not an error.
    static ApiEnvironments load(const QString &path, QString *error = nullptr);
    bool save(const QString &path, QString *error = nullptr) const;
};

namespace Api {

QString globalSecretPrefix();
QString environmentSecretPrefix(const QString &environmentId);
QString groupSecretPrefix(const QString &groupId);
QString proxyPasswordKey(const QString &owner); // "proxy/<global or environment id>/password"

// The variable names used as {{name}} in a text, in order, each once.
QStringList variableNames(const QString &text);
// All names a request uses (URL, header names and values, body, its `auth` fields).
QStringList variableNames(const ApiDefinition &definition);

// The layers for a request, innermost first: its groups (the nearest first), the active
// environment, the global variables.
// `session`: values taken from answers for this session only; they come first.
std::vector<ApiVariableLayer> layersFor(const std::vector<const ApiNode *> &groups, const ApiEnvironments &environments,
                                        const std::vector<ApiVariable> *session = nullptr);

// The variable a name resolves to (the first layer that defines it), or null.
const ApiVariable *lookup(const std::vector<ApiVariableLayer> &layers, const QString &name, QString *secretKey = nullptr,
                          const ApiVariableLayer **layer = nullptr);
// Whether a variable has no value (none defined, empty, or its secret not stored) or its
// lifetime is over; then a request that fills it runs first (ApiDefinition::needs).
bool isStale(const std::vector<ApiVariableLayer> &layers, const QString &name, const SecretStore *secrets, const QDateTime &now);
// Whether resolving the request reads a secret.
bool usesSecrets(const ApiDefinition &definition, const std::vector<ApiVariableLayer> &layers);

struct Resolved
{
    ApiDefinition definition; // {{name}} replaced (values as they are, not encoded)
    QStringList missing;      // names without a value
    QStringList secretValues; // to mask wherever the request is shown
    QHash<QString, QString> secretNames; // secret value -> "{{name}}"
};
// `secrets` may be null (or locked): secret variables then count as missing.
Resolved resolve(const ApiDefinition &definition, const std::vector<ApiVariableLayer> &layers, const SecretStore *secrets);

// Problems of a set of variables: empty or invalid names, names used twice.
QStringList validateVariables(const std::vector<ApiVariable> &variables);

} // namespace Api

} // namespace wplus
