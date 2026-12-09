#include "StringScan.h"

#include "core/PieceTable.h"

#include <algorithm>

namespace wplus {

namespace {

constexpr qint64 kBlock = 1024 * 1024;
constexpr qsizetype kBatch = 2000;

bool printable(uchar c)
{
    return (c >= 0x20 && c <= 0x7E) || c == '\t';
}

struct Run
{
    qint64 start = -1;
    qint64 count = 0; // characters
    QByteArray chars; // the first maxTextLength of them
};

} // namespace

bool scanStrings(const PieceTable &text, const StringScanOptions &options, const std::atomic_bool *cancelled,
                 const std::function<void(QList<FoundString> &&)> &found)
{
    const qint64 minLength = std::max(1, options.minLength);
    const qsizetype maxText = std::max(1, options.maxTextLength);
    QList<FoundString> batch;
    qint64 total = 0;
    Run ascii;
    Run wide[2]; // UTF-16 runs at even and odd offsets

    const auto flush = [&](Run &run, bool utf16) {
        if (run.count >= minLength && total < options.maxResults) {
            FoundString s;
            s.offset = run.start;
            s.length = utf16 ? run.count * 2 : run.count;
            s.utf16 = utf16;
            s.text = QString::fromLatin1(run.chars);
            if (run.count > maxText)
                s.text += QChar(0x2026);
            batch.append(std::move(s));
            ++total;
        }
        run.start = -1;
        run.count = 0;
        run.chars.clear();
    };
    const auto extend = [&](Run &run, qint64 at, uchar c) {
        if (run.count == 0)
            run.start = at;
        ++run.count;
        if (run.chars.size() < maxText)
            run.chars.append(char(c));
    };
    const auto deliver = [&] {
        if (batch.isEmpty())
            return;
        std::sort(batch.begin(), batch.end(), [](const FoundString &a, const FoundString &b) { return a.offset < b.offset; });
        found(std::move(batch));
        batch.clear();
    };

    int previous = -1; // the byte before, for the UTF-16 pairs
    const qint64 size = text.size();
    for (qint64 block = 0; block < size; block += kBlock) {
        if (cancelled && *cancelled)
            return false;
        const QByteArray bytes = text.read(block, std::min(kBlock, size - block));
        const auto *data = reinterpret_cast<const uchar *>(bytes.constData());
        for (qsizetype k = 0; k < bytes.size(); ++k) {
            const uchar c = data[k];
            const qint64 at = block + k;
            if (options.ascii) {
                if (printable(c))
                    extend(ascii, at, c);
                else if (ascii.count)
                    flush(ascii, false);
            }
            if (options.utf16 && previous >= 0) {
                // The pair (previous, c) starting at at − 1.
                Run &run = wide[(at - 1) & 1];
                if (c == 0 && printable(uchar(previous)))
                    extend(run, at - 1, uchar(previous));
                else if (run.count)
                    flush(run, true);
            }
            previous = c;
        }
        if (batch.size() >= kBatch)
            deliver();
        if (total >= options.maxResults)
            break;
    }
    flush(ascii, false);
    flush(wide[0], true);
    flush(wide[1], true);
    deliver();
    return true;
}

} // namespace wplus
