// Body kinds and compressed/binary answers of API requests: form,
// multipart (text and file fields), a file as the body, the file format, cURL in and out,
// the body editor, answers in gzip/deflate also with a request's own Accept-Encoding, and
// binary answers opening in the hex view.

#include "app/ApiActions.h"
#include "app/ApiBodyEditor.h"
#include "app/ApiClient.h"
#include "app/ApiCurl.h"
#include "app/ApiDefinitions.h"
#include "app/ApiVariables.h"
#include "app/AppSettings.h"
#include "app/DocumentPage.h"
#include "app/MainWindow.h"
#include "core/Document.h"
#include "editor/EditorView.h"

#include <QComboBox>
#include <QFile>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QTableWidget>
#include <QTabWidget>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QtTest>

using namespace wplus;

namespace {

quint32 crc32(const QByteArray &data)
{
    quint32 crc = 0xFFFFFFFFu;
    for (const char c : data) {
        crc ^= quint8(c);
        for (int k = 0; k < 8; ++k)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

// zlib stream (Content-Encoding: deflate) and gzip from Qt's qCompress.
QByteArray zlibStream(const QByteArray &data)
{
    return qCompress(data).mid(4); // without Qt's 4-byte length
}

QByteArray gzip(const QByteArray &data)
{
    const QByteArray zlib = zlibStream(data);
    const QByteArray raw = zlib.mid(2, zlib.size() - 6); // without the zlib header and Adler-32
    QByteArray out("\x1f\x8b\x08\x00\x00\x00\x00\x00\x00\xff", 10);
    out += raw;
    const quint32 crc = crc32(data);
    const quint32 size = quint32(data.size());
    for (int k = 0; k < 4; ++k)
        out += char((crc >> (8 * k)) & 0xFF);
    for (int k = 0; k < 4; ++k)
        out += char((size >> (8 * k)) & 0xFF);
    return out;
}

// Echoes what it got; /gzip and /deflate answer compressed when allowed; /png a picture.
class BodyServer : public QObject
{
public:
    QByteArray lastBody;
    QList<QByteArray> lastHeaders;

    BodyServer()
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
                    for (const QByteArray &line : lines)
                        if (line.toLower().startsWith("content-length:"))
                            length = line.mid(15).trimmed().toLongLong();
                    if (buffer->size() < end + 4 + length)
                        return;
                    lastHeaders = lines;
                    lastBody = buffer->mid(end + 4, length);
                    socket->write(answer(lines.first().split(' ').value(1)));
                    socket->disconnectFromHost();
                });
            }
        });
        m_server.listen(QHostAddress::LocalHost);
    }
    QString base() const { return QStringLiteral("http://127.0.0.1:%1").arg(m_server.serverPort()); }
    QByteArray header(const QByteArray &name) const
    {
        for (const QByteArray &line : lastHeaders)
            if (line.toLower().startsWith(name.toLower() + ':'))
                return line.mid(name.size() + 1).trimmed();
        return {};
    }

private:
    static QByteArray reply(const QByteArray &type, const QByteArray &body, const QByteArray &encoding = {})
    {
        return "HTTP/1.1 200 OK\r\nContent-Type: " + type + "\r\n" + (encoding.isEmpty() ? QByteArray() : "Content-Encoding: " + encoding + "\r\n")
               + "Content-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
    }
    QByteArray answer(const QByteArray &path) const
    {
        static const QByteArray json = "{\"compressed\": true, \"text\": \"" + QByteArray(2000, 'x') + "\"}";
        const QByteArray accepted = header("Accept-Encoding");
        if (path == "/gzip" && accepted.contains("gzip"))
            return reply("application/json", gzip(json), "gzip");
        if (path == "/deflate" && accepted.contains("deflate"))
            return reply("application/json", zlibStream(json), "deflate");
        if (path == "/gzip" || path == "/deflate")
            return reply("application/json", json);
        if (path == "/png")
            return reply("image/png", QByteArray("\x89PNG\r\n\x1a\n\0\0\0\rIHDR", 16) + QByteArray(64, '\x01'));
        return reply("text/plain", "ok");
    }
    QTcpServer m_server;
};

