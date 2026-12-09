#include "TestUtil.h"
#include "core/Document.h"
#include "core/Encoding.h"
#include "core/LineDecoder.h"
#include "core/SearchJob.h"
#include "core/TextSearch.h"

#include <QSignalSpy>
#include <QtTest>

using namespace wplus;

Q_DECLARE_METATYPE(wplus::TextEncoding)

namespace {

QByteArray contents(const Document &document)
{
    return document.read(0, document.size());
}

QByteArray utf16le(const QString &text)
{
    return convertFromUtf8(text.toUtf8(), Encoding::Utf16LE);
}

} // namespace

class TestEncoding : public QObject
{
    Q_OBJECT

    QTemporaryDir m_dir;
    int m_files = 0;

    QString file(const QByteArray &content)
    {
        return test::writeFile(m_dir, QStringLiteral("e%1.txt").arg(m_files++), content);
    }

private slots:
    void detection_data()
    {
        QTest::addColumn<QByteArray>("head");
        QTest::addColumn<TextEncoding>("expected");
        QTest::newRow("ascii") << QByteArray("plain text\n") << TextEncoding{Encoding::Utf8, false};
        QTest::newRow("utf-8") << QByteArray("Gr\xC3\xB6\xC3\x9F" "e") << TextEncoding{Encoding::Utf8, false};
        QTest::newRow("utf-8 bom") << QByteArray("\xEF\xBB\xBFx") << TextEncoding{Encoding::Utf8, true};
        QTest::newRow("utf-16le bom") << QByteArray("\xFF\xFEx\0", 4) << TextEncoding{Encoding::Utf16LE, true};
        QTest::newRow("utf-16be bom") << QByteArray("\xFE\xFF\0x", 4) << TextEncoding{Encoding::Utf16BE, true};
        QTest::newRow("utf-32le bom") << QByteArray("\xFF\xFE\0\0x\0\0\0", 8) << TextEncoding{Encoding::Utf32LE, true};
        QTest::newRow("utf-16le without bom") << utf16le("hello world, this is text")
                                              << TextEncoding{Encoding::Utf16LE, false};
        QTest::newRow("windows-1252") << QByteArray("Gr\xF6\xDF" "e \x80") << TextEncoding{Encoding::Windows1252, false};
        QTest::newRow("binary") << QByteArray("\x01\x02\0\xFF\xFE\x80\0\0\x10", 9) << TextEncoding{Encoding::Utf8, false};
        QTest::newRow("short with NUL") << QByteArray("a\0\xE4z", 4) << TextEncoding{Encoding::Utf8, false};
    }

    void detection()
    {
        QFETCH(QByteArray, head);
        QFETCH(TextEncoding, expected);
        QCOMPARE(detectEncoding(head, true), expected);
    }

    void truncatedUtf8AtTheEndOfASampleIsStillUtf8()
    {
        QCOMPARE(detectEncoding(QByteArray("abc\xC3"), false).encoding, Encoding::Utf8);
        QCOMPARE(detectEncoding(QByteArray("abc\xC3"), true).encoding, Encoding::Windows1252);
    }

    void singleByteDecoding()
    {
        const auto units = decodeLine(QByteArray("\x80\xE4\x81\xA4"), Encoding::Windows1252);
        QCOMPARE(units[0].codePoint, char32_t(0x20AC)); // €
        QCOMPARE(units[1].codePoint, char32_t(0xE4));   // ä
        QCOMPARE(units[2].kind, DisplayUnit::Kind::Invalid); // undefined in Windows-1252
        QCOMPARE(units[3].codePoint, char32_t(0xA4));
        QCOMPARE(decodeLine(QByteArray("\xA4"), Encoding::Iso8859_15)[0].codePoint, char32_t(0x20AC));
        QCOMPARE(decodeLine(QByteArray("\x85"), Encoding::Iso8859_1)[0].kind, DisplayUnit::Kind::Control);
    }

