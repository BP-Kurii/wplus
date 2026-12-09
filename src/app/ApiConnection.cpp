#include "ApiConnection.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QUrl>

namespace wplus {

namespace Api {

ApiConnection effectiveConnection(const ApiDefinition &request, const std::vector<const ApiNode *> &groups, QString *clientOwner)
{
    ApiConnection result;
    result.certificates = ApiConnection::Certificates::Verify;
    std::vector<std::pair<QString, const ApiConnection *>> chain{{request.id, &request.connection}};
    for (const ApiNode *group : groups)
        chain.emplace_back(group->id(), &group->api.connection);
    for (const auto &[id, c] : chain) {
        if (c->certificates != ApiConnection::Certificates::Inherit) {
            result.certificates = c->certificates;
            break;
        }
    }
    if (clientOwner)
        clientOwner->clear();
    for (const auto &[id, c] : chain) {
        if (!c->clientCertificate.isEmpty()) {
            result.clientCertificate = c->clientCertificate;
            result.clientKey = c->clientKey;
            result.passwordStored = c->passwordStored;
            if (clientOwner)
                *clientOwner = id;
            break;
        }
    }
    return result;
}

QString clientPasswordKey(const QString &ownerId)
{
    return QStringLiteral("tls/%1/password").arg(ownerId);
}

QString endpointOf(const QString &url)
{
    const QUrl parsed(url);
    const int port = parsed.port(parsed.scheme() == QLatin1String("http") ? 80 : 443);
    return QStringLiteral("%1:%2").arg(parsed.host().toLower()).arg(port);
}

} // namespace Api

ApiTrustStore::ApiTrustStore(QString path)
    : m_path(std::move(path))
{
}

void ApiTrustStore::load() const
{
    if (m_loaded)
        return;
    m_loaded = true;
    QFile file(m_path);
    if (!file.open(QIODevice::ReadOnly))
        return;
    const QJsonObject pins = QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("certificates")).toObject();
    for (auto it = pins.begin(); it != pins.end(); ++it)
        m_pins.insert(it.key(), it.value().toString());
}

bool ApiTrustStore::save(QString *error) const
{
    QJsonObject pins;
    for (auto it = m_pins.cbegin(); it != m_pins.cend(); ++it)
        pins.insert(it.key(), it.value());
    const QJsonObject root{{QStringLiteral("format"), QStringLiteral("wplus-api-trust")},
                           {QStringLiteral("version"), 1},
                           {QStringLiteral("certificates"), pins}};
    QDir().mkpath(QFileInfo(m_path).absolutePath());
    QSaveFile file(m_path);
    if (!file.open(QIODevice::WriteOnly) || file.write(QJsonDocument(root).toJson(QJsonDocument::Indented)) < 0 || !file.commit()) {
        if (error)
            *error = file.errorString();
        return false;
    }
    return true;
}

QString ApiTrustStore::fingerprint(const QString &endpoint) const
{
    load();
    return m_pins.value(endpoint);
}

bool ApiTrustStore::remember(const QString &endpoint, const QString &fingerprint, QString *error)
{
    load();
    m_pins.insert(endpoint, fingerprint);
    return save(error);
}

bool ApiTrustStore::forget(const QString &endpoint, QString *error)
{
    load();
    if (m_pins.remove(endpoint) == 0)
        return true;
    return save(error);
}

QHash<QString, QString> ApiTrustStore::all() const
{
    load();
    return m_pins;
}

} // namespace wplus
