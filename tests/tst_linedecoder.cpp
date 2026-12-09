#include "TestUtil.h"
#include "core/LineDecoder.h"

#include <QtTest>

using namespace wplus;
using Kind = DisplayUnit::Kind;

class TestLineDecoder : public QObject
{
    Q_OBJECT

    static qint64 totalBytes(const std::vector<DisplayUnit> &units)
    {
        qint64 total = 0;
        for (const DisplayUnit &unit : units)
            total += unit.byteLength;
        return total;
    }

private slots:
    void asciiText()
    {
        const auto units = decodeUtf8Line("ab c");
        QCOMPARE(units.size(), size_t(4));
        QCOMPARE(units[2].codePoint, char32_t(' '));
        QCOMPARE(units[3].byteOffset, 3);
    }

    void multiByteCharacters()
    {
        const auto units = decodeUtf8Line("\xC3\xA4\xE2\x82\xAC\xF0\x9F\x98\x80"); // ä € 😀
        QCOMPARE(units.size(), size_t(3));
        QCOMPARE(units[0].codePoint, char32_t(0xE4));
        QCOMPARE(units[1].codePoint, char32_t(0x20AC));
        QCOMPARE(units[2].codePoint, char32_t(0x1F600));
        QCOMPARE(units[2].byteOffset, 5);
        QCOMPARE(units[2].byteLength, quint8(4));
    }

    void tabsAndControlCharacters()
    {
        const auto units = decodeUtf8Line(QByteArray("\t\0\x1B\x7F\r", 5));
        QCOMPARE(units[0].kind, Kind::Tab);
        QCOMPARE(units[1].kind, Kind::Control);
        QCOMPARE(controlCharacterName(units[1].byte), QStringLiteral("NUL"));
        QCOMPARE(controlCharacterName(units[2].byte), QStringLiteral("ESC"));
        QCOMPARE(controlCharacterName(units[3].byte), QStringLiteral("DEL"));
        QCOMPARE(controlCharacterName(units[4].byte), QStringLiteral("CR"));
    }

    void invalidBytesBecomeSingleUnits_data()
    {
        QTest::addColumn<QByteArray>("bytes");
        QTest::newRow("latin1 umlaut") << QByteArray("a\xE4z");
        QTest::newRow("truncated sequence") << QByteArray("a\xE2\x82z");
        QTest::newRow("overlong encoding") << QByteArray("a\xC0\x80z");
        QTest::newRow("surrogate") << QByteArray("a\xED\xA0\x80z");
        QTest::newRow("stray continuation") << QByteArray("a\x80z");
    }

    void invalidBytesBecomeSingleUnits()
    {
        QFETCH(QByteArray, bytes);
        const auto units = decodeUtf8Line(bytes);
        QCOMPARE(totalBytes(units), bytes.size()); // no byte is lost
        QCOMPARE(units.front().codePoint, char32_t('a'));
        QCOMPARE(units.back().codePoint, char32_t('z'));
        for (size_t i = 1; i + 1 < units.size(); ++i) {
            QCOMPARE(units[i].kind, Kind::Invalid);
            QCOMPARE(units[i].byteLength, quint8(1));
        }
    }

    void invalidByteLabel()
    {
        QCOMPARE(wplus::invalidByteLabel(0xE4), QStringLiteral("xE4"));
        QCOMPARE(wplus::invalidByteLabel(0x0A), QStringLiteral("x0A"));
    }
};

QTEST_GUILESS_MAIN(TestLineDecoder)
#include "tst_linedecoder.moc"
