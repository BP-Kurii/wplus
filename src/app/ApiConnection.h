#pragma once

#include "ApiDefinitions.h"

#include <QHash>
#include <QString>

namespace wplus {

namespace Api {

// The connection settings a request uses: the certificate check of its
// nearest group that sets one (Inherit at the top: Verify), and the client certificate of
// the nearest one that names a file (`clientOwner`: whose secret holds its password).
ApiConnection effectiveConnection(const ApiDefinition &request, const std::vector<const ApiNode *> &groups,
                                  QString *clientOwner = nullptr);
QString clientPasswordKey(const QString &ownerId); // "tls/<id>/password"

// "host:port" of a URL (port 443/80 when none is given), the key of a remembered certificate.
QString endpointOf(const QString &url);

} // namespace Api

// Certificates accepted on first use (trust on first use): SHA-256 fingerprints per
// "host:port" in <data>/api-trusted-certificates.json. Not secret, but only what the user
// accepted; a different certificate later is refused.
class ApiTrustStore
{
public:
    explicit ApiTrustStore(QString path);

    QString fingerprint(const QString &endpoint) const; // empty: none remembered
    bool remember(const QString &endpoint, const QString &fingerprint, QString *error = nullptr);
    bool forget(const QString &endpoint, QString *error = nullptr);
    QHash<QString, QString> all() const;

private:
    void load() const;
    bool save(QString *error) const;

    QString m_path;
    mutable bool m_loaded = false;
    mutable QHash<QString, QString> m_pins;
};

} // namespace wplus
