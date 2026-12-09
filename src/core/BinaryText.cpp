#include "BinaryText.h"

#include <QCoreApplication>

#include <algorithm>
#include <vector>

namespace wplus::BinaryText {

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("wplus::BinaryText", text);
}

int hexDigit(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    return -1;
}

// Hex pairs into bytes; false on an odd length or a non-hex character.
bool fromHex(QByteArrayView text, QByteArray &out)
{
    if (text.size() % 2)
        return false;
    out.resize(text.size() / 2);
    for (qsizetype i = 0; i < out.size(); ++i) {
        const int high = hexDigit(text[2 * i]);
        const int low = hexDigit(text[2 * i + 1]);
        if (high < 0 || low < 0)
            return false;
        out[i] = char(high << 4 | low);
    }
    return true;
}

bool isHexText(QByteArrayView text)
{
    return !text.isEmpty() && std::all_of(text.begin(), text.end(), [](char c) { return hexDigit(c) >= 0; });
}

// The lines of `text` without their line ends and surrounding white space; empty ones too
// (their numbers count).
std::vector<QByteArrayView> lines(QByteArrayView text)
{
    std::vector<QByteArrayView> out;
    qsizetype start = 0;
    while (start <= text.size()) {
        qsizetype end = text.indexOf('\n', start);
        if (end < 0)
            end = text.size();
        out.push_back(text.sliced(start, end - start).trimmed());
        start = end + 1;
    }
    return out;
}

struct Piece
{
    quint64 address;
    QByteArray data;
};

// Pieces at their addresses into one array from the lowest address on.
bool assemble(std::vector<Piece> &pieces, char fill, Decoded &result)
{
    if (pieces.empty())
        return true;
    quint64 low = pieces.front().address;
    quint64 high = 0;
    for (const Piece &piece : pieces) {
        low = std::min(low, piece.address);
        high = std::max(high, piece.address + quint64(piece.data.size()));
    }
    if (high - low > quint64(kMaxSpan)) {
        result.error = tr("The addresses span more than %1 MB.").arg(kMaxSpan >> 20);
        return false;
    }
    result.address = low;
    result.bytes = QByteArray(qsizetype(high - low), fill);
    std::vector<bool> written(size_t(high - low), false);
    qint64 covered = 0;
    for (const Piece &piece : pieces) { // a later record wins where they overlap
        const qsizetype offset = qsizetype(piece.address - low);
        std::copy(piece.data.begin(), piece.data.end(), result.bytes.begin() + offset);
        for (qsizetype i = 0; i < piece.data.size(); ++i) {
            if (!written[size_t(offset + i)]) {
                written[size_t(offset + i)] = true;
                ++covered;
            }
        }
    }
    result.gapBytes = qint64(high - low) - covered;
    return true;
}

Decoded decodeIntelHex(QByteArrayView text, char fill)
{
    Decoded result;
    std::vector<Piece> pieces;
    quint64 base = 0;
    bool ended = false;
    const std::vector<QByteArrayView> all = lines(text);
    for (size_t n = 0; n < all.size() && !ended; ++n) {
        const QByteArrayView line = all[n];
        if (line.isEmpty())
            continue;
        const auto fail = [&](const QString &message) {
            result.error = message;
            result.errorLine = int(n + 1);
            return result;
        };
        QByteArray record;
        if (line.front() != ':' || !fromHex(line.sliced(1), record) || record.size() < 5)
            return fail(tr("Not an Intel HEX record."));
        const auto byte = [&record](qsizetype i) { return quint8(record[i]); };
        const int count = byte(0);
        if (record.size() != count + 5)
            return fail(tr("The record's length does not match its byte count."));
        quint8 sum = 0;
        for (const char c : record)
            sum += quint8(c);
        if (sum != 0)
            return fail(tr("Wrong checksum."));
        const quint16 offset = quint16(byte(1) << 8 | byte(2));
        const QByteArray data = record.sliced(4, count);
        const auto value = [&data] {
            quint64 v = 0;
            for (const char c : data)
                v = v << 8 | quint8(c);
            return v;
        };
        switch (byte(3)) {
        case 0x00:
            pieces.push_back({base + offset, data});
            ++result.records;
            break;
        case 0x01:
            ended = true;
            break;
        case 0x02: // extended segment address
            if (count != 2)
                return fail(tr("A segment address has two bytes."));
            base = value() << 4;
            break;
        case 0x03: // start segment address CS:IP
            if (count != 4)
                return fail(tr("A start address has four bytes."));
            result.start = (value() >> 16 << 4) + (value() & 0xFFFF);
            break;
        case 0x04: // extended linear address
            if (count != 2)
                return fail(tr("A linear address has two bytes."));
            base = value() << 16;
            break;
        case 0x05: // start linear address
            if (count != 4)
                return fail(tr("A start address has four bytes."));
            result.start = value();
            break;
        default:
            return fail(tr("Unknown record type %1.").arg(byte(3), 2, 16, QLatin1Char('0')));
        }
    }
    assemble(pieces, fill, result);
    return result;
}

