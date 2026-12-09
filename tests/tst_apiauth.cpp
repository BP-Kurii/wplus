// Authentication of API requests: inheritance from groups, the file
// format without secrets, Basic/Bearer/API key, PKCE (RFC 7636 test vector), token
// responses, the OAuth2 grants against a local token server (client credentials,
// password, refresh, authorization code with a simulated browser), the token cache, a
// 401 with a cached token, and the authorization editor in Manage APIs.

#include "app/ApiActions.h"
#include "app/ApiAuth.h"
#include "app/ApiAuthEditor.h"
#include "app/ApiClient.h"
#include "app/ApiDialogs.h"
#include "app/ApiSecrets.h"
#include "app/AppSettings.h"
#include "app/ComparePage.h"
#include "app/MainWindow.h"
#include "core/Document.h"
#include "editor/EditorView.h"

#include <QComboBox>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QTabWidget>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QUrlQuery>
#include <QtTest>

using namespace wplus;

namespace {

struct Received
{
    QString path;
    QMap<QString, QString> form; // decoded body fields
    QByteArray authorization;
};

// A token endpoint (/token) and a protected resource (/data) on 127.0.0.1.
class AuthServer : public QObject
{
public:
    QList<Received> received;
    int expiresIn = 3600;
    bool refuseRefresh = false;
    bool sendRefreshToken = true;
    QSet<QByteArray> validTokens;
    int issued = 0;

    AuthServer()
    {
        connect(&m_server, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket *socket = m_server.nextPendingConnection()) {
                auto buffer = std::make_shared<QByteArray>();
                connect(socket, &QTcpSocket::readyRead, socket, [this, socket, buffer] {
                    *buffer += socket->readAll();
                    const qsizetype end = buffer->indexOf("\r\n\r\n");
                    if (end < 0)
                        return;
                    const QList<QByteArray> lines = buffer->left(end).split('\n');
                    qsizetype length = 0;
                    QByteArray authorization;
                    for (const QByteArray &line : lines) {
                        if (line.toLower().startsWith("content-length:"))
                            length = line.mid(15).trimmed().toLongLong();
                        if (line.toLower().startsWith("authorization:"))
                            authorization = line.mid(14).trimmed();
                    }
                    if (buffer->size() < end + 4 + length)
                        return;
                    Received r;
                    r.path = QString::fromLatin1(lines.first().split(' ').value(1));
                    r.authorization = authorization;
                    const QUrlQuery form(QString::fromUtf8(buffer->mid(end + 4, length)).replace(QLatin1Char('+'), QLatin1String("%20")));
                    for (const auto &[k, v] : form.queryItems(QUrl::FullyDecoded))
                        r.form.insert(k, v);
                    received << r;
                    socket->write(answer(r));
                    socket->disconnectFromHost();
                });
            }
        });
        m_server.listen(QHostAddress::LocalHost);
    }
    QString base() const { return QStringLiteral("http://127.0.0.1:%1").arg(m_server.serverPort()); }
    QList<Received> tokenRequests() const
    {
        QList<Received> list;
        for (const Received &r : received)
            if (r.path == QLatin1String("/token"))
                list << r;
        return list;
    }

