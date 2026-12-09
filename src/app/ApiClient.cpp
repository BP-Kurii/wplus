#include "ApiClient.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QNetworkAccessManager>
#include <QNetworkProxyFactory>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslKey>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>

#include <memory>

namespace wplus {

QByteArray ApiResponse::header(const QByteArray &name) const
{
    for (const auto &[key, value] : headers) {
        if (key.compare(name, Qt::CaseInsensitive) == 0)
            return value;
    }
    return {};
}

ApiClient::ApiClient(QObject *parent)
    : QObject(parent)
{
}

namespace {

// The system's proxy settings, asked per request.
class SystemProxyFactory : public QNetworkProxyFactory
{
public:
    QList<QNetworkProxy> queryProxy(const QNetworkProxyQuery &query) override { return systemProxyForQuery(query); }
};

struct TlsState
{
    QString fingerprint;
    bool accepted = false;
    bool changed = false;
    QStringList errors;
};

} // namespace

QNetworkProxy ApiClient::proxyFor(const ApiRequest &request, const QUrl &url)
{
    const ApiProxy &p = request.proxy;
    // This computer is never reached through a proxy (it could not reach it anyway).
    const QHostAddress address(url.host());
    if (url.host().compare(QLatin1String("localhost"), Qt::CaseInsensitive) == 0 || (!address.isNull() && address.isLoopback()))
        return QNetworkProxy::NoProxy;
    switch (p.kind) {
    case ApiProxy::Kind::None:
        return QNetworkProxy::NoProxy;
    case ApiProxy::Kind::Http:
    case ApiProxy::Kind::Socks5:
        return QNetworkProxy(p.kind == ApiProxy::Kind::Http ? QNetworkProxy::HttpProxy : QNetworkProxy::Socks5Proxy, p.host,
                             quint16(p.port), p.user, request.proxyPassword);
    default:
        break;
    }
    const QList<QNetworkProxy> system = QNetworkProxyFactory::systemProxyForQuery(QNetworkProxyQuery(url));
    return system.isEmpty() ? QNetworkProxy(QNetworkProxy::NoProxy) : system.first();
}

QNetworkAccessManager *ApiClient::managerFor(const ApiRequest &request, const QUrl &url)
{
    ApiProxy::Kind kind = request.proxy.kind;
    if (kind == ApiProxy::Kind::Inherit)
        kind = ApiProxy::Kind::System;
    const QHostAddress address(url.host());
    const bool loopback =
        url.host().compare(QLatin1String("localhost"), Qt::CaseInsensitive) == 0 || (!address.isNull() && address.isLoopback());
    if (loopback)
        kind = ApiProxy::Kind::None;
    const bool manual = kind == ApiProxy::Kind::Http || kind == ApiProxy::Kind::Socks5;
    const QString key = manual ? QStringLiteral("%1|%2|%3|%4|%5")
                                     .arg(int(kind))
                                     .arg(request.proxy.host)
                                     .arg(request.proxy.port)
                                     .arg(request.proxy.user, QString::number(qHash(request.proxyPassword)))
                               : QString::number(int(kind));
    if (QNetworkAccessManager *manager = m_managers.value(key))
        return manager;
    auto *manager = new QNetworkAccessManager(this);
    if (kind == ApiProxy::Kind::System)
        manager->setProxyFactory(new SystemProxyFactory); // the manager owns it
    else
        manager->setProxy(manual ? proxyFor(request, url) : QNetworkProxy(QNetworkProxy::NoProxy));
    m_managers.insert(key, manager);
    return manager;
}

bool ApiClient::loadClientCertificate(const QString &certificate, const QString &keyPath, const QString &password,
                                      QSslConfiguration &configuration, QString *error)
{
    const auto fail = [error](const QString &text) {
        if (error)
            *error = text;
        return false;
    };
    QFile file(certificate);
    if (!file.open(QIODevice::ReadOnly))
        return fail(tr("The client certificate %1 cannot be read: %2").arg(certificate, file.errorString()));
    const QString suffix = QFileInfo(certificate).suffix().toLower();
    if (suffix == QLatin1String("p12") || suffix == QLatin1String("pfx")) {
        QSslKey key;
        QSslCertificate cert;
        QList<QSslCertificate> chain;
        if (!QSslCertificate::importPkcs12(&file, &key, &cert, &chain, password.toUtf8()))
            return fail(tr("The client certificate %1 cannot be opened (wrong password, or not a PKCS#12 file).").arg(certificate));
        configuration.setPrivateKey(key);
        configuration.setLocalCertificateChain(QList<QSslCertificate>{cert} + chain);
        return true;
    }
    const QList<QSslCertificate> certificates = QSslCertificate::fromData(file.readAll(), QSsl::Pem);
    if (certificates.isEmpty())
        return fail(tr("%1 holds no PEM certificate.").arg(certificate));
    QFile keyFile(keyPath.isEmpty() ? certificate : keyPath);
    if (!keyFile.open(QIODevice::ReadOnly))
        return fail(tr("The key %1 cannot be read: %2").arg(keyFile.fileName(), keyFile.errorString()));
    const QByteArray keyData = keyFile.readAll();
    QSslKey key;
    for (const QSsl::KeyAlgorithm algorithm : {QSsl::Rsa, QSsl::Ec, QSsl::Dsa}) {
        key = QSslKey(keyData, algorithm, QSsl::Pem, QSsl::PrivateKey, password.toUtf8());
        if (!key.isNull())
            break;
    }
    if (key.isNull())
        return fail(tr("The key %1 cannot be read (wrong password or format).").arg(keyFile.fileName()));
    configuration.setPrivateKey(key);
    configuration.setLocalCertificateChain(certificates);
    return true;
}

void ApiClient::send(const ApiRequest &request, int timeoutSeconds, std::function<void(const ApiResponse &)> done)
{
    const QUrl url(request.url, QUrl::StrictMode);
    if (!url.isValid() || (url.scheme() != QLatin1String("http") && url.scheme() != QLatin1String("https"))) {
        ApiResponse response;
        response.error = tr("The URL is not valid: %1").arg(request.url);
        done(response);
        return;
    }
    QNetworkAccessManager *manager = managerFor(request, url);
    QNetworkRequest networkRequest(url);
    if (!request.clientCertificate.isEmpty()) {
        QSslConfiguration configuration = networkRequest.sslConfiguration();
        QString error;
        if (!loadClientCertificate(request.clientCertificate, request.clientKey, request.clientPassword, configuration, &error)) {
            ApiResponse response;
            response.error = error;
            done(response);
            return;
        }
        networkRequest.setSslConfiguration(configuration);
    }
    networkRequest.setTransferTimeout(std::max(1, timeoutSeconds) * 1000);
    networkRequest.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    networkRequest.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("w+"));
    const bool negotiate = negotiatesEncoding(request);
    for (const auto &[name, value] : request.headers) {
        // Compression is left to Qt, which then decodes the answer (gzip, deflate, ...).
        if (negotiate && name.compare("accept-encoding", Qt::CaseInsensitive) == 0)
            continue;
        networkRequest.setRawHeader(name, value);
    }