    // The DOS code pages of the Windows console: letters in 0x80-0x9F, not controls.
    void dosCodePages()
    {
        const auto units = decodeLine(QByteArray("\x81\x84\x94\xE1\xD5\xC4"), Encoding::Ibm850);
        QCOMPARE(units[0].codePoint, char32_t(0xFC)); // ü
        QCOMPARE(units[1].codePoint, char32_t(0xE4)); // ä
        QCOMPARE(units[2].codePoint, char32_t(0xF6)); // ö
        QCOMPARE(units[3].codePoint, char32_t(0xDF)); // ß
        QCOMPARE(units[4].codePoint, char32_t(0x131)); // ı
        QCOMPARE(units[5].codePoint, char32_t(0x2500)); // ─
        QCOMPARE(decodeLine(QByteArray("\xD5"), Encoding::Ibm858)[0].codePoint, char32_t(0x20AC)); // €
        QCOMPARE(decodeLine(QByteArray("\xE0\x9B"), Encoding::Ibm437)[0].codePoint, char32_t(0x3B1)); // α
        QCOMPARE(decodeLine(QByteArray("\x9B"), Encoding::Ibm437)[0].codePoint, char32_t(0xA2)); // ¢ (ø in 850)
        int lost = 0;
        QCOMPARE(encodeText(QStringLiteral("Grüße €"), Encoding::Ibm858, &lost), QByteArray("Gr\x81\xE1" "e \xD5"));
        QCOMPARE(lost, 0);
        QCOMPARE(encodeText(QStringLiteral("€"), Encoding::Ibm850, &lost), QByteArray("?"));
        QCOMPARE(encodingName({Encoding::Ibm850, false}), QStringLiteral("OEM-850"));
        QCOMPARE(encodingFromKey(QStringLiteral("ibm858")), std::optional<TextEncoding>({Encoding::Ibm858, false}));
    }

    void consoleScriptsMayBeInADosCodePage()
    {
        const QByteArray oem("@echo off\r\necho F\x81r die Gr\x94\xE1" "e\r\n");
        QCOMPARE(detectEncoding(oem, true, QStringLiteral("C:/x/run.bat")).encoding, Encoding::Ibm850);
        QCOMPARE(detectEncoding(oem, true, QStringLiteral("run.CMD")).encoding, Encoding::Ibm850);
        QCOMPARE(detectEncoding(oem, true, QStringLiteral("notes.txt")).encoding, Encoding::Windows1252); // only console scripts
        QCOMPARE(detectEncoding(oem, true).encoding, Encoding::Windows1252);
        const QByteArray ansi("@echo off\r\necho F\xFCr die Gr\xF6\xDF" "e\r\n");
        QCOMPARE(detectEncoding(ansi, true, QStringLiteral("run.bat")).encoding, Encoding::Windows1252);
        // The code page the script switches to wins.
        QCOMPARE(detectEncoding("chcp 858 >nul\r\necho \xD5\r\n", true, QStringLiteral("run.bat")).encoding, Encoding::Ibm858);
        QCOMPARE(detectEncoding("@chcp 1252\r\necho \x81\x84\r\n", true, QStringLiteral("run.bat")).encoding, Encoding::Windows1252);
        QCOMPARE(detectEncoding("chcp 65001\r\necho Gr\xC3\xBC\xC3\x9F" "e\r\n", true, QStringLiteral("run.bat")).encoding, Encoding::Utf8);
        QCOMPARE(detectEncoding("chcp 850\r\necho plain\r\n", true, QStringLiteral("run.bat")).encoding, Encoding::Ibm850);
        QCOMPARE(detectEncoding("echo Gr\xC3\xBC\xC3\x9F" "e\r\n", true, QStringLiteral("run.bat")).encoding, Encoding::Utf8);
        QCOMPARE(detectEncoding("\xC9\xCD\xBB\r\n", true, QStringLiteral("readme.nfo")).encoding, Encoding::Ibm437);
        // A loaded Batch file keeps its bytes and shows the umlauts.
        const QString path = test::writeFile(m_dir, QStringLiteral("oem%1.bat").arg(m_files++), oem);
        Document document;
        QVERIFY(document.load(path));
        QCOMPARE(document.encoding().encoding, Encoding::Ibm850);
        QCOMPARE(decodeToString(document.read(0, document.size()), Encoding::Ibm850), QStringLiteral("@echo off\r\necho Für die Größe\r\n"));
        document.insert(document.size(), document.encodeText(QStringLiteral("rem Ä")));
        QVERIFY(document.save());
        QCOMPARE(test::readFile(path), oem + QByteArray("rem \x8E"));
    }