private:
    static QByteArray reply(int status, const QByteArray &reason, const QByteArray &body)
    {
        return "HTTP/1.1 " + QByteArray::number(status) + ' ' + reason + "\r\nContent-Type: application/json\r\nContent-Length: "
               + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
    }
    QByteArray answer(const Received &r)
    {
        if (r.path == QLatin1String("/token")) {
            const QString grant = r.form.value("grant_type");
            if (grant == QLatin1String("refresh_token") && refuseRefresh)
                return reply(400, "Bad Request", R"({"error": "invalid_grant", "error_description": "refresh token expired"})");
            if (grant == QLatin1String("password") && r.form.value("password") != QLatin1String("pw"))
                return reply(400, "Bad Request", R"({"error": "invalid_grant", "error_description": "wrong password pw2"})");
            const QByteArray token = "access-" + QByteArray::number(++issued);
            validTokens.insert(token);
            QJsonObject o{{"access_token", QString::fromLatin1(token)}, {"token_type", "Bearer"}, {"expires_in", expiresIn}};
            if (sendRefreshToken)
                o.insert("refresh_token", QStringLiteral("refresh-%1").arg(issued));
            return reply(200, "OK", QJsonDocument(o).toJson(QJsonDocument::Compact));
        }
        if (r.path.startsWith(QLatin1String("/data"))) {
            if (!r.authorization.startsWith("Bearer ") || !validTokens.contains(r.authorization.mid(7)))
                return reply(401, "Unauthorized", R"({"error": "unauthorized"})");
            return reply(200, "OK", R"({"ok": true})");
        }
        return reply(404, "Not Found", "{}");
    }
    QTcpServer m_server;
};

ApiAuth oauth(const QString &base, ApiAuth::Grant grant = ApiAuth::Grant::ClientCredentials)
{
    ApiAuth a;
    a.kind = ApiAuth::Kind::OAuth2;
    a.grant = grant;
    a.tokenUrl = base + "/token";
    a.authorizationUrl = base + "/authorize";
    a.clientId = "client";
    a.clientSecret = "s3cret";
    a.scope = "read write";
    a.redirectUri = "http://127.0.0.1:0/callback";
    return a;
}

// Runs a token request to its end.
ApiOAuth::Result fetch(ApiOAuth &oauth, const ApiAuth &auth, SecretStore *cache, bool forceNew = false)
{
    std::optional<ApiOAuth::Result> result;
    oauth.token(auth, "owner", cache, [&](const ApiOAuth::Result &r) { result = r; }, forceNew);
    if (!QTest::qWaitFor([&] { return result.has_value(); }, 10000))
        return {{}, QStringLiteral("timeout"), false};
    return *result;
}

QByteArray header(const ApiRequest &request, const QByteArray &name)
{
    for (const auto &[n, v] : request.headers)
        if (n.compare(name, Qt::CaseInsensitive) == 0)
            return v;
    return {};
}

} // namespace

class TestApiAuth : public QObject
{
    Q_OBJECT

private slots:
    void inheritance()
    {
        ApiDefinition request;
        request.id = "r";
        ApiNode inner = ApiNode::makeGroup("Inner", {}, "inner");
        ApiNode outer = ApiNode::makeGroup("Outer", {}, "outer");
        outer.api.auth.kind = ApiAuth::Kind::Bearer;
        QString owner;
        QCOMPARE(Api::effectiveAuth(request, {&inner, &outer}, &owner).kind, ApiAuth::Kind::Bearer);
        QCOMPARE(owner, QStringLiteral("outer"));
        inner.api.auth.kind = ApiAuth::Kind::None; // the nearest group wins, also with "none"
        QCOMPARE(Api::effectiveAuth(request, {&inner, &outer}, &owner).kind, ApiAuth::Kind::None);
        request.auth.kind = ApiAuth::Kind::Basic;
        QCOMPARE(Api::effectiveAuth(request, {&inner, &outer}, &owner).kind, ApiAuth::Kind::Basic);
        QCOMPARE(owner, QStringLiteral("r"));
        request.auth.kind = ApiAuth::Kind::Inherit;
        QCOMPARE(Api::effectiveAuth(request, {}, &owner).kind, ApiAuth::Kind::None);
        QVERIFY(owner.isEmpty());
    }

