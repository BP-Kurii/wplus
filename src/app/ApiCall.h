#pragma once

#include "ApiClient.h"
#include "ApiDefinitions.h"

#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QPointer>

#include <functional>
#include <optional>

class QPushButton;

namespace wplus {

class Document;
class DocumentPage;
class EditorView;

// One API call as a record: what was sent and what came back, with
// every secret replaced by its placeholder ({{token}}, {{auth.accessToken}}, ...). The
// parts of a call document and the history entries are made from it.
struct ApiCall
{
    QString apiId;
    QString apiName;
    QString summary;     // "id=2"
    QString environment; // the active one when it was sent
    QMap<QString, QString> values; // the parameter values ("Send again")
    QDateTime time;
    // Request (masked)
    QString method;
    QString url;
    std::vector<std::pair<QByteArray, QByteArray>> requestHeaders;
    QByteArray requestBody; // text, or a note for a binary body
    bool requestBodyBinary = false;
    QString requestFormat;
    // Response
    int status = 0;
    QByteArray reason;
    QByteArray httpVersion = "HTTP/1.1";
    std::vector<std::pair<QByteArray, QByteArray>> responseHeaders;
    QByteArray responseBody; // UTF-8 for text answers (converted from its charset)
    bool responseBinary = false;
    bool truncated = false;  // the history kept only the start of the body
    QString responseFormat;  // json, xml, ... ("" : detect)
    qint64 elapsedMs = 0;
    qint64 size = 0;         // bytes of the answer as received
    QString finalUrl;
    QString error;
    QString certificate;     // fingerprint of a certificate accepted on first use
    // Memory only, never written: placeholder -> secret value (to send an edited request).
    QHash<QString, QString> placeholders;

    // "GET https://... HTTP/1.1" and the headers.
    QByteArray requestHeaderText() const;
    // "HTTP/1.1 200 OK" and the headers.
    QByteArray responseHeaderText() const;
    // Status, duration, size, environment, time: one "Name: value" line each.
    QByteArray detailsText() const;
    // What the Response part shows (the headers for HEAD).
    QByteArray responseText() const;
    QString responseTextFormat() const;
    // "200 OK · 123 ms · 1.2 KB"
    QString statusSummary() const;

    QJsonObject toJson(qint64 maxBodyBytes) const;
    static ApiCall fromJson(const QJsonObject &object);

    // A record of a request and its answer. `request.placeholders` names the secrets.
    static ApiCall make(const ApiDefinition &api, const ApiRequest &request, const ApiResponse &response, const QString &summary,
                        const QMap<QString, QString> &values, const QString &environment);
};

namespace Api {
// Replaces every secret value in a text by its placeholder (or *** without one).
QString withPlaceholders(QString text, const ApiRequest &request);
QByteArray withPlaceholders(const QByteArray &bytes, const ApiRequest &request);
// Reads the Request Header part: request line ("METHOD URL [HTTP/x]") and headers.
bool parseRequestHeader(const QByteArray &text, QString *method, QString *url,
                        std::vector<std::pair<QByteArray, QByteArray>> *headers, QString *error);
} // namespace Api

// The parts of a call document on a DocumentPage: Response (the page's
// own editor), Request, HTTP Response Header, HTTP Request Header, Details; the buttons
// "Send again" and "Send" right-aligned in the part bar. Request and Request Header can be
// edited (marked " *"); "Send" sends them as they are, the placeholders filled in again.
class ApiCallController : public QObject
{
    Q_OBJECT

public:
    // `makeView` makes a prepared editor for a part's document with a format.
    using MakeView = std::function<EditorView *(Document *document, const QString &format)>;
    ApiCallController(DocumentPage *page, MakeView makeView);

    static ApiCallController *of(const DocumentPage *page);
    static const QStringList &partIds(); // response, request, responseHeader, requestHeader, details
    static QString partTitle(const QString &id);
    // The text and format of a part of a call (also for one that is not shown, e.g. from the history).
    static QByteArray partText(const ApiCall &call, const QString &id);
    static QString partFormat(const ApiCall &call, const QString &id);

    // Shows a call: the first time the parts are made; later their texts are replaced.
    // `sent`: the request exactly as sent (memory only), for "Send" without edits.
    void show(const ApiCall &call, const ApiRequest &sent);
    const ApiCall &call() const { return m_call; }
    DocumentPage *page() const { return m_page; }
    bool isEdited() const;
    // The request as the Request and Request Header parts are now, placeholders filled in
    // from the call; the transport (proxy, certificates) as sent. nullopt with `error`.
    std::optional<ApiRequest> editedRequest(QString *error) const;
    // A call from the history: no buttons for sending (they belong to the newest one).
    void setReadOnlyCall(bool on);

    QPushButton *sendAgainButton() const { return m_sendAgain; }
    QPushButton *sendButton() const { return m_send; }

signals:
    void sendAgainRequested();
    void sendRequested();

private:
    void setText(const QString &part, const QByteArray &text);

    DocumentPage *m_page;
    MakeView m_makeView;
    ApiCall m_call;
    ApiRequest m_sent;
    QPushButton *m_sendAgain = nullptr;
    QPushButton *m_send = nullptr;
    bool m_filling = false;
};

} // namespace wplus
