#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/MainWindow.h"
#include "core/Document.h"
#include "editor/EditorView.h"
#include "plugins/TextTools.h"

#include <QAction>
#include <QComboBox>
#include <QDialog>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QTimer>
#include <QTreeWidget>
#include <QtTest>

using namespace wplus;
using namespace wplus::TextTools;

class TestTextTools : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;

    EditorView *openText(const QByteArray &text)
    {
        if (!m_window) {
            m_settings = std::make_unique<AppSettings>(
                std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
            m_window = std::make_unique<MainWindow>(m_settings.get());
        }
        m_window->newDocument();
        EditorView *view = m_window->currentEditor();
        view->document()->insert(0, text);
        return view;
    }
    void run(const char *id) const
    {
        auto *action = m_window->findChild<QAction *>(QStringLiteral("plugin:org.wplus.converter:") + QLatin1String(id));
        QVERIFY2(action, id);
        action->trigger();
    }
    static QByteArray contents(const EditorView *view) { return view->document()->read(0, view->document()->size()); }

private slots:
    void init() { m_dir = std::make_unique<QTemporaryDir>(); }
    void cleanup()
    {
        m_window.reset();
        m_settings.reset();
        m_dir.reset();
    }

    void encodings()
    {
        QCOMPARE(base64Encode("Grüße"), QByteArray("R3LDvMOfZQ=="));
        QCOMPARE(base64Decode("R3LDvMOfZQ=="), std::optional<QByteArray>("Grüße"));
        QCOMPARE(base64Decode("R3LD\nvMOfZQ"), std::optional<QByteArray>("Grüße")); // line breaks, no padding
        QCOMPARE(base64Decode("-_8"), std::optional<QByteArray>("\xfb\xff")); // base64url
        QVERIFY(!base64Decode("not base64!"));
        QCOMPARE(urlEncode("a b&c=ä/~"), QByteArray("a%20b%26c%3D%C3%A4%2F~"));
        QCOMPARE(urlDecode("a%20b%26c%3D%C3%A4"), std::optional<QByteArray>("a b&c=ä"));
        QVERIFY(!urlDecode("100%"));
        QCOMPARE(htmlEncode("<a href=\"x\">Tom & 'Jerry'</a>"),
                 QStringLiteral("&lt;a href=&quot;x&quot;&gt;Tom &amp; &#39;Jerry&#39;&lt;/a&gt;"));
        QCOMPARE(htmlDecode("&lt;p&gt;Gr&uuml;&szlig;e &amp; &#8364;5 &#x1F600; &unknown;"), QStringLiteral("<p>Grüße & €5 😀 &unknown;"));
        QCOMPARE(quotedPrintableEncode("Grüße = Hallo \nEnde"), QByteArray("Gr=C3=BC=C3=9Fe =3D Hallo=20\nEnde"));
        QCOMPARE(quotedPrintableDecode("Gr=C3=BC=C3=9Fe =3D Hallo=20\nEnde"), std::optional<QByteArray>("Grüße = Hallo \nEnde"));
        QCOMPARE(quotedPrintableDecode("lang=\r\nes Wort"), std::optional<QByteArray>("langes Wort")); // soft line break
        const QByteArray longLine(100, 'x');
        for (const QByteArray &line : quotedPrintableEncode(longLine).split('\n'))
            QVERIFY(line.size() <= 77); // 76 and the CR
        QCOMPARE(jsonEscape("Er sagte \"Hi\"\n\tC:\\x\x01"), QStringLiteral("Er sagte \\\"Hi\\\"\\n\\tC:\\\\x\\u0001"));
        QCOMPARE(jsonUnescape("\"Er sagte \\\"Hi\\\"\\n\\u00e4\\ud83d\\ude00\""), std::optional<QString>("Er sagte \"Hi\"\nä😀"));
        QVERIFY(!jsonUnescape("bad \\q"));
        QCOMPARE(cEscape("a\"b\\c\n\x01\x7f"), QByteArray("a\\\"b\\\\c\\n\\x01\\x7f"));
        QCOMPARE(cUnescape("a\\\"b\\\\c\\n\\x41\\101\\u00e4"), std::optional<QByteArray>("a\"b\\c\nAAä"));
        QCOMPARE(unicodeEscape("Grüße 😀"), QStringLiteral("Gr\\u00fc\\u00dfe \\ud83d\\ude00"));
        QCOMPARE(unicodeUnescape("Gr\\u00fc\\u00dfe \\ud83d\\ude00 \\u{1F600} \\U0001F600 \\uZZ"), QStringLiteral("Grüße 😀 😀 😀 \\uZZ"));
    }

    // A read-only document keeps its text: the result opens in a new tab.
    void readOnlyDocumentsGetTheResultInANewTab()
    {
        EditorView *view = openText("{\"a\":\"x\\u0026y \\\"q\\\"\"}");
        Document *document = view->document();
        document->setWriteProtected(true);
        view->setSelection(6, document->size() - 2); // the escaped value
        const QByteArray before = contents(view);
        run("jsonUnescape");
        QCOMPARE(contents(view), before);
        EditorView *result = m_window->currentEditor();
        QVERIFY(result != view);
        QCOMPARE(contents(result), QByteArray("x&y \"q\""));
        QVERIFY(!result->document()->isReadOnly());
    }

    void jwt()
    {
        // {"alg":"HS256","typ":"JWT"} . {"sub":"1234567890","name":"John Doe","iat":1516239022}
        const QByteArray token = "eyJhbGciOiJIUzI1NiIsInR5cCI6IkpXVCJ9.eyJzdWIiOiIxMjM0NTY3ODkwIiwibmFtZSI6IkpvaG4gRG9lIiwiaWF0IjoxNTE2MjM5MDIyfQ."
                                 "SflKxwRJSMeKKF2QT4fwpMeJf36POk6yJV_adQssw5c";
        const auto decoded = decodeJwt(token);
        QVERIFY(decoded);
        QCOMPARE(decoded->algorithm, QStringLiteral("HS256"));
        QVERIFY(decoded->signedToken);
        QVERIFY(decoded->payload.contains("\"name\": \"John Doe\""));
        QCOMPARE(decoded->times.size(), size_t(1));
        QCOMPARE(decoded->times[0].when.toSecsSinceEpoch(), 1516239022);
        QVERIFY(!decodeJwt("abc.def"));
        QVERIFY(!decodeJwt("hello"));
    }

    void generators()
    {
        const QString id = uuid(false, false);
        QVERIFY(QRegularExpression("^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$").match(id).hasMatch());
        QVERIFY(QRegularExpression("^\\{[0-9A-F-]{36}\\}$").match(uuid(true, true)).hasMatch());
        RandomTextOptions options;
        options.length = 64;
        options.symbols = false;
        options.avoidLookAlikes = true;
        const QString random = randomText(options);
        QCOMPARE(random.size(), 64);
        QVERIFY(QRegularExpression("^[A-Za-z0-9]+$").match(random).hasMatch());
        QVERIFY(!random.contains('0') && !random.contains('O') && !random.contains('l'));
        QVERIFY(random != randomText(options));
        options.lower = options.upper = options.digits = false;
        QVERIFY(randomText(options).isEmpty());
        const QString lorem = loremIpsum(3, "\r\n");
        QVERIFY(lorem.startsWith("Lorem ipsum dolor sit amet"));
        QCOMPARE(lorem.count("\r\n\r\n"), 2);
        QCOMPARE(loremIpsum(3, "\n"), loremIpsum(3, "\n")); // the same every time
        const QDateTime moment = QDateTime::fromSecsSinceEpoch(1763460000, QTimeZone::UTC); // 2025-11-18T10:00:00Z
        QCOMPARE(formatDateTime("isoUtc", moment), QStringLiteral("2025-11-18T10:00:00Z"));
        QCOMPARE(formatDateTime("unix", moment), QStringLiteral("1763460000"));
        QCOMPARE(formatDateTime("unixMs", moment), QStringLiteral("1763460000000"));
        QCOMPARE(formatDateTime("custom", moment, "yyyy"), QStringLiteral("2025"));
    }

    void conversions()
    {
        QCOMPARE(convertUnixTime("1700000000"), std::optional<QString>("2023-11-14T22:13:20Z"));
        QCOMPARE(convertUnixTime("1700000000123"), std::optional<QString>("2023-11-14T22:13:20.123Z"));
        QCOMPARE(convertUnixTime("2023-11-14T22:13:20Z"), std::optional<QString>("1700000000"));
        QCOMPARE(convertUnixTime("2023-11-14T23:13:20+01:00"), std::optional<QString>("1700000000"));
        QVERIFY(!convertUnixTime("tomorrow"));
        QCOMPARE(convertNumbers("255", NumberBase::Hex), std::optional<QString>("0xFF"));
        QCOMPARE(convertNumbers("0xff, 0b101 and 0o17", NumberBase::Decimal), std::optional<QString>("255, 5 and 15"));
        QCOMPARE(convertNumbers("10", NumberBase::Binary), std::optional<QString>("0b1010"));
        QCOMPARE(convertNumbers("-42", NumberBase::Hex), std::optional<QString>("-0x2A"));
        QCOMPARE(convertNumbers("DEADBEEF", NumberBase::Decimal), std::optional<QString>("3735928559"));
        QVERIFY(!convertNumbers("no numbers", NumberBase::Hex));
        QVERIFY(!convertNumbers("99999999999999999999999", NumberBase::Hex));
        QCOMPARE(splitWords("parseHTTPRequest_v2"), (QStringList{"parse", "HTTP", "Request", "v2"}));
        QCOMPARE(convertCase("parseHTTPRequest", CaseStyle::Snake), QStringLiteral("parse_http_request"));
        QCOMPARE(convertCase("user-account id", CaseStyle::Camel), QStringLiteral("userAccountId"));
        QCOMPARE(convertCase("user_account_id", CaseStyle::Pascal), QStringLiteral("UserAccountId"));
        QCOMPARE(convertCase("UserAccountId", CaseStyle::Kebab), QStringLiteral("user-account-id"));
        QCOMPARE(convertCase("maxRetryCount", CaseStyle::Constant), QStringLiteral("MAX_RETRY_COUNT"));
        QCOMPARE(convertCase("  firstName\n  lastName", CaseStyle::Snake), QStringLiteral("  first_name\n  last_name"));
        QCOMPARE(convertCase("größeÄnderung", CaseStyle::Snake), QStringLiteral("größe_änderung"));
    }

    // XOR, ROT, Base64 with an own alphabet, trying keys.
    void decodingTools()
    {
        QCOMPARE(xorBytes("Hallo", QByteArray(1, '\x2A')), QByteArray("bKFFE"));
        QCOMPARE(xorBytes(xorBytes("secret text", "\xDE\xAD"), "\xDE\xAD"), QByteArray("secret text"));
        QCOMPARE(xorBytes("abc", {}), QByteArray("abc"));
        QCOMPARE(rotate("Hello, World!", 13), QByteArray("Uryyb, Jbeyq!"));
        QCOMPARE(rotate(rotate("Zebra", 3), -3), QByteArray("Zebra"));
        QCOMPARE(rot47("Hello"), QByteArray("w6==@"));
        QCOMPARE(rot47(rot47("p@ss w0rd~")), QByteArray("p@ss w0rd~"));

        const QByteArray standard = standardBase64Alphabet();
        QVERIFY(isBase64Alphabet(standard));
        QVERIFY(isBase64Alphabet(standard.left(64)));
        QVERIFY(!isBase64Alphabet("ABC"));
        QVERIFY(!isBase64Alphabet(QByteArray(64, 'A'))); // repeated characters
        for (const QByteArray &data : {QByteArray("Grüße"), QByteArray("a"), QByteArray("ab"), QByteArray(), QByteArray("\0\xff\x10", 3)}) {
            QCOMPARE(base64EncodeWith(data, standard), data.toBase64());
            QCOMPARE(base64DecodeWith(data.toBase64(), standard), std::optional<QByteArray>(data));
        }
        QCOMPARE(base64DecodeWith("R3LD\nvMOfZQ", standard), std::optional<QByteArray>("Grüße")); // no padding, line break
        // A shuffled alphabet as malware uses it: encode and decode round trip, and differs from standard.
        const QByteArray own = "ZYXWVUTSRQPONMLKJIHGFEDCBAzyxwvutsrqponmlkjihgfedcba9876543210-_.";
        const QByteArray encoded = base64EncodeWith("http://example.com/x", own);
        QVERIFY(encoded != QByteArray("http://example.com/x").toBase64());
        QVERIFY(encoded.endsWith('.')); // its own padding
        QCOMPARE(base64DecodeWith(encoded, own), std::optional<QByteArray>("http://example.com/x"));
        QVERIFY(!base64DecodeWith("abc!", standard));
        QVERIFY(!base64DecodeWith("QQ==QQ", standard)); // data after the padding
        QVERIFY(!base64DecodeWith("Q", standard));

        // Single-byte XOR: the right key wins, with and without known text.
        const QByteArray plain = "The quick brown fox jumps over the lazy dog. See http://example.com for more.";
        const QByteArray hidden = xorBytes(plain, QByteArray(1, '\x5A'));
        auto keys = guessXorKeys(hidden);
        QCOMPARE(keys.size(), size_t(255));
        QCOMPARE(keys.front().key, 0x5A);
        QVERIFY(keys.front().score > 0.9);
        keys = guessXorKeys(hidden, "http");
        QCOMPARE(keys.size(), size_t(1));
        QCOMPARE(keys.front().key, 0x5A);
        const auto shifts = guessRotations(rotate(plain, 7));
        QCOMPARE(shifts.size(), size_t(25));
        QCOMPARE(guessRotations(rotate(plain, 7), "quick").front().key, 19); // 7 + 19 = 26
        QVERIFY(textScore("hello world") > textScore("\x01\x02\x03\xff"));
        QCOMPARE(textScore(""), 0.0);
    }

    // The dialog: try all keys, pick the best, replace the selection (one undo step).
    void decodeDialog()
    {
        const QByteArray plain = "Visit http://example.com to see the hidden configuration of this sample.";
        EditorView *view = openText(xorBytes(plain, QByteArray(1, '\x13')));
        QTimer::singleShot(0, this, [] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            auto *method = dialog->findChild<QComboBox *>("decodeMethod");
            method->setCurrentIndex(0); // XOR
            dialog->findChild<QLineEdit *>("decodeKnown")->setText("http");
            dialog->findChild<QPushButton *>("decodeTryAll")->click();
            auto *guesses = dialog->findChild<QTreeWidget *>("decodeGuesses");
            QCOMPARE(guesses->topLevelItemCount(), 1);
            guesses->setCurrentItem(guesses->topLevelItem(0));
            QCOMPARE(dialog->findChild<QLineEdit *>("decodeKey")->text(), QStringLiteral("13"));
            QVERIFY(dialog->findChild<QPlainTextEdit *>("decodePreview")->toPlainText().startsWith("Visit http://"));
            // A wrong key is refused with a reason.
            dialog->findChild<QLineEdit *>("decodeKey")->setText("zz");
            QVERIFY(!dialog->findChild<QPushButton *>("decodeReplace")->isEnabled());
            QVERIFY(!dialog->findChild<QLabel *>("decodeStatus")->text().isEmpty());
            dialog->findChild<QLineEdit *>("decodeKey")->setText("0x13");
            dialog->findChild<QPushButton *>("decodeReplace")->click();
        });
        run("decodeBytes");
        QCOMPARE(contents(view), plain);
        view->document()->undo();
        QCOMPARE(contents(view), xorBytes(plain, QByteArray(1, '\x13')));

        // Base64 with an own alphabet into a new tab.
        const QByteArray own = "ZYXWVUTSRQPONMLKJIHGFEDCBAzyxwvutsrqponmlkjihgfedcba9876543210-_";
        view = openText(base64EncodeWith("C2 server: 10.0.0.1", own));
        const int tabs = m_window->findChild<QTabWidget *>()->count();
        QTimer::singleShot(0, this, [own] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            auto *method = dialog->findChild<QComboBox *>("decodeMethod");
            method->setCurrentIndex(3); // Base64 decode
            dialog->findChild<QLineEdit *>("decodeAlphabet")->setText(QString::fromLatin1(own));
            QCOMPARE(dialog->findChild<QPlainTextEdit *>("decodePreview")->toPlainText(), QStringLiteral("C2 server: 10.0.0.1"));
            dialog->findChild<QPushButton *>("decodeOpen")->click();
        });
        run("decodeBytes");
        QCOMPARE(m_window->findChild<QTabWidget *>()->count(), tabs + 1);
        QCOMPARE(contents(m_window->currentEditor()), QByteArray("C2 server: 10.0.0.1"));
        QCOMPARE(contents(view), base64EncodeWith("C2 server: 10.0.0.1", own)); // unchanged
    }

    // In the window: without a selection, encoders take the document, converters the word at the caret.
    void inTheWindow()
    {
        EditorView *view = openText("Hallo Welt");
        run("base64Encode");
        QCOMPARE(contents(view), QByteArray("SGFsbG8gV2VsdA=="));
        QVERIFY(view->hasSelection()); // the result stays selected
        run("base64Decode");
        QCOMPARE(contents(view), QByteArray("Hallo Welt"));
        view->document()->undo();
        view->document()->undo();
        QCOMPARE(contents(view), QByteArray("Hallo Welt")); // each tool is one undo step

        view = openText("int maxRetryCount = 255;");
        view->setSelection(8, 8); // in "maxRetryCount"
        run("snakeCase");
        QCOMPARE(contents(view), QByteArray("int max_retry_count = 255;"));
        view->setSelection(23, 23); // in "255"
        run("toHexadecimal");
        QCOMPARE(contents(view), QByteArray("int max_retry_count = 0xFF;"));

        view = openText("created: 1700000000\n");
        view->setSelection(12, 12);
        run("unixTime");
        QCOMPARE(contents(view), QByteArray("created: 2023-11-14T22:13:20Z\n"));

        view = openText("id=");
        view->setSelection(3, 3);
        run("uuid");
        QCOMPARE(view->document()->size(), 3 + 36);
        QCOMPARE(view->caretPosition(), 39);
        view = openText("");
        view->document()->setLineEnding(Document::LineEnding::CRLF);
        run("lorem5");
        QVERIFY(contents(view).contains("\r\n\r\n"));
        QVERIFY(!contents(view).contains("\n\n"));

        // Show JWT at the caret; "Open as JSON" opens a new tab (PluginHost::openText, 1.31).
        view = openText("Authorization: Bearer eyJhbGciOiJIUzI1NiJ9.eyJzdWIiOiJhbGljZSJ9.c2ln\n");
        view->setSelection(30, 30);
        const int tabs = m_window->findChild<QTabWidget *>()->count();
        QTimer::singleShot(0, this, [this] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            QVERIFY(dialog->findChild<QPlainTextEdit *>("jwtPayload")->toPlainText().contains("alice"));
            for (QPushButton *button : dialog->findChildren<QPushButton *>())
                if (button->text() == "Open as JSON")
                    button->click();
        });
        run("showJwt");
        QCOMPARE(m_window->findChild<QTabWidget *>()->count(), tabs + 1);
        EditorView *json = m_window->currentEditor();
        QCOMPARE(json->format()->formatId(), QStringLiteral("json"));
        QJsonParseError error;
        const QJsonDocument parsed = QJsonDocument::fromJson(contents(json), &error);
        QCOMPARE(error.error, QJsonParseError::NoError);
        QCOMPARE(parsed["payload"]["sub"].toString(), QStringLiteral("alice"));
    }
};

QTEST_MAIN(TestTextTools)
#include "tst_texttools.moc"