QByteArray headerOf(const ApiRequest &r, const QByteArray &name)
{
    for (const auto &[n, v] : r.headers)
        if (n.compare(name, Qt::CaseInsensitive) == 0)
            return v;
    return {};
}

// The parts of a multipart body: name -> (headers, content).
QMap<QByteArray, std::pair<QByteArray, QByteArray>> parts(const QByteArray &body, const QByteArray &boundary)
{
    QMap<QByteArray, std::pair<QByteArray, QByteArray>> result;
    qsizetype at = 0;
    const QByteArray marker = "--" + boundary;
    while ((at = body.indexOf(marker, at)) >= 0) {
        at += marker.size();
        if (body.mid(at, 2) == "--")
            break;
        at += 2; // \r\n
        const qsizetype headEnd = body.indexOf("\r\n\r\n", at);
        const qsizetype next = body.indexOf("\r\n" + marker, headEnd);
        const QByteArray head = body.mid(at, headEnd - at);
        const QByteArray content = body.mid(headEnd + 4, next - headEnd - 4);
        const qsizetype n = head.indexOf("name=\"") + 6;
        result.insert(head.mid(n, head.indexOf('"', n) - n), {head, content});
        at = next;
    }
    return result;
}

} // namespace

class TestApiBody : public QObject
{
    Q_OBJECT

    QTemporaryDir m_dir;

    QString writeFile(const QString &name, const QByteArray &data)
    {
        QFile file(m_dir.filePath(name));
        if (!file.open(QIODevice::WriteOnly))
            return {};
        file.write(data);
        return file.fileName();
    }

private slots:
    void formBodies()
    {
        ApiDefinition d;
        d.method = "POST";
        d.url = "https://h/x";
        d.bodyKind = ApiDefinition::BodyKind::Form;
        d.formFields = {{"user", "{name}", false, {}}, {"note", "a&b=c ä", false, {}}, {"", "dropped", false, {}}};
        ApiParameter name;
        name.name = "name";
        d.parameters.push_back(name);
        const ApiRequest r = Api::build(d, {{"name", "Anna Maria"}});
        QCOMPARE(r.body, QByteArray("user=Anna%20Maria&note=a%26b%3Dc%20%C3%A4"));
        QCOMPARE(headerOf(r, "Content-Type"), QByteArray("application/x-www-form-urlencoded"));
        QCOMPARE(r.url, QStringLiteral("https://h/x")); // the parameter was used: no query item
        // GET has no body.
        d.method = "GET";
        QVERIFY(Api::build(d, {{"name", "x"}}).body.isEmpty());
    }

    void multipartBodies()
    {
        const QString png = writeFile("pic.png", QByteArray("\x89PNG\r\n\x1a\n", 8) + QByteArray("\0data--", 7));
        const QString text = writeFile("notes.txt", "hello");
        ApiDefinition d;
        d.method = "POST";
        d.url = "https://h/upload";
        d.bodyKind = ApiDefinition::BodyKind::Multipart;
        d.headers = {{"Content-Type", "multipart/form-data"}}; // cannot fit: the boundary is ours
        d.formFields = {{"title", "My \"pic\"", false, {}},
                        {"image", png, true, {}},
                        {"doc", "{dir}/notes.txt", true, "text/x-custom"}};
        ApiParameter dir;
        dir.name = "dir";
        d.parameters.push_back(dir);
        const ApiRequest r = Api::build(d, {{"dir", m_dir.path()}});
        QVERIFY2(r.error.isEmpty(), qPrintable(r.error));
        const QByteArray type = headerOf(r, "Content-Type");
        QVERIFY(type.startsWith("multipart/form-data; boundary=----wplus"));
        int types = 0;
        for (const auto &[n, v] : r.headers)
            types += n.compare("content-type", Qt::CaseInsensitive) == 0;
        QCOMPARE(types, 1);
        const QByteArray boundary = type.mid(type.indexOf("boundary=") + 9);
        const auto p = parts(r.body, boundary);
        QCOMPARE(p.keys(), (QList<QByteArray>{"doc", "image", "title"}));
        QCOMPARE(p.value("doc").second, QByteArray("hello")); // the path came from a parameter
        QVERIFY(p.value("doc").first.contains("Content-Type: text/x-custom"));
        // A quote in a field name is escaped.
        d.formFields = {{"a\"b", "x", false, {}}};
        QVERIFY(Api::build(d, {{"dir", m_dir.path()}}).body.contains("name=\"a%22b\""));
    }