    void encodingText()
    {
        int lost = 0;
        QCOMPARE(encodeText(QStringLiteral("Grüße €"), Encoding::Windows1252, &lost), QByteArray("Gr\xFC\xDF" "e \x80"));
        QCOMPARE(lost, 0);
        QCOMPARE(encodeText(QStringLiteral("a€😀"), Encoding::Iso8859_1, &lost), QByteArray("a??"));
        QCOMPARE(lost, 2);
    }

    void utf16RoundTrip()
    {
        const QString text = QStringLiteral("Zeile 1\r\nÄ😀");
        for (Encoding encoding : {Encoding::Utf16LE, Encoding::Utf16BE, Encoding::Utf32LE, Encoding::Utf32BE}) {
            const QByteArray encoded = convertFromUtf8(text.toUtf8(), encoding);
            QCOMPARE(convertToUtf8(encoded, encoding), std::optional<QByteArray>(text.toUtf8()));
        }
        QByteArray lossy;
        QVERIFY(!convertToUtf8(QByteArray("a\0\0\xD8" "b\0", 6), Encoding::Utf16LE, &lossy)); // unpaired surrogate
        QVERIFY(!lossy.isEmpty());
    }

    void keysAndNames()
    {
        for (const TextEncoding &encoding : supportedEncodings())
            QCOMPARE(encodingFromKey(encodingKey(encoding)), std::optional<TextEncoding>(encoding));
        QCOMPARE(encodingName({Encoding::Utf16LE, true}), QStringLiteral("UTF-16 LE BOM"));
    }

    // --- documents

    void utf8BomIsHiddenAndWrittenBack()
    {
        const QByteArray original("\xEF\xBB\xBF" "first\nsecond");
        const QString path = file(original);
        Document document;
        QVERIFY(document.load(path));
        QCOMPARE(document.encoding(), (TextEncoding{Encoding::Utf8, true}));
        QCOMPARE(contents(document), QByteArray("first\nsecond"));
        QCOMPARE(document.lineStart(1), 6);
        document.insert(0, ">");
        QVERIFY(document.save());
        QCOMPARE(test::readFile(path), QByteArray("\xEF\xBB\xBF>first\nsecond"));
    }

    void windows1252FileKeepsItsBytes()
    {
        const QString path = file("Gr\xFC\xDF" "e\n");
        Document document;
        QVERIFY(document.load(path));
        QCOMPARE(document.encoding().encoding, Encoding::Windows1252);
        document.insert(document.size(), document.encodeText(QStringLiteral("Ä€")));
        QVERIFY(document.save());
        QCOMPARE(test::readFile(path), QByteArray("Gr\xFC\xDF" "e\n\xC4\x80"));
    }

    void detectionCanBeTurnedOff()
    {
        Document document;
        Document::LoadOptions options;
        options.detectEncoding = false;
        QVERIFY(document.load(file("Gr\xFC\xDF" "e"), nullptr, options));
        QCOMPARE(document.encoding().encoding, Encoding::Utf8);
    }

