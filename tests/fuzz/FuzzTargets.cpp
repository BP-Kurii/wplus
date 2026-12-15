#include "FuzzTargets.h"

#include "core/BinaryTemplate.h"
#include "core/BinaryText.h"
#include "core/BytePatches.h"
#include "core/Encoding.h"
#include "core/ExecutableMap.h"
#include "core/FtpReply.h"
#include "core/Indentation.h"
#include "core/LineDecoder.h"
#include "core/ProgramSymbols.h"
#include "core/X86Disassembler.h"
#include "core/YamlReader.h"
#include "core/Yara.h"
#include "plugins/CsvPlugin.h"
#include "plugins/HttpHeadersPlugin.h"
#include "plugins/IniPlugin.h"
#include "plugins/JsonPlugin.h"
#include "plugins/LogPlugin.h"
#include "plugins/MarkdownPlugin.h"
#include "plugins/TomlPlugin.h"
#include "plugins/XmlPlugin.h"
#include "plugins/YamlPlugin.h"
#include "plugins/archives/ArchiveData.h"
#include "plugins/archives/ArchiveList.h"
#include "plugins/binary/BinaryFormats.h"
#include "plugins/languages/DescribedLanguage.h"
#include "plugins/languages/LanguagesPlugin.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>

#include <atomic>
#include <memory>
#include <vector>