Decoded decodeSRecord(QByteArrayView text, char fill)
{
    Decoded result;
    std::vector<Piece> pieces;
    const std::vector<QByteArrayView> all = lines(text);
    for (size_t n = 0; n < all.size(); ++n) {
        const QByteArrayView line = all[n];
        if (line.isEmpty())
            continue;
        const auto fail = [&](const QString &message) {
            result.error = message;
            result.errorLine = int(n + 1);
            return result;
        };
        QByteArray record;
        if (line.size() < 4 || (line[0] != 'S' && line[0] != 's') || line[1] < '0' || line[1] > '9' || !fromHex(line.sliced(2), record))
            return fail(tr("Not an S-Record."));
        const int type = line[1] - '0';
        const int count = quint8(record[0]);
        if (record.size() != count + 1)
            return fail(tr("The record's length does not match its byte count."));
        quint8 sum = 0;
        for (const char c : record)
            sum += quint8(c);
        if (sum != 0xFF)
            return fail(tr("Wrong checksum."));
        static constexpr int kAddressBytes[10] = {2, 2, 3, 4, 0, 2, 3, 4, 3, 2};
        const int addressBytes = kAddressBytes[type];
        if (type == 4 || count < addressBytes + 1)
            return fail(tr("Unknown record type S%1.").arg(type));
        quint64 address = 0;
        for (int i = 0; i < addressBytes; ++i)
            address = address << 8 | quint8(record[1 + i]);
        const QByteArray data = record.sliced(1 + addressBytes, count - addressBytes - 1);
        switch (type) {
        case 0:
            result.header = data;
            break;
        case 1:
        case 2:
        case 3:
            pieces.push_back({address, data});
            ++result.records;
            break;
        case 5:
        case 6: // record count: checked loosely, some tools count differently
            break;
        default: // 7, 8, 9: start address, the end
            result.start = address;
            n = all.size();
            break;
        }
    }
    assemble(pieces, fill, result);
    return result;
}

// Base64 (also Base64url and PEM files: "-----BEGIN ...-----" lines are skipped).
Decoded decodeBase64(QByteArrayView text)
{
    Decoded result;
    QByteArray compact;
    compact.reserve(text.size());
    for (const QByteArrayView line : lines(text)) {
        if (line.startsWith("-----"))
            continue;
        for (const char c : line) {
            if (c != ' ' && c != '\t' && c != '\r')
                compact.append(c);
        }
    }
    for (const auto options : {QByteArray::Base64Encoding, QByteArray::Base64UrlEncoding}) {
        auto decoded = QByteArray::fromBase64Encoding(compact, options | QByteArray::AbortOnBase64DecodingErrors);
        if (decoded) {
            result.bytes = std::move(*decoded);
            return result;
        }
    }
    result.error = tr("Not valid Base64.");
    return result;
}

QByteArray hexByte(quint8 value)
{
    static const char digits[] = "0123456789ABCDEF";
    const char pair[2] = {digits[value >> 4], digits[value & 15]};
    return QByteArray(pair, 2);
}

// One record: the bytes as hex, then the checksum.
QByteArray intelRecord(quint8 type, quint16 offset, QByteArrayView data)
{
    QByteArray line(":");
    quint8 sum = quint8(data.size()) + quint8(offset >> 8) + quint8(offset) + type;
    line += hexByte(quint8(data.size())) + hexByte(quint8(offset >> 8)) + hexByte(quint8(offset)) + hexByte(type);
    for (const char c : data) {
        line += hexByte(quint8(c));
        sum += quint8(c);
    }
    line += hexByte(quint8(-sum)) + '\n';
    return line;
}

QByteArray sRecord(int type, quint64 address, int addressBytes, QByteArrayView data)
{
    const int count = addressBytes + int(data.size()) + 1;
    QByteArray line = "S" + QByteArray::number(type) + hexByte(quint8(count));
    quint8 sum = quint8(count);
    for (int i = addressBytes - 1; i >= 0; --i) {
        const quint8 b = quint8(address >> (8 * i));
        line += hexByte(b);
        sum += b;
    }
    for (const char c : data) {
        line += hexByte(quint8(c));
        sum += quint8(c);
    }
    line += hexByte(quint8(~sum)) + '\n';
    return line;
}

QByteArray bigEndian(quint64 value, int bytes)
{
    QByteArray out(bytes, '\0');
    for (int i = 0; i < bytes; ++i)
        out[i] = char(value >> (8 * (bytes - 1 - i)));
    return out;
}

} // namespace

