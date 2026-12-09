// Certificates and proxies of API requests: the file format and
// inheritance, a TLS server with a self-signed certificate (refused by default, accepted
// on first use and remembered, a changed certificate refused), client certificates
// (PKCS#12, PEM with an encrypted key), an HTTP proxy with credentials, and the editors.

#include "app/ApiActions.h"
#include "app/ApiClient.h"
#include "app/ApiConnection.h"
#include "app/ApiConnectionEditor.h"
#include "app/ApiDialogs.h"
#include "app/ApiEnvironmentDialogs.h"
#include "app/ApiSecrets.h"
#include "app/ApiVariables.h"
#include "app/AppSettings.h"
#include "app/MainWindow.h"

#include <QComboBox>
#include <QFile>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QSpinBox>
#include <QSslKey>
#include <QSslServer>
#include <QSslSocket>
#include <QTabWidget>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QtTest>

using namespace wplus;

namespace {

QString tlsFile(const QString &name)
{
    return QStringLiteral(WPLUS_TEST_TLS_DIR "/") + name;
}

QByteArray readAll(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QString fingerprintOf(const QString &certificate)
{
    return QString::fromLatin1(QSslCertificate(readAll(certificate), QSsl::Pem).digest(QCryptographicHash::Sha256).toHex());
}

// An HTTPS server on 127.0.0.1 with one of the test certificates; it asks for a client
// certificate without checking it and remembers whose it was.
class TlsServer : public QObject
{
public:
    QString lastClient; // the common name of the client certificate, if any
    int requests = 0;

    explicit TlsServer(const QString &name = QStringLiteral("server"))
    {
        setCertificate(name);
        connect(&m_server, &QSslServer::pendingConnectionAvailable, this, [this] {
            while (auto *socket = qobject_cast<QSslSocket *>(m_server.nextPendingConnection())) {
                auto buffer = std::make_shared<QByteArray>();
                connect(socket, &QSslSocket::readyRead, socket, [this, socket, buffer] {
                    *buffer += socket->readAll();
                    if (!buffer->contains("\r\n\r\n"))
                        return;
                    ++requests;
                    const QSslCertificate peer = socket->peerCertificate();
                    lastClient = peer.isNull() ? QString() : peer.subjectInfo(QSslCertificate::CommonName).value(0);
                    const QByteArray body = "{\"secure\": true}";
                    socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " + QByteArray::number(body.size())
                                  + "\r\nConnection: close\r\n\r\n" + body);
                    socket->disconnectFromHost();
                });
            }
        });
        QVERIFY(m_server.listen(QHostAddress::LocalHost));
    }
    void setCertificate(const QString &name)
    {
        QSslConfiguration configuration = QSslConfiguration::defaultConfiguration();
        configuration.setLocalCertificate(QSslCertificate(readAll(tlsFile(name + ".crt")), QSsl::Pem));
        configuration.setPrivateKey(QSslKey(readAll(tlsFile(name + ".key")), QSsl::Rsa, QSsl::Pem));
        configuration.setPeerVerifyMode(QSslSocket::QueryPeer);
        m_server.setSslConfiguration(configuration);
    }
    QString url(const QString &path = QStringLiteral("/data")) const
    {
        return QStringLiteral("https://127.0.0.1:%1%2").arg(m_server.serverPort()).arg(path);
    }

private:
    QSslServer m_server;
};

// An HTTP proxy that answers itself: it records the request line and Proxy-Authorization.
class ProxyServer : public QObject
{
public:
    QByteArray requestLine;
    QByteArray authorization;

