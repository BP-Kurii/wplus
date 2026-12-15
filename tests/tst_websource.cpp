// Files from the web shown in w+ (user 2026-12-15): Ctrl+Shift+Click on a web link and File >
// Open Address download the file into a temporary folder and open it read-only; the relative
// links of such a page (<script src="js/main.js">) lead back to its address, in w+ too. HTML's
// href/src values are links. A local server stands in for the web.

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/MainWindow.h"
#include "core/Document.h"
#include "editor/DocumentStructure.h"
#include "editor/EditorView.h"
#include "plugins/XmlPlugin.h"
#include <QInputDialog>
#include <QMessageBox>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>

using namespace wplus;

namespace {

// Answers GET requests from a table of paths; everything else is a 404.
class WebServer : public QObject
{
public:
    QHash<QByteArray, QByteArray> pages;
    QStringList requested;

    WebServer()
    {
        connect(&m_server, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket *socket = m_server.nextPendingConnection()) {
                auto buffer = std::make_shared<QByteArray>();
                connect(socket, &QTcpSocket::readyRead, socket, [this, socket, buffer] {
                    *buffer += socket->readAll();
                    if (buffer->indexOf("\r\n\r\n") < 0)
                        return;
                    const QByteArray path = buffer->split('\n').first().split(' ').value(1);
                    requested << QString::fromUtf8(path);
                    const bool found = pages.contains(path);
                    const QByteArray body = found ? pages.value(path) : QByteArray("not here");
                    const QByteArray type = path.endsWith(".js") ? "text/javascript" : path.endsWith("/") ? "text/html" : "text/plain";
                    socket->write("HTTP/1.1 " + QByteArray(found ? "200 OK" : "404 Not Found") + "\r\nContent-Type: " + type
                                  + "\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
                    socket->disconnectFromHost();
                });
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            }
        });
        m_server.listen(QHostAddress::LocalHost);
    }
    QUrl url(const QString &path) const { return QUrl(QStringLiteral("http://127.0.0.1:%1%2").arg(m_server.serverPort()).arg(path)); }

private:
    QTcpServer m_server;
};

// Clicks the button of the next modal message box and tells its object name.
void answerNextBox(QString *name)
{
    QTimer::singleShot(0, [name] {
        auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
        if (!box)
            return answerNextBox(name);
        *name = box->objectName().isEmpty() ? box->text() : box->objectName();
        box->accept();
    });
}

} // namespace

class TestWebSource : public QObject
{
    Q_OBJECT

private:
    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;
    std::unique_ptr<WebServer> m_web;

