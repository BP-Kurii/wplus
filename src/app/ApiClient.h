#pragma once

#include "ApiDefinitions.h"

#include <QHash>
#include <QNetworkProxy>
#include <QObject>
#include <QPointer>

#include <functional>

class QNetworkAccessManager;
class QSslConfiguration;
class QNetworkReply;

namespace wplus {

// The answer to an API request.
struct ApiResponse
{
    bool ok = false;        // a reply with a status below 400
    int status = 0;         // HTTP status, 0 without a reply
    QByteArray reason;      // "Not Found"
    std::vector<std::pair<QByteArray, QByteArray>> headers;
    QByteArray body;
    QString error;          // network error or why it failed
    int networkError = 0;   // QNetworkReply::NetworkError
    qint64 elapsedMs = 0;
    QString finalUrl;       // after redirects
    QByteArray httpVersion; // "HTTP/1.1", "HTTP/2"
    // Certificates: the fingerprint of a server certificate accepted on first use
    // (to remember when `certificateNewlyTrusted`), a refused changed one, the TLS errors.
    QString certificateFingerprint;
    bool certificateNewlyTrusted = false;
    bool certificateChanged = false;
    QStringList sslErrors;

    QByteArray header(const QByteArray &name) const;
};

// Sends API requests in the background. The network stack is created with the first
// request, so starting w+ costs nothing.
class ApiClient : public QObject
{
    Q_OBJECT

public:
    explicit ApiClient(QObject *parent = nullptr);

    // `done` is called on the GUI thread with the response (also on errors and timeouts).
    void send(const ApiRequest &request, int timeoutSeconds, std::function<void(const ApiResponse &)> done);

    // An explanation for the user: what was sent, what came back, and likely causes.
    static QString diagnosis(const ApiRequest &request, const ApiResponse &response);
    // The likely cause in one sentence (part of the diagnosis), or empty.
    static QString hint(const ApiRequest &request, const ApiResponse &response);
    // The response as text for a HEAD request: status line and headers.
    static QByteArray headerText(const ApiResponse &response);
    // The text with every secret value (ApiRequest::secrets) replaced by ***.
    static QString masked(QString text, const QStringList &secrets);
    // Whether a request's own Accept-Encoding header is left out so that Qt negotiates the
    // compression and decodes the answer (any value but "identity").
    static bool negotiatesEncoding(const ApiRequest &request);
    // Whether an answer is binary (images, PDF, archives, NUL bytes): it opens in the hex view.
    static bool isBinary(const ApiResponse &response);

    static constexpr qint64 kMaxResponseBytes = 256LL * 1024 * 1024;

    // Puts a client certificate (.p12/.pfx, or PEM with a PEM key) into a TLS configuration.
    static bool loadClientCertificate(const QString &certificate, const QString &key, const QString &password,
                                      QSslConfiguration &configuration, QString *error);
    // The proxy a request uses (Inherit and System: the system's settings); never one for
    // loopback addresses (localhost, 127.0.0.1, ::1).
    static QNetworkProxy proxyFor(const ApiRequest &request, const QUrl &url);

private:
    QNetworkAccessManager *managerFor(const ApiRequest &request, const QUrl &url);
    QHash<QString, QNetworkAccessManager *> m_managers; // per proxy
};

} // namespace wplus