    void multipartBodiesDetails()
    {
        const QString png = writeFile("pic.png", QByteArray("\x89PNG\r\n\x1a\n", 8) + QByteArray("\0data--", 7));
        ApiDefinition d;
        d.method = "POST";
        d.url = "https://h/upload";
        d.bodyKind = ApiDefinition::BodyKind::Multipart;
        d.formFields = {{"title", "My \"pic\"", false, {}}, {"image", png, true, {}}};
        const ApiRequest r = Api::build(d, {});
        const QByteArray type = headerOf(r, "Content-Type");
        const auto p = parts(r.body, type.mid(type.indexOf("boundary=") + 9));
        QCOMPARE(p.value("title").second, QByteArray("My \"pic\""));
        QVERIFY(p.value("image").first.contains("filename=\"pic.png\""));
        QVERIFY(p.value("image").first.contains("Content-Type: image/png"));
        QCOMPARE(p.value("image").second, QByteArray("\x89PNG\r\n\x1a\n", 8) + QByteArray("\0data--", 7));
        QVERIFY(r.body.endsWith("--\r\n"));
        // A missing file: an error, nothing to send.
        d.formFields.push_back({"gone", m_dir.filePath("nothing.bin"), true, {}});
        QVERIFY(Api::build(d, {}).error.contains("nothing.bin"));
        // Two builds use different boundaries.
        d.formFields.pop_back();
        QVERIFY(headerOf(Api::build(d, {}), "Content-Type") != type);
    }

    void fileBodies()
    {
        const QString pdf = writeFile("doc.pdf", "%PDF-1.7 binary\x01\x02");
        ApiDefinition d;
        d.method = "PUT";
        d.url = "https://h/files";
        d.bodyKind = ApiDefinition::BodyKind::Binary;
        d.bodyFile = "{{folder}}/doc.pdf";
        d.contentType.clear();
        ApiEnvironments environments;
        environments.globals = {{"folder", m_dir.path(), false}};
        const Api::Resolved resolved = Api::resolve(d, Api::layersFor({}, environments), nullptr);
        QVERIFY(resolved.missing.isEmpty());
        ApiRequest r = Api::build(resolved.definition, {});
        QVERIFY2(r.error.isEmpty(), qPrintable(r.error));
        QCOMPARE(r.body, QByteArray("%PDF-1.7 binary\x01\x02"));
        QCOMPARE(headerOf(r, "Content-Type"), QByteArray("application/pdf")); // guessed
        d.bodyFile = pdf;
        d.contentType = "application/octet-stream";
        QCOMPARE(headerOf(Api::build(d, {}), "Content-Type"), QByteArray("application/octet-stream"));
        d.bodyFile.clear();
        QVERIFY(!Api::build(d, {}).error.isEmpty());
        QVERIFY(Api::validate(d).join(' ').contains("file"));
    }

    void fileFormat()
    {
        QTemporaryDir dir;
        ApiDefinition d;
        d.id = "r";
        d.name = "Upload";
        d.method = "POST";
        d.url = "https://h";
        d.bodyKind = ApiDefinition::BodyKind::Multipart;
        d.formFields = {{"a", "1", false, {}}, {"f", "/tmp/x.png", true, "image/png"}};
        ApiDefinition b = d;
        b.id = "b";
        b.bodyKind = ApiDefinition::BodyKind::Binary;
        b.formFields.clear();
        b.bodyFile = "C:/data/x.bin";
        b.contentType = "application/octet-stream";
        QVERIFY(ApiStore(dir.filePath("apis")).save({ApiNode::request(d), ApiNode::request(b)}));
        const std::vector<ApiDefinition> back = ApiStore(dir.filePath("apis")).requests();
        QCOMPARE(back.size(), size_t(2));
        QCOMPARE(back[0], d);
        QCOMPARE(back[1], b);
    }