    void fileFormatWithoutSecrets()
    {
        QTemporaryDir dir;
        ApiDefinition request;
        request.id = "r1";
        request.name = "R";
        request.url = "https://x";
        request.auth.kind = ApiAuth::Kind::Basic;
        request.auth.user = "anna";
        request.auth.password = "pa55word"; // never written
        request.auth.storedSecrets = {"password", "token"}; // "token" is not used by Basic
        ApiNode group = ApiNode::makeGroup("G", {ApiNode::request(request)}, "g");
        group.api.auth = oauth("https://login");
        group.api.auth.storedSecrets = {"clientSecret"};
        ApiStore store(dir.filePath("apis"));
        QVERIFY(store.save({group}));
        QFile file(dir.filePath("apis/g.json"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray data = file.readAll();
        QVERIFY(!data.contains("pa55word"));
        QVERIFY(!data.contains("s3cret"));
        const ApiNode back = ApiStore(dir.filePath("apis")).roots().front();
        QCOMPARE(back.api.auth.kind, ApiAuth::Kind::OAuth2);
        QCOMPARE(back.api.auth.tokenUrl, QStringLiteral("https://login/token"));
        QCOMPARE(back.api.auth.storedSecrets, QStringList{"clientSecret"});
        QVERIFY(back.api.auth.clientSecret.isEmpty());
        const ApiAuth &r = back.children.front().api.auth;
        QCOMPARE(r.kind, ApiAuth::Kind::Basic);
        QCOMPARE(r.user, QStringLiteral("anna"));
        QCOMPARE(r.storedSecrets, QStringList{"password"});
        // Inherit writes nothing.
        QVERIFY(Api::authToJson(ApiAuth{}).isEmpty());
    }

    void secretsFromTheStore()
    {
        ApiAuth auth;
        auth.kind = ApiAuth::Kind::Basic;
        auth.storedSecrets = {"password"};
        MemorySecretStore store;
        QStringList missing;
        QVERIFY(!Api::fillAuthSecrets(auth, "r", &store, &missing));
        QCOMPARE(missing, QStringList{"password"});
        QVERIFY(store.write(Api::authSecretKey("r", "password"), "pw"));
        QVERIFY(Api::fillAuthSecrets(auth, "r", &store));
        QCOMPARE(auth.password, QStringLiteral("pw"));
        auth.storedSecrets.clear(); // nothing stored: nothing needed
        QVERIFY(Api::fillAuthSecrets(auth, "r", nullptr));
    }

    void applyingAuthentication()
    {
        ApiRequest base;
        base.url = "https://h/x?a=1#top";
        ApiAuth a;
        a.kind = ApiAuth::Kind::Basic;
        a.user = "anna";
        a.password = "pä55";
        ApiRequest r = base;
        QStringList secrets = Api::applyAuth(r, a);
        QCOMPARE(header(r, "Authorization"), "Basic " + QByteArray("anna:p\xC3\xA4" "55").toBase64());
        QVERIFY(secrets.contains("pä55"));
        QVERIFY(secrets.contains(QString::fromLatin1(QByteArray("anna:p\xC3\xA4" "55").toBase64())));

        a.kind = ApiAuth::Kind::Bearer;
        a.token = "tok";
        r = base;
        QCOMPARE(Api::applyAuth(r, a), QStringList{"tok"});
        QCOMPARE(header(r, "authorization"), QByteArray("Bearer tok"));
        // A header the request sets itself wins.
        r = base;
        r.headers.emplace_back("authorization", "Custom x");
        Api::applyAuth(r, a);
        QCOMPARE(r.headers.size(), size_t(1));

        a.kind = ApiAuth::Kind::ApiKey;
        a.keyName = "X-Key";
        a.keyValue = "k&1";
        r = base;
        Api::applyAuth(r, a);
        QCOMPARE(header(r, "X-Key"), QByteArray("k&1"));
        a.keyInQuery = true;
        a.keyName = "api key";
        r = base;
        secrets = Api::applyAuth(r, a);
        QCOMPARE(r.url, QStringLiteral("https://h/x?a=1&api%20key=k%261#top"));
        QVERIFY(secrets.contains("k%261")); // masked in the URL too
        QCOMPARE(ApiClient::masked(r.url, secrets), QStringLiteral("https://h/x?a=1&api%20key=***#top"));

        a.kind = ApiAuth::Kind::OAuth2;
        r = base;
        Api::applyAuth(r, a, "access");
        QCOMPARE(header(r, "Authorization"), QByteArray("Bearer access"));
    }

    void pkceAndForms()
    {
        // RFC 7636, appendix B.
        QCOMPARE(Api::pkceChallenge("dBjftJeZ4CVP-mB92K27uhbUJU1p1r_wW1gFWFOEjXk"),
                 QStringLiteral("E9Melhoa2OwvFrEMTJguCHaoeK1t8URWbuGJSstw-cM"));
        const QString verifier = Api::pkceVerifier();
        QVERIFY(verifier.size() >= 43 && verifier.size() <= 128);
        QVERIFY(QRegularExpression("^[A-Za-z0-9_-]+$").match(verifier).hasMatch());
        QVERIFY(Api::pkceVerifier() != verifier);
        QCOMPARE(Api::formEncode({{"a b", "x+y&z"}, {"e", ""}}), QByteArray("a%20b=x%2By%26z&e="));

        ApiAuth a = oauth("https://login");
        ApiRequest r = Api::tokenRequest(a, "client_credentials", {{"scope", "read"}});
        QCOMPARE(r.method, QStringLiteral("POST"));
        QCOMPARE(header(r, "Authorization"), "Basic " + QByteArray("client:s3cret").toBase64());
        QVERIFY(!r.body.contains("s3cret"));
        a.clientSecretInBody = true;
        r = Api::tokenRequest(a, "client_credentials", {});
        QVERIFY(header(r, "Authorization").isEmpty());
        QVERIFY(r.body.contains("client_id=client&client_secret=s3cret"));
        QVERIFY(r.secrets.contains("s3cret"));

        const QUrl url = Api::authorizationUrl(a, "st", "ch");
        const QUrlQuery q(url);
        QCOMPARE(q.queryItemValue("response_type"), QStringLiteral("code"));
        QCOMPARE(q.queryItemValue("redirect_uri", QUrl::FullyDecoded), a.redirectUri);
        QCOMPARE(q.queryItemValue("scope", QUrl::FullyDecoded), QStringLiteral("read write"));
        QCOMPARE(q.queryItemValue("code_challenge_method"), QStringLiteral("S256"));
    }

    void tokenResponses()
    {
        const QDateTime now = QDateTime::fromString("2026-11-12T10:00:00Z", Qt::ISODate);
        Api::OAuthToken t = Api::parseTokenResponse(R"({"access_token":"a","expires_in":"60","refresh_token":"r"})", now);
        QCOMPARE(t.accessToken, QStringLiteral("a"));
        QCOMPARE(t.expiresAt, now.addSecs(60));
        QVERIFY(t.isValid(now));
        QVERIFY(!t.isValid(now.addSecs(31))); // renewed a little early
        t = Api::parseTokenResponse(R"({"error":"invalid_client","error_description":"bad"})", now);
        QCOMPARE(t.error, QStringLiteral("invalid_client: bad"));
        t = Api::parseTokenResponse("access_token=x%2By&token_type=bearer", now); // form-encoded
        QCOMPARE(t.accessToken, QStringLiteral("x+y"));
        QVERIFY(!t.expiresAt.isValid());
        QVERIFY(t.isValid(now.addYears(1)));
        QVERIFY(!Api::parseTokenResponse("{}", now).error.isEmpty());

        // The cache entry keeps the settings' fingerprint.
        QString print;
        const Api::OAuthToken back = Api::OAuthToken::fromJson(Api::parseTokenResponse(R"({"access_token":"a","expires_in":60})", now).toJson("fp"), &print);
        QCOMPARE(print, QStringLiteral("fp"));
        QCOMPARE(back.expiresAt, now.addSecs(60));
        ApiAuth a = oauth("https://x");
        const QString before = Api::oauthFingerprint(a);
        a.clientSecret = "other"; // the secret is not part of it
        QCOMPARE(Api::oauthFingerprint(a), before);
        a.scope = "read";
        QVERIFY(Api::oauthFingerprint(a) != before);
    }

    void clientCredentialsCacheAndRefresh()
    {
        AuthServer server;
        ApiClient client;
        ApiOAuth oauth(&client);
        QDateTime clock = QDateTime::currentDateTimeUtc();
        oauth.now = [&clock] { return clock; };
        MemorySecretStore cache;
        const ApiAuth auth = ::oauth(server.base());

        ApiOAuth::Result r = fetch(oauth, auth, &cache);
        QCOMPARE(r.error, QString());
        QCOMPARE(r.accessToken, QStringLiteral("access-1"));
        QVERIFY(!r.fromCache);
        QCOMPARE(server.tokenRequests().size(), 1);
        const Received first = server.tokenRequests().first();
        QCOMPARE(first.form.value("grant_type"), QStringLiteral("client_credentials"));
        QCOMPARE(first.form.value("scope"), QStringLiteral("read write"));
        QCOMPARE(first.authorization, "Basic " + QByteArray("client:s3cret").toBase64());
        QVERIFY(cache.read("oauth/owner").has_value());
        QVERIFY(!cache.read("oauth/owner")->contains("s3cret"));

        // Cached while valid.
        r = fetch(oauth, auth, &cache);
        QVERIFY(r.fromCache);
        QCOMPARE(server.tokenRequests().size(), 1);
        // Expired: the refresh token is used.
        clock = clock.addSecs(3600);
        r = fetch(oauth, auth, &cache);
        QCOMPARE(r.accessToken, QStringLiteral("access-2"));
        QCOMPARE(server.tokenRequests().last().form.value("grant_type"), QStringLiteral("refresh_token"));
        QCOMPARE(server.tokenRequests().last().form.value("refresh_token"), QStringLiteral("refresh-1"));
        // A refused refresh: the grant runs again.
        server.refuseRefresh = true;
        clock = clock.addSecs(3600);
        r = fetch(oauth, auth, &cache);
        QCOMPARE(r.accessToken, QStringLiteral("access-3"));
        QCOMPARE(server.tokenRequests().last().form.value("grant_type"), QStringLiteral("client_credentials"));
        // Other settings: the cached token does not count; forceNew skips it as well.
        ApiAuth other = auth;
        other.scope = "admin";
        QVERIFY(!fetch(oauth, other, &cache).fromCache);
        const int count = int(server.tokenRequests().size());
        QVERIFY(!fetch(oauth, other, &cache, true).fromCache);
        // The refresh token first (the server refuses it here), then the grant.
        QCOMPARE(int(server.tokenRequests().size()), count + 2);
        ApiOAuth::forget("owner", &cache);
        QVERIFY(!cache.read("oauth/owner"));
        // Without a cache it still works.
        QVERIFY(fetch(oauth, auth, nullptr).error.isEmpty());
    }

    void passwordGrantAndErrors()
    {
        AuthServer server;
        ApiClient client;
        ApiOAuth oauth(&client);
        ApiAuth auth = ::oauth(server.base(), ApiAuth::Grant::Password);
        auth.clientSecret.clear(); // a public client: client_id in the body
        auth.user = "anna";
        auth.password = "pw2";
        ApiOAuth::Result r = fetch(oauth, auth, nullptr);
        QVERIFY2(r.error.contains("invalid_grant"), qPrintable(r.error));
        QVERIFY(r.error.contains("wrong password ***")); // the password is masked in the message
        auth.password = "pw";
        r = fetch(oauth, auth, nullptr);
        QVERIFY2(r.error.isEmpty(), qPrintable(r.error));
        const Received last = server.tokenRequests().last();
        QCOMPARE(last.form.value("username"), QStringLiteral("anna"));
        QCOMPARE(last.form.value("client_id"), QStringLiteral("client"));
        QVERIFY(last.authorization.isEmpty());

        auth.tokenUrl = "http://127.0.0.1:1/token"; // nobody listens
        r = fetch(oauth, auth, nullptr);
        QVERIFY2(r.error.contains("cannot be reached"), qPrintable(r.error));
        auth.tokenUrl.clear();
        QVERIFY(!fetch(oauth, auth, nullptr).error.isEmpty());
    }

    void authorizationCodeWithPkce()
    {
        AuthServer server;
        ApiClient client;
        ApiOAuth oauth(&client);
        QUrl opened;
        oauth.setBrowserOpener([&opened](const QUrl &url) { opened = url; }); // no real browser
        MemorySecretStore cache;
        const ApiAuth auth = ::oauth(server.base(), ApiAuth::Grant::AuthorizationCode);

        std::optional<ApiOAuth::Result> result;
        oauth.token(auth, "owner", &cache, [&](const ApiOAuth::Result &r) { result = r; });
        QVERIFY(opened.isValid());
        QVERIFY(opened.toString().startsWith(server.base() + "/authorize?"));
        const QUrlQuery query(opened);
        const QUrl redirect(query.queryItemValue("redirect_uri", QUrl::FullyDecoded));
        QCOMPARE(redirect.host(), QStringLiteral("127.0.0.1"));
        QVERIFY(redirect.port() > 0); // port 0: a free one was chosen
        const QString state = query.queryItemValue("state");
        const QString challenge = query.queryItemValue("code_challenge");

        // A second sign-in waits for the first.
        std::optional<ApiOAuth::Result> second;
        oauth.token(auth, "other", nullptr, [&](const ApiOAuth::Result &r) { second = r; });
        QVERIFY(second && second->error.contains("still waiting"));

        // The "browser" first asks for a favicon, then comes back with the code.
        const auto get = [](const QUrl &url) {
            QTcpSocket socket;
            socket.connectToHost(QHostAddress::LocalHost, quint16(url.port()));
            if (!socket.waitForConnected(3000))
                return QByteArray();
            socket.write("GET " + url.toEncoded(QUrl::RemoveScheme | QUrl::RemoveAuthority) + " HTTP/1.1\r\nHost: x\r\n\r\n");
            QByteArray answer;
            (void)QTest::qWaitFor([&] {
                answer += socket.readAll();
                return socket.state() == QAbstractSocket::UnconnectedState || answer.contains("</html>");
            }, 3000);
            return answer;
        };
        QUrl favicon = redirect;
        favicon.setPath("/favicon.ico");
        QVERIFY(get(favicon).startsWith("HTTP/1.1 404"));
        QUrl back = redirect;
        back.setQuery("code=the-code&state=" + state);
        const QByteArray page = get(back);
        QVERIFY(page.contains("200 OK"));
        QVERIFY(page.contains("close this tab"));
        QTRY_VERIFY(result.has_value());
        QVERIFY2(result->error.isEmpty(), qPrintable(result->error));
        const Received exchange = server.tokenRequests().last();
        QCOMPARE(exchange.form.value("grant_type"), QStringLiteral("authorization_code"));
        QCOMPARE(exchange.form.value("code"), QStringLiteral("the-code"));
        QCOMPARE(exchange.form.value("redirect_uri"), redirect.toString());
        QCOMPARE(Api::pkceChallenge(exchange.form.value("code_verifier")), challenge);

        // A wrong state is refused; so is an error from the provider; and no answer in time.
        oauth.token(auth, "owner2", nullptr, [&](const ApiOAuth::Result &r) { result = r; }, true);
        result.reset();
        QUrl wrong(QUrlQuery(opened).queryItemValue("redirect_uri", QUrl::FullyDecoded));
        wrong.setQuery("code=x&state=forged");
        get(wrong);
        QTRY_VERIFY(result.has_value());
        QVERIFY(result->error.contains("state"));
        result.reset();
        oauth.token(auth, "owner3", nullptr, [&](const ApiOAuth::Result &r) { result = r; }, true);
        QUrl denied(QUrlQuery(opened).queryItemValue("redirect_uri", QUrl::FullyDecoded));
        denied.setQuery("error=access_denied&error_description=user%20said%20no&state="
                        + QUrlQuery(opened).queryItemValue("state"));
        get(denied);
        QTRY_VERIFY(result.has_value());
        QVERIFY(result->error.contains("user said no"));
        result.reset();
        oauth.setLoginTimeout(100);
        oauth.token(auth, "owner4", nullptr, [&](const ApiOAuth::Result &r) { result = r; }, true);
        QTRY_VERIFY(result.has_value());
        QVERIFY(result->error.contains("in time"));
    }

    // The API menu: OAuth2 of the group; a cached token the server no longer takes (401)
    // is replaced once and the request sent again.
    void requestsThroughTheMenu()
    {
        AuthServer server;
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.restoreSession = false;
        values.apiSecretStorage = "session"; // never the real keychain in tests
        settings.setValues(values);
        ApiDefinition request;
        request.id = "data";
        request.name = "Data";
        request.url = server.base() + "/data";
        ApiNode group = ApiNode::makeGroup("Secured", {ApiNode::request(request)}, "secured");
        group.api.auth = oauth(server.base());
        group.api.auth.clientSecret.clear();
        group.api.auth.storedSecrets = {"clientSecret"};
        QVERIFY(ApiStore(dir.filePath("apis")).save({group}));
        MainWindow window(&settings);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *secrets = window.findChild<ApiSecrets *>();
        QVERIFY(secrets->current()->write(Api::authSecretKey("secured", "clientSecret"), "s3cret"));
        auto *actions = window.findChild<ApiActions *>();
        auto *tabs = window.findChild<QTabWidget *>();

        actions->runWith("data", {});
        QTRY_COMPARE(tabs->count(), 1);
        QCOMPARE(server.tokenRequests().size(), 1);
        QCOMPARE(server.tokenRequests().first().authorization, "Basic " + QByteArray("client:s3cret").toBase64());
        QCOMPARE(server.received.last().authorization, QByteArray("Bearer access-1"));

        server.validTokens.clear(); // the server forgot the token: 401, a new one, sent again
        actions->runWith("data", {});
        QTRY_COMPARE(server.received.last().authorization, QByteArray("Bearer access-2"));
        QTRY_VERIFY(window.findChild<ComparePage *>() || tabs->count() == 2);
        QVERIFY(!window.findChild<QMessageBox *>("apiErrorBox"));

        // A stored secret that is gone: a message, nothing sent.
        secrets->current()->remove(Api::authSecretKey("secured", "clientSecret"));
        const int sent = int(server.received.size());
        actions->runWith("data", {});
        QMessageBox *box = nullptr;
        QTRY_VERIFY((box = window.findChild<QMessageBox *>("apiErrorBox")) && box->isVisible());
        QVERIFY(box->text().contains("clientSecret"));
        box->close();
        QCOMPARE(int(server.received.size()), sent);
    }

    void managerEditsAuthentication()
    {
        QTemporaryDir dir;
        ApiSecrets secrets(dir.filePath("v.vault"));
        secrets.setKind(ApiSecrets::Kind::Session);
        SecretStore *store = secrets.current();
        ApiDefinition request;
        request.id = "r";
        request.name = "R";
        request.url = "https://x";
        request.auth.kind = ApiAuth::Kind::Basic;
        request.auth.user = "anna";
        request.auth.storedSecrets = {"password"};
        ApiDefinition gone = request;
        gone.id = "gone";
        gone.name = "Gone";
        ApiNode group = ApiNode::makeGroup("G", {ApiNode::request(request)}, "g");
        ApiStore apis(dir.filePath("apis"));
        QVERIFY(apis.save({group, ApiNode::request(gone)}));
        QVERIFY(store->write(Api::authSecretKey("r", "password"), "old"));
        QVERIFY(store->write(Api::authSecretKey("gone", "password"), "x"));
        QVERIFY(store->write(Api::oauthTokenKey("gone"), "{}"));

        ApiManagerDialog dialog(&apis, nullptr, &secrets);
        QTreeWidget *tree = dialog.tree();
        // The group: Bearer with a typed token.
        tree->setCurrentItem(tree->topLevelItem(0));
        ApiAuthEditor *groupAuth = dialog.groupAuth();
        QCOMPARE(groupAuth->kindBox()->currentData().toInt(), int(ApiAuth::Kind::Inherit));
        groupAuth->kindBox()->setCurrentIndex(groupAuth->kindBox()->findData(int(ApiAuth::Kind::Bearer)));
        groupAuth->field("token")->setText("group-token");
        // The request: it shows "(stored)"; switched to inherit, its password goes.
        tree->setCurrentItem(tree->topLevelItem(0)->child(0));
        ApiAuthEditor *requestAuth = dialog.requestAuth();
        QCOMPARE(requestAuth->kindBox()->currentData().toInt(), int(ApiAuth::Kind::Basic));
        QCOMPARE(requestAuth->field("user")->text(), QStringLiteral("anna"));
        QCOMPARE(requestAuth->field("password")->placeholderText(), QStringLiteral("(stored)"));
        QVERIFY(requestAuth->field("password")->text().isEmpty());
        requestAuth->kindBox()->setCurrentIndex(requestAuth->kindBox()->findData(int(ApiAuth::Kind::Inherit)));
        // Back to the group: the typed token is pending.
        tree->setCurrentItem(tree->topLevelItem(0));
        QCOMPARE(groupAuth->field("token")->placeholderText(), QStringLiteral("(changed)"));
        // An OAuth2 problem is reported.
        groupAuth->kindBox()->setCurrentIndex(groupAuth->kindBox()->findData(int(ApiAuth::Kind::OAuth2)));
        dialog.accept();
        QVERIFY(dialog.result() != QDialog::Accepted);
        groupAuth->kindBox()->setCurrentIndex(groupAuth->kindBox()->findData(int(ApiAuth::Kind::Bearer)));
        // "Gone" is deleted.
        tree->setCurrentItem(tree->topLevelItem(1));
        dialog.removeItem();
        dialog.accept();
        QCOMPARE(dialog.result(), int(QDialog::Accepted));

        QCOMPARE(store->keys(), QStringList{Api::authSecretKey("g", "token")});
        QCOMPARE(store->read(Api::authSecretKey("g", "token")).value_or(QString()), QStringLiteral("group-token"));
        ApiStore again(dir.filePath("apis"));
        QCOMPARE(again.roots().size(), size_t(1));
        QCOMPARE(again.roots()[0].api.auth.kind, ApiAuth::Kind::Bearer);
        QCOMPARE(again.roots()[0].api.auth.storedSecrets, QStringList{"token"});
        QCOMPARE(again.roots()[0].children[0].api.auth.kind, ApiAuth::Kind::Inherit);
    }

    void validation()
    {
        ApiAuth a;
        a.kind = ApiAuth::Kind::ApiKey;
        a.keyName.clear();
        QCOMPARE(Api::validateAuth(a).size(), 1);
        a = oauth("https://x", ApiAuth::Grant::AuthorizationCode);
        QVERIFY(Api::validateAuth(a).isEmpty());
        a.redirectUri = "https://example.org/cb";
        QCOMPARE(Api::validateAuth(a).size(), 1);
        a.tokenUrl = "{{tokenUrl}}"; // a variable is fine
        a.redirectUri = "http://localhost:9000/cb";
        QVERIFY(Api::validateAuth(a).isEmpty());
        a.clientId.clear();
        QCOMPARE(Api::validateAuth(a).size(), 1);
    }
};

QTEST_MAIN(TestApiAuth)
#include "tst_apiauth.moc"