namespace wplus::fuzz {

namespace {

// What an input may unpack to at most: enough to reach every decoder state, small enough
// that a bomb costs seconds, not minutes.
constexpr qint64 kMaxOutput = qint64(32) << 20;

const std::atomic_bool kNotCancelled{false};

struct Shared
{
    std::vector<std::unique_ptr<BinaryFormat>> binaryFormats; // JPEG, PE, then the JSON descriptions
    std::vector<std::unique_ptr<FormatPlugin>> textFormats;
    std::vector<std::unique_ptr<languages::DescribedLanguage>> languages;
};

Shared &shared()
{
    static Shared s;
    return s;
}

archives::Reader readerOf(const QByteArray &bytes)
{
    return [bytes](qint64 offset, qint64 length) -> QByteArray {
        if (offset < 0 || length <= 0 || offset >= bytes.size())
            return {};
        return bytes.mid(qsizetype(offset), qsizetype(std::min<qint64>(length, bytes.size() - offset)));
    };
}

void drain(archives::Decoder &decoder)
{
    std::vector<char> buffer(64 * 1024);
    qint64 total = 0;
    while (total < kMaxOutput) {
        const qint64 got = decoder.read(buffer.data(), qint64(buffer.size()));
        if (got <= 0)
            break;
        total += got;
    }
    (void)decoder.finished();
    (void)decoder.error();
}

// --- archives ------------------------------------------------------------------------------

void archive(const QByteArray &bytes)
{
    using namespace archives;
    const QByteArrayView head = QByteArrayView(bytes).first(std::min<qsizetype>(bytes.size(), kDetectionHead));
    const QByteArrayView tail = QByteArrayView(bytes).last(std::min<qsizetype>(bytes.size(), 65536 + 22));
    ArchiveKind kind = detectArchive(head, tail);
    if (kind == ArchiveKind::None && mayHoldArchives(head))
        kind = ArchiveKind::Program;
    if (kind == ArchiveKind::None)
        return;
    const Reader read = readerOf(bytes);
    const ArchiveListing listing = listArchive(kind, QStringLiteral("fuzz.bin"), bytes.size(), read, kNotCancelled);
    (void)kindName(listing.kind);
    std::vector<int> entries;
    for (int i = 0; i < int(listing.entries.size()); ++i) {
        (void)whyNotUnpacked(listing, i);
        if (!listing.entries[size_t(i)].directory)
            entries.push_back(i);
    }
    qint64 total = 0;
    std::atomic_bool stop{false};
    unpackEntries(
        listing, entries, read, bytes.size(),
        [&](int) -> Sink {
            return [&](const char *, qint64 length) {
                total += length;
                if (total > kMaxOutput)
                    stop = true;
                return !stop.load();
            };
        },
        [](int, const QString &) {}, stop);
}

// One coder over the input: byte 0 the method, byte 1 the length of the properties (up to
// 8, they follow), then 4 bytes of output size (top bit: unknown), then the packed bytes.
void decoder(const QByteArray &bytes)
{
    using namespace archives;
    using Method = PackedData::Method;
    if (bytes.size() < 6)
        return;
    const auto *p = reinterpret_cast<const uchar *>(bytes.constData());
    constexpr int kMethods = int(Method::LzhOld) + 1;
    const auto method = Method(p[0] % kMethods);
    if (method == Method::Gzip || method == Method::Xz || method == Method::OleStream)
        return; // they read through a Reader: the archive target covers them
    const int propertyLength = std::min<int>(p[1] % 9, int(bytes.size()) - 6);
    PackedData::Coder coder;
    coder.method = method;
    coder.properties = bytes.mid(2, propertyLength);
    const qsizetype at = 2 + propertyLength;
    const quint32 size = quint32(p[at]) << 24 | quint32(p[at + 1]) << 16 | quint32(p[at + 2]) << 8 | p[at + 3];
    coder.size = (size & 0x80000000u) ? -1 : qint64(size % (kMaxOutput + 1));
    const qint64 start = at + 4;
    ByteInput input(readerOf(bytes), start, bytes.size());
    QString error;
    const auto chain = chainDecoder({coder}, input, error);
    if (chain)
        drain(*chain);
}

// --- binary formats and programs -----------------------------------------------------------

void binary(const QByteArray &bytes)
{
    auto &formats = shared().binaryFormats;
    const auto read = readerOf(bytes);
    const QByteArrayView head = QByteArrayView(bytes).first(std::min<qsizetype>(bytes.size(), 64 * 1024));
    bool any = false;
    for (const auto &format : formats) {
        if (format->detect(QStringLiteral("fuzz.bin"), head) > 0) {
            any = true;
            (void)format->analyze(bytes.size(), read, kNotCancelled);
        }
    }
    if (!any && !bytes.isEmpty()) // a format whose signature the fuzzer has not found yet
        (void)formats[uchar(bytes[0]) % formats.size()]->analyze(bytes.size(), read, kNotCancelled);
}

X86::Mode modeOf(const ExecutableMap &map)
{
    if (map.machine == QLatin1String("x64"))
        return X86::Mode::Bits64;
    return X86::Mode::Bits32;
}

void executable(const QByteArray &bytes)
{
    const auto read = readerOf(bytes);
    const auto map = readExecutableMap(read, bytes.size());
    if (!map)
        return;
    (void)readProgramSymbols(read, bytes.size(), *map);
    if (map->entryPoint)
        (void)map->locate(*map->entryPoint);
    int swept = 0;
    for (const ExecutableRegion &region : map->regions) {
        (void)map->addressOf(region.fileOffset);
        if (!region.code || region.fileOffset < 0 || region.fileOffset >= bytes.size() || swept++ >= 4)
            continue;
        const qint64 end = std::min<qint64>(bytes.size(), region.fileOffset + std::min<qint64>(region.fileSize, 1 << 20));
        (void)X86::sweep(read, region.fileOffset, end, region.address, modeOf(*map));
    }
}

// Byte 0 the mode; every offset of the rest decoded with text.
void disassembler(const QByteArray &bytes)
{
    if (bytes.isEmpty())
        return;
    static constexpr X86::Mode kModes[] = {X86::Mode::Bits16, X86::Mode::Bits32, X86::Mode::Bits64};
    const X86::Mode mode = kModes[uchar(bytes[0]) % 3];
    const auto *code = reinterpret_cast<const uchar *>(bytes.constData()) + 1;
    const qint64 length = std::min<qint64>(bytes.size() - 1, 8192);
    for (qint64 i = 0; i < length; ++i)
        (void)X86::decode(code + i, length - i, 0x401000 + quint64(i), mode, true).text();
    (void)X86::sweep(readerOf(bytes), 1, bytes.size(), 0x401000, mode, {qint64(bytes.size() / 2)});
}

// --- text ----------------------------------------------------------------------------------

void encoding(const QByteArray &bytes)
{
    const TextEncoding detected = detectEncoding(bytes, true, QStringLiteral("fuzz.txt"));
    (void)encodingName(detected);
    std::vector<Encoding> encodings{detected.encoding, Encoding::Utf8};
    if (!bytes.isEmpty())
        encodings.push_back(supportedEncodings()[uchar(bytes[0]) % supportedEncodings().size()].encoding);
    for (const Encoding e : encodings) {
        QByteArray text = bytes;
        if (!isByteCompatible(e)) {
            const auto converted = convertToUtf8(bytes, e);
            if (!converted)
                continue;
            text = *converted;
            (void)convertFromUtf8(text, e);
        }
        const Encoding inMemory = internalEncoding(e);
        int lines = 0;
        for (const QByteArray &line : text.split('\n')) {
            std::vector<qint32> offsets;
            (void)decodeLine(line, inMemory);
            (void)decodeToString(line, inMemory, &offsets);
            if (++lines > 2000)
                break;
        }
    }
}

void runFormat(const FormatPlugin &format, const QByteArray &bytes)
{
    (void)format.detect(QStringLiteral("fuzz"), bytes);
    (void)format.analyze(bytes, kNotCancelled);
    const std::unique_ptr<SyntaxHighlighter> highlighter(format.createHighlighter());
    int lines = 0;
    for (const QByteArray &line : bytes.split('\n')) {
        std::vector<Token> tokens;
        if (highlighter)
            highlighter->highlightLine(line, tokens);
        std::vector<LineBreak> breaks;
        format.formatLine(line, tokens, breaks);
        std::vector<InlineObject> objects;
        format.inlineObjects(line, objects);
        (void)format.lineFormat(line);
        // Where the mouse rests: a few places per line, as w+ asks only on hover.
        for (qsizetype i = 0; i < line.size(); i += std::max<qsizetype>(7, line.size() / 32))
            (void)format.linkAt(line, i);
        if (++lines > 2000)
            break;
    }
}

void text(const QByteArray &bytes)
{
    for (const auto &format : shared().textFormats)
        runFormat(*format, bytes);
    QString error;
    (void)readYaml(bytes, &error);
    (void)EditorConfig::parse(bytes);
}

// Byte 0 picks the language when none claims the text; the rest is the source.
void languages(const QByteArray &bytes)
{
    auto &all = shared().languages;
    if (bytes.isEmpty() || all.empty())
        return;
    const QByteArray source = bytes.mid(1);
    languages::DescribedLanguage *best = all[uchar(bytes[0]) % all.size()].get();
    int bestScore = 0;
    for (const auto &language : all) {
        const int score = language->detect(QStringLiteral("fuzz"), source);
        if (score > bestScore) {
            bestScore = score;
            best = language.get();
        }
    }
    runFormat(*best, source);
}

// --- files the user loads ------------------------------------------------------------------

void yara(const QByteArray &bytes)
{
    const Yara::CompileResult compiled = Yara::compile(bytes);
    (void)Yara::scan(*compiled.rules, readerOf(bytes), bytes.size());
}

void binaryTemplate(const QByteArray &bytes)
{
    BinaryTemplate::ParseError error;
    const auto parsed = BinaryTemplate::parse(QString::fromUtf8(bytes), QStringLiteral("fuzz.bt"), {}, &error);
    (void)BinaryTemplate::readHeader(QString::fromUtf8(bytes));
    if (!parsed)
        return;
    TemplateRunOptions options;
    options.maxSteps = 2'000'000;
    options.maxNodes = 50'000;
    (void)parsed->run(bytes.size(), readerOf(bytes), kNotCancelled, options);
}

void userFiles(const QByteArray &bytes)
{
    const auto read = readerOf(bytes);
    const auto map = readExecutableMap(read, bytes.size());
    (void)readSymbolFile(bytes, map ? &*map : nullptr);
    QString error;
    (void)readIdaDif(bytes, &error);
    (void)readIps(bytes, &error);
    for (const auto kind : {BinaryText::Kind::IntelHex, BinaryText::Kind::SRecord, BinaryText::Kind::Base64})
        (void)BinaryText::decode(kind, bytes);
    (void)BinaryText::detect(bytes);
    (void)parseAddress(QString::fromUtf8(bytes.left(64)));
}

// What an FTP server sends (a link can lead to any server): replies fed in pieces of the sizes
// the first byte chooses, and each reply's numbers read.
void network(const QByteArray &bytes)
{
    if (bytes.isEmpty())
        return;
    const int step = 1 + (quint8(bytes[0]) % 64);
    Ftp::ReplyReader reader;
    for (qsizetype at = 1; at < bytes.size() && !reader.failed(); at += step) {
        reader.feed(bytes.mid(at, step));
        while (const auto reply = reader.next()) {
            (void)Ftp::passivePort(reply->code, reply->text);
            (void)Ftp::replySize(reply->text);
            (void)Ftp::mayWrite(reply->text);
            (void)Ftp::safeArgument(reply->text);
        }
    }
}

using Target = void (*)(const QByteArray &);
struct Entry
{
    const char *name;
    Target run;
};
constexpr Entry kTargets[] = {
    {"archive", archive},       {"decoder", decoder},     {"binary", binary},       {"executable", executable},
    {"disassembler", disassembler}, {"encoding", encoding}, {"text", text},          {"languages", languages},
    {"yara", yara},             {"template", binaryTemplate}, {"userfiles", userFiles},   {"network", network},
};

} // namespace

int writeDecoderSeeds(const QString &archiveFolder, const QString &outFolder)
{
    using namespace archives;
    using Method = PackedData::Method;
    QDir().mkpath(outFolder);
    int written = 0;
    QDirIterator it(archiveFolder, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        QFile file(it.next());
        if (file.size() > (qint64(16) << 20) || !file.open(QIODevice::ReadOnly))
            continue;
        const QByteArray bytes = file.readAll();
        const QByteArrayView head = QByteArrayView(bytes).first(std::min<qsizetype>(bytes.size(), kDetectionHead));
        const QByteArrayView tail = QByteArrayView(bytes).last(std::min<qsizetype>(bytes.size(), 65536 + 22));
        ArchiveKind kind = detectArchive(head, tail);
        if (kind == ArchiveKind::None && mayHoldArchives(head))
            kind = ArchiveKind::Program;
        if (kind == ArchiveKind::None)
            continue;
        const ArchiveListing listing = listArchive(kind, file.fileName(), bytes.size(), readerOf(bytes), kNotCancelled);
        for (const PackedData &data : listing.data) {
            if (data.coders.size() != 1 || data.inside >= 0 || data.zipHeader || data.offset < 0 || data.size <= 0
                || data.offset + data.size > bytes.size() || data.size > (1 << 20))
                continue;
            const PackedData::Coder &coder = data.coders.front();
            if (coder.method == Method::Gzip || coder.method == Method::Xz || coder.method == Method::OleStream
                || coder.properties.size() > 8)
                continue;
            QByteArray seed;
            seed += char(int(coder.method));
            seed += char(coder.properties.size());
            seed += coder.properties;
            const quint32 size = coder.size < 0 ? 0x80000000u : quint32(std::min<qint64>(coder.size, kMaxOutput));
            for (int shift = 24; shift >= 0; shift -= 8)
                seed += char((size >> shift) & 0xFF);
            seed += bytes.mid(qsizetype(data.offset), qsizetype(data.size));
            QFile out(QDir(outFolder).filePath(QStringLiteral("%1-%2").arg(QFileInfo(file.fileName()).fileName()).arg(written)));
            if (out.open(QIODevice::WriteOnly) && out.write(seed) == seed.size())
                ++written;
        }
    }
    return written;
}

qint64 maxInput(const QByteArray &target)
{
    // Text targets read line by line: long inputs only make each run slower (run_fuzz.py: -max_len).
    if (target == "text" || target == "languages" || target == "yara" || target == "template" || target == "network")
        return 65536;
    if (target == "userfiles" || target == "encoding")
        return 262144;
    return 1 << 20;
}

QStringList targetNames()
{
    QStringList names;
    for (const Entry &entry : kTargets)
        names << QString::fromLatin1(entry.name);
    return names;
}

void initialize()
{
    Shared &s = shared();
    if (!s.binaryFormats.empty())
        return;
    s.binaryFormats.push_back(std::make_unique<binary::JpegFormat>());
    s.binaryFormats.push_back(std::make_unique<binary::PeFormat>());
    for (auto &format : binary::BinaryFormatsPlugin::loadDescriptions({}, nullptr))
        s.binaryFormats.push_back(std::move(format));
    s.textFormats.push_back(std::make_unique<JsonFormat>());
    s.textFormats.push_back(std::make_unique<YamlFormat>());
    s.textFormats.push_back(std::make_unique<XmlFormat>(false));
    s.textFormats.push_back(std::make_unique<XmlFormat>(true));
    s.textFormats.push_back(std::make_unique<TomlFormat>());
    s.textFormats.push_back(std::make_unique<IniFormat>());
    s.textFormats.push_back(std::make_unique<MarkdownFormat>());
    s.textFormats.push_back(std::make_unique<CsvFormat>());
    s.textFormats.push_back(std::make_unique<LogFormat>());
    s.textFormats.push_back(std::make_unique<HttpHeadersFormat>());
    s.languages = languages::LanguagesPlugin::loadDescriptions({});
    for (const auto &language : s.languages)
        (void)language->load(); // read everything now, not inside the first input
}

bool run(const QByteArray &target, const uint8_t *data, size_t size)
{
    for (const Entry &entry : kTargets) {
        if (target == entry.name) {
            // A copy, not fromRawData: w+'s own byte arrays always end with a 0 after the data.
            entry.run(QByteArray(reinterpret_cast<const char *>(data), qsizetype(size)));
            return true;
        }
    }
    return false;
}

} // namespace wplus::fuzz
