// YARA rules: our own subset.

#include "core/Yara.h"

#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

using namespace wplus;

namespace {

struct Outcome
{
    Yara::CompileResult compiled;
    Yara::ScanResult scanned;
    bool matched(const QString &rule) const
    {
        for (const Yara::RuleResult &r : scanned.rules)
            if (r.name == rule)
                return r.matched;
        return false;
    }
    QList<Yara::Match> matches(const QString &rule, const QString &id) const
    {
        for (const Yara::RuleResult &r : scanned.rules)
            if (r.name == rule)
                for (const Yara::StringResult &s : r.strings)
                    if (s.id == id)
                        return s.matches;
        return {};
    }
    QString problems() const
    {
        QStringList out;
        for (const Yara::Problem &p : compiled.problems)
            out << QStringLiteral("%1: %2").arg(p.line).arg(p.message);
        return out.join(QLatin1Char('\n'));
    }
};

Outcome run(const QByteArray &rules, const QByteArray &data)
{
    Outcome out;
    out.compiled = Yara::compile(rules);
    out.scanned = Yara::scan(*out.compiled.rules, [&data](qint64 at, qint64 length) { return data.mid(at, length); }, data.size());
    return out;
}

// A rule "r" with `strings` and `condition`, matched against `data`.
bool matches(const QByteArray &strings, const QByteArray &condition, const QByteArray &data, QString *problems = nullptr)
{
    QByteArray rule = "rule r {\n";
    if (!strings.isEmpty())
        rule += "strings:\n" + strings + "\n";
    rule += "condition:\n" + condition + "\n}\n";
    const Outcome out = run(rule, data);
    if (problems)
        *problems = out.problems();
    if (out.compiled.hasErrors())
        qWarning().noquote() << out.problems();
    return out.matched(QStringLiteral("r"));
}

QList<qint64> offsets(const QList<Yara::Match> &matches)
{
    QList<qint64> out;
    for (const Yara::Match &m : matches)
        out << m.offset;
    return out;
}

} // namespace

