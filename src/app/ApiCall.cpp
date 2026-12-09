#include "ApiCall.h"

#include "DocumentPage.h"
#include "core/Document.h"
#include "editor/EditorView.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QLocale>
#include <QPushButton>
#include <QRegularExpression>
#include <QStringDecoder>
#include <QTabBar>

#include <algorithm>

namespace wplus {

namespace {

class CallText
{
    Q_DECLARE_TR_FUNCTIONS(wplus::ApiCall)
};

constexpr int kMinMaskedLength = 4; // shorter values would be replaced everywhere ("1", "ok")

QJsonArray headersToJson(const std::vector<std::pair<QByteArray, QByteArray>> &headers)
{
    QJsonArray array;
    for (const auto &[name, value] : headers)
        array.append(QJsonArray{QString::fromUtf8(name), QString::fromUtf8(value)});
    return array;
}

std::vector<std::pair<QByteArray, QByteArray>> headersFromJson(const QJsonArray &array)
{
    std::vector<std::pair<QByteArray, QByteArray>> headers;
    for (const QJsonValue &item : array) {
        const QJsonArray pair = item.toArray();
        headers.emplace_back(pair.at(0).toString().toUtf8(), pair.at(1).toString().toUtf8());
    }
    return headers;
}

QByteArray headerLines(const std::vector<std::pair<QByteArray, QByteArray>> &headers)
{
    QByteArray text;
    for (const auto &[name, value] : headers)
        text += name + ": " + value + '\n';
    return text;
}

bool isText(const QByteArray &bytes)
{
    if (bytes.contains('\0'))
        return false;
    QStringDecoder decoder(QStringDecoder::Utf8);
    (void)decoder.decode(bytes);
    return !decoder.hasError();
}

QString sizeText(qint64 bytes)
{
    const QLocale locale;
    if (bytes < 1024)
        return CallText::tr("%1 bytes").arg(locale.toString(bytes));
    return QStringLiteral("%1 (%2)").arg(locale.formattedDataSize(bytes, 1, QLocale::DataSizeTraditionalFormat),
                                         CallText::tr("%1 bytes").arg(locale.toString(bytes)));
}

} // namespace

namespace Api {

QString withPlaceholders(QString text, const ApiRequest &request)
{
    // Longer values first: one secret may contain another.
    QStringList secrets = request.secrets;
    std::sort(secrets.begin(), secrets.end(), [](const QString &a, const QString &b) { return a.size() > b.size(); });
    for (const QString &secret : std::as_const(secrets))
        if (secret.size() >= kMinMaskedLength)
            text.replace(secret, request.placeholders.value(secret, QStringLiteral("***")));
    return text;
}

QByteArray withPlaceholders(const QByteArray &bytes, const ApiRequest &request)
{
    return withPlaceholders(QString::fromUtf8(bytes), request).toUtf8();
}

bool parseRequestHeader(const QByteArray &text, QString *method, QString *url, std::vector<std::pair<QByteArray, QByteArray>> *headers,
                        QString *error)
{
    const QList<QByteArray> lines = text.split('\n');
    qsizetype first = 0;
    while (first < lines.size() && lines[first].trimmed().isEmpty())
        ++first;
    static const QRegularExpression requestLine(QStringLiteral("^([A-Za-z]+)\\s+(\\S+)(?:\\s+HTTP/\\d(?:\\.\\d)?)?$"));
    const QRegularExpressionMatch m = requestLine.match(QString::fromUtf8(lines.value(first).trimmed()));
    if (!m.hasMatch()) {
        if (error)
            *error = CallText::tr("The first line must be the request line, e.g. GET https://example.org/ HTTP/1.1.");
        return false;
    }
    *method = m.captured(1).toUpper();
    *url = m.captured(2);
    headers->clear();
    for (qsizetype i = first + 1; i < lines.size(); ++i) {
        QByteArray line = lines[i];
        if (line.endsWith('\r'))
            line.chop(1);
        if (line.trimmed().isEmpty())
            break; // the end of the headers
        if ((line.startsWith(' ') || line.startsWith('\t')) && !headers->empty()) {
            headers->back().second += ' ' + line.trimmed(); // a continuation line
            continue;
        }
        const qsizetype colon = line.indexOf(':');
        if (colon <= 0) {
            if (error)
                *error = CallText::tr("Line %1 is no header (Name: value): %2").arg(i + 1).arg(QString::fromUtf8(line));
            return false;
        }
        headers->emplace_back(line.left(colon).trimmed(), line.mid(colon + 1).trimmed());
    }
    return true;
}

} // namespace Api

// ---------------------------------------------------------------- record

ApiCall ApiCall::make(const ApiDefinition &api, const ApiRequest &request, const ApiResponse &response, const QString &summary,
                      const QMap<QString, QString> &values, const QString &environment)
{
    ApiCall call;
    call.apiId = api.id;
    call.apiName = api.name;
    call.summary = summary;
    call.values = values;
    call.environment = environment;
    call.time = QDateTime::currentDateTime();
    call.method = request.method;
    call.url = Api::withPlaceholders(request.url, request);
    bool agent = false;
    for (const auto &[name, value] : request.headers) {
        call.requestHeaders.emplace_back(name, Api::withPlaceholders(value, request));
        agent = agent || name.compare("user-agent", Qt::CaseInsensitive) == 0;
    }
    if (!agent)
        call.requestHeaders.emplace_back("User-Agent", "w+"); // what ApiClient sends
    QByteArray requestType;
    for (const auto &[name, value] : request.headers)
        if (name.compare("content-type", Qt::CaseInsensitive) == 0)
            requestType = value;
    if (!request.body.isEmpty() && !isText(request.body)) {
        call.requestBodyBinary = true;
        call.requestBody = CallText::tr("(a binary body of %n byte(s); \"Send\" sends it unchanged)", nullptr, int(request.body.size())).toUtf8();
    } else {
        call.requestBody = Api::withPlaceholders(request.body, request);
        call.requestFormat = Api::formatOf(requestType, request.body);
    }
    call.status = response.status;
    call.reason = response.reason;
    call.httpVersion = response.httpVersion.isEmpty() ? QByteArray("HTTP/1.1") : response.httpVersion;
    for (const auto &[name, value] : response.headers)
        call.responseHeaders.emplace_back(name, Api::withPlaceholders(value, request));
    call.size = response.body.size();
    call.responseBinary = ApiClient::isBinary(response);
    QByteArray body = response.body;
    const QByteArray contentType = response.header("Content-Type");
    // Another charset than UTF-8 is converted, so the document is UTF-8.
    const qsizetype charset = contentType.toLower().indexOf("charset=");
    if (charset >= 0 && !call.responseBinary) {
        const QByteArray name = contentType.mid(charset + 8).split(';').first().trimmed().replace("\"", "");
        if (name.compare("utf-8", Qt::CaseInsensitive) != 0 && name.compare("utf8", Qt::CaseInsensitive) != 0) {
            QStringDecoder decoder(name.constData());
            if (decoder.isValid())
                body = QString(decoder(body)).toUtf8();
        }
    }
    call.responseBody = call.responseBinary ? body : Api::withPlaceholders(body, request);
    call.responseFormat = call.responseBinary ? QString() : Api::formatOf(contentType, body);
    call.elapsedMs = response.elapsedMs;
    call.finalUrl = response.finalUrl == request.url ? QString() : Api::withPlaceholders(response.finalUrl, request);
    call.error = Api::withPlaceholders(response.error, request);
    call.certificate = response.certificateFingerprint;
    for (auto it = request.placeholders.cbegin(); it != request.placeholders.cend(); ++it)
        call.placeholders.insert(it.value(), it.key());
    return call;
}

QByteArray ApiCall::requestHeaderText() const
{
    return method.toUtf8() + ' ' + url.toUtf8() + " HTTP/1.1\n" + headerLines(requestHeaders);
}

QByteArray ApiCall::responseHeaderText() const
{
    if (status == 0)
        return {};
    return httpVersion + ' ' + QByteArray::number(status) + (reason.isEmpty() ? QByteArray() : ' ' + reason) + '\n'
           + headerLines(responseHeaders);
}

QByteArray ApiCall::responseText() const
{
    return method == QLatin1String("HEAD") ? responseHeaderText() : responseBody;
}

QString ApiCall::responseTextFormat() const
{
    return method == QLatin1String("HEAD") ? QStringLiteral("http-headers") : responseFormat;
}

QString ApiCall::statusSummary() const
{
    const QString shown = status > 0 ? QStringLiteral("%1 %2").arg(status).arg(QString::fromUtf8(reason)).trimmed()
                                     : CallText::tr("no answer");
    return QStringLiteral("%1 · %2 · %3")
        .arg(shown, CallText::tr("%1 ms").arg(QLocale().toString(elapsedMs)),
             QLocale().formattedDataSize(size, 1, QLocale::DataSizeTraditionalFormat));
}

QByteArray ApiCall::detailsText() const
{
    QStringList lines;
    const auto add = [&lines](const QString &label, const QString &value) {
        if (!value.isEmpty())
            lines << QStringLiteral("%1: %2").arg(label, value);
    };
    add(CallText::tr("API"), apiName);
    add(CallText::tr("Parameters"), summary);
    add(CallText::tr("Environment"), environment.isEmpty() ? CallText::tr("(none)") : environment);
    add(CallText::tr("Time"), QLocale().toString(time, QLocale::LongFormat));
    add(CallText::tr("Status"), status > 0 ? QStringLiteral("%1 %2").arg(status).arg(QString::fromUtf8(reason)).trimmed()
                                           : CallText::tr("no answer"));
    add(CallText::tr("Duration"), CallText::tr("%1 ms").arg(QLocale().toString(elapsedMs)));
    add(CallText::tr("Size"), sizeText(size) + (truncated ? QStringLiteral(" ") + CallText::tr("(only the start was kept)") : QString()));
    add(CallText::tr("Request"), method + QLatin1Char(' ') + url);
    add(CallText::tr("Redirected to"), finalUrl);
    add(CallText::tr("Certificate (SHA-256)"), certificate);
    add(CallText::tr("Error"), error);
    return lines.join(QLatin1Char('\n')).toUtf8() + '\n';
}

QJsonObject ApiCall::toJson(qint64 maxBodyBytes) const
{
    QJsonObject parameters;
    for (auto it = values.cbegin(); it != values.cend(); ++it)
        parameters.insert(it.key(), it.value());
    const bool cut = responseBody.size() > maxBodyBytes;
    const QByteArray body = cut ? responseBody.left(maxBodyBytes) : responseBody;
    QJsonObject o{{QStringLiteral("apiId"), apiId},
                  {QStringLiteral("apiName"), apiName},
                  {QStringLiteral("summary"), summary},
                  {QStringLiteral("environment"), environment},
                  {QStringLiteral("values"), parameters},
                  {QStringLiteral("time"), time.toUTC().toString(Qt::ISODateWithMs)},
                  {QStringLiteral("method"), method},
                  {QStringLiteral("url"), url},
                  {QStringLiteral("requestHeaders"), headersToJson(requestHeaders)},
                  {QStringLiteral("requestBody"), QString::fromUtf8(requestBody.left(maxBodyBytes))},
                  {QStringLiteral("requestBodyBinary"), requestBodyBinary},
                  {QStringLiteral("requestFormat"), requestFormat},
                  {QStringLiteral("status"), status},
                  {QStringLiteral("reason"), QString::fromUtf8(reason)},
                  {QStringLiteral("httpVersion"), QString::fromUtf8(httpVersion)},
                  {QStringLiteral("responseHeaders"), headersToJson(responseHeaders)},
                  {QStringLiteral("responseBinary"), responseBinary},
                  {QStringLiteral("responseFormat"), responseFormat},
                  {QStringLiteral("truncated"), truncated || cut},
                  {QStringLiteral("elapsedMs"), elapsedMs},
                  {QStringLiteral("size"), size},
                  {QStringLiteral("finalUrl"), finalUrl},
                  {QStringLiteral("error"), error},
                  {QStringLiteral("certificate"), certificate}};
    if (responseBinary)
        o.insert(QStringLiteral("responseBodyBase64"), QString::fromLatin1(body.toBase64()));
    else
        o.insert(QStringLiteral("responseBody"), QString::fromUtf8(body));
    return o;
}

ApiCall ApiCall::fromJson(const QJsonObject &o)
{
    ApiCall call;
    call.apiId = o.value(QStringLiteral("apiId")).toString();
    call.apiName = o.value(QStringLiteral("apiName")).toString();
    call.summary = o.value(QStringLiteral("summary")).toString();
    call.environment = o.value(QStringLiteral("environment")).toString();
    const QJsonObject values = o.value(QStringLiteral("values")).toObject();
    for (auto it = values.begin(); it != values.end(); ++it)
        call.values.insert(it.key(), it.value().toString());
    call.time = QDateTime::fromString(o.value(QStringLiteral("time")).toString(), Qt::ISODateWithMs).toLocalTime();
    call.method = o.value(QStringLiteral("method")).toString();
    call.url = o.value(QStringLiteral("url")).toString();
    call.requestHeaders = headersFromJson(o.value(QStringLiteral("requestHeaders")).toArray());
    call.requestBody = o.value(QStringLiteral("requestBody")).toString().toUtf8();
    call.requestBodyBinary = o.value(QStringLiteral("requestBodyBinary")).toBool();
    call.requestFormat = o.value(QStringLiteral("requestFormat")).toString();
    call.status = o.value(QStringLiteral("status")).toInt();
    call.reason = o.value(QStringLiteral("reason")).toString().toUtf8();
    call.httpVersion = o.value(QStringLiteral("httpVersion")).toString(QStringLiteral("HTTP/1.1")).toUtf8();
    call.responseHeaders = headersFromJson(o.value(QStringLiteral("responseHeaders")).toArray());
    call.responseBinary = o.value(QStringLiteral("responseBinary")).toBool();
    call.responseBody = call.responseBinary
                            ? QByteArray::fromBase64(o.value(QStringLiteral("responseBodyBase64")).toString().toLatin1())
                            : o.value(QStringLiteral("responseBody")).toString().toUtf8();
    call.responseFormat = o.value(QStringLiteral("responseFormat")).toString();
    call.truncated = o.value(QStringLiteral("truncated")).toBool();
    call.elapsedMs = qint64(o.value(QStringLiteral("elapsedMs")).toDouble());
    call.size = qint64(o.value(QStringLiteral("size")).toDouble());
    call.finalUrl = o.value(QStringLiteral("finalUrl")).toString();
    call.error = o.value(QStringLiteral("error")).toString();
    call.certificate = o.value(QStringLiteral("certificate")).toString();
    return call;
}

// ---------------------------------------------------------------- the parts

ApiCallController::ApiCallController(DocumentPage *page, MakeView makeView)
    : QObject(page)
    , m_page(page)
    , m_makeView(std::move(makeView))
{
    setObjectName(QStringLiteral("apiCall"));
}

ApiCallController *ApiCallController::of(const DocumentPage *page)
{
    return page ? page->findChild<ApiCallController *>(QStringLiteral("apiCall"), Qt::FindDirectChildrenOnly) : nullptr;
}

const QStringList &ApiCallController::partIds()
{
    static const QStringList ids{QStringLiteral("response"), QStringLiteral("request"), QStringLiteral("responseHeader"),
                                 QStringLiteral("requestHeader"), QStringLiteral("details")};
    return ids;
}

QString ApiCallController::partTitle(const QString &id)
{
    if (id == QLatin1String("request"))
        return tr("Request");
    if (id == QLatin1String("responseHeader"))
        return tr("HTTP Response Header");
    if (id == QLatin1String("requestHeader"))
        return tr("HTTP Request Header");
    if (id == QLatin1String("details"))
        return tr("Details");
    return tr("Response");
}

QByteArray ApiCallController::partText(const ApiCall &call, const QString &id)
{
    if (id == QLatin1String("request"))
        return call.requestBody;
    if (id == QLatin1String("responseHeader"))
        return call.responseHeaderText();
    if (id == QLatin1String("requestHeader"))
        return call.requestHeaderText();
    if (id == QLatin1String("details"))
        return call.detailsText();
    return call.responseText();
}

QString ApiCallController::partFormat(const ApiCall &call, const QString &id)
{
    if (id == QLatin1String("request"))
        return call.requestFormat;
    if (id == QLatin1String("responseHeader") || id == QLatin1String("requestHeader"))
        return QStringLiteral("http-headers");
    if (id == QLatin1String("details"))
        return {};
    return call.responseBinary ? QString() : call.responseTextFormat();
}

void ApiCallController::setText(const QString &part, const QByteArray &text)
{
    EditorView *view = m_page->partView(part);
    if (!view)
        return;
    Document *document = view->document();
    const bool locked = document->isWriteProtected();
    document->setWriteProtected(false);
    document->replace(0, document->size(), text);
    document->breakUndoGroup();
    document->markUnmodified(); // closing it does not ask
    document->setWriteProtected(locked);
}

void ApiCallController::show(const ApiCall &call, const ApiRequest &sent)
{
    m_call = call;
    m_sent = sent;
    m_filling = true;
    if (!m_page->hasParts()) {
        // The parts: the page's editor holds the response; the others get editors of their own.
        const auto make = [this](const QByteArray &text, const QString &format, bool readOnly) {
            auto *document = new Document;
            document->insert(0, text);
            document->breakUndoGroup();
            document->markUnmodified();
            document->setWriteProtected(readOnly);
            return m_makeView(document, format);
        };
        std::vector<DocumentPage::Part> parts{{QStringLiteral("response"), partTitle(QStringLiteral("response")), nullptr}};
        for (const QString &id : partIds().mid(1)) {
            // Writable: the request and its header (to send them changed).
            const bool readOnly = id == QLatin1String("responseHeader") || id == QLatin1String("details")
                                  || (id == QLatin1String("request") && call.requestBodyBinary);
            parts.push_back({id, partTitle(id), make(partText(call, id), partFormat(call, id), readOnly)});
        }
        m_page->setParts(parts);
        m_sendAgain = new QPushButton(tr("Send &Again"), m_page);
        m_sendAgain->setObjectName(QStringLiteral("callSendAgain"));
        m_sendAgain->setToolTip(tr("Sends the request as defined again (current variables and authentication); the "
                                   "answer replaces this one, which goes to the history"));
        m_send = new QPushButton(tr("&Send"), m_page);
        m_send->setObjectName(QStringLiteral("callSend"));
        m_send->setToolTip(tr("Sends the request as the parts Request and HTTP Request Header show it now (edits "
                              "included; placeholders such as {{token}} are filled in)"));
        for (QPushButton *button : {m_sendAgain, m_send}) {
            button->setAutoDefault(false);
            button->setFlat(true);
            m_page->addPartButton(button);
        }
        connect(m_sendAgain, &QPushButton::clicked, this, &ApiCallController::sendAgainRequested);
        connect(m_send, &QPushButton::clicked, this, &ApiCallController::sendRequested);
        for (const QString &id : {QStringLiteral("request"), QStringLiteral("requestHeader")}) {
            Document *document = m_page->partView(id)->document();
            connect(document, &Document::modificationChanged, this, [this, id, document] {
                if (!m_filling)
                    m_page->setPartMarked(id, document->isModified());
            });
        }
    } else {
        setText(QStringLiteral("response"), call.responseText());
        setText(QStringLiteral("request"), call.requestBody);
        setText(QStringLiteral("responseHeader"), call.responseHeaderText());
        setText(QStringLiteral("requestHeader"), call.requestHeaderText());
        setText(QStringLiteral("details"), call.detailsText());
        m_page->partView(QStringLiteral("request"))->document()->setWriteProtected(call.requestBodyBinary);
    }
    for (const QString &id : partIds())
        m_page->setPartMarked(id, false);
    m_filling = false;
}

void ApiCallController::setReadOnlyCall(bool on)
{
    if (m_sendAgain)
        m_sendAgain->setVisible(!on);
    if (m_send)
        m_send->setVisible(!on);
}

bool ApiCallController::isEdited() const
{
    for (const QString &id : {QStringLiteral("request"), QStringLiteral("requestHeader")})
        if (const EditorView *view = m_page->partView(id); view && view->document()->isModified())
            return true;
    return false;
}

std::optional<ApiRequest> ApiCallController::editedRequest(QString *error) const
{
    ApiRequest request = m_sent;
    const auto fill = [this](QString text) {
        for (auto it = m_call.placeholders.cbegin(); it != m_call.placeholders.cend(); ++it)
            text.replace(it.key(), it.value());
        return text;
    };
    const Document *header = m_page->partView(QStringLiteral("requestHeader"))->document();
    if (header->isModified()) {
        QString method;
        QString url;
        std::vector<std::pair<QByteArray, QByteArray>> headers;
        if (!Api::parseRequestHeader(header->read(0, header->size()), &method, &url, &headers, error))
            return std::nullopt;
        request.method = method;
        request.url = fill(url);
        request.headers.clear();
        for (const auto &[name, value] : headers)
            request.headers.emplace_back(name, fill(QString::fromUtf8(value)).toUtf8());
    }
    const Document *body = m_page->partView(QStringLiteral("request"))->document();
    if (body->isModified() && !m_call.requestBodyBinary)
        request.body = fill(QString::fromUtf8(body->read(0, body->size()))).toUtf8();
    return request;
}

} // namespace wplus
