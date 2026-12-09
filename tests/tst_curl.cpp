// cURL commands: reading bash/cmd/PowerShell commands as copied from
// browsers and API documentation, warnings for what w+ does not take over yet, writing a
// request as a command, and the dialogs.

#include "TestUtil.h"
#include "app/ApiActions.h"
#include "app/ApiCurl.h"
#include "app/ApiDialogs.h"
#include "app/AppSettings.h"
#include "app/MainWindow.h"

#include <QAction>
#include <QClipboard>
#include <QLabel>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QTimer>
#include <QTreeWidget>
#include <QtTest>

using namespace wplus;

namespace {

QString header(const ApiDefinition &d, const QString &name)
{
    for (const auto &[key, value] : d.headers)
        if (key.compare(name, Qt::CaseInsensitive) == 0)
            return value;
    return {};
}

} // namespace

class TestCurl : public QObject
{
    Q_OBJECT

private slots:
    void quoting()
    {
        QCOMPARE(ApiCurl::split("curl 'a b' \"c \\\"d\\\"\" e\\ f $'x\\ny'"),
                 (QStringList{"curl", "a b", "c \"d\"", "e f", "x\ny"}));
        QCOMPARE(ApiCurl::split("curl -H 'A: 1' \\\n  -H \"B: 2\""), (QStringList{"curl", "-H", "A: 1", "-H", "B: 2"}));
        QString error;
        QVERIFY(ApiCurl::split("curl 'open", &error).isEmpty());
        QVERIFY(!error.isEmpty());
    }

    void browserBash()
    {
        // Chrome/Edge "Copy as cURL (bash)".
        const auto r = ApiCurl::parse("curl 'https://api.example.org/v1/users?page=2' \\\n"
                                      "  -H 'accept: application/json' \\\n"
                                      "  -H 'authorization: Bearer abc.def' \\\n"
                                      "  --compressed");
        QVERIFY2(r.ok, qPrintable(r.error));
        QCOMPARE(r.definition.method, QStringLiteral("GET"));
        QCOMPARE(r.definition.url, QStringLiteral("https://api.example.org/v1/users?page=2"));
        QCOMPARE(header(r.definition, "Authorization"), QStringLiteral("Bearer abc.def"));
        QCOMPARE(r.definition.name, QStringLiteral("GET /v1/users"));
        QVERIFY(r.warnings.isEmpty()); // --compressed: w+ decompresses anyway
    }

    void browserCmd()
    {
        // Chrome/Edge "Copy as cURL (cmd)": ^ escapes everything special.
        const auto r = ApiCurl::parse("curl ^\"https://api.example.org/v1/users^\" ^\n"
                                      "  -H ^\"content-type: application/json^\" ^\n"
                                      "  --data-raw ^\"^{^\\^\"name^\\^\":^\\^\"Anna ^& Co^\\^\"^}^\"");
        QVERIFY2(r.ok, qPrintable(r.error));
        QCOMPARE(r.definition.method, QStringLiteral("POST"));
        QCOMPARE(r.definition.contentType, QStringLiteral("application/json")); // moved from the headers
        QVERIFY(header(r.definition, "content-type").isEmpty());
        QCOMPARE(r.definition.body, QStringLiteral("{\"name\":\"Anna & Co\"}"));
    }

    void documentationStyle()
    {
        // GitHub's REST documentation.
        const auto r = ApiCurl::parse("curl -L \\\n  -X POST \\\n  -H \"Accept: application/vnd.github+json\" \\\n"
                                      "  -H \"Authorization: Bearer <YOUR-TOKEN>\" \\\n"
                                      "  -H \"X-GitHub-Api-Version: 2022-11-28\" \\\n"
                                      "  https://api.github.com/repos/OWNER/REPO/issues \\\n"
                                      "  -d '{\"title\":\"Found a bug\",\"labels\":[\"bug\"]}'");
        QVERIFY2(r.ok, qPrintable(r.error));
        QCOMPARE(r.definition.method, QStringLiteral("POST"));
        QCOMPARE(r.definition.url, QStringLiteral("https://api.github.com/repos/OWNER/REPO/issues"));
        QCOMPARE(r.definition.headers.size(), size_t(3));
        QCOMPARE(r.definition.body, QStringLiteral("{\"title\":\"Found a bug\",\"labels\":[\"bug\"]}"));
        QCOMPARE(r.definition.contentType, QStringLiteral("application/x-www-form-urlencoded")); // what curl sends for -d
    }