    ProxyServer()
    {
        connect(&m_server, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket *socket = m_server.nextPendingConnection()) {
                auto buffer = std::make_shared<QByteArray>();
                connect(socket, &QTcpSocket::readyRead, socket, [this, socket, buffer] {
                    *buffer += socket->readAll();
                    if (!buffer->contains("\r\n\r\n"))
                        return;
                    const QList<QByteArray> lines = buffer->left(buffer->indexOf("\r\n\r\n")).split('\n');
                    QByteArray auth;
                    for (const QByteArray &line : lines)
                        if (line.toLower().startsWith("proxy-authorization:"))
                            auth = line.mid(20).trimmed();
                    buffer->clear();
                    if (auth.isEmpty()) { // ask for credentials first, as real proxies do
                        socket->write("HTTP/1.1 407 Proxy Authentication Required\r\nProxy-Authenticate: Basic realm=\"test\"\r\n"
                                      "Content-Length: 0\r\n\r\n");
                        return;
                    }
                    requestLine = lines.first().trimmed();
                    authorization = auth;
                    socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 13\r\nConnection: close\r\n\r\n"
                                  "via the proxy");
                    socket->disconnectFromHost();
                });
            }
        });
        m_server.listen(QHostAddress::LocalHost);
    }
    quint16 port() const { return m_server.serverPort(); }

private:
    QTcpServer m_server;
};

ApiResponse send(ApiClient &client, const ApiRequest &request)
{
    std::optional<ApiResponse> result;
    client.send(request, 10, [&](const ApiResponse &r) { result = r; });
    (void)QTest::qWaitFor([&] { return result.has_value(); }, 15000);
    return result.value_or(ApiResponse{});
}

} // namespace