    auto timer = std::make_shared<QElapsedTimer>();
    timer->start();
    QNetworkReply *reply = request.method == QLatin1String("HEAD")
                               ? manager->head(networkRequest)
                               : manager->sendCustomRequest(networkRequest, request.method.toLatin1(), request.body);
    // Trust on first use: an invalid certificate is accepted when it is the remembered one,
    // or when none is remembered yet (then the caller remembers it).
    auto tls = std::make_shared<TlsState>();
    connect(reply, &QNetworkReply::sslErrors, reply, [reply, tls, trustFirst = request.trustFirstCertificate,
                                                     pinned = request.pinnedCertificate](const QList<QSslError> &errors) {
        for (const QSslError &e : errors)
            tls->errors << e.errorString();
        QSslCertificate certificate = reply->sslConfiguration().peerCertificate();
        for (const QSslError &e : errors)
            if (certificate.isNull())
                certificate = e.certificate();
        tls->fingerprint = QString::fromLatin1(certificate.digest(QCryptographicHash::Sha256).toHex());
        if (!trustFirst || certificate.isNull())
            return;
        if (pinned.isEmpty() || pinned == tls->fingerprint) {
            tls->accepted = true;
            reply->ignoreSslErrors(errors);
        } else {
            tls->changed = true;
        }
    });
    // Very large answers are stopped instead of filling the memory.
    connect(reply, &QNetworkReply::downloadProgress, reply, [reply](qint64 received, qint64) {
        if (received > kMaxResponseBytes)
            reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [reply, timer, done, tls, pinned = request.pinnedCertificate, host = url.host()] {
        reply->deleteLater();
        ApiResponse response;
        response.sslErrors = tls->errors;
        if (tls->accepted) {
            response.certificateFingerprint = tls->fingerprint;
            response.certificateNewlyTrusted = pinned.isEmpty();
        }
        response.certificateChanged = tls->changed;
        response.elapsedMs = timer->elapsed();
        response.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        response.reason = reply->attribute(QNetworkRequest::HttpReasonPhraseAttribute).toByteArray();
        for (const auto &[name, value] : reply->rawHeaderPairs())
            response.headers.emplace_back(name, value);
        response.body = reply->readAll();
        response.finalUrl = reply->url().toString();
        response.httpVersion = reply->attribute(QNetworkRequest::Http2WasUsedAttribute).toBool() ? "HTTP/2" : "HTTP/1.1";
        response.networkError = int(reply->error());
        if (tls->changed) {
            response.error = tr("The certificate of %1 is not the one accepted before; the connection was refused.").arg(host);
        } else if (response.status == 0 || (reply->error() != QNetworkReply::NoError && response.status < 400)) {
            response.error = reply->error() == QNetworkReply::OperationCanceledError && response.body.size() > 0
                                 ? tr("The answer is larger than %1 MB.").arg(kMaxResponseBytes / (1024 * 1024))
                                 : reply->errorString();
        } else if (response.status >= 400) {
            response.error = tr("The server answered %1 %2.").arg(response.status).arg(QString::fromUtf8(response.reason));
        } else {
            response.ok = true;
        }
        done(response);
    });
}

QByteArray ApiClient::headerText(const ApiResponse &response)
{
    QByteArray text = (response.httpVersion.isEmpty() ? QByteArray("HTTP/1.1") : response.httpVersion) + ' '
                      + QByteArray::number(response.status) + ' ' + response.reason + '\n';
    for (const auto &[name, value] : response.headers)
        text += name + ": " + value + '\n';
    return text;
}

QString ApiClient::diagnosis(const ApiRequest &request, const ApiResponse &response)
{
    QStringList lines;
    lines << tr("Request: %1 %2").arg(request.method, request.url);
    for (const auto &[name, value] : request.headers) {
        // Credentials are not repeated in full.
        const bool secret = name.compare("authorization", Qt::CaseInsensitive) == 0 || name.toLower().contains("token")
                            || name.toLower().contains("key");
        lines << QStringLiteral("  %1: %2").arg(QString::fromUtf8(name), secret ? QStringLiteral("***") : QString::fromUtf8(value));
    }
    if (!request.body.isEmpty())
        lines << tr("Body: %n byte(s)", nullptr, int(request.body.size()));
    lines << QString();
    if (response.status > 0) {
        lines << tr("Response: %1 %2 after %3 ms").arg(response.status).arg(QString::fromUtf8(response.reason)).arg(response.elapsedMs);
        if (!response.finalUrl.isEmpty() && response.finalUrl != request.url)
            lines << tr("Redirected to: %1").arg(response.finalUrl);
        for (const auto &[name, value] : response.headers)
            lines << QStringLiteral("  %1: %2").arg(QString::fromUtf8(name), QString::fromUtf8(value));
        if (!response.body.isEmpty()) {
            lines << QString() << tr("Start of the answer:");
            lines << QString::fromUtf8(response.body.left(2000)) + (response.body.size() > 2000 ? QStringLiteral(" …") : QString());
        }
    } else {
        lines << tr("No answer after %1 ms: %2").arg(response.elapsedMs).arg(response.error);
    }
    if (!response.sslErrors.isEmpty())
        lines << tr("Certificate problems: %1").arg(response.sslErrors.join(QStringLiteral("; ")));
    if (!response.certificateFingerprint.isEmpty())
        lines << tr("Accepted certificate (SHA-256): %1").arg(response.certificateFingerprint);
    if (request.proxy.kind == ApiProxy::Kind::Http || request.proxy.kind == ApiProxy::Kind::Socks5)
        lines << tr("Proxy: %1:%2").arg(request.proxy.host).arg(request.proxy.port);

    if (const QString cause = hint(request, response); !cause.isEmpty())
        lines << QString() << tr("Hint: %1").arg(cause);
    // Secret values never show, wherever they appear (URL, headers, an echoing answer).
    return masked(lines.join(QLatin1Char('\n')), request.secrets);
}

bool ApiClient::negotiatesEncoding(const ApiRequest &request)
{
    for (const auto &[name, value] : request.headers)
        if (name.compare("accept-encoding", Qt::CaseInsensitive) == 0)
            return value.trimmed().compare("identity", Qt::CaseInsensitive) != 0;
    return false;
}

bool ApiClient::isBinary(const ApiResponse &response)
{
    const QByteArray type = response.header("Content-Type").split(';').first().trimmed().toLower();
    if (type.startsWith("image/svg"))
        return false; // XML text
    if (type.startsWith("image/") || type.startsWith("audio/") || type.startsWith("video/") || type.startsWith("font/"))
        return true;
    static const QList<QByteArray> binaryTypes{"application/pdf", "application/octet-stream", "application/zip",
                                               "application/gzip", "application/x-gzip", "application/x-7z-compressed",
                                               "application/x-tar", "application/vnd.rar", "application/x-protobuf",
                                               "application/protobuf", "application/wasm", "application/msword"};
    if (binaryTypes.contains(type) || type.startsWith("application/vnd.openxmlformats") || type.startsWith("application/vnd.ms-"))
        return true;
    return response.body.left(8192).contains('\0');
}

QString ApiClient::masked(QString text, const QStringList &secrets)
{
    for (const QString &secret : secrets)
        if (!secret.isEmpty())
            text.replace(secret, QStringLiteral("***"));
    return text;
}

QString ApiClient::hint(const ApiRequest &request, const ApiResponse &response)
{
    QString hint;
    switch (QNetworkReply::NetworkError(response.networkError)) {
    case QNetworkReply::HostNotFoundError:
        hint = tr("The server name was not found. Is the URL right, and is there a network connection (VPN)?");
        break;
    case QNetworkReply::ConnectionRefusedError:
        hint = tr("The server refused the connection. Does the service run, and is the port right?");
        break;
    case QNetworkReply::TimeoutError:
    case QNetworkReply::OperationCanceledError:
        hint = tr("No answer in time. Is the server reachable, or does it need longer (timeout of the API)?");
        break;
    case QNetworkReply::SslHandshakeFailedError:
        hint = response.certificateChanged
                   ? tr("The server shows another certificate than the one accepted before. If the change is expected, "
                        "forget the remembered certificate (Manage APIs → Connection).")
                   : tr("The secure connection failed (certificate). Is the certificate valid and the host name right? "
                        "For a self-signed certificate choose \"Accept a self-signed certificate\" under Manage APIs → Connection.");
        break;
    case QNetworkReply::ProxyConnectionRefusedError:
    case QNetworkReply::ProxyNotFoundError:
    case QNetworkReply::ProxyAuthenticationRequiredError:
        hint = tr("A proxy is in the way. Check the proxy settings of the system.");
        break;
    default:
        break;
    }
    if (hint.isEmpty()) {
        if (response.status == 401 || response.status == 403)
            hint = tr("Access denied: check the Authorization header or the API key.");
        else if (response.status == 404)
            hint = tr("Not found: check the path and the parameter values.");
        else if (response.status == 400 || response.status == 422)
            hint = tr("The server rejected the request: check the parameters and the body.");
        else if (response.status == 405)
            hint = tr("The method %1 is not allowed for this URL.").arg(request.method);
        else if (response.status >= 500)
            hint = tr("An error on the server. Try again later or ask its operators.");
    }
    return hint;
}

} // namespace wplus