    static QByteArray text(const EditorView *view) { return view->document()->read(0, view->document()->size()); }

private slots:
    void init()
    {
        m_dir = std::make_unique<QTemporaryDir>();
        // The downloads go into the temporary folder: this test's own.
        qputenv("TMPDIR", m_dir->filePath("tmp").toUtf8());
        qputenv("TEMP", m_dir->filePath("tmp").toUtf8());
        qputenv("TMP", m_dir->filePath("tmp").toUtf8());
        QDir().mkpath(m_dir->filePath("tmp"));
        m_settings = std::make_unique<AppSettings>(std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
        m_window = std::make_unique<MainWindow>(m_settings.get());
        m_web = std::make_unique<WebServer>();
        m_web->pages.insert("/site/", "<html>\n<script src='js/main.js'></script>\n<a href=\"/about.html\">about</a>\n</html>\n");
        m_web->pages.insert("/site/js/main.js", "console.log(1);\n");
        m_web->pages.insert("/about.html", "<p>about</p>\n");
    }
    void cleanup()
    {
        m_window.reset();
        m_settings.reset();
        m_web.reset();
        m_dir.reset();
    }

    void htmlAttributesAreLinks()
    {
        const XmlFormat html(true);
        const QByteArray line = "<script src='js/main.js'></script><a class=\"x\" HREF=\"a b.html\">x</a><a href=\"#\">";
        const auto script = html.linkAt(line, line.indexOf("main"));
        QVERIFY(script);
        QCOMPARE(script->target, QStringLiteral("js/main.js"));
        QCOMPARE(script->start, line.indexOf("js/main.js"));
        QCOMPARE(script->length, qsizetype(10));
        const auto anchor = html.linkAt(line, line.indexOf("a b"));
        QVERIFY(anchor && anchor->target == QStringLiteral("a b.html"));
        QVERIFY(!html.linkAt(line, line.indexOf("class") + 1)); // not a link attribute
        QVERIFY(!html.linkAt(line, line.lastIndexOf('#')));     // "#" alone
        QVERIFY(!html.linkAt("<a href=\"javascript:run()\">", 10));
        QVERIFY(!html.linkAt("<img src=\"data:image/png;base64,AA\">", 12));
        QVERIFY(!XmlFormat(false).linkAt(line, line.indexOf("main"))); // XML: no links
    }

    // The page opens read-only from a temporary copy; Ctrl+Click on its relative script opens
    // the script from the page's address, also in w+.
    void pageAndItsScriptOpenInWplus()
    {
        m_window->openWebSource(m_web->url(QStringLiteral("/site/")));
        QTRY_VERIFY(m_window->currentEditor() && m_window->currentEditor()->document()->filePath().endsWith(QLatin1String(".html")));
        EditorView *page = m_window->currentEditor();
        QCOMPARE(text(page), m_web->pages.value("/site/"));
        QVERIFY(page->document()->isReadOnly());
        QVERIFY(page->document()->filePath().startsWith(m_dir->filePath("tmp")));
        QCOMPARE(page->linkBase(), m_web->url(QStringLiteral("/site/")));
        QTRY_VERIFY(page->structure()->tree());

        const qint64 script = page->document()->read(0, page->document()->size()).indexOf("main.js");
        const auto link = page->linkAtOffset(script);
        QVERIFY(link);
        QCOMPARE(page->webLinkFor(link->target), m_web->url(QStringLiteral("/site/js/main.js")));
        page->openLink(link->target);
        QTRY_VERIFY(m_window->currentEditor() != page && m_window->currentEditor()->document()->filePath().endsWith(QLatin1String("main.js")));
        QCOMPARE(text(m_window->currentEditor()), QByteArray("console.log(1);\n"));
        QVERIFY(m_window->currentEditor()->document()->isReadOnly());

        // An absolute path goes to the server's root.
        const qint64 about = text(page).indexOf("/about.html");
        QCOMPARE(page->webLinkFor(page->linkAtOffset(about + 2)->target), m_web->url(QStringLiteral("/about.html")));
        // Two downloads of the same name do not overwrite each other.
        const QString first = m_window->currentEditor()->document()->filePath();
        m_window->openWebSource(m_web->url(QStringLiteral("/site/js/main.js")));
        QTRY_VERIFY(m_window->currentEditor()->document()->filePath() != first);
    }

    // Ctrl+Shift+Click on a web link asks for its source; Ctrl+Click keeps opening the browser.
    void ctrlShiftClickAsksForTheSource()
    {
        Document document;
        document.insert(0, "see https://example.org/x.json here\n");
        EditorView view(&document);
        view.resize(600, 200);
        QSignalSpy source(&view, &EditorView::linkSourceRequested);
        QSignalSpy browser(&view, &EditorView::linkActivated);
        const qint64 at = document.read(0, document.size()).indexOf("example");
        view.setSelection(at + 2, at + 2); // where the caret is drawn: inside the address
        const QPoint point = static_cast<QWidget &>(view).inputMethodQuery(Qt::ImCursorRectangle).toRect().center() + QPoint(2, 0);
        QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::ControlModifier | Qt::ShiftModifier, point);
        QCOMPARE(source.size(), 1);
        QCOMPARE(source[0][0].toUrl(), QUrl(QStringLiteral("https://example.org/x.json")));
        QCOMPARE(browser.size(), 0);
        QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::ControlModifier, point);
        QCOMPARE(browser.size(), 1);
        QCOMPARE(source.size(), 1);
    }

    void errorsAndOfflineMode()
    {
        QString shown;
        answerNextBox(&shown);
        m_window->openWebSource(m_web->url(QStringLiteral("/missing.txt")));
        QTRY_COMPARE(shown, QStringLiteral("webSourceError"));
        QVERIFY(!m_window->currentEditor() || !m_window->currentEditor()->document()->filePath().contains(QLatin1String("missing")));

        AppSettingsValues values = m_settings->values();
        values.offline = true;
        m_settings->setValues(values);
        const int requests = m_web->requested.size();
        shown.clear();
        answerNextBox(&shown);
        m_window->openWebSource(m_web->url(QStringLiteral("/site/")));
        QVERIFY(shown.contains(QLatin1String("offline")));
        QTest::qWait(100);
        QCOMPARE(m_web->requested.size(), requests); // nothing was fetched
    }

    // File > Open Address: an address without a scheme gets https://; other schemes are refused.
    void openAddressAsks()
    {
        QTimer::singleShot(0, [this] {
            auto *dialog = qobject_cast<QInputDialog *>(QApplication::activeModalWidget());
            QVERIFY(dialog && dialog->objectName() == QLatin1String("openAddressDialog"));
            dialog->setTextValue(m_web->url(QStringLiteral("/about.html")).toString());
            dialog->accept();
        });
        m_window->openAddress();
        QTRY_VERIFY(m_window->currentEditor() && m_window->currentEditor()->document()->filePath().endsWith(QLatin1String("about.html")));
        QCOMPARE(text(m_window->currentEditor()), QByteArray("<p>about</p>\n"));

        QString shown;
        QTimer::singleShot(0, [&shown] {
            auto *dialog = qobject_cast<QInputDialog *>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            dialog->setTextValue(QStringLiteral("gopher://example.org/x"));
            answerNextBox(&shown);
            dialog->accept();
        });
        const int requests = m_web->requested.size();
        m_window->openAddress();
        QVERIFY(shown.contains(QLatin1String("http")));
        QCOMPARE(m_web->requested.size(), requests);
    }
};

QTEST_MAIN(TestWebSource)
#include "tst_websource.moc"
