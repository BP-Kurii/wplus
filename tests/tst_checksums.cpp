// Tools → Checksums: the algorithms against known test vectors, chunked
// reading, cancelling, comparing with pasted values, the Tools menu and the dialog.

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/MainWindow.h"
#include "app/PluginManager.h"
#include "editor/EditorView.h"
#include "plugins/AnalysisHashes.h"
#include "plugins/ChecksumPlugin.h"

#include <QAction>
#include <QCheckBox>
#include <QClipboard>
#include <QCryptographicHash>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QTreeWidget>
#include <QtTest>

using namespace wplus;

namespace {

QStringList allIds()
{
    QStringList ids;
    for (const Checksums::Algorithm &algorithm : Checksums::algorithms())
        ids << algorithm.id;
    return ids;
}

QString valueOf(const Checksums::Results &results, const QString &id)
{
    for (const auto &[resultId, value] : results) {
        if (resultId == id)
            return value;
    }
    return {};
}

std::function<QByteArray(qint64, qint64)> reader(const QByteArray &data)
{
    return [data](qint64 offset, qint64 length) { return data.mid(offset, length); };
}

} // namespace

// The dialog of the window's checksum plugin. It comes from plugins/wplus_checksums,
// a copy of the class this test links, so findChild<ChecksumDialog *> (a cast by meta-object)
// does not find it; the class name does.
static ChecksumDialog *checksumDialog(QWidget &window)
{
    for (QDialog *dialog : window.findChildren<QDialog *>()) {
        if (qstrcmp(dialog->metaObject()->className(), ChecksumDialog::staticMetaObject.className()) == 0)
            return static_cast<ChecksumDialog *>(dialog);
    }
    return nullptr;
}

