#pragma once

#include "ApiDefinitions.h"
#include "ApiVariables.h"

#include <QHash>
#include <QMap>

namespace wplus {

// What an import brings.
struct ApiImportResult
{
    QString kind;                // "Postman", "Postman environment", "OpenAPI 3.0.3", "Swagger 2.0"
    std::vector<ApiNode> nodes;  // new ids
    std::vector<ApiEnvironment> environments;
    // Secret values: of the authentication per node id (field -> value), of environments
    // ("env/<id>/<name>" -> value). They go to the secret store, never into a file.
    QHash<QString, QMap<QString, QString>> authSecrets;
    QHash<QString, QString> environmentSecrets;
    QStringList warnings;        // what was not taken over
    QString error;               // nothing could be read
    int requestCount() const;
};

namespace Api {

// Reads a Postman collection (v2.0/v2.1) or environment, an OpenAPI 3.x or Swagger 2.0
// description, as JSON or YAML. Unknown content: `error`.
ApiImportResult importData(const QByteArray &data);
ApiImportResult importPostman(const QJsonObject &collection);
ApiImportResult importPostmanEnvironment(const QJsonObject &environment);
ApiImportResult importOpenApi(const QJsonObject &spec);
// The file holds something importData() understands (not the own format).
bool isForeignApiFile(const QByteArray &data);

} // namespace Api

} // namespace wplus