    void curl()
    {
        ApiCurl::ParseResult r = ApiCurl::parse("curl https://h/upload -F 'title=Hi;type=text/plain' -F 'img=@/tmp/a b.png;type=image/png' "
                                     "--form-string 'raw=@not a file'");
        QVERIFY(r.ok);
        QCOMPARE(r.definition.method, QStringLiteral("POST"));
        QCOMPARE(r.definition.bodyKind, ApiDefinition::BodyKind::Multipart);
        QCOMPARE(r.definition.formFields,
                 (std::vector<ApiFormField>{{"title", "Hi", false, {}}, {"img", "/tmp/a b.png", true, "image/png"}, {"raw", "@not a file", false, {}}}));
        QVERIFY(r.warnings.isEmpty());
        // Back to curl and in again: the same.
        const ApiCurl::ParseResult again = ApiCurl::parse(ApiCurl::toCommand(r.definition));
        QCOMPARE(again.definition.formFields, r.definition.formFields);

        r = ApiCurl::parse("curl -X PUT https://h/f --data-binary @/tmp/data.bin -H 'Content-Type: application/octet-stream'");
        QCOMPARE(r.definition.bodyKind, ApiDefinition::BodyKind::Binary);
        QCOMPARE(r.definition.bodyFile, QStringLiteral("/tmp/data.bin"));
        QCOMPARE(r.definition.contentType, QStringLiteral("application/octet-stream"));
        QCOMPARE(ApiCurl::parse(ApiCurl::toCommand(r.definition)).definition.bodyFile, QStringLiteral("/tmp/data.bin"));

        ApiDefinition form;
        form.method = "POST";
        form.url = "https://h";
        form.bodyKind = ApiDefinition::BodyKind::Form;
        form.formFields = {{"q", "a b&c", false, {}}};
        const QString command = ApiCurl::toCommand(form);
        QVERIFY(command.contains("--data-urlencode 'q=a b&c'"));
        QCOMPARE(ApiCurl::parse(command).definition.body, QStringLiteral("q=a%20b%26c"));
    }

    void bodyEditor()
    {
        ApiBodyEditor editor;
        ApiDefinition d;
        d.bodyKind = ApiDefinition::BodyKind::Multipart;
        d.formFields = {{"a", "1", false, {}}, {"f", "/x.png", true, "image/png"}};
        editor.load(d);
        QCOMPARE(editor.kindBox()->currentData().toInt(), int(ApiDefinition::BodyKind::Multipart));
        QCOMPARE(editor.multipartTable()->rowCount(), 2);
        ApiDefinition out;
        editor.storeInto(out);
        QCOMPARE(out.formFields, d.formFields);
        // Another kind keeps only its own fields.
        editor.kindBox()->setCurrentIndex(editor.kindBox()->findData(int(ApiDefinition::BodyKind::Form)));
        editor.addFormField("k", "v");
        editor.storeInto(out);
        QCOMPARE(out.formFields, (std::vector<ApiFormField>{{"k", "v", false, {}}}));
        editor.kindBox()->setCurrentIndex(editor.kindBox()->findData(int(ApiDefinition::BodyKind::Binary)));
        editor.fileEdit()->setText("/data/x.bin");
        editor.storeInto(out);
        QCOMPARE(out.bodyFile, QStringLiteral("/data/x.bin"));
        QVERIFY(out.formFields.empty());
        QVERIFY(out.contentType.isEmpty()); // guessed when sending
        editor.kindBox()->setCurrentIndex(0);
        editor.bodyEdit()->setPlainText("{}");
        editor.storeInto(out);
        QCOMPARE(out.bodyKind, ApiDefinition::BodyKind::Raw);
        QCOMPARE(out.contentType, QStringLiteral("application/json"));
        QVERIFY(out.bodyFile.isEmpty());
    }

