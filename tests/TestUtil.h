#pragma once

#include <QByteArray>
#include <QFile>
#include <QRandomGenerator>
#include <QString>
#include <QTemporaryDir>

#include <vector>

#ifdef _MSC_VER
#  include <crtdbg.h>
#  include <cstdlib>
#endif

namespace wplus::test {

// Time limits of speed tests are meant for optimized builds. The MSVC Debug build checks every
// container access and runs such tests up to ~20 times slower (XML validation: 229 ms Release,
// 5 s Debug, 2026-11-19); limits are multiplied by this factor there.
#if defined(_MSC_VER) && defined(_DEBUG)
inline constexpr int kSlowBuildFactor = 4;
#else
inline constexpr int kSlowBuildFactor = 1;
#endif

#ifdef _MSC_VER
// Debug builds on Windows show a modal "Debug Error!" dialog on abort() or a
// failed assertion, which blocks unattended test runs. Report to stderr instead.
inline const bool kNoCrashDialogs = [] {
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    for (int type : {_CRT_WARN, _CRT_ERROR, _CRT_ASSERT}) {
        _CrtSetReportMode(type, _CRTDBG_MODE_FILE | _CRTDBG_MODE_DEBUG);
        _CrtSetReportFile(type, _CRTDBG_FILE_STDERR);
    }
    return true;
}();
#endif

// The dictionaries that come with w+ lie next to the program, and so next to the tests.
// Tests see none of them unless they set WPLUS_DICTIONARY_DIR themselves.
inline const bool kNoBundledDictionaries = [] {
    qputenv("WPLUS_DICTIONARY_DIR", "none");
    qputenv("WPLUS_SCHEMA_DIR", "none"); // the same for the JSON Schemas
    qputenv("WPLUS_NO_NETWORK", "1");    // tests never download schemas or catalogs
    qputenv("WPLUS_ARCHIVE_TOOLS", "none"); // no installed unpacking programs
    return true;
}();

inline QString writeFile(const QTemporaryDir &dir, const QString &name, const QByteArray &content)
{
    const QString path = dir.filePath(name);
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(content) != content.size())
        qFatal("cannot write test file %s", qPrintable(path));
    return path;
}

inline QByteArray readFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        qFatal("cannot read test file %s", qPrintable(path));
    return file.readAll();
}

// Random bytes with a high share of newlines, CRs, NULs and non-ASCII bytes.
inline QByteArray randomBytes(QRandomGenerator &rng, qsizetype length)
{
    static const char alphabet[] = {'a', 'b', 'x', ' ', '\t', '\n', '\n', '\r', '\0', '\xE4', '\xC3', '\xBC'};
    QByteArray bytes(length, Qt::Uninitialized);
    for (qsizetype i = 0; i < length; ++i)
        bytes[i] = alphabet[rng.bounded(int(sizeof(alphabet)))];
    return bytes;
}

// Start offsets of all lines, computed the obvious way.
inline std::vector<qint64> naiveLineStarts(const QByteArray &text)
{
    std::vector<qint64> starts{0};
    for (qsizetype i = 0; i < text.size(); ++i) {
        if (text.at(i) == '\n')
            starts.push_back(i + 1);
    }
    return starts;
}

} // namespace wplus::test