class TestYara : public QObject
{
    Q_OBJECT

private slots:
    void textStrings()
    {
        const QByteArray data = QByteArray("xx Hello hello HELLO yy ") + QByteArray("h\0e\0l\0l\0o\0", 10) + "helloworld";
        const Outcome out = run(R"(
rule plain { strings: $a = "hello" condition: $a }
rule nocaseRule { strings: $a = "hello" nocase condition: #a == 4 }
rule wideRule { strings: $a = "hello" wide condition: $a }
rule both { strings: $a = "hello" ascii wide condition: #a == 3 }
rule fullwordRule { strings: $a = "hello" fullword condition: #a == 1 }
)", data);
        QVERIFY2(!out.compiled.hasErrors(), qPrintable(out.problems()));
        QCOMPARE(out.compiled.ruleCount, 5);
        QVERIFY(out.matched(QStringLiteral("plain")));
        QCOMPARE(offsets(out.matches(QStringLiteral("plain"), QStringLiteral("$a"))), (QList<qint64>{9, 34}));
        QVERIFY(out.matched(QStringLiteral("nocaseRule")));
        QVERIFY(out.matched(QStringLiteral("wideRule")));
        QCOMPARE(offsets(out.matches(QStringLiteral("wideRule"), QStringLiteral("$a"))), (QList<qint64>{24}));
        QCOMPARE(out.matches(QStringLiteral("wideRule"), QStringLiteral("$a")).front().length, 10);
        QVERIFY(out.matched(QStringLiteral("both")));
        QVERIFY2(out.matched(QStringLiteral("fullwordRule")), "helloworld is not a whole word");
        // Escapes.
        QVERIFY(matches("$a = \"a\\\"b\\\\c\\x41\\t\"", "$a", QByteArray("--a\"b\\cA\t--")));
    }

    void xorAndBase64()
    {
        QByteArray secret = "This program";
        QByteArray x5 = secret;
        for (char &c : x5)
            c = char(c ^ 0x05);
        QVERIFY(matches(R"($a = "This program" xor)", "$a", "...." + x5 + "...."));
        QVERIFY(matches(R"($a = "This program" xor(5))", "$a", x5));
        QVERIFY(!matches(R"($a = "This program" xor(6-255))", "$a", x5));
        QVERIFY(matches(R"($a = "This program" xor(1-10))", "@a[1] == 2", "ab" + x5));
        // base64 at every alignment, standard and own alphabet.
        for (const QByteArray &prefix : {QByteArray(), QByteArray("a"), QByteArray("ab")}) {
            const QByteArray encoded = (prefix + "This program cannot").toBase64();
            QVERIFY2(matches(R"($a = "This program" base64)", "$a", "<<" + encoded + ">>"), prefix.constData());
            QByteArray wide;
            for (char c : encoded)
                wide += QByteArray(1, c) + QByteArray(1, '\0');
            QVERIFY(matches(R"($a = "This program" base64wide)", "$a", wide));
        }
        QVERIFY(!matches(R"($a = "This program" base64)", "$a", "This program"));
        QString problems;
        QVERIFY(!matches(R"($a = "abc" xor nocase)", "$a", "abc", &problems));
        QVERIFY(problems.contains(QStringLiteral("nocase and xor")));
    }

    void hexStrings()
    {
        const QByteArray data = QByteArray::fromHex("00 4D 5A 90 00 03 00 E8 11 22 33 44 C3 FF 4A 01 02 03 4B");
        QVERIFY(matches("$a = { 4D 5A 90 }", "$a at 1", data));
        QVERIFY(matches("$a = { 4D 5A ?? 00 }", "$a", data));
        QVERIFY(matches("$a = { 4D ?A }", "$a", data));
        QVERIFY(matches("$a = { 4? 5A }", "$a", data));
        QVERIFY(matches("$a = { E8 [4] C3 }", "$a", data));
        QVERIFY(matches("$a = { E8 [2-6] C3 }", "!a == 6", data));
        QVERIFY(matches("$a = { E8 [-] C3 }", "$a", data));
        QVERIFY(!matches("$a = { E8 [1-3] C3 }", "$a", data));
        QVERIFY(matches("$a = { 4A ( 01 02 | 05 06 ) 03 }", "$a", data));
        QVERIFY(matches("$a = { 4A ( 05 | 01 ( 07 | 02 ) ) 03 4B }", "$a", data));
        QVERIFY(!matches("$a = { 4A ( 05 06 | 07 ) 03 }", "$a", data));
        QVERIFY(matches("$a = { 4D ~5B }", "$a", data));
        QVERIFY(!matches("$a = { 4D ~5A }", "$a", data));
        QVERIFY(matches("$a = { 4D 5A // comment\n 90 /* more */ 00 }", "$a", data));
        QString problems;
        QVERIFY(!matches("$a = { [2] 4D }", "$a", data, &problems));
        QVERIFY(problems.contains(QStringLiteral("jump")));
        QVERIFY(!matches("$a = { 4D 5 }", "$a", data, &problems));
        QVERIFY(!matches("$a = { 4D 5A", "$a", data, &problems));
    }

    void regularExpressions()
    {
        const QByteArray data = "GET /index.php?id=1 HTTP/1.1\r\nHost: Example.COM\r\n" + QByteArray("m\0d\0z\0", 6);
        QVERIFY(matches(R"($a = /GET \/\w+\.php/)", "$a at 0", data));
        QVERIFY(matches(R"($a = /host: example\.com/i)", "$a", data));
        QVERIFY(matches(R"($a = /host: example\.com/ nocase)", "$a", data));
        QVERIFY(!matches(R"($a = /host: example\.com/)", "$a", data));
        QVERIFY(matches(R"($a = /m.z/ wide)", "@a[1] == 49 and !a[1] == 6", data));
        QVERIFY(matches(R"($a = /HTTP.1\.[01]/ fullword)", "$a", data));
        QVERIFY(matches(R"($a = /[0-9]/)", "#a == 3", data)); // 1, 1, 1 of "id=1 HTTP/1.1"
        QString problems;
        QVERIFY(!matches(R"($a = /(unclosed/)", "$a", data, &problems));
        QVERIFY(problems.contains(QStringLiteral("regular expression")));
    }

    void conditions()
    {
        const QByteArray data = QByteArray::fromHex("4D5A900001000000") + "abc abc abc" + QByteArray(100, 'x');
        const QByteArray strings = R"($a = "abc"
$b = "zzz"
$c = { 4D 5A })";
        QVERIFY(matches(strings, "uint16(0) == 0x5A4D", data));
        QVERIFY(matches(strings, "uint16be(0) == 0x4D5A and uint8(2) == 0x90", data));
        QVERIFY(matches(strings, "uint32(2) == 0x10090 and int8(2) == -112", data));
        QVERIFY(matches(strings, "filesize == 119 and filesize < 1KB", data));
        QVERIFY(matches(strings, "#a == 3 and @a[2] == 12 and !a[1] == 3 and @a == 8", data));
        QVERIFY(matches(strings, "$a in (0..10) and not $a in (0..7) and $c at 0", data));
        QVERIFY(matches(strings, "#a in (9..100) == 2", data));
        QVERIFY(matches(strings, "any of them and 2 of them and not all of them", data));
        QVERIFY(matches(strings, "none of ($b) and any of ($a, $c) and 66% of them", data));
        QVERIFY(!matches(strings, "67% of them", data));
        QVERIFY(matches(strings, "any of ($a*) at 8", data));
        QVERIFY(matches(strings, "for all i in (1..#a) : (@a[i] >= 8)", data));
        QVERIFY(matches(strings, "for any i in (1, 2, 3) : (i * 4 == @a[2])", data));
        QVERIFY(matches(strings, "for 2 of ($a, $c) : ($ in (0..8))", data));
        QVERIFY(matches(strings, "for all of ($a, $c) : (# >= 1 and @ < 20)", data));
        QVERIFY(matches(strings, "(1 + 2 * 3 == 7) and (10 \\ 3 == 3) and (10 % 3 == 1) and (1 << 4 == 16) and (0xF0 >> 4 == 15)", data));
        QVERIFY(matches(strings, "(6 & 3 == 2) and (6 | 1 == 7) and (6 ^ 2 == 4) and (~0 == -1) and (-5 < 0)", data));
        QVERIFY(matches(strings, "1.5 * 2 == 3 and 0o17 == 15 and 2MB == 2097152", data));
        QVERIFY(matches(strings, "\"abcdef\" contains \"cde\" and \"ABC\" iequals \"abc\" and \"abc\" startswith \"ab\"", data));
        QVERIFY(matches(strings, "\"abc\" matches /^a.c$/ and \"Hello\" iendswith \"LLO\"", data));
        // Undefined values: beyond the file, a missing match.
        QVERIFY(!matches(strings, "uint32(1000) == 0", data));
        QVERIFY(matches(strings, "not defined uint32(1000) and defined uint32(0)", data));
        QVERIFY(!matches(strings, "@b[1] == 0 or @a[9] > 0", data));
        QVERIFY(!matches(strings, "1 \\ 0 == 0", data));
        QVERIFY(matches(strings, "true and not false", data));
    }

    void rulesAndModifiers()
    {
        const Outcome out = run(R"(
import "math"
private rule isMz { condition: uint16(0) == 0x5A4D }
rule usesPrivate : tag1 tag2 {
    meta:
        author = "w+"
        score = -5
        enabled = true
    strings:
        $hidden = "abc" private
        $shown = "def"
    condition:
        isMz and $hidden and $shown
}
rule anyRule { condition: any of (isMz, usesPrivate) }
rule prefixRules { condition: all of (uses*) }
)", "MZabcdef");
        QVERIFY2(!out.compiled.hasErrors(), qPrintable(out.problems()));
        QCOMPARE(out.scanned.rules.size(), 3); // the private rule is not reported
        const Yara::RuleResult &r = out.scanned.rules.front();
        QCOMPARE(r.name, QStringLiteral("usesPrivate"));
        QVERIFY(r.matched);
        QCOMPARE(r.tags, (QStringList{QStringLiteral("tag1"), QStringLiteral("tag2")}));
        QCOMPARE(r.meta.size(), 3);
        QCOMPARE(r.meta[1].second, QStringLiteral("-5"));
        QCOMPARE(r.strings.size(), 1); // not the private string
        QCOMPARE(r.strings.front().id, QStringLiteral("$shown"));
        QVERIFY(out.matched(QStringLiteral("anyRule")));
        QVERIFY(out.matched(QStringLiteral("prefixRules")));

        // A global rule that fails makes every rule fail.
        const Outcome global = run(R"(
global rule small { condition: filesize < 4 }
rule always { condition: true }
)", "12345");
        QVERIFY(!global.matched(QStringLiteral("always")));
        QVERIFY(run("global rule small { condition: filesize < 10 }\nrule always { condition: true }", "12345").matched(QStringLiteral("always")));
    }

    void modules()
    {
        QFile file(QStringLiteral(WPLUS_TEST_ASSETS_DIR "/binary-formats/Library.dll"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray dll = file.readAll();
        const Outcome out = run(R"(
import "pe"
import "math"
import "hash"
rule pe32 {
    condition:
        pe.is_pe and pe.machine == pe.MACHINE_I386 and pe.number_of_sections == 1
        and pe.sections[0].name == ".text" and pe.sections[0].raw_data_offset == 0x200
        and pe.is_dll() and pe.is_32bit() and not pe.is_64bit()
        and pe.characteristics & pe.DLL and pe.entry_point == 0 and entrypoint == 0
        and for any i in (0..pe.number_of_sections - 1) : (pe.sections[i].name == ".text")
}
rule hashes {
    condition:
        hash.md5(0, filesize) == "86400e9d65d9f19772170605572b6271"
        and hash.md5("abc") == "900150983cd24fb0d6963f7d28e17f72"
        and hash.sha1("abc") == "a9993e364706816aba3e25717850c26c9cd0d89d"
        and hash.crc32("123456789") == 0xCBF43926 and hash.checksum32("ab") == 195
}
rule maths {
    condition:
        math.entropy("aaaa") == 0 and math.entropy("ab") == 1 and math.mean("\x01\x03") == 2
        and math.count(0x4D, 0, 2) == 1 and math.percentage(0x4D, 0, 2) == 0.5
        and math.max(3, 7) == 7 and math.min(3, 7) == 3 and math.abs(-4) == 4
        and math.in_range(0.5, 0, 1) and math.to_number(true) == 1
        and math.entropy(0, filesize) > 0
}
)", dll);
        QVERIFY2(!out.compiled.hasErrors(), qPrintable(out.problems()));
        QVERIFY(out.matched(QStringLiteral("pe32")));
        QVERIFY(out.matched(QStringLiteral("hashes")));
        QVERIFY(out.matched(QStringLiteral("maths")));
        // Not a PE file: pe.is_pe is false, the fields are undefined.
        const Outcome text = run("import \"pe\"\nrule r { condition: not pe.is_pe and not defined pe.machine }", "hello");
        QVERIFY(text.matched(QStringLiteral("r")));
        // Unsupported parts make only that rule fail to compile.
        const Outcome unsupported = run(R"(
import "pe"
import "cuckoo"
rule a { condition: pe.imphash() == "x" }
rule b { condition: cuckoo.network.http_request(/x/) }
rule c { condition: true }
)", "x");
        QCOMPARE(unsupported.compiled.ruleCount, 3);
        QVERIFY(unsupported.matched(QStringLiteral("c")));
        QCOMPARE(unsupported.scanned.rules.size(), 1);
        QVERIFY(unsupported.problems().contains(QStringLiteral("pe.imphash() is not supported")));
        QVERIFY(unsupported.problems().contains(QStringLiteral("\"cuckoo\" is not supported")));
    }

    // Found by fuzzing: "((((" and long chains ran the parser or the evaluation out of stack;
    // "9999999999999999MB" overflowed.
    void hostileRules()
    {
        const QByteArray deep = "rule a { condition: " + QByteArray(5000, '(') + "1" + QByteArray(5000, ')') + " }";
        Yara::CompileResult result = Yara::compile(deep);
        QCOMPARE(result.runnable, 0);
        QVERIFY(result.problems.first().message.contains(QStringLiteral("nested too deeply")));

        QByteArray chain = "rule b { condition: 1";
        for (int i = 0; i < 20000; ++i)
            chain += " + 1";
        result = Yara::compile(chain + " > 0 }");
        QCOMPARE(result.runnable, 0);
        QVERIFY(result.problems.first().message.contains(QStringLiteral("nested too deeply")));

        result = Yara::compile("rule c { condition: not not not -~-~1 and (filesize < 99999999999999999MB) }");
        QCOMPARE(result.runnable, 0);
        QVERIFY(result.problems.first().message.contains(QStringLiteral("Invalid number")));

        QByteArray fine = "rule d { condition: 1";
        for (int i = 0; i < 400; ++i) // long "or" chains of real rules stay fine
            fine += " + 1";
        result = Yara::compile(fine + " > 0 }");
        QCOMPARE(result.runnable, 1);
    }

    void problemsWithLines()
    {
        const QByteArray source = R"(rule ok { condition: true }
rule broken {
    strings:
        $a = "x"
    condition:
        $b
}
rule unused {
    strings:
        $a = "x"
        $b = "y"
    condition:
        $a
}
rule ok { condition: true }
rule afterwards { condition: ok and broken }
rule bad syntax here
rule last { condition: filesize > 0 }
)";
        const Yara::CompileResult result = Yara::compile(source);
        QCOMPARE(result.ruleCount, 7);
        QStringList seen;
        for (const Yara::Problem &p : result.problems)
            seen << QStringLiteral("%1%2: %3").arg(p.warning ? QStringLiteral("w") : QStringLiteral("e")).arg(p.line).arg(p.message);
        const QString all = seen.join(QLatin1Char('\n'));
        QVERIFY2(all.contains(QStringLiteral("e6: The string $b is not defined.")), qPrintable(all));
        QVERIFY2(all.contains(QStringLiteral("w11: The string $b is not used in the condition.")), qPrintable(all));
        QVERIFY2(all.contains(QStringLiteral("e15: The rule \"ok\" exists already.")), qPrintable(all));
        QVERIFY2(all.contains(QStringLiteral("e16: The rule \"broken\" has errors.")), qPrintable(all));
        QVERIFY2(all.contains(QStringLiteral("e17:")), qPrintable(all));
        // The rules without errors still run.
        const auto read = [](qint64, qint64) { return QByteArray("x"); };
        const Yara::ScanResult scanned = Yara::scan(*result.rules, read, 1);
        QStringList names;
        for (const Yara::RuleResult &r : scanned.rules)
            names << r.name;
        QCOMPARE(names, (QStringList{QStringLiteral("ok"), QStringLiteral("unused"), QStringLiteral("last")}));
        // Offsets point at the problem in the text.
        for (const Yara::Problem &p : result.problems) {
            if (p.line == 6)
                QCOMPARE(source.mid(p.offset, p.length), QByteArray("$b"));
            if (p.line == 15)
                QCOMPARE(source.mid(p.offset, p.length), QByteArray("ok"));
        }
        // Unclosed things.
        QVERIFY(Yara::compile("rule a { condition: true").hasErrors());
        QVERIFY(Yara::compile("rule a { strings: $a = \"abc condition: $a }").hasErrors());
        QVERIFY(Yara::compile("/* open").hasErrors());
        QVERIFY(Yara::compile("rule a { }").hasErrors());
    }

    void includes()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QFile common(dir.filePath(QStringLiteral("common.yar")));
        QVERIFY(common.open(QIODevice::WriteOnly));
        common.write("rule fromInclude { strings: $a = \"abc\" condition: $a }\nrule wrong { condition: $x }\n");
        common.close();
        const Yara::CompileResult result = Yara::compile("include \"common.yar\"\ninclude \"missing.yar\"\nrule mine { condition: fromInclude }",
                                                         Yara::includeFromDirectory(dir.path()));
        QCOMPARE(result.ruleCount, 3);
        QCOMPARE(result.problems.size(), 2);
        QCOMPARE(result.problems[0].line, 1);
        QVERIFY(result.problems[0].message.startsWith(QStringLiteral("common.yar, line 2: ")));
        QCOMPARE(result.problems[1].line, 2);
        const auto read = [](qint64 at, qint64 length) { return QByteArray("--abc--").mid(at, length); };
        const Yara::ScanResult scanned = Yara::scan(*result.rules, read, 7);
        QCOMPARE(scanned.rules.size(), 2);
        QVERIFY(scanned.rules[1].matched);
        QVERIFY(Yara::compile("include \"x.yar\"\nrule a { condition: true }").hasErrors()); // no reader
    }

    // The sample of the language tests: valid, without warnings, runs over a real DLL.
    void sampleRules()
    {
        QFile rules(QStringLiteral(WPLUS_TEST_ASSETS_DIR "/languages/sample.yar"));
        QVERIFY(rules.open(QIODevice::ReadOnly));
        QFile file(QStringLiteral(WPLUS_TEST_ASSETS_DIR "/binary-formats/Library.dll"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const Outcome out = run(rules.readAll(), file.readAll());
        QVERIFY2(out.compiled.problems.isEmpty(), qPrintable(out.problems()));
        QCOMPARE(out.compiled.ruleCount, 5);
        QCOMPARE(out.scanned.rules.size(), 4); // IsPe is private
        QVERIFY(out.matched(QStringLiteral("Not_Empty")));
        QVERIFY(!out.matched(QStringLiteral("Packed_Upx")));
        QVERIFY(!out.matched(QStringLiteral("Sections_And_Entropy"))); // i386, not AMD64
    }

    void largeDataInChunks()
    {
        // Matches across the 8 MB pieces, the limit of matches and cancelling.
        const qint64 size = 20 * 1024 * 1024;
        QByteArray data(size, '\0');
        const QByteArray needle = "NEEDLE-STRING";
        const qint64 at[] = {0, 8 * 1024 * 1024 - 5, 16 * 1024 * 1024 - 1, size - needle.size()};
        for (qint64 a : at)
            data.replace(a, needle.size(), needle);
        const Outcome out = run(R"(
rule n { strings: $a = "NEEDLE-STRING" $h = { 4E 45 [0-4] 44 4C 45 } condition: #a == 4 and #h == 4 }
rule many { strings: $z = { 00 00 } condition: #z > 0 }
)", data);
        QVERIFY(out.matched(QStringLiteral("n")));
        QCOMPARE(offsets(out.matches(QStringLiteral("n"), QStringLiteral("$a"))), (QList<qint64>{at[0], at[1], at[2], at[3]}));
        QCOMPARE(out.matches(QStringLiteral("many"), QStringLiteral("$z")).size(), Yara::kMaxMatches);
        QCOMPARE(out.scanned.problems.size(), 1);
        std::atomic_bool cancelled = true;
        const Yara::ScanResult stopped = Yara::scan(*out.compiled.rules, [&data](qint64 a, qint64 l) { return data.mid(a, l); }, size, &cancelled);
        QVERIFY(stopped.cancelled);
    }
};

QTEST_GUILESS_MAIN(TestYara)
#include "tst_yara.moc"