    // EBCDIC: every byte maps to one character and back; NL (0x15) is the line end.
    void ebcdicRoundTripsEveryByte()
    {
        QByteArray all(256, '\0');
        for (int b = 0; b < 256; ++b)
            all[b] = char(b);
        for (const Encoding encoding : {Encoding::Ebcdic037, Encoding::Ebcdic273, Encoding::Ebcdic500, Encoding::Ebcdic1140}) {
            const auto utf8 = convertToUtf8(all, encoding);
            QVERIFY(utf8);
            QCOMPARE(convertFromUtf8(*utf8, encoding), all);
            QVERIFY(isEbcdic(encoding));
            QVERIFY(!isByteCompatible(encoding));
            QCOMPARE(encodingFromKey(encodingKey({encoding, false}))->encoding, encoding);
        }
        // Checked against Python's codecs.
        QCOMPARE(*convertToUtf8(QByteArray::fromHex("c885939396"), Encoding::Ebcdic037), QByteArray("Hello"));
        QCOMPARE(QString::fromUtf8(*convertToUtf8(QByteArray::fromHex("4a9786859340c799d0a185"), Encoding::Ebcdic273)),
                 QStringLiteral("Äpfel Grüße"));
        QCOMPARE(convertFromUtf8(QStringLiteral("€").toUtf8(), Encoding::Ebcdic1140), QByteArray("\x9F"));
        QCOMPARE(convertFromUtf8("[]", Encoding::Ebcdic500), QByteArray::fromHex("4a5a"));
        QCOMPARE(*convertToUtf8(QByteArray("\x15", 1), Encoding::Ebcdic037), QByteArray("\n"));
        QCOMPARE(convertFromUtf8(QStringLiteral("€").toUtf8(), Encoding::Ebcdic037), QByteArray("\x6F")); // '?'
        QCOMPARE(singleByteCodePoint(Encoding::Ebcdic037, 0xC1), char32_t('A'));
        QCOMPARE(encodingName({Encoding::Ebcdic273, false}), QStringLiteral("EBCDIC 273"));
    }

    void ebcdicFileIsEditedAndSavedBack()
    {
        // "ZEILE 1" NL "ZEILE 2" NL in EBCDIC 037.
        const QByteArray original = QByteArray::fromHex("e9c5c9d3c540f115e9c5c9d3c540f215");
        const QString path = file(original);
        Document document;
        Document::LoadOptions options;
        options.encoding = TextEncoding{Encoding::Ebcdic037, false};
        QVERIFY(document.load(path, nullptr, options));
        QCOMPARE(contents(document), QByteArray("ZEILE 1\nZEILE 2\n"));
        QCOMPARE(document.lineCount(), 3);
        document.insert(0, "NEU ");
        QVERIFY(document.save());
        QFile saved(path);
        QVERIFY(saved.open(QIODevice::ReadOnly));
        QCOMPARE(saved.readAll(), QByteArray::fromHex("d5c5e440") + original);
    }

    void utf16FileIsEditedAsUtf8AndSavedAsUtf16()
    {
        const QByteArray original = QByteArray("\xFF\xFE") + utf16le(QStringLiteral("eins\r\nzwei"));
        const QString path = file(original);
        Document document;
        QVERIFY(document.load(path));
        QCOMPARE(document.encoding(), (TextEncoding{Encoding::Utf16LE, true}));
        QCOMPARE(contents(document), QByteArray("eins\r\nzwei"));
        QCOMPARE(document.lineCount(), 2);
        QVERIFY(document.save());
        QCOMPARE(test::readFile(path), original); // byte-exact round trip
        document.insert(0, document.encodeText(QStringLiteral("ü")));
        QVERIFY(document.save());
        QCOMPARE(test::readFile(path), QByteArray("\xFF\xFE") + utf16le(QStringLiteral("üeins\r\nzwei")));
    }

    void invalidUtf16GivesAWarning()
    {
        Document document;
        QVERIFY(document.load(file(QByteArray("\xFF\xFE" "a\0\0\xD8" "b\0", 8))));
        QVERIFY(!document.loadWarning().isEmpty());
    }

    void reinterpretKeepsTheBytes()
    {
        const QString path = file("Gr\xC3\xBC\xC3\x9F" "e");
        Document document;
        QVERIFY(document.load(path));
        QVERIFY(document.reinterpret({Encoding::Windows1252, false}));
        QCOMPARE(contents(document), QByteArray("Gr\xC3\xBC\xC3\x9F" "e"));
        QVERIFY(!document.isModified()); // the file would not change
        QVERIFY(document.reinterpret({Encoding::Utf8, true}));
        QVERIFY(document.isModified()); // adding a BOM changes the file
        document.undo();
        QCOMPARE(document.encoding(), (TextEncoding{Encoding::Windows1252, false}));
    }

