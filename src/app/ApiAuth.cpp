#include "ApiAuth.h"

#include "ApiClient.h"
#include "SecretStore.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUrlQuery>

namespace wplus {

namespace {

class AuthText
{
    Q_DECLARE_TR_FUNCTIONS(wplus::ApiAuth)
};

bool hasHeader(const ApiRequest &request, const QByteArray &name)
{
    for (const auto &[n, v] : request.headers)
        if (n.compare(name, Qt::CaseInsensitive) == 0)
            return true;
    return false;
}

void addQueryItem(QString &url, const QString &name, const QString &value)
{
    const QString item = QString::fromUtf8(QUrl::toPercentEncoding(name)) + QLatin1Char('=')
                         + QString::fromUtf8(QUrl::toPercentEncoding(value));
    const qsizetype fragment = url.indexOf(QLatin1Char('#'));
    const QString base = fragment >= 0 ? url.left(fragment) : url;
    url = base + (base.contains(QLatin1Char('?')) ? QLatin1String("&") : QLatin1String("?")) + item
          + (fragment >= 0 ? url.mid(fragment) : QString());
}

QString randomUrlSafe(int bytes)
{
    QByteArray data(bytes, Qt::Uninitialized);
    QRandomGenerator::system()->fillRange(reinterpret_cast<quint32 *>(data.data()), bytes / 4);
    return QString::fromLatin1(data.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}

} // namespace

namespace Api {

ApiAuth effectiveAuth(const ApiDefinition &request, const std::vector<const ApiNode *> &groups, QString *owner)
{
    if (request.auth.kind != ApiAuth::Kind::Inherit) {
        if (owner)
            *owner = request.id;
        return request.auth;
    }
    for (const ApiNode *group : groups) {
        if (group->api.auth.kind != ApiAuth::Kind::Inherit) {
            if (owner)
                *owner = group->id();
            return group->api.auth;
        }
    }
    if (owner)
        owner->clear();
    ApiAuth none;
    none.kind = ApiAuth::Kind::None;
    return none;
}

QString authSecretPrefix(const QString &ownerId)
{
    return QStringLiteral("auth/%1/").arg(ownerId);
}

QString authSecretKey(const QString &ownerId, const QString &field)
{
    return authSecretPrefix(ownerId) + field;
}

QString oauthTokenKey(const QString &ownerId)
{
    return QStringLiteral("oauth/%1").arg(ownerId);
}

bool fillAuthSecrets(ApiAuth &auth, const QString &ownerId, const SecretStore *store, QStringList *missing)
{
    bool ok = true;
    for (const QString &field : auth.usedSecrets()) {
        if (!auth.storedSecrets.contains(field))
            continue; // not set: empty (e.g. no client secret with PKCE)
        std::optional<QString> value;
        if (store && store->isOpen())
            value = store->read(authSecretKey(ownerId, field));
        if (!value) {
            ok = false;
            if (missing)
                *missing << field;
            continue;
        }
        auth.setSecret(field, *value);
    }
    return ok;
}

QStringList applyAuth(ApiRequest &request, const ApiAuth &auth, const QString &accessToken)
{
    QStringList secrets;
    const auto header = [&](const QByteArray &name, const QByteArray &value, const QString &secret) {
        if (hasHeader(request, name))
            return; // the request's own header wins
        request.headers.emplace_back(name, value);
        if (!secret.isEmpty())
            secrets << secret;
    };
    switch (auth.kind) {
    case ApiAuth::Kind::Basic: {
        const QByteArray credentials = (auth.user + QLatin1Char(':') + auth.password).toUtf8().toBase64();
        header("Authorization", "Basic " + credentials, QString::fromLatin1(credentials));
        if (!auth.password.isEmpty())
            secrets << auth.password;
        break;
    }
    case ApiAuth::Kind::Bearer:
        header("Authorization", "Bearer " + auth.token.toUtf8(), auth.token);
        break;
    case ApiAuth::Kind::OAuth2:
        header("Authorization", "Bearer " + accessToken.toUtf8(), accessToken);
        break;
    case ApiAuth::Kind::ApiKey:
        if (auth.keyName.trimmed().isEmpty())
            break;
        if (auth.keyInQuery) {
            addQueryItem(request.url, auth.keyName.trimmed(), auth.keyValue);
            if (!auth.keyValue.isEmpty())
                secrets << auth.keyValue << QString::fromUtf8(QUrl::toPercentEncoding(auth.keyValue));
        } else {
            header(auth.keyName.trimmed().toUtf8(), auth.keyValue.toUtf8(), auth.keyValue);
        }
        break;
    default:
        break;
    }
    secrets.removeAll(QString());
    secrets.removeDuplicates();
    return secrets;
}

QString pkceVerifier()
{
    return randomUrlSafe(48); // 64 characters (43..128 allowed)
}

QString pkceChallenge(const QString &verifier)
{
    return QString::fromLatin1(QCryptographicHash::hash(verifier.toLatin1(), QCryptographicHash::Sha256)
                                   .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}

QByteArray formEncode(const std::vector<std::pair<QString, QString>> &fields)
{
    QByteArray body;
    for (const auto &[name, value] : fields) {
        if (!body.isEmpty())
            body += '&';
        body += QUrl::toPercentEncoding(name) + '=' + QUrl::toPercentEncoding(value);
    }
    return body;
}

bool OAuthToken::isValid(const QDateTime &now) const
{
    // A little early: the request still has to reach the server.
    return !accessToken.isEmpty() && (!expiresAt.isValid() || now.addSecs(30) < expiresAt);
}

QByteArray OAuthToken::toJson(const QString &fingerprint) const
{
    QJsonObject o{{QStringLiteral("access_token"), accessToken}, {QStringLiteral("fingerprint"), fingerprint}};
    if (!refreshToken.isEmpty())
        o.insert(QStringLiteral("refresh_token"), refreshToken);
    if (expiresAt.isValid())
        o.insert(QStringLiteral("expires_at"), expiresAt.toUTC().toString(Qt::ISODate));
    return QJsonDocument(o).toJson(QJsonDocument::Compact);
}

OAuthToken OAuthToken::fromJson(const QByteArray &json, QString *fingerprint)
{
    const QJsonObject o = QJsonDocument::fromJson(json).object();
    OAuthToken token;
    token.accessToken = o.value(QStringLiteral("access_token")).toString();
    token.refreshToken = o.value(QStringLiteral("refresh_token")).toString();
    token.expiresAt = QDateTime::fromString(o.value(QStringLiteral("expires_at")).toString(), Qt::ISODate);
    if (fingerprint)
        *fingerprint = o.value(QStringLiteral("fingerprint")).toString();
    return token;
}

OAuthToken parseTokenResponse(const QByteArray &body, const QDateTime &now)
{
    OAuthToken token;
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(body, &parseError);
    if (!document.isObject()) {
        // Some servers answer form-encoded (GitHub without Accept: application/json).
        const QUrlQuery form(QString::fromUtf8(body));
        token.accessToken = form.queryItemValue(QStringLiteral("access_token"), QUrl::FullyDecoded);
        token.refreshToken = form.queryItemValue(QStringLiteral("refresh_token"), QUrl::FullyDecoded);
        const int expires = form.queryItemValue(QStringLiteral("expires_in")).toInt();
        if (expires > 0)
            token.expiresAt = now.addSecs(expires);
        const QString error = form.queryItemValue(QStringLiteral("error"), QUrl::FullyDecoded);
        if (!error.isEmpty())
            token.error = error;
        else if (token.accessToken.isEmpty())
            token.error = AuthText::tr("The token endpoint sent no access token.");
        return token;
    }
    const QJsonObject o = document.object();
    if (o.contains(QStringLiteral("error"))) {
        token.error = o.value(QStringLiteral("error")).toString();
        if (const QString description = o.value(QStringLiteral("error_description")).toString(); !description.isEmpty())
            token.error += QStringLiteral(": ") + description;
        return token;
    }
    token.accessToken = o.value(QStringLiteral("access_token")).toString();
    token.refreshToken = o.value(QStringLiteral("refresh_token")).toString();
    const QJsonValue expires = o.value(QStringLiteral("expires_in"));
    const qint64 seconds = expires.isString() ? expires.toString().toLongLong() : qint64(expires.toDouble());
    if (seconds > 0)
        token.expiresAt = now.addSecs(seconds);
    if (token.accessToken.isEmpty())
        token.error = AuthText::tr("The token endpoint sent no access token.");
    return token;
}

QString oauthFingerprint(const ApiAuth &a)
{
    const QString text = QStringList{QString::number(int(a.grant)), a.tokenUrl, a.authorizationUrl, a.clientId, a.scope,
                                     a.grant == ApiAuth::Grant::Password ? a.user : QString()}
                             .join(QChar(0x1f));
    return QString::fromLatin1(QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha256).toHex().left(32));
}

ApiRequest tokenRequest(const ApiAuth &auth, const QString &grantType, const std::vector<std::pair<QString, QString>> &extra)
{
    ApiRequest request;
    request.method = QStringLiteral("POST");
    request.url = auth.tokenUrl.trimmed();
    std::vector<std::pair<QString, QString>> fields{{QStringLiteral("grant_type"), grantType}};
    fields.insert(fields.end(), extra.begin(), extra.end());
    request.headers.emplace_back("Content-Type", "application/x-www-form-urlencoded");
    request.headers.emplace_back("Accept", "application/json");
    if (auth.clientSecret.isEmpty() || auth.clientSecretInBody) {
        fields.emplace_back(QStringLiteral("client_id"), auth.clientId);
        if (!auth.clientSecret.isEmpty())
            fields.emplace_back(QStringLiteral("client_secret"), auth.clientSecret);
    } else {
        const QByteArray basic = (auth.clientId + QLatin1Char(':') + auth.clientSecret).toUtf8().toBase64();
        request.headers.emplace_back("Authorization", "Basic " + basic);
        request.secrets << QString::fromLatin1(basic);
    }
    for (const auto &[name, value] : fields)
        if ((name == QLatin1String("client_secret") || name == QLatin1String("password") || name == QLatin1String("refresh_token")
             || name == QLatin1String("code") || name == QLatin1String("code_verifier"))
            && !value.isEmpty())
            request.secrets << value << QString::fromUtf8(QUrl::toPercentEncoding(value));
    request.body = formEncode(fields);
    request.secrets.removeDuplicates();
    return request;
}

QUrl authorizationUrl(const ApiAuth &auth, const QString &state, const QString &challenge)
{
    QUrl url(auth.authorizationUrl.trimmed());
    QUrlQuery query(url);
    query.addQueryItem(QStringLiteral("response_type"), QStringLiteral("code"));
    query.addQueryItem(QStringLiteral("client_id"), QString::fromUtf8(QUrl::toPercentEncoding(auth.clientId)));
    query.addQueryItem(QStringLiteral("redirect_uri"), QString::fromUtf8(QUrl::toPercentEncoding(auth.redirectUri)));
    if (!auth.scope.isEmpty())
        query.addQueryItem(QStringLiteral("scope"), QString::fromUtf8(QUrl::toPercentEncoding(auth.scope)));
    query.addQueryItem(QStringLiteral("state"), state);
    query.addQueryItem(QStringLiteral("code_challenge"), challenge);
    query.addQueryItem(QStringLiteral("code_challenge_method"), QStringLiteral("S256"));
    url.setQuery(query);
    return url;
}

} // namespace Api

// ---------------------------------------------------------------- OAuth2

ApiOAuth::ApiOAuth(ApiClient *client, QObject *parent)
    : QObject(parent)
    , m_client(client)
    , m_openBrowser([](const QUrl &url) { QDesktopServices::openUrl(url); })
{
}

ApiOAuth::~ApiOAuth() = default;

void ApiOAuth::forget(const QString &ownerId, SecretStore *cache)
{
    if (cache && cache->isOpen())
        cache->remove(Api::oauthTokenKey(ownerId));
}

void ApiOAuth::token(const ApiAuth &auth, const QString &ownerId, SecretStore *cache, Done done, bool forceNew)
{
    if (auth.tokenUrl.trimmed().isEmpty()) {
        done({{}, tr("The OAuth 2.0 settings need a token URL."), false});
        return;
    }
    const QString fingerprint = Api::oauthFingerprint(auth);
    Api::OAuthToken cached;
    if (cache && cache->isOpen()) {
        QString cachedPrint;
        if (const std::optional<QString> json = cache->read(Api::oauthTokenKey(ownerId)))
            cached = Api::OAuthToken::fromJson(json->toUtf8(), &cachedPrint);
        if (cachedPrint != fingerprint) // other settings: not this token
            cached = {};
    }
    if (!forceNew && cached.isValid(now())) {
        done({cached.accessToken, {}, true});
        return;
    }
    const auto fresh = [this, auth, ownerId, cache, done] {
        switch (auth.grant) {
        case ApiAuth::Grant::ClientCredentials: {
            std::vector<std::pair<QString, QString>> extra;
            if (!auth.scope.isEmpty())
                extra.emplace_back(QStringLiteral("scope"), auth.scope);
            request(auth, QStringLiteral("client_credentials"), extra, ownerId, cache, done);
            break;
        }
        case ApiAuth::Grant::Password: {
            std::vector<std::pair<QString, QString>> extra{{QStringLiteral("username"), auth.user},
                                                           {QStringLiteral("password"), auth.password}};
            if (!auth.scope.isEmpty())
                extra.emplace_back(QStringLiteral("scope"), auth.scope);
            request(auth, QStringLiteral("password"), extra, ownerId, cache, done);
            break;
        }
        case ApiAuth::Grant::AuthorizationCode:
            authorizationCode(auth, ownerId, cache, done);
            break;
        }
    };
    if (cached.refreshToken.isEmpty()) {
        fresh();
        return;
    }
    // Refresh first; when the server refuses it, the full grant runs.
    QPointer<ApiOAuth> self(this);
    request(auth, QStringLiteral("refresh_token"), {{QStringLiteral("refresh_token"), cached.refreshToken}}, ownerId, cache,
            [self, fresh, done](const Result &result) {
                if (!self)
                    return;
                if (result.error.isEmpty())
                    done(result);
                else
                    fresh();
            });
}

void ApiOAuth::request(const ApiAuth &auth, const QString &grantType, const std::vector<std::pair<QString, QString>> &extra,
                       const QString &ownerId, SecretStore *cache, Done done)
{
    ApiRequest request = Api::tokenRequest(auth, grantType, extra);
    request.proxy = m_proxy;
    request.proxyPassword = m_proxyPassword;
    QPointer<ApiOAuth> self(this);
    const QString fingerprint = Api::oauthFingerprint(auth);
    QString oldRefresh;
    for (const auto &[name, value] : extra)
        if (name == QLatin1String("refresh_token"))
            oldRefresh = value;
    m_client->send(request, 60, [self, request, grantType, ownerId, cache, fingerprint, oldRefresh, done](const ApiResponse &response) {
        if (!self)
            return;
        if (response.status == 0) {
            done({{}, tr("The token endpoint cannot be reached: %1").arg(response.error), false});
            return;
        }
        Api::OAuthToken token = Api::parseTokenResponse(response.body, self->now());
        if (!response.ok && token.error.isEmpty())
            token.error = QStringLiteral("HTTP %1 %2").arg(response.status).arg(QString::fromUtf8(response.reason));
        if (!token.error.isEmpty()) {
            done({{}, tr("The token endpoint refused the request (%1): %2").arg(grantType, ApiClient::masked(token.error, request.secrets)),
                  false});
            return;
        }
        if (cache && cache->isOpen()) {
            // A refresh answer without a new refresh token: the old one stays valid.
            if (token.refreshToken.isEmpty() && grantType == QLatin1String("refresh_token"))
                token.refreshToken = oldRefresh;
            cache->write(Api::oauthTokenKey(ownerId), QString::fromUtf8(token.toJson(fingerprint)));
        }
        done({token.accessToken, {}, false});
    });
}

void ApiOAuth::authorizationCode(const ApiAuth &auth, const QString &ownerId, SecretStore *cache, Done done)
{
    if (m_login) {
        done({{}, tr("A sign-in in the browser is still waiting."), false});
        return;
    }
    QUrl redirect(auth.redirectUri.trimmed());
    const QString host = redirect.host();
    if (redirect.scheme() != QLatin1String("http") || (host != QLatin1String("127.0.0.1") && host != QLatin1String("localhost"))) {
        done({{}, tr("The redirect URI must be a loopback address such as http://127.0.0.1:8400/callback."), false});
        return;
    }
    if (auth.authorizationUrl.trimmed().isEmpty()) {
        done({{}, tr("The OAuth 2.0 settings need an authorization URL."), false});
        return;
    }
    m_server = new QTcpServer(this);
    if (!m_server->listen(QHostAddress::LocalHost, quint16(std::max(0, redirect.port(0))))) {
        const QString error = m_server->errorString();
        delete m_server;
        m_server = nullptr;
        done({{}, tr("The port of the redirect URI cannot be used: %1").arg(error), false});
        return;
    }
    redirect.setPort(m_server->serverPort()); // port 0: the one the system chose
    m_login = std::make_unique<Login>();
    m_login->auth = auth;
    m_login->auth.redirectUri = redirect.toString();
    m_login->ownerId = ownerId;
    m_login->cache = cache;
    m_login->state = randomUrlSafe(24);
    m_login->verifier = Api::pkceVerifier();
    m_login->redirectUri = m_login->auth.redirectUri;
    m_login->path = redirect.path().isEmpty() ? QStringLiteral("/") : redirect.path();
    m_login->done = std::move(done);

    connect(m_server, &QTcpServer::newConnection, this, [this] {
        while (QTcpSocket *socket = m_server ? m_server->nextPendingConnection() : nullptr) {
            socket->setParent(this); // outlives the server, which closes after the answer
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            auto buffer = std::make_shared<QByteArray>();
            connect(socket, &QTcpSocket::readyRead, socket, [this, socket, buffer] {
                *buffer += socket->readAll();
                if (!buffer->contains("\r\n\r\n") || !m_login)
                    return;
                const QList<QByteArray> requestLine = buffer->left(buffer->indexOf("\r\n")).split(' ');
                const QUrl target(QStringLiteral("http://127.0.0.1") + QString::fromLatin1(requestLine.value(1)));
                const auto answer = [socket](int status, const QString &title, const QString &text) {
                    const QByteArray html = QStringLiteral("<!doctype html><html><head><meta charset=\"utf-8\"><title>w+</title></head>"
                                                           "<body style=\"font-family: sans-serif; margin: 3em\"><h2>%1</h2><p>%2</p>"
                                                           "</body></html>")
                                                .arg(title.toHtmlEscaped(), text.toHtmlEscaped())
                                                .toUtf8();
                    socket->write("HTTP/1.1 " + QByteArray::number(status) + (status == 200 ? " OK" : " Not Found")
                                  + "\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: "
                                  + QByteArray::number(html.size()) + "\r\nConnection: close\r\n\r\n" + html);
                    socket->disconnectFromHost();
                };
                if (requestLine.value(0) != "GET" || target.path() != m_login->path) {
                    answer(404, QStringLiteral("w+"), QString()); // e.g. /favicon.ico: keep waiting
                    return;
                }
                const QUrlQuery query(target);
                const QString state = query.queryItemValue(QStringLiteral("state"), QUrl::FullyDecoded);
                const QString code = query.queryItemValue(QStringLiteral("code"), QUrl::FullyDecoded);
                QString error = query.queryItemValue(QStringLiteral("error"), QUrl::FullyDecoded);
                if (const QString description = query.queryItemValue(QStringLiteral("error_description"), QUrl::FullyDecoded);
                    !error.isEmpty() && !description.isEmpty())
                    error += QStringLiteral(": ") + description;
                if (error.isEmpty() && state != m_login->state)
                    error = tr("The answer does not belong to this sign-in (state differs).");
                if (error.isEmpty() && code.isEmpty())
                    error = tr("The answer holds no authorization code.");
                if (error.isEmpty())
                    answer(200, tr("Signed in"), tr("w+ received the authorization. You can close this tab."));
                else
                    answer(200, tr("Sign-in failed"), error);
                finishLogin(error, code);
            });
        }
    });
    m_loginTimer = new QTimer(this);
    m_loginTimer->setSingleShot(true);
    connect(m_loginTimer, &QTimer::timeout, this, [this] { finishLogin(tr("No sign-in in the browser in time.")); });
    m_loginTimer->start(m_loginTimeoutMs);
    const QUrl url = Api::authorizationUrl(m_login->auth, m_login->state, Api::pkceChallenge(m_login->verifier));
    emit browserOpened(url);
    m_openBrowser(url);
}

void ApiOAuth::finishLogin(const QString &error, const QString &code)
{
    if (!m_login)
        return;
    std::unique_ptr<Login> login = std::move(m_login);
    if (m_loginTimer) {
        m_loginTimer->deleteLater();
        m_loginTimer = nullptr;
    }
    if (m_server) {
        m_server->close();
        m_server->deleteLater(); // the socket that answers may still be writing
        m_server = nullptr;
    }
    if (!error.isEmpty()) {
        login->done({{}, tr("Sign-in failed: %1").arg(error), false});
        return;
    }
    request(login->auth, QStringLiteral("authorization_code"),
            {{QStringLiteral("code"), code},
             {QStringLiteral("redirect_uri"), login->redirectUri},
             {QStringLiteral("code_verifier"), login->verifier}},
            login->ownerId, login->cache, login->done);
}

} // namespace wplus