    void powerShellAndOptions()
    {
        const auto ps = ApiCurl::parse("curl.exe -X DELETE `\n  -H 'X-Api-Key: k1' `\n  'https://x.example/items/5'");
        QVERIFY2(ps.ok, qPrintable(ps.error));
        QCOMPARE(ps.definition.method, QStringLiteral("DELETE"));
        QCOMPARE(ps.definition.url, QStringLiteral("https://x.example/items/5"));

        const auto basic = ApiCurl::parse("curl -u user:pass https://x.example/me");
        QCOMPARE(header(basic.definition, "Authorization"), QStringLiteral("Basic dXNlcjpwYXNz"));

        const auto json = ApiCurl::parse("curl --json '{\"a\":1}' https://x.example/items");
        QCOMPARE(json.definition.method, QStringLiteral("POST"));
        QCOMPARE(json.definition.contentType, QStringLiteral("application/json"));
        QCOMPARE(header(json.definition, "Accept"), QStringLiteral("application/json"));

        const auto query = ApiCurl::parse("curl -G https://x.example/search -d q=w%2B -d limit=5");
        QCOMPARE(query.definition.method, QStringLiteral("GET"));
        QCOMPARE(query.definition.url, QStringLiteral("https://x.example/search?q=w%2B&limit=5"));
        QVERIFY(query.definition.body.isEmpty());

        const auto packed = ApiCurl::parse("curl -sSLXPUT -H'A: b' --max-time 7.5 --url=https://x.example/a -I");
        QVERIFY2(packed.ok, qPrintable(packed.error));
        QCOMPARE(packed.definition.method, QStringLiteral("HEAD")); // -I after -X
        QCOMPARE(header(packed.definition, "A"), QStringLiteral("b"));
        QCOMPARE(packed.definition.timeoutSeconds, 8);
        QCOMPARE(packed.definition.url, QStringLiteral("https://x.example/a"));

        const auto noScheme = ApiCurl::parse("$ curl example.org/x");
        QCOMPARE(noScheme.definition.url, QStringLiteral("https://example.org/x"));
    }

    void warningsAndErrors()
    {
        const auto r = ApiCurl::parse("curl -k -F 'file=@a.png' -o out.json --frobnicate -d @body.json https://x.example/up");
        QVERIFY(r.ok);
        QCOMPARE(r.warnings.size(), 4); // -k, -o, unknown option, the file next to -F
        QVERIFY(r.warnings.join('\n').contains("--frobnicate"));
        QVERIFY(r.warnings.join('\n').contains("body.json"));
        QCOMPARE(r.definition.bodyKind, ApiDefinition::BodyKind::Multipart); // -F is taken over

        QVERIFY(!ApiCurl::parse("wget https://x.example").ok);
        QVERIFY(!ApiCurl::parse("curl -H 'A: b'").ok); // no URL
        QVERIFY(!ApiCurl::parse("curl -H").ok);         // a value is missing
        QVERIFY(!ApiCurl::parse("").ok);
        QVERIFY(ApiCurl::looksLikeCurl("  curl https://x"));
        QVERIFY(ApiCurl::looksLikeCurl("$ curl -X GET y"));
        QVERIFY(!ApiCurl::looksLikeCurl("curly braces"));
    }

    void writingCommands()
    {
        ApiDefinition d;
        d.method = "POST";
        d.url = "https://x.example/users/{id}";
        d.headers = {{"Authorization", "Bearer it's"}};
        d.body = "{\"note\": \"it's {name}\"}";
        d.timeoutSeconds = 12;
        const QString command = ApiCurl::toCommand(d);
        QVERIFY(command.startsWith("curl -X POST 'https://x.example/users/{id}'"));
        // Read back, it is the same request (quotes in the values survive).
        const auto back = ApiCurl::parse(command);
        QVERIFY2(back.ok, qPrintable(back.error));
        QCOMPARE(back.definition.method, d.method);
        QCOMPARE(back.definition.url, d.url);
        QCOMPARE(back.definition.body, d.body);
        QCOMPARE(back.definition.contentType, d.contentType);
        QCOMPARE(header(back.definition, "Authorization"), QStringLiteral("Bearer it's"));
        QCOMPARE(back.definition.timeoutSeconds, 12);
        ApiDefinition head;
        head.method = "HEAD";
        head.url = "https://x.example";
        QCOMPARE(ApiCurl::toCommand(head), QStringLiteral("curl -I 'https://x.example'"));
    }

    void dialogs()
    {
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        MainWindow window(&settings);
        // The import window takes a curl command from the clipboard.
        QGuiApplication::clipboard()->setText("curl https://x.example/ping -k");
        CurlImportDialog import(&window);
        QCOMPARE(import.edit()->toPlainText(), QStringLiteral("curl https://x.example/ping -k"));
        import.edit()->setPlainText("not curl");
        import.accept();
        QCOMPARE(import.result(), int(QDialog::Rejected)); // stays open with the reason
        QVERIFY(!import.findChild<QLabel *>("curlError")->text().isEmpty());
        import.edit()->setPlainText("curl https://x.example/ping -k");
        import.accept();
        QCOMPARE(import.result(), int(QDialog::Accepted));
        QCOMPARE(import.definition().url, QStringLiteral("https://x.example/ping"));
        QCOMPARE(import.warnings().size(), 1);

        // In the manager: added like a new request, the warnings shown; copied back as curl.
        ApiManagerDialog manager(window.findChild<ApiActions *>()->store());
        manager.addDefinition(import.definition(), import.warnings());
        QCOMPARE(manager.tree()->topLevelItemCount(), 1);
        QCOMPARE(manager.tree()->currentItem()->text(0), QStringLiteral("GET /ping"));
        QVERIFY(manager.findChild<QLabel *>("apiProblems")->text().contains("-k"));
        QCOMPARE(manager.curlOfCurrent(), QStringLiteral("curl 'https://x.example/ping'"));
        manager.accept();
        QCOMPARE(manager.result(), int(QDialog::Accepted));
        QCOMPARE(window.findChild<ApiActions *>()->store()->requests().size(), size_t(1)); // saved
        // The menu has the entry.
        auto *menu = window.findChild<QMenu *>("apiMenu");
        emit menu->aboutToShow();
        QVERIFY(menu->findChild<QAction *>("newFromCurl"));
    }
};

QTEST_MAIN(TestCurl)
#include "tst_curl.moc"