    void convertIsOneUndoStepIncludingTheEncoding()
    {
        const QString path = file("Gr\xFC\xDF" "e");
        Document document;
        QVERIFY(document.load(path));
        QSignalSpy encodingSpy(&document, &Document::encodingChanged);
        QVERIFY(document.convertTo({Encoding::Utf8, false}));
        QCOMPARE(contents(document), QByteArray("Gr\xC3\xBC\xC3\x9F" "e"));
        QCOMPARE(document.encoding().encoding, Encoding::Utf8);
        document.undo();
        QCOMPARE(contents(document), QByteArray("Gr\xFC\xDF" "e"));
        QCOMPARE(document.encoding().encoding, Encoding::Windows1252);
        document.redo();
        QCOMPARE(document.encoding().encoding, Encoding::Utf8);
        QVERIFY(encodingSpy.count() >= 3);

        QVERIFY(document.convertTo({Encoding::Utf16BE, true})); // UTF-8 inside: bytes stay the same
        QCOMPARE(contents(document), QByteArray("Gr\xC3\xBC\xC3\x9F" "e"));
        QVERIFY(document.save());
        QCOMPARE(test::readFile(path), QByteArray("\xFE\xFF") + convertFromUtf8("Gr\xC3\xBC\xC3\x9F" "e", Encoding::Utf16BE));
    }

    void unrepresentableCharactersAreCounted()
    {
        Document document;
        document.insert(0, QStringLiteral("a😀b€").toUtf8());
        QCOMPARE(document.unrepresentableIn({Encoding::Windows1252, false}), 1);
        QCOMPARE(document.unrepresentableIn({Encoding::Iso8859_1, false}), 2);
        int lost = 0;
        QVERIFY(document.convertTo({Encoding::Iso8859_1, false}, nullptr, &lost));
        QCOMPARE(lost, 2);
        QCOMPARE(contents(document), QByteArray("a?b?"));
    }

    void largeFileWithBomIsIndexedCorrectly()
    {
        QByteArray data("\xEF\xBB\xBF");
        for (int i = 0; data.size() <= Document::kSynchronousIndexLimit; ++i)
            data.append(QByteArray::number(i).rightJustified(9, '0')).append('\n'); // 10 bytes per line
        Document document;
        QSignalSpy finished(&document, &Document::indexingFinished);
        QVERIFY(document.load(file(data)));
        QVERIFY(finished.wait(30000));
        QCOMPARE(document.lineStart(1000), 10000);
        QCOMPARE(document.read(document.lineStart(1000), 9), QByteArray("000001000"));
    }

    // --- search

    void searchUsesTheDocumentEncoding()
    {
        Document document;
        QVERIFY(document.load(file("Gr\xFC\xDF" "e GR\xDC\xDF" "E")));
        const auto pattern = SearchPattern::compile({QStringLiteral("grüße")}, nullptr, document.textEncoding());
        QVERIFY(pattern);
        int count = 0;
        TextSearch::forEachMatch(document.snapshot(), *pattern, 0, document.size(), [&](const SearchMatch &) {
            ++count;
            return true;
        });
        QCOMPARE(count, 2); // case folding works on the decoded Windows-1252 text
        QString error;
        QVERIFY(!SearchPattern::compile({QStringLiteral("😀"), SearchQuery::Mode::Normal, true}, &error,
                                        Encoding::Windows1252));
        QVERIFY(!error.isEmpty());
    }

    void findInFilesHandlesEachFilesEncoding()
    {
        QTemporaryDir root;
        test::writeFile(root, "latin.txt", "Stra\xDF" "e");
        test::writeFile(root, "utf8.txt", "Stra\xC3\x9F" "e");
        test::writeFile(root, "utf16.txt", QByteArray("\xFF\xFE") + utf16le(QStringLiteral("x\nStraße")));
        SearchJob job;
        QList<SearchResult> results;
        connect(&job, &SearchJob::resultsFound, this, [&](const QList<SearchResult> &batch) { results += batch; });
        QSignalSpy finished(&job, &SearchJob::finished);
        job.searchFiles({root.path(), "*.txt", false, true, {}}, {QStringLiteral("Straße"), SearchQuery::Mode::Normal, true});
        QVERIFY(finished.wait(10000));
        QCOMPARE(results.size(), 3);
        for (const SearchResult &result : results)
            QCOMPARE(result.lineText, QStringLiteral("Straße"));
    }
};

QTEST_GUILESS_MAIN(TestEncoding)
#include "tst_encoding.moc"
