#pragma once

#include "ApiDefinitions.h"

#include <QDateTime>
#include <QObject>
#include <QPointer>
#include <QUrl>

#include <functional>

class QTcpServer;
class QTimer;

namespace wplus {

class ApiClient;
class SecretStore;

namespace Api {

// The authentication a request uses: its own, else that of its nearest group that sets one
// (groups nearest first); Inherit at the top means None. `owner` is the id of the node it
// comes from (its secrets and OAuth2 tokens are stored under that id).
ApiAuth effectiveAuth(const ApiDefinition &request, const std::vector<const ApiNode *> &groups, QString *owner = nullptr);

QString authSecretKey(const QString &ownerId, const QString &field); // "auth/<id>/<field>"
QString authSecretPrefix(const QString &ownerId);                    // "auth/<id>/"
QString oauthTokenKey(const QString &ownerId);                       // "oauth/<id>"

// Reads the stored secret fields into `auth`. False (with the missing field names) when a
// stored value is gone or the store is not open.
bool fillAuthSecrets(ApiAuth &auth, const QString &ownerId, const SecretStore *store, QStringList *missing = nullptr);

// Adds the authentication to a built request: an Authorization header (Basic, Bearer,
// OAuth2 with `accessToken`) or the API key as a header or query parameter. A header the
// request sets itself wins. Returns the values to mask.
QStringList applyAuth(ApiRequest &request, const ApiAuth &auth, const QString &accessToken = {});

// PKCE (RFC 7636): a random verifier and its S256 challenge.
QString pkceVerifier();
QString pkceChallenge(const QString &verifier);
// application/x-www-form-urlencoded
QByteArray formEncode(const std::vector<std::pair<QString, QString>> &fields);

struct OAuthToken
{
    QString accessToken;
    QString refreshToken;
    QDateTime expiresAt; // invalid: no expiry given
    QString error;       // the server's error (error, error_description)
    bool isValid(const QDateTime &now) const;
    QByteArray toJson(const QString &fingerprint) const;
    static OAuthToken fromJson(const QByteArray &json, QString *fingerprint);
};
// A token endpoint's answer (RFC 6749 5.1/5.2).
OAuthToken parseTokenResponse(const QByteArray &body, const QDateTime &now);
// What makes a cached token belong to these settings (endpoint, client, scope, grant, user).
QString oauthFingerprint(const ApiAuth &auth);
// The token request for a grant; `extra` adds e.g. code, redirect_uri, refresh_token.
ApiRequest tokenRequest(const ApiAuth &auth, const QString &grantType, const std::vector<std::pair<QString, QString>> &extra);
// The URL the browser opens for the authorization code grant.
QUrl authorizationUrl(const ApiAuth &auth, const QString &state, const QString &challenge);

} // namespace Api

// Gets OAuth2 access tokens (an own implementation, Qt Network
// Authorization is GPL/commercial only). Tokens are cached in the secret store
// with their expiry and refreshed with the refresh token when they run out. The
// authorization code grant opens the browser and takes the answer on a loopback address
// (127.0.0.1) with PKCE and a state check.
class ApiOAuth : public QObject
{
    Q_OBJECT

public:
    struct Result
    {
        QString accessToken;
        QString error;
        bool fromCache = false;
    };
    using Done = std::function<void(const Result &)>;

    ApiOAuth(ApiClient *client, QObject *parent = nullptr);
    ~ApiOAuth() override;

    // `auth` with its secrets and variables filled in. `cache` may be null (no caching).
    // `forceNew`: ignore a cached access token (e.g. after a 401).
    void token(const ApiAuth &auth, const QString &ownerId, SecretStore *cache, Done done, bool forceNew = false);
    // The proxy token requests go through (that of the API request's environment).
    void setProxy(const ApiProxy &proxy, const QString &password)
    {
        m_proxy = proxy;
        m_proxyPassword = password;
    }
    // Forgets the cached token of an owner.
    static void forget(const QString &ownerId, SecretStore *cache);

    // For tests: no real browser; a shorter wait for the browser.
    void setBrowserOpener(std::function<void(const QUrl &)> opener) { m_openBrowser = std::move(opener); }
    void setLoginTimeout(int milliseconds) { m_loginTimeoutMs = milliseconds; }
    std::function<QDateTime()> now = [] { return QDateTime::currentDateTimeUtc(); };

signals:
    void browserOpened(const QUrl &url); // waiting for the sign-in in the browser

private:
    void request(const ApiAuth &auth, const QString &grantType, const std::vector<std::pair<QString, QString>> &extra,
                 const QString &ownerId, SecretStore *cache, Done done);
    void authorizationCode(const ApiAuth &auth, const QString &ownerId, SecretStore *cache, Done done);
    void finishLogin(const QString &error, const QString &code = {});

    ApiClient *m_client;
    ApiProxy m_proxy;
    QString m_proxyPassword;
    std::function<void(const QUrl &)> m_openBrowser;
    int m_loginTimeoutMs = 5 * 60 * 1000;
    // The sign-in that waits for the browser (one at a time).
    struct Login
    {
        ApiAuth auth;
        QString ownerId;
        SecretStore *cache = nullptr;
        QString state;
        QString verifier;
        QString redirectUri;
        QString path;
        Done done;
    };
    std::unique_ptr<Login> m_login;
    QTcpServer *m_server = nullptr;
    QTimer *m_loginTimer = nullptr;
};

} // namespace wplus