std::optional<Kind> detect(QByteArrayView text)
{
    const QByteArrayView head = text.first(std::min<qsizetype>(text.size(), 4096));
    for (const QByteArrayView line : lines(head)) {
        if (line.isEmpty())
            continue;
        if (line.front() == ':' && line.size() >= 11 && isHexText(line.sliced(1)))
            return Kind::IntelHex;
        if (line.size() >= 10 && (line[0] == 'S' || line[0] == 's') && line[1] >= '0' && line[1] <= '9' && isHexText(line.sliced(2)))
            return Kind::SRecord;
        if (line.startsWith("-----BEGIN "))
            return Kind::Base64;
        const bool base64 = std::all_of(line.begin(), line.end(), [](char c) {
            return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '+' || c == '/' || c == '='
                || c == '-' || c == '_';
        });
        return base64 && line.size() >= 4 ? std::optional(Kind::Base64) : std::nullopt;
    }
    return std::nullopt;
}

QString name(Kind kind)
{
    switch (kind) {
    case Kind::IntelHex:
        return QStringLiteral("Intel HEX");
    case Kind::SRecord:
        return QStringLiteral("Motorola S-Record");
    case Kind::Base64:
        return QStringLiteral("Base64");
    }
    return {};
}

Decoded decode(Kind kind, QByteArrayView text, char fill)
{
    switch (kind) {
    case Kind::IntelHex:
        return decodeIntelHex(text, fill);
    case Kind::SRecord:
        return decodeSRecord(text, fill);
    case Kind::Base64:
        return decodeBase64(text);
    }
    return {};
}

QByteArray encode(Kind kind, QByteArrayView bytes, const EncodeOptions &options, QString *error)
{
    const auto fail = [error](const QString &message) {
        if (error)
            *error = message;
        return QByteArray();
    };
    const quint64 end = options.address + quint64(bytes.size());
    QByteArray out;
    if (kind == Kind::Base64) {
        const QByteArray encoded = bytes.toByteArray().toBase64();
        if (options.lineWidth <= 0)
            return encoded + '\n';
        for (qsizetype i = 0; i < encoded.size(); i += options.lineWidth)
            out += encoded.mid(i, options.lineWidth) + '\n';
        return out;
    }
    if (kind == Kind::IntelHex) {
        if (end > (quint64(1) << 32))
            return fail(tr("Intel HEX addresses end at 4 GB."));
        const int perRecord = std::clamp(options.bytesPerRecord, 1, 255);
        quint64 upper = 0;
        qsizetype i = 0;
        while (i < bytes.size()) {
            const quint64 address = options.address + quint64(i);
            if ((address >> 16) != upper) {
                upper = address >> 16;
                out += intelRecord(0x04, 0, bigEndian(upper, 2));
            }
            // A record stays inside its 64 KB page.
            const qsizetype length = qsizetype(std::min<quint64>({quint64(perRecord), quint64(bytes.size() - i), 0x10000 - (address & 0xFFFF)}));
            out += intelRecord(0x00, quint16(address), bytes.sliced(i, length));
            i += length;
        }
        if (options.start)
            out += intelRecord(0x05, 0, bigEndian(*options.start, 4));
        out += intelRecord(0x01, 0, {});
        return out;
    }
    // S-Records
    const quint64 highest = std::max(end ? end - 1 : 0, options.start.value_or(0));
    int addressBytes = options.addressBytes;
    if (addressBytes == 0)
        addressBytes = highest <= 0xFFFF ? 2 : highest <= 0xFFFFFF ? 3 : 4;
    addressBytes = std::clamp(addressBytes, 2, 4);
    if (addressBytes < 4 && highest >= (quint64(1) << (8 * addressBytes)))
        return fail(tr("The addresses do not fit %1 address bytes.").arg(addressBytes));
    if (highest > 0xFFFFFFFFull)
        return fail(tr("S-Record addresses end at 4 GB."));
    const int perRecord = std::clamp(options.bytesPerRecord, 1, 254 - addressBytes);
    out += sRecord(0, 0, 2, options.header);
    qint64 records = 0;
    for (qsizetype i = 0; i < bytes.size(); i += perRecord) {
        out += sRecord(addressBytes - 1, options.address + quint64(i), addressBytes, bytes.sliced(i, std::min<qsizetype>(perRecord, bytes.size() - i)));
        ++records;
    }
    if (records <= 0xFFFF)
        out += sRecord(5, quint64(records), 2, {});
    else if (records <= 0xFFFFFF)
        out += sRecord(6, quint64(records), 3, {});
    out += sRecord(11 - addressBytes, options.start.value_or(0), addressBytes, {}); // S9, S8, S7
    return out;
}

} // namespace wplus::BinaryText