    void compressedAnswers()
    {
        BodyServer server;
        ApiClient client;
        const auto send = [&client](const ApiRequest &request) {
            std::optional<ApiResponse> result;
            client.send(request, 10, [&](const ApiResponse &r) { result = r; });
            (void)QTest::qWaitFor([&] { return result.has_value(); }, 10000);
            return result.value_or(ApiResponse{});
        };
        for (const char *path : {"/gzip", "/deflate"}) {
            ApiRequest request;
            request.method = "GET";
            request.url = server.base() + path;
            ApiResponse r = send(request);
            QVERIFY2(r.ok, qPrintable(r.error));
            QVERIFY2(r.body.startsWith("{\"compressed\": true"), r.body.left(40).toHex().constData());
            QVERIFY(server.header("Accept-Encoding").contains(path + 1)); // Qt offered it
            // The request's own header: left to Qt, so the answer is still decoded.
            request.headers = {{"Accept-Encoding", path == QByteArray("/gzip") ? "gzip" : "deflate"}};
            QVERIFY(ApiClient::negotiatesEncoding(request));
            r = send(request);
            QVERIFY(r.body.startsWith("{\"compressed\": true"));
        }
        // "identity" is sent as it is: no compression.
        ApiRequest plain;
        plain.method = "GET";
        plain.url = server.base() + "/gzip";
        plain.headers = {{"Accept-Encoding", "identity"}};
        QVERIFY(!ApiClient::negotiatesEncoding(plain));
        const ApiResponse r = send(plain);
        QCOMPARE(server.header("Accept-Encoding"), QByteArray("identity"));
        QVERIFY(r.body.startsWith("{\"compressed\": true"));
    }

    void binaryAnswersOpenInHex()
    {
        ApiResponse response;
        response.headers = {{"Content-Type", "image/png"}};
        QVERIFY(ApiClient::isBinary(response));
        response.headers = {{"Content-Type", "image/svg+xml"}};
        QVERIFY(!ApiClient::isBinary(response));
        response.headers = {{"Content-Type", "application/json; charset=utf-8"}};
        QVERIFY(!ApiClient::isBinary(response));
        response.body = QByteArray("a\0b", 3);
        QVERIFY(ApiClient::isBinary(response));

        BodyServer server;
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.restoreSession = false;
        values.apiSecretStorage = "session";
        settings.setValues(values);
        ApiDefinition png;
        png.id = "png";
        png.name = "Picture";
        png.url = server.base() + "/png";
        ApiDefinition upload;
        upload.id = "upload";
        upload.name = "Upload";
        upload.method = "POST";
        upload.url = server.base() + "/echo";
        upload.bodyKind = ApiDefinition::BodyKind::Multipart;
        upload.formFields = {{"note", "hi", false, {}}, {"file", writeFile("up.txt", "file content"), true, {}}};
        QVERIFY(ApiStore(dir.filePath("apis")).save({ApiNode::request(png), ApiNode::request(upload)}));
        MainWindow window(&settings);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *actions = window.findChild<ApiActions *>();
        auto *tabs = window.findChild<QTabWidget *>();
        actions->runWith("png", {});
        QTRY_COMPARE(tabs->count(), 1);
        QCOMPARE(window.currentPage()->mode(), DocumentPage::Mode::Hex);
        QVERIFY(window.currentEditor()->document()->read(0, 4) == "\x89PNG");

        actions->runWith("upload", {});
        QTRY_COMPARE(tabs->count(), 2);
        QVERIFY(server.lastBody.contains("file content"));
        QVERIFY(server.lastBody.contains("filename=\"up.txt\""));
        QVERIFY(server.header("Content-Type").startsWith("multipart/form-data; boundary="));
        QCOMPARE(window.currentPage()->mode(), DocumentPage::Mode::Text);
    }
};

QTEST_MAIN(TestApiBody)
#include "tst_apibody.moc"
