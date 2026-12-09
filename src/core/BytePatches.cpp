#include "BytePatches.h"

#include <QCoreApplication>
#include <QRegularExpression>

#include <algorithm>

namespace wplus {

namespace {

constexpr qint64 kBlock = 1024 * 1024;
constexpr qint64 kIpsLimit = 0x1000000;  // 24-bit offsets
constexpr qint64 kIpsEof = 0x454F46;     // "EOF" as an offset would end the file
constexpr qint64 kIpsRecord = 0xFFFF;    // the most bytes in one record

class BytePatchesText
{
    Q_DECLARE_TR_FUNCTIONS(wplus::BytePatches)
};

// Adds byte `offset` (old, new) to the list, extending the last run when it is a neighbour.
void addChange(std::vector<BytePatch> &patches, qint64 offset, std::optional<char> old, char now)
{
    if (!patches.empty()) {
        BytePatch &last = patches.back();
        if (last.offset + last.patched.size() == offset) {
            if (old)
                last.original += *old;
            last.patched += now;
            return;
        }
    }
    BytePatch patch;
    patch.offset = offset;
    if (old)
        patch.original = QByteArray(1, *old);
    patch.patched = QByteArray(1, now);
    patches.push_back(std::move(patch));
}

void putBigEndian(QByteArray &out, qint64 value, int bytes)
{
    for (int shift = (bytes - 1) * 8; shift >= 0; shift -= 8)
        out += char((value >> shift) & 0xFF);
}

qint64 bigEndian(const QByteArray &data, qsizetype at, int bytes)
{
    qint64 value = 0;
    for (int i = 0; i < bytes; ++i)
        value = (value << 8) | quint8(data[at + i]);
    return value;
}

} // namespace

std::optional<PatchList> comparePatches(const PatchReader &original, qint64 originalSize, const PatchReader &patched,
                                        qint64 patchedSize, const std::atomic_bool &cancelled,
                                        const std::vector<std::pair<qint64, qint64>> *ranges, qint64 maxChanged)
{
    PatchList list;
    list.originalSize = originalSize;
    list.patchedSize = patchedSize;
    const qint64 common = std::min(originalSize, patchedSize);

    // The ranges to compare inside both, sorted and merged.
    std::vector<std::pair<qint64, qint64>> todo;
    if (ranges) {
        for (auto [start, end] : *ranges) {
            start = std::max<qint64>(0, start);
            end = std::min(end, common);
            if (start < end)
                todo.emplace_back(start, end);
        }
        std::sort(todo.begin(), todo.end());
        std::vector<std::pair<qint64, qint64>> merged;
        for (const auto &range : todo) {
            if (!merged.empty() && range.first <= merged.back().second)
                merged.back().second = std::max(merged.back().second, range.second);
            else
                merged.push_back(range);
        }
        todo = std::move(merged);
    } else if (common > 0) {
        todo.emplace_back(0, common);
    }

    qint64 changed = 0;
    for (const auto &[start, end] : todo) {
        for (qint64 at = start; at < end; at += kBlock) {
            if (cancelled)
                return std::nullopt;
            const qint64 length = std::min(kBlock, end - at);
            const QByteArray before = original(at, length);
            const QByteArray now = patched(at, length);
            const qsizetype n = std::min(before.size(), now.size());
            if (n == 0)
                break; // a source got shorter
            if (before.first(n) == now.first(n))
                continue;
            for (qsizetype i = 0; i < n; ++i) {
                if (before[i] == now[i])
                    continue;
                addChange(list.patches, at + i, before[i], now[i]);
                if (++changed >= maxChanged) {
                    list.complete = false;
                    return list;
                }
            }
        }
    }
    // Bytes added at the end: one patch without original bytes.
    for (qint64 at = common; at < patchedSize; at += kBlock) {
        if (cancelled)
            return std::nullopt;
        const qint64 length = std::min({kBlock, patchedSize - at, maxChanged - changed});
        const QByteArray now = patched(at, length);
        if (now.isEmpty())
            break;
        if (list.patches.empty() || list.patches.back().offset + list.patches.back().patched.size() != at) {
            BytePatch patch;
            patch.offset = at;
            list.patches.push_back(std::move(patch));
        }
        list.patches.back().patched += now;
        changed += now.size();
        if (changed >= maxChanged && at + now.size() < patchedSize) {
            list.complete = false;
            break;
        }
    }
    return list;
}

QByteArray writeIdaDif(const PatchList &list, const QString &fileName, qint64 offsetBase)
{
    QByteArray out = "This difference file was created by IDA\r\n\r\n";
    out += fileName.toUtf8() + "\r\n";
    for (const BytePatch &patch : list.patches) {
        for (qsizetype i = 0; i < patch.original.size() && i < patch.patched.size(); ++i) {
            out += QStringLiteral("%1: %2 %3\r\n")
                       .arg(patch.offset + offsetBase + i, 8, 16, QLatin1Char('0'))
                       .arg(quint8(patch.original[i]), 2, 16, QLatin1Char('0'))
                       .arg(quint8(patch.patched[i]), 2, 16, QLatin1Char('0'))
                       .toUpper()
                       .toLatin1();
        }
    }
    return out;
}

std::optional<PatchImport> readIdaDif(const QByteArray &text, QString *error)
{
    static const QRegularExpression line(QStringLiteral("^([0-9A-Fa-f]{1,16}):\\s*([0-9A-Fa-f]{2})\\s+([0-9A-Fa-f]{2})$"));
    PatchImport result;
    bool data = false;
    int number = 0;
    for (const QByteArray &raw : text.split('\n')) {
        ++number;
        const QString trimmed = QString::fromUtf8(raw).trimmed();
        if (trimmed.isEmpty())
            continue;
        const QRegularExpressionMatch match = line.match(trimmed);
        if (!match.hasMatch()) {
            if (data) { // the header is free text, the data is not
                if (error)
                    *error = BytePatchesText::tr("Line %1 is not \"OFFSET: OLD NEW\".").arg(number);
                return std::nullopt;
            }
            continue;
        }
        data = true;
        const qint64 offset = match.captured(1).toLongLong(nullptr, 16);
        const char old = char(match.captured(2).toInt(nullptr, 16));
        const char now = char(match.captured(3).toInt(nullptr, 16));
        if (!result.patches.empty() && result.patches.back().offset + result.patches.back().patched.size() == offset) {
            result.patches.back().original += old;
            result.patches.back().patched += now;
        } else {
            result.patches.push_back({offset, QByteArray(1, old), QByteArray(1, now)});
        }
    }
    if (result.patches.empty()) {
        if (error)
            *error = BytePatchesText::tr("The file has no patched bytes (lines \"OFFSET: OLD NEW\").");
        return std::nullopt;
    }
    std::stable_sort(result.patches.begin(), result.patches.end(),
                     [](const BytePatch &a, const BytePatch &b) { return a.offset < b.offset; });
    return result;
}

std::optional<QByteArray> writeIps(const PatchList &list, QString *error, qint64 offsetBase)
{
    QByteArray out = "PATCH";
    for (const BytePatch &patch : list.patches) {
        for (qsizetype done = 0; done < patch.patched.size(); done += kIpsRecord) {
            const qint64 offset = patch.offset + offsetBase + done;
            const qsizetype length = std::min<qsizetype>(kIpsRecord, patch.patched.size() - done);
            if (offset + length > kIpsLimit) {
                if (error)
                    *error = BytePatchesText::tr("IPS patches reach only the first 16 MB of a file; this one changes bytes at 0x%1.")
                                 .arg(QString::number(offset, 16).toUpper());
                return std::nullopt;
            }
            if (offset == kIpsEof) {
                if (error)
                    *error = BytePatchesText::tr("IPS cannot write a patch that starts at offset 0x454F46 (it reads as the end mark).");
                return std::nullopt;
            }
            putBigEndian(out, offset, 3);
            putBigEndian(out, length, 2);
            out += patch.patched.mid(done, length);
        }
    }
    out += "EOF";
    if (list.patchedSize < list.originalSize) {
        const qint64 size = list.patchedSize + offsetBase;
        if (size >= kIpsLimit) {
            if (error)
                *error = BytePatchesText::tr("IPS can shorten a file only to less than 16 MB.");
            return std::nullopt;
        }
        putBigEndian(out, size, 3);
    }
    return out;
}

std::optional<PatchImport> readIps(const QByteArray &data, QString *error)
{
    const auto fail = [error](const QString &text) -> std::optional<PatchImport> {
        if (error)
            *error = text;
        return std::nullopt;
    };
    if (!data.startsWith("PATCH"))
        return fail(BytePatchesText::tr("This is no IPS patch (it does not start with \"PATCH\")."));
    PatchImport result;
    qsizetype at = 5;
    while (true) {
        if (at + 3 > data.size())
            return fail(BytePatchesText::tr("The IPS patch ends without \"EOF\"."));
        if (data.mid(at, 3) == "EOF") {
            at += 3;
            if (at + 3 <= data.size())
                result.truncateTo = bigEndian(data, at, 3);
            return result;
        }
        if (at + 5 > data.size())
            return fail(BytePatchesText::tr("The IPS patch is cut off."));
        const qint64 offset = bigEndian(data, at, 3);
        const qint64 size = bigEndian(data, at + 3, 2);
        at += 5;
        BytePatch patch;
        patch.offset = offset;
        if (size > 0) {
            if (at + size > data.size())
                return fail(BytePatchesText::tr("The IPS patch is cut off."));
            patch.patched = data.mid(at, size);
            at += size;
        } else { // a run of one byte
            if (at + 3 > data.size())
                return fail(BytePatchesText::tr("The IPS patch is cut off."));
            const qint64 count = bigEndian(data, at, 2);
            patch.patched = QByteArray(count, data[at + 2]);
            at += 3;
        }
        if (!patch.patched.isEmpty())
            result.patches.push_back(std::move(patch));
    }
}

} // namespace wplus