class TestApiTls : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        if (!QSslSocket::supportsSsl())
            QSKIP("no TLS backend");
    }

    void model()
    {
        ApiConnection c;
        c.certificates = ApiConnection::Certificates::TrustFirst;
        c.clientCertificate = "C:/certs/me.p12";
        c.passwordStored = true;
        QCOMPARE(Api::connectionFromJson(Api::connectionToJson(c)), c);
        QVERIFY(Api::connectionToJson(ApiConnection{}).isEmpty());

        ApiDefinition request;
        request.id = "r";
        ApiNode inner = ApiNode::makeGroup("Inner", {}, "inner");
        ApiNode outer = ApiNode::makeGroup("Outer", {}, "outer");
        outer.api.connection = c;
        QString owner;
        ApiConnection effective = Api::effectiveConnection(request, {&inner, &outer}, &owner);
        QCOMPARE(effective.certificates, ApiConnection::Certificates::TrustFirst);
        QCOMPARE(effective.clientCertificate, c.clientCertificate);
        QCOMPARE(owner, QStringLiteral("outer"));
        inner.api.connection.certificates = ApiConnection::Certificates::Verify; // nearest wins, each part on its own
        effective = Api::effectiveConnection(request, {&inner, &outer}, &owner);
        QCOMPARE(effective.certificates, ApiConnection::Certificates::Verify);
        QCOMPARE(owner, QStringLiteral("outer"));
        QCOMPARE(Api::effectiveConnection(request, {}, &owner).certificates, ApiConnection::Certificates::Verify);
        QVERIFY(owner.isEmpty());

        ApiEnvironments environments;
        QString proxyOwner;
        QCOMPARE(environments.effectiveProxy(&proxyOwner).kind, ApiProxy::Kind::System);
        QCOMPARE(proxyOwner, QStringLiteral("global"));
        environments.proxy = {ApiProxy::Kind::Http, "proxy.local", 3128, "anna", true};
        environments.environments = {{"dev", "Dev", {}, {}}, {"prod", "Prod", {}, {ApiProxy::Kind::None, {}, 8080, {}, false}}};
        environments.activeId = "dev"; // inherits the global one
        QCOMPARE(environments.effectiveProxy(&proxyOwner).host, QStringLiteral("proxy.local"));
        environments.activeId = "prod";
        QCOMPARE(environments.effectiveProxy(&proxyOwner).kind, ApiProxy::Kind::None);
        QCOMPARE(proxyOwner, QStringLiteral("prod"));
        const ApiEnvironments back = ApiEnvironments::fromJson(environments.toJson());
        QCOMPARE(back, environments);

        QCOMPARE(Api::endpointOf("https://API.example.org/x"), QStringLiteral("api.example.org:443"));
        QCOMPARE(Api::endpointOf("http://h:8080/x"), QStringLiteral("h:8080"));
        QCOMPARE(Api::endpointOf("http://h/x"), QStringLiteral("h:80"));

        QTemporaryDir dir;
        {
            ApiTrustStore trust(dir.filePath("trust.json"));
            QVERIFY(trust.fingerprint("h:443").isEmpty());
            QVERIFY(trust.remember("h:443", "abc"));
        }
        ApiTrustStore again(dir.filePath("trust.json"));
        QCOMPARE(again.fingerprint("h:443"), QStringLiteral("abc"));
        QVERIFY(again.forget("h:443"));
        QVERIFY(ApiTrustStore(dir.filePath("trust.json")).all().isEmpty());
    }

    void selfSignedCertificates()
    {
        TlsServer server;
        ApiClient client;
        ApiRequest request;
        request.method = "GET";
        request.url = server.url();

        // Verified: refused, with the reason and a hint.
        ApiResponse r = send(client, request);
        QVERIFY(!r.ok);
        QVERIFY(!r.sslErrors.isEmpty());
        QVERIFY(ApiClient::hint(request, r).contains("self-signed"));
        QCOMPARE(server.requests, 0);

        // Trust on first use: accepted, its fingerprint reported to be remembered.
        request.trustFirstCertificate = true;
        r = send(client, request);
        QVERIFY2(r.ok, qPrintable(r.error));
        QCOMPARE(r.body, QByteArray("{\"secure\": true}"));
        QVERIFY(r.certificateNewlyTrusted);
        QCOMPARE(r.certificateFingerprint, fingerprintOf(tlsFile("server.crt")));
        QVERIFY(ApiClient::diagnosis(request, r).contains(r.certificateFingerprint));

        // The remembered one: accepted, nothing new.
        request.pinnedCertificate = r.certificateFingerprint;
        r = send(client, request);
        QVERIFY(r.ok);
        QVERIFY(!r.certificateNewlyTrusted);

        // Another certificate on the same address: refused.
        server.setCertificate("server2");
        const int before = server.requests;
        r = send(client, request);
        QVERIFY(!r.ok);
        QVERIFY(r.certificateChanged);
        QVERIFY(r.error.contains("not the one accepted before"));
        QVERIFY(ApiClient::hint(request, r).contains("forget"));
        QCOMPARE(server.requests, before);
    }

    void clientCertificates()
    {
        TlsServer server;
        ApiClient client;
        ApiRequest request;
        request.method = "GET";
        request.url = server.url();
        request.trustFirstCertificate = true;

        request.clientCertificate = tlsFile("client.p12");
        request.clientPassword = "test-pass";
        ApiResponse r = send(client, request);
        QVERIFY2(r.ok, qPrintable(r.error));
        QCOMPARE(server.lastClient, QStringLiteral("wplus test client"));

        request.clientPassword = "wrong";
        r = send(client, request);
        QVERIFY(!r.ok);
        QVERIFY(r.error.contains("client.p12"));

        server.lastClient.clear();
        request.clientCertificate = tlsFile("client.crt");
        request.clientKey = tlsFile("client-encrypted.key");
        request.clientPassword = "test-pass";
        r = send(client, request);
        QVERIFY2(r.ok, qPrintable(r.error));
        QCOMPARE(server.lastClient, QStringLiteral("wplus test client"));

        request.clientKey = tlsFile("missing.key");
        QVERIFY(send(client, request).error.contains("missing.key"));
    }

    void proxies()
    {
        ProxyServer proxy;
        ApiClient client;
        ApiRequest request;
        request.method = "GET";
        request.url = "http://api.example.invalid/x?y=1"; // only the proxy can answer this
        request.proxy = {ApiProxy::Kind::Http, "127.0.0.1", proxy.port(), "anna", true};
        request.proxyPassword = "pr0xy";
        const ApiResponse r = send(client, request);
        QVERIFY2(r.ok, qPrintable(r.error));
        QCOMPARE(r.body, QByteArray("via the proxy"));
        QCOMPARE(proxy.requestLine, QByteArray("GET http://api.example.invalid/x?y=1 HTTP/1.1"));
        QCOMPARE(proxy.authorization, "Basic " + QByteArray("anna:pr0xy").toBase64());
        QVERIFY(ApiClient::diagnosis(request, r).contains(QStringLiteral("127.0.0.1:%1").arg(proxy.port())));

        request.proxy.kind = ApiProxy::Kind::Socks5;
        QCOMPARE(ApiClient::proxyFor(request, QUrl(request.url)).type(), QNetworkProxy::Socks5Proxy);
        request.proxy.kind = ApiProxy::Kind::None;
        QCOMPARE(ApiClient::proxyFor(request, QUrl(request.url)).type(), QNetworkProxy::NoProxy);
        // No proxy is used for this computer.
        request.proxy.kind = ApiProxy::Kind::Http;
        QCOMPARE(ApiClient::proxyFor(request, QUrl("http://[::1]:1/x")).type(), QNetworkProxy::NoProxy);
        request.proxy.kind = ApiProxy::Kind::System;
        QCOMPARE(ApiClient::proxyFor(request, QUrl("http://127.0.0.1:1/x")).type(), QNetworkProxy::NoProxy);
        QCOMPARE(ApiClient::proxyFor(request, QUrl("http://localhost:1/x")).type(), QNetworkProxy::NoProxy);
    }

    // The API menu: the group accepts the self-signed certificate, the first one is
    // remembered in the data folder; the environment's proxy password comes from the store.
    void throughTheMenu()
    {
        TlsServer server;
        ProxyServer proxy;
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.restoreSession = false;
        values.apiSecretStorage = "session";
        settings.setValues(values);
        ApiDefinition secure;
        secure.id = "secure";
        secure.name = "Secure";
        secure.url = server.url();
        ApiNode group = ApiNode::makeGroup("Own server", {ApiNode::request(secure)}, "own");
        group.api.connection.certificates = ApiConnection::Certificates::TrustFirst;
        ApiDefinition outside;
        outside.id = "outside";
        outside.name = "Outside";
        outside.url = "http://api.example.invalid/ping";
        QVERIFY(ApiStore(dir.filePath("apis")).save({group, ApiNode::request(outside)}));
        ApiEnvironments environments;
        environments.environments = {{"office", "Office", {}, {ApiProxy::Kind::Http, "127.0.0.1", proxy.port(), "anna", true}}};
        environments.activeId = "office";
        QVERIFY(environments.save(dir.filePath("api-environments.json")));

        MainWindow window(&settings);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *actions = window.findChild<ApiActions *>();
        auto *tabs = window.findChild<QTabWidget *>();
        QVERIFY(window.findChild<ApiSecrets *>()->current()->write(Api::proxyPasswordKey("office"), "pr0xy"));

        actions->runWith("secure", {});
        QTRY_COMPARE(tabs->count(), 1);
        QCOMPARE(actions->trust()->fingerprint(Api::endpointOf(server.url())), fingerprintOf(tlsFile("server.crt")));
        QVERIFY(readAll(dir.filePath("api-trusted-certificates.json")).contains(fingerprintOf(tlsFile("server.crt")).toLatin1()));

        actions->runWith("outside", {});
        QTRY_COMPARE(tabs->count(), 2);
        QCOMPARE(proxy.authorization, "Basic " + QByteArray("anna:pr0xy").toBase64());

        // The certificate changes: refused, with a message.
        server.setCertificate("server2");
        actions->runWith("secure", {});
        QMessageBox *box = nullptr;
        QTRY_VERIFY((box = window.findChild<QMessageBox *>("apiErrorBox")) && box->isVisible());
        QVERIFY(box->text().contains("not the one accepted before"));
        box->close();
        QCOMPARE(tabs->count(), 2);
    }

    void editors()
    {
        QTemporaryDir dir;
        ApiSecrets secrets(dir.filePath("v.vault"));
        secrets.setKind(ApiSecrets::Kind::Session);
        SecretStore *store = secrets.current();
        ApiTrustStore trust(dir.filePath("trust.json"));
        QVERIFY(trust.remember("h:443", QString(64, QLatin1Char('a'))));

        ApiDefinition request;
        request.id = "r";
        request.name = "R";
        request.url = "https://h/x";
        request.connection.clientCertificate = "C:/old.p12";
        request.connection.passwordStored = true;
        ApiStore apis(dir.filePath("apis"));
        QVERIFY(apis.save({ApiNode::makeGroup("G", {ApiNode::request(request)}, "g")}));
        QVERIFY(store->write(Api::clientPasswordKey("r"), "old"));

        ApiManagerDialog dialog(&apis, nullptr, &secrets);
        dialog.setTrustStore(&trust);
        dialog.tree()->setCurrentItem(dialog.tree()->topLevelItem(0));
        ApiConnectionEditor *group = dialog.groupConnection();
        group->certificatesBox()->setCurrentIndex(group->certificatesBox()->findData(int(ApiConnection::Certificates::TrustFirst)));
        group->certificateEdit()->setText("C:/group.p12");
        group->passwordEdit()->setText("group-pass");
        QCOMPARE(group->trustedList()->count(), 1);
        group->trustedList()->setCurrentRow(0);
        group->forgetSelected();
        QVERIFY(trust.all().isEmpty());
        // The request drops its own certificate: its stored password goes.
        dialog.tree()->setCurrentItem(dialog.tree()->topLevelItem(0)->child(0));
        ApiConnectionEditor *own = dialog.requestConnection();
        QCOMPARE(own->passwordEdit()->placeholderText(), QStringLiteral("(stored)"));
        own->certificateEdit()->clear();
        dialog.accept();
        QCOMPARE(dialog.result(), int(QDialog::Accepted));
        QCOMPARE(store->keys(), QStringList{Api::clientPasswordKey("g")});
        QCOMPARE(store->read(Api::clientPasswordKey("g")).value_or(QString()), QStringLiteral("group-pass"));
        const ApiNode saved = ApiStore(dir.filePath("apis")).roots().front();
        QCOMPARE(saved.api.connection.certificates, ApiConnection::Certificates::TrustFirst);
        QVERIFY(saved.api.connection.passwordStored);
        QVERIFY(saved.children.front().api.connection.clientCertificate.isEmpty());

        // Environments: a proxy with a password.
        ApiEnvironments environments;
        environments.environments = {{"dev", "Dev", {}, {}}};
        ApiEnvironmentsDialog environmentsDialog(environments, &secrets);
        ApiProxyEditor *global = environmentsDialog.proxyAt(0);
        QCOMPARE(global->kindBox()->currentData().toInt(), int(ApiProxy::Kind::System)); // no "inherit" for all
        ApiProxyEditor *dev = environmentsDialog.proxyAt(1);
        QCOMPARE(dev->kindBox()->currentData().toInt(), int(ApiProxy::Kind::Inherit));
        dev->kindBox()->setCurrentIndex(dev->kindBox()->findData(int(ApiProxy::Kind::Socks5)));
        dev->hostEdit()->setText("socks.local");
        dev->portBox()->setValue(1080);
        dev->passwordEdit()->setText("s0cks");
        environmentsDialog.accept();
        QCOMPARE(environmentsDialog.result(), int(QDialog::Accepted));
        const ApiEnvironments edited = environmentsDialog.environments();
        QCOMPARE(edited.environments[0].proxy.kind, ApiProxy::Kind::Socks5);
        QCOMPARE(edited.environments[0].proxy.port, 1080);
        QVERIFY(edited.environments[0].proxy.passwordStored);
        QCOMPARE(store->read(Api::proxyPasswordKey("dev")).value_or(QString()), QStringLiteral("s0cks"));
        QVERIFY(!edited.toJson().contains("s0cks"));
    }
};

QTEST_MAIN(TestApiTls)
#include "tst_apitls.moc"