class TestChecksums : public QObject
{
    Q_OBJECT

private slots:
    void knownValues()
    {
        Checksums sums(allIds());
        sums.add("ab");
        sums.add("c"); // in pieces
        const Checksums::Results results = sums.results();
        QCOMPARE(results.size(), size_t(14));
        QCOMPARE(results.front().first, QStringLiteral("crc32")); // in the shown order
        QCOMPARE(valueOf(results, "crc32"), QStringLiteral("352441c2"));
        QCOMPARE(valueOf(results, "md5"), QStringLiteral("900150983cd24fb0d6963f7d28e17f72"));
        QCOMPARE(valueOf(results, "sha1"), QStringLiteral("a9993e364706816aba3e25717850c26c9cd0d89d"));
        QCOMPARE(valueOf(results, "sha256"), QStringLiteral("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
        QCOMPARE(valueOf(results, "sha512"),
                 QStringLiteral("ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a2192992a274fc1a836ba3c23a3feebbd"
                                "454d4423643ce80e2a9ac94fa54ca49f"));
        QCOMPARE(valueOf(results, "sha3-256"), QStringLiteral("3a985da74fe225b2045c172d6bd390bd855f086e3e9d525b46bfe24511431532"));
        QCOMPARE(valueOf(results, "blake2b-512"),
                 QStringLiteral("ba80a53f981c4d0d6a2797b69f12f6e94c212f14685ac4b74b12bb6fdbffa2d17d87c5392aab792dc252d5de4533cc95"
                                "18d38aa8dbf1925ab92386edd4009923"));
        // Only the chosen ones.
        QCOMPARE(Checksums({"md5"}).results().size(), size_t(1));
        QCOMPARE(Checksums({"crc32"}).results().front().second, QStringLiteral("00000000")); // nothing hashed
    }

    void chunkedAndCancelled()
    {
        QByteArray data(10 * 1024 * 1024 + 123, Qt::Uninitialized); // more than two chunks
        for (int i = 0; i < data.size(); ++i)
            data[i] = char((i * 31) ^ (i >> 7));
        std::atomic_bool cancelled = false;
        qint64 lastProgress = 0;
        const auto results = Checksums::compute({"sha256", "crc32"}, data.size(), reader(data), cancelled,
                                                [&](qint64 done) { lastProgress = done; });
        QCOMPARE(lastProgress, data.size());
        QCOMPARE(valueOf(results, "sha256"),
                 QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex()));
        cancelled = true;
        QVERIFY(Checksums::compute({"sha256"}, data.size(), reader(data), cancelled).empty());
    }

    void comparing()
    {
        Checksums sums({"md5", "sha256"});
        sums.add("abc");
        const auto results = sums.results();
        const QString sha = QStringLiteral("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
        QCOMPARE(Checksums::match(sha, results), QStringLiteral("sha256"));
        QCOMPARE(Checksums::match(sha.toUpper(), results), QStringLiteral("sha256"));
        QCOMPARE(Checksums::match("  sha256:" + sha + "  ", results), QStringLiteral("sha256"));
        QCOMPARE(Checksums::match("SHA256 (file.iso) = " + sha, results), QStringLiteral("sha256"));
        QCOMPARE(Checksums::match(sha + "  file.iso", results), QStringLiteral("sha256"));
        QCOMPARE(Checksums::match(sha + " *file.iso", results), QStringLiteral("sha256"));
        QCOMPARE(Checksums::match("BA7816BF 8F01CFEA 414140DE 5DAE2223 B00361A3 96177A9C B410FF61 F20015AD", results),
                 QStringLiteral("sha256"));
        QCOMPARE(Checksums::match("90:01:50:98:3c:d2:4f:b0:d6:96:3f:7d:28:e1:7f:72", results), QStringLiteral("md5"));
        QVERIFY(Checksums::match(sha.left(60) + "0000", results).isEmpty());
        QVERIFY(Checksums::match("", results).isEmpty());
    }

    // imphash and Rich header hash as pefile computes them, ssdeep as ppdeep/ssdeep,
    // TLSH as Trend Micro's py-tlsh (reference values from those libraries).
    void analysisHashes()
    {
        const QStringList ids{"imphash", "rich", "ssdeep", "tlsh"};
        const auto hashesOf = [&](const QByteArray &data) {
            std::atomic_bool cancelled = false;
            return Checksums::compute(ids, data.size(), reader(data), cancelled);
        };
        const auto file = [](const QString &name) {
            QFile f(QStringLiteral(WPLUS_TEST_ASSETS_DIR "/") + name);
            return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
        };

        // Programs from tools/testassets/make_hash_samples.py: imports by name and by ordinal.
        for (const QString name : {"hashes/imports32.exe", "hashes/imports64.dll"}) {
            const auto results = hashesOf(file(name));
            QCOMPARE(valueOf(results, "imphash"), QStringLiteral("b36d5261c29fbfff1ac5cd841adce2b1"));
            QCOMPARE(valueOf(results, "rich"), QStringLiteral("4ac4eacfe9c304c43411461258555cbd"));
        }
        const auto results32 = hashesOf(file("hashes/imports32.exe"));
        QCOMPARE(valueOf(results32, "ssdeep"), QStringLiteral("12:GVpGSGRVO+3p/6PiixyUStxyUS2pORzWRsH+TZLl5:OGSaVF3APijJ6J2pORUZLn"));
        QCOMPARE(valueOf(results32, "tlsh"),
                 QStringLiteral("T132112E939A75FEF3D95C07750287494C7E688110565781255794293EEC67394B063A11"));
        // Without imports or Rich header: empty.
        const auto library = hashesOf(file("binary-formats/Library.dll"));
        QVERIFY(valueOf(library, "imphash").isEmpty());
        QVERIFY(valueOf(library, "rich").isEmpty());
        QCOMPARE(valueOf(library, "ssdeep"),
                 QStringLiteral("3:Gltl9lel/t/vErVl/B//llrll/l/B1t1l9tllFllFtslHlNlt/lvFSlkl7lXull7:yuZt/cFiwlkjK6VQ/C0EhxTHOyER"));
        QCOMPARE(valueOf(library, "tlsh"),
                 QStringLiteral("T13811804347544473C01F43300BC345197AF1E5D037B3D7606650422AB9177C45674F12"));
        const auto msi = hashesOf(file("archives/msi-in-exe.exe"));
        QCOMPARE(valueOf(msi, "ssdeep"), QStringLiteral("48:vFyAKyE8ASFfAmsSEyjgQFP3Qzm/YjnHEVxPSmUovl:ty9xSFfzuyekfDZ"));
        QCOMPARE(valueOf(msi, "tlsh"), QStringLiteral("T198A2FD027521CA2AF4040B318EA2F7DE43367D02FE56070736E0B39F6E75380AA5C2E5"));

        // Generated text: words chosen by a 32-bit LCG (the same as the reference script).
        const auto pattern = [](int n) {
            static const char *words[] = {"alpha", "beta", "gamma", "delta", "epsilon", "zeta", "eta", "theta", "\n", " 42 ", "{", "}"};
            QByteArray out;
            quint32 state = 12345;
            while (out.size() < n) {
                state = state * 1103515245u + 12345u;
                out += words[(state >> 16) % 12];
                out += ' ';
            }
            return out.left(n);
        };
        QCOMPARE(valueOf(hashesOf(pattern(0)), "ssdeep"), QStringLiteral("3::"));
        QVERIFY(valueOf(hashesOf(pattern(0)), "tlsh").isEmpty());
        QCOMPARE(valueOf(hashesOf(pattern(49)), "ssdeep"), QStringLiteral("3:eYY2xJXWMMXJKL:eYYP5ZKL"));
        QVERIFY(valueOf(hashesOf(pattern(49)), "tlsh").isEmpty()); // fewer than 50 bytes
        QCOMPARE(valueOf(hashesOf(pattern(50)), "tlsh"),
                 QStringLiteral("T17990028B4789E01004210046116445913118C3B03860B326900B664441441851A53D44"));
        const auto small = hashesOf(pattern(4096));
        QCOMPARE(valueOf(small, "ssdeep"),
                 QStringLiteral("96:XyJ2TTPxZpXEXegL6CM/l+E+VnNdLY7hne/h1q3xyN8QFjTY/Nr3b1aJm58xo6iZ:XyJ2TTPxZBEXegL6CM/l+E+VnNdLY7hR"));
        QCOMPARE(valueOf(small, "tlsh"),
                 QStringLiteral("T14781859FC749F3F85AB3406F2955E5832698D3F8BC20FBA5E29B720485841C67A636C1"));
        const auto large = hashesOf(pattern(300000)); // block size retried downwards
        QCOMPARE(valueOf(large, "ssdeep"),
                 QStringLiteral("768:VtYoVqvx8151JuHvZEzbNZ9Dt2G9theimth8o1AnBQIcaHsH6bftv0yIEhPLHHzS:A"));
        QCOMPARE(valueOf(large, "tlsh"),
                 QStringLiteral("T15854A89F8789F3F44AB3406B3955E5832698D3F8FC30FBA2E29B770485881C57A63591"));
        const auto uniform = hashesOf(QByteArray(1000, 'a'));
        QVERIFY(valueOf(uniform, "tlsh").isEmpty()); // too uniform
        QCOMPARE(valueOf(uniform, "ssdeep"), QStringLiteral("3:tjN:/"));

        // TLSH fed in pieces gives the same digest.
        Tlsh pieces;
        const QByteArray text = pattern(4096);
        for (qsizetype at = 0; at < text.size(); at += 7)
            pieces.add(QByteArrayView(text).mid(at, 7));
        QCOMPARE(pieces.digest(), valueOf(small, "tlsh"));

        // Comparing: ssdeep exactly, TLSH in any case; empty values never match.
        QCOMPARE(Checksums::match(valueOf(small, "ssdeep"), small), QStringLiteral("ssdeep"));
        QCOMPARE(Checksums::match(" " + valueOf(small, "tlsh").toLower(), small), QStringLiteral("tlsh"));
        QCOMPARE(Checksums::match("", library), QString());
        QVERIFY(Checksums::isCaseSensitive("ssdeep"));
        QVERIFY(!Checksums::isCaseSensitive("tlsh"));
    }

    void toolsMenuAndDialog()
    {
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        MainWindow window(&settings);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        // The Tools menu stands before Plugins and holds the checksum entries.
        QStringList titles;
        for (QAction *action : window.menuBar()->actions())
            titles << action->text();
        QVERIFY(titles.indexOf("&Tools") >= 0 && titles.indexOf("&Tools") < titles.indexOf("&Plugins")); // API sits between them
        auto *tools = window.findChild<QMenu *>("toolsMenu");
        QVERIFY(tools->menuAction()->isVisible());
        QAction *open = nullptr;
        QAction *compareAction = nullptr;
        for (QAction *action : tools->actions()) {
            if (action->text() == "&Checksums...")
                open = action;
            if (action->text() == "Co&mpare Checksum...")
                compareAction = action;
        }
        QVERIFY(open && compareAction);

        const QString path = test::writeFile(dir, "data.bin", "abc");
        window.openFiles({path});
        window.currentEditor()->setSelection(1, 3); // "bc"
        open->trigger();
        auto *dialog = checksumDialog(window);
        QVERIFY(dialog && dialog->isVisible());
        QVERIFY(dialog->findChild<QRadioButton *>("sourceSelection")->isChecked()); // a selection is there
        QCOMPARE(dialog->findChild<QLineEdit *>("path")->text(), QDir::toNativeSeparators(path)); // the document's file

        // The selection.
        for (const Checksums::Algorithm &algorithm : Checksums::algorithms())
            dialog->findChild<QCheckBox *>("algorithm:" + algorithm.id)->setChecked(algorithm.id == "md5" || algorithm.id == "crc32");
        QSignalSpy finished(dialog, SIGNAL(finished()));
        dialog->findChild<QPushButton *>("calculate")->click();
        QTRY_COMPARE(finished.count(), 1);
        QCOMPARE(valueOf(dialog->results(), "md5"), QString::fromLatin1(QCryptographicHash::hash("bc", QCryptographicHash::Md5).toHex()));
        QCOMPARE(dialog->findChild<QTreeWidget *>("results")->topLevelItemCount(), 2);

        // The file on disk.
        dialog->findChild<QRadioButton *>("sourceFile")->setChecked(true);
        dialog->findChild<QPushButton *>("calculate")->click();
        QTRY_COMPARE(finished.count(), 2);
        QCOMPARE(valueOf(dialog->results(), "md5"), QStringLiteral("900150983cd24fb0d6963f7d28e17f72"));

        // The text with unsaved changes.
        window.currentEditor()->setSelection(3, 3);
        QTest::keyClicks(window.currentEditor(), "d");
        dialog->findChild<QRadioButton *>("sourceText")->setChecked(true);
        dialog->findChild<QPushButton *>("calculate")->click();
        QTRY_COMPARE(finished.count(), 3);
        QCOMPARE(valueOf(dialog->results(), "md5"), QString::fromLatin1(QCryptographicHash::hash("abcd", QCryptographicHash::Md5).toHex()));

        // Uppercase and comparing.
        dialog->findChild<QCheckBox *>("uppercase")->setChecked(true);
        QCOMPARE(dialog->findChild<QTreeWidget *>("results")->topLevelItem(1)->text(1),
                 QString::fromLatin1(QCryptographicHash::hash("abcd", QCryptographicHash::Md5).toHex()).toUpper());
        auto *verdict = dialog->findChild<QLabel *>("verdict");
        dialog->findChild<QLineEdit *>("expected")->setText(valueOf(dialog->results(), "crc32"));
        QVERIFY(verdict->text().contains("CRC32"));
        dialog->findChild<QLineEdit *>("expected")->setText("deadbeef");
        QVERIFY(verdict->text().contains("none"));

        // The algorithm choice is remembered.
        dialog->close();
        QTRY_VERIFY(!checksumDialog(window));
        QGuiApplication::clipboard()->setText("900150983cd24fb0d6963f7d28e17f72"); // MD5 of the file
        window.currentEditor()->setSelection(0, 0);
        compareAction->trigger(); // takes the clipboard and calculates right away
        dialog = checksumDialog(window);
        QVERIFY(dialog);
        QVERIFY(dialog->findChild<QCheckBox *>("algorithm:md5")->isChecked());
        QVERIFY(!dialog->findChild<QCheckBox *>("algorithm:sha256")->isChecked());
        QCOMPARE(dialog->findChild<QLineEdit *>("expected")->text(), QStringLiteral("900150983cd24fb0d6963f7d28e17f72"));
        QVERIFY(dialog->findChild<QRadioButton *>("sourceFile")->isChecked()); // no selection: the file
        QTRY_VERIFY(dialog->findChild<QLabel *>("verdict")->text().contains("MD5"));
        dialog->close();
    }

    // A picture of the dialog: WPLUS_SCREENSHOT=<file.png>.
    void screenshot()
    {
        const QString target = qEnvironmentVariable("WPLUS_SCREENSHOT");
        if (target.isEmpty())
            QSKIP("set WPLUS_SCREENSHOT=<file.png>");
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        MainWindow window(&settings);
        window.show();
        window.openFiles({test::writeFile(dir, "setup-1.4.2.iso", QByteArray(3 * 1024 * 1024, 'x'))});
        QGuiApplication::clipboard()->setText("not a checksum");
        for (QAction *action : window.findChild<QMenu *>("toolsMenu")->actions())
            if (action->text() == "&Checksums...")
                action->trigger();
        auto *dialog = checksumDialog(window);
        QSignalSpy finished(dialog, SIGNAL(finished()));
        dialog->calculate();
        QTRY_COMPARE(finished.count(), 1);
        dialog->findChild<QLineEdit *>("expected")->setText(dialog->results().at(3).second.toUpper());
        QTest::qWait(100);
        QVERIFY(dialog->grab().save(target));
        dialog->close();
    }
};

QTEST_MAIN(TestChecksums)
#include "tst_checksums.moc"
