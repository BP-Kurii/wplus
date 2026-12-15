#include "ArchiveData.h"

#include "Bzip2.h"
#include "CompoundFile.h"
#include "Inflate.h"
#include "Lzma.h"
#include "Lzh.h"
#include "Lz4.h"
#include "Lzx.h"
#include "Quantum.h"
#include "Ppmd.h"
#include "Zstd.h"

#include <algorithm>
#include <limits>
#include <map>

namespace wplus::archives {

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("wplus::archives", text);
}

QString damaged()
{
    return tr("The compressed data is damaged.");
}

Reader shifted(const Reader &read, qint64 base)
{
    if (base == 0)
        return read;
    return [read, base](qint64 offset, qint64 length) { return read(base + offset, length); };
}

// A CAB folder: its data blocks one after another (checksum, packed and unpacked length, the
// reserved bytes, the data), stored, MSZIP ("CK", then Deflate that may refer to the blocks
// before), LZX or Quantum (one frame per block, the decoder's state kept across them).
class CabFolder : public Decoder
{
public:
    CabFolder(ByteInput &input, int blocks, int reserve, bool mszip, int lzxWindowBits = 0, int quantumWindowBits = 0)
        : m_in(input)
        , m_blocks(blocks)
        , m_reserve(reserve)
        , m_mszip(mszip)
    {
        if (lzxWindowBits > 0)
            m_lzx = std::make_unique<LzxDecoder>(lzxWindowBits);
        if (quantumWindowBits > 0)
            m_quantum = std::make_unique<QuantumDecoder>(quantumWindowBits);
    }
    qint64 read(char *out, qint64 max) override
    {
        while (!m_failed) {
            if (m_left == 0) {
                if (m_blocks == 0)
                    return 0;
                --m_blocks;
                const QByteArray header = m_in.read(8 + m_reserve);
                if (header.size() < 8 + m_reserve)
                    return fail(damaged());
                const qint64 packed = qint64(le(header, 4, 2));
                m_left = qint64(le(header, 6, 2));
                if (m_left == 0) // the rest is in the next cabinet
                    return fail(splitFile());
                m_blockEnd = m_in.position() + packed;
                if (m_lzx || m_quantum) { // the whole frame at once
                    const QByteArray input = m_in.read(packed);
                    m_frame.clear();
                    m_frameAt = 0;
                    if (input.size() < packed || m_left > 32768)
                        return fail(damaged());
                    if (m_lzx && !m_lzx->frame(input, int(m_left), m_frame))
                        return fail(m_lzx->error().isEmpty() ? damaged() : m_lzx->error());
                    if (m_quantum && !m_quantum->frame(input, int(m_left), m_frame))
                        return fail(m_quantum->error().isEmpty() ? damaged() : m_quantum->error());
                } else if (m_mszip) {
                    if (m_in.read(2) != "CK")
                        return fail(damaged());
                    if (!m_inflate)
                        m_inflate = std::make_unique<Inflate>(m_in);
                    else
                        m_inflate->restart();
                }
            }
            const qint64 want = std::min(max, m_left);
            if (m_lzx || m_quantum) {
                std::memcpy(out, m_frame.constData() + m_frameAt, size_t(want));
                m_frameAt += want;
                m_left -= want;
                return want;
            }
            const qint64 got = m_mszip ? m_inflate->read(out, want) : m_in.read(out, std::min(want, m_blockEnd - m_in.position()));
            if (got <= 0)
                return fail(m_mszip && !m_inflate->error().isEmpty() ? m_inflate->error() : damaged());
            m_left -= got;
            if (m_left == 0)
                m_in.seek(m_blockEnd);
            return got;
        }
        return -1;
    }
    bool finished() const override { return !m_failed && m_left == 0 && m_blocks == 0; }
    QString error() const override { return m_error; }

private:
    qint64 fail(const QString &error)
    {
        m_failed = true;
        m_error = error;
        return -1;
    }

    ByteInput &m_in;
    int m_blocks;
    int m_reserve;
    bool m_mszip;
    std::unique_ptr<Inflate> m_inflate;
    std::unique_ptr<LzxDecoder> m_lzx;
    std::unique_ptr<QuantumDecoder> m_quantum;
    QByteArray m_frame; // LZX and Quantum: the block's output
    qint64 m_frameAt = 0;
    qint64 m_left = 0;     // of the block, unpacked
    qint64 m_blockEnd = 0; // where the next block starts
    bool m_failed = false;
    QString m_error;
};

// A decoder with the input it reads and what keeps that alive.
class Owned : public Decoder
{
public:
    explicit Owned(std::unique_ptr<ByteInput> input = {})
        : m_input(std::move(input))
    {
    }
    ByteInput &input() { return *m_input; }
    void setInner(std::unique_ptr<Decoder> inner) { m_inner = std::move(inner); }
    qint64 read(char *out, qint64 max) override { return m_inner->read(out, max); }
    bool finished() const override { return m_inner->finished(); }
    QString error() const override { return m_inner->error(); }

private:
    std::unique_ptr<ByteInput> m_input;
    std::unique_ptr<Decoder> m_inner; // destroyed before the input
};

// Where the bytes of `data` are read from: the file, or the OLE stream that holds them.
bool sourceOf(const ArchiveListing &listing, const PackedData &data, const Reader &read, qint64 fileSize, Reader &source,
              qint64 &sourceSize, QString &error, int depth = 0)
{
    if (!data.content.isEmpty()) {
        const QByteArray content = data.content;
        source = [content](qint64 offset, qint64 count) {
            return offset < 0 || offset >= content.size() ? QByteArray() : content.mid(offset, count);
        };
        sourceSize = content.size();
        return true;
    }
    if (data.inside < 0) {
        source = read;
        sourceSize = fileSize;
        return true;
    }
    if (data.inside >= int(listing.data.size()) || depth > 4) {
        error = damaged();
        return false;
    }
    const PackedData &parent = listing.data[size_t(data.inside)];
    if (!parent.unsupported.isEmpty()) {
        error = parent.unsupported;
        return false;
    }
    if (parent.coders.size() != 1 || parent.coders[0].method != PackedData::Method::OleStream) {
        error = damaged();
        return false;
    }
    Reader outer;
    qint64 outerSize = 0;
    if (!sourceOf(listing, parent, read, fileSize, outer, outerSize, error, depth + 1))
        return false;
    // The compound file starts at the parent's offset.
    const qint64 start = std::max<qint64>(parent.offset, 0);
    CompoundFile file(shifted(outer, start), outerSize - start);
    const quint32 index = quint32(le(parent.coders[0].properties, 0, 4));
    if (!file.open() || index >= file.entries().size()) {
        error = file.error().isEmpty() ? damaged() : file.error();
        return false;
    }
    source = file.streamReader(file.entries()[index]);
    sourceSize = qint64(file.entries()[index].size);
    return true;
}

} // namespace

std::unique_ptr<Decoder> chainDecoder(const std::vector<PackedData::Coder> &coders, ByteInput &input, QString &error)
{
    using M = PackedData::Method;
    std::unique_ptr<Decoder> decoder;
    for (const PackedData::Coder &coder : coders) {
        const QByteArray &p = coder.properties;
        if (decoder) { // only filters work on the output of another coder
            if (coder.method != M::X86) {
                error = damaged();
                return nullptr;
            }
            decoder = std::make_unique<X86Filter>(std::move(decoder));
            continue;
        }
        switch (coder.method) {
        case M::Store:
            decoder = std::make_unique<CopyDecoder>(input, coder.size);
            break;
        case M::Deflate:
            decoder = std::make_unique<Inflate>(input);
            break;
        case M::Bzip2:
            decoder = std::make_unique<Bzip2Decoder>(input);
            break;
        case M::NsisBzip2:
            decoder = std::make_unique<Bzip2Decoder>(input, true);
            break;
        case M::Lzma:
            if (p.size() < 5)
                break;
            decoder = std::make_unique<LzmaDecoder>(input, uchar(p[0]), quint32(le(p, 1, 4)), coder.size);
            break;
        case M::Lzma2:
            if (p.isEmpty())
                break;
            decoder = std::make_unique<LzmaDecoder>(input, uchar(p[0]));
            break;
        case M::NsisLzma: { // a byte for the x86 filter (solid installers), then 5 property bytes
            const qint64 at = input.position();
            const int first = input.get();
            if (first != 0 && first != 1)
                input.seek(at);
            decoder = LzmaDecoder::withProperties(input);
            if (decoder && first == 1)
                decoder = std::make_unique<X86Filter>(std::move(decoder));
            break;
        }
        case M::ZipLzma: { // version (2 bytes), the properties' length (2), the properties
            const QByteArray head = input.read(4);
            const QByteArray properties = input.read(qint64(le(head, 2, 2)));
            if (head.size() < 4 || properties.size() < 5)
                break;
            decoder = std::make_unique<LzmaDecoder>(input, uchar(properties[0]), quint32(le(properties, 1, 4)), coder.size);
            break;
        }
        case M::Lzh:
            if (p.isEmpty() || coder.size < 0)
                break;
            decoder = std::make_unique<LzhDecoder>(input, uchar(p[0]), coder.size);
            break;
        case M::LzhOld:
            if (p.isEmpty() || coder.size < 0 || uchar(p[0]) < 1 || uchar(p[0]) > 3)
                break;
            decoder = std::make_unique<LzhOldDecoder>(input, LzhOldDecoder::Kind(uchar(p[0])), coder.size);
            break;
        case M::Lz4:
            decoder = std::make_unique<Lz4ChunkDecoder>(input);
            break;
        case M::Zstd:
            decoder = std::make_unique<ZstdDecoder>(input);
            break;
        case M::Ppmd7:
            if (p.size() < 5 || coder.size < 0)
                break;
            decoder = std::make_unique<Ppmd7Decoder>(input, int(uchar(p[0])), quint32(le(p, 1, 4)), coder.size);
            break;
        case M::Ppmd8:
            if (coder.size < 0)
                break;
            decoder = std::make_unique<Ppmd8Decoder>(input, coder.size);
            break;
        case M::Lz4Frame:
            decoder = std::make_unique<Lz4FrameDecoder>(input);
            break;
        case M::ArjFastest:
            if (coder.size < 0)
                break;
            decoder = std::make_unique<ArjFastestDecoder>(input, coder.size);
            break;
        case M::CabStore:
        case M::CabMsZip:
        case M::CabLzx:
        case M::CabQuantum:
            decoder = std::make_unique<CabFolder>(input, int(le(p, 0, 2)), int(le(p, 2, 1)), coder.method == M::CabMsZip,
                                                  coder.method == M::CabLzx ? int(le(p, 3, 1)) : 0,
                                                  coder.method == M::CabQuantum ? int(le(p, 3, 1)) : 0);
            break;
        case M::X86:
        case M::Gzip:
        case M::Xz:
        case M::OleStream:
            break;
        }
        if (!decoder) {
            error = damaged();
            return nullptr;
        }
    }
    if (!decoder)
        error = damaged();
    return decoder;
}

std::unique_ptr<Decoder> openData(const ArchiveListing &listing, int index, const Reader &read, qint64 fileSize, QString &error)
{
    if (index < 0 || index >= int(listing.data.size())) {
        error = damaged();
        return nullptr;
    }
    const PackedData &data = listing.data[size_t(index)];
    if (!data.unsupported.isEmpty()) {
        error = data.unsupported;
        return nullptr;
    }
    if (data.coders.empty()) {
        error = damaged();
        return nullptr;
    }
    Reader source;
    qint64 sourceSize = 0;
    if (!sourceOf(listing, data, read, fileSize, source, sourceSize, error))
        return nullptr;
    qint64 start = std::max<qint64>(data.offset, 0);
    if (data.zipHeader) { // the local header: its name and extra field come before the data
        const QByteArray header = source(start, 30);
        if (header.size() < 30 || !header.startsWith("PK\x03\x04")) {
            error = damaged();
            return nullptr;
        }
        start += 30 + qint64(le(header, 26, 2)) + qint64(le(header, 28, 2));
    }
    const qint64 end = data.size >= 0 ? std::min(sourceSize, start + data.size) : sourceSize;
    using M = PackedData::Method;
    const M first = data.coders[0].method;
    if (first == M::Gzip || first == M::Xz || first == M::OleStream) { // these read through a Reader
        std::unique_ptr<Decoder> decoder;
        auto owned = std::make_unique<Owned>();
        if (first == M::Gzip) {
            decoder = std::make_unique<GzipStream>(shifted(source, start), end - start);
        } else if (first == M::Xz) {
            decoder = std::make_unique<XzStream>(shifted(source, start), end - start);
        } else { // the stream of the compound file that starts here
            CompoundFile file(shifted(source, start), end - start);
            const quint32 entry = quint32(le(data.coders[0].properties, 0, 4));
            if (!file.open() || entry >= file.entries().size()) {
                error = file.error().isEmpty() ? damaged() : file.error();
                return nullptr;
            }
            const CompoundFile::Entry &e = file.entries()[entry];
            owned = std::make_unique<Owned>(std::make_unique<ByteInput>(file.streamReader(e), 0, qint64(e.size)));
            decoder = std::make_unique<CopyDecoder>(owned->input(), qint64(e.size));
        }
        if (data.coders.size() > 1) {
            for (size_t i = 1; i < data.coders.size(); ++i) {
                if (data.coders[i].method != M::X86) {
                    error = damaged();
                    return nullptr;
                }
                decoder = std::make_unique<X86Filter>(std::move(decoder));
            }
        }
        owned->setInner(std::move(decoder));
        return owned;
    }
    auto owned = std::make_unique<Owned>(std::make_unique<ByteInput>(source, start, end));
    std::unique_ptr<Decoder> decoder = chainDecoder(data.coders, owned->input(), error);
    if (!decoder)
        return nullptr;
    owned->setInner(std::move(decoder));
    return owned;
}

QString whyNotUnpacked(const ArchiveListing &listing, int index)
{
    if (index < 0 || index >= int(listing.entries.size()))
        return damaged();
    const ArchiveEntry &entry = listing.entries[size_t(index)];
    if (entry.directory)
        return tr("A folder has no content of its own.");
    if (entry.data < 0) {
        if (!entry.link.isEmpty())
            return tr("The entry is a link to %1 and has no content of its own.").arg(entry.link);
        if (entry.size == 0)
            return {};
        if (entry.method == tr("Outside the package"))
            return tr("The file is not inside the package: it is installed from a cabinet or folder beside it.");
        return tr("The content of this file cannot be found in the archive.");
    }
    if (entry.data >= int(listing.data.size()))
        return damaged();
    const PackedData &data = listing.data[size_t(entry.data)];
    if (!data.unsupported.isEmpty())
        return data.unsupported;
    if (data.inside >= 0 && data.inside < int(listing.data.size()) && !listing.data[size_t(data.inside)].unsupported.isEmpty())
        return listing.data[size_t(data.inside)].unsupported;
    return {};
}

void unpackEntries(const ArchiveListing &listing, const std::vector<int> &entries, const Reader &read, qint64 fileSize,
                   const std::function<Sink(int entry)> &begin, const std::function<void(int entry, const QString &error)> &end,
                   const std::atomic_bool &cancelled, const std::function<void(qint64)> &progress)
{
    const QString cancelledText = tr("Cancelled.");
    // A single compressed file (.gz, .xz, .bz2, .zst, .lz4): its content goes to the end of the
    // stream (GZIP stores the size modulo 4 GB only).
    const bool wholeStream = listing.kind == ArchiveKind::Gzip || listing.kind == ArchiveKind::Xz || listing.kind == ArchiveKind::Bzip2
                             || listing.kind == ArchiveKind::Zstd || listing.kind == ArchiveKind::Lz4;
    std::map<int, std::vector<int>> streams; // data -> entries
    for (const int index : entries) {
        if (index < 0 || index >= int(listing.entries.size()))
            continue;
        const ArchiveEntry &entry = listing.entries[size_t(index)];
        const QString why = whyNotUnpacked(listing, index);
        if (!why.isEmpty()) {
            end(index, why);
        } else if (entry.size == 0 && !wholeStream) { // empty: nothing to unpack
            if (const Sink sink = begin(index); sink && !sink("", 0))
                end(index, tr("The file could not be written."));
            else
                end(index, {});
        } else {
            streams[entry.data].push_back(index);
        }
    }
    qint64 written = 0;
    std::vector<char> buffer(1 << 16);
    for (auto &[data, members] : streams) {
        std::stable_sort(members.begin(), members.end(), [&](int a, int b) {
            return listing.entries[size_t(a)].dataOffset < listing.entries[size_t(b)].dataOffset;
        });
        std::unique_ptr<Decoder> decoder;
        qint64 position = 0; // in the unpacked data
        for (const int index : members) {
            if (cancelled) {
                end(index, cancelledText);
                continue;
            }
            const ArchiveEntry &entry = listing.entries[size_t(index)];
            QString error;
            if (!decoder || entry.dataOffset < position) {
                decoder = openData(listing, data, read, fileSize, error);
                position = 0;
                if (!decoder) {
                    end(index, error);
                    continue;
                }
            }
            const qint64 gap = entry.dataOffset - position;
            if (gap > 0 && decoder->skip(gap, [&] { return bool(cancelled); }) != gap) {
                end(index, cancelled ? cancelledText : decoder->error().isEmpty() ? damaged() : decoder->error());
                decoder.reset();
                continue;
            }
            position = entry.dataOffset;
            const Sink sink = begin(index);
            const qint64 size = wholeStream ? std::numeric_limits<qint64>::max() : entry.size;
            Crc32 crc;
            Crc16 crc16;
            qint64 done = 0;
            bool sinkFailed = false;
            while (done < size && !cancelled) {
                const qint64 got = decoder->read(buffer.data(), std::min<qint64>(qint64(buffer.size()), size - done));
                if (got <= 0) {
                    if (got < 0)
                        error = decoder->error().isEmpty() ? damaged() : decoder->error();
                    break;
                }
                done += got;
                written += got;
                if (entry.hasCrc && entry.crc16)
                    crc16.add(buffer.data(), got);
                else if (entry.hasCrc)
                    crc.add(buffer.data(), got);
                if (sink && !sinkFailed && !sink(buffer.data(), got))
                    sinkFailed = true;
                if (progress)
                    progress(written);
            }
            position += done;
            if (cancelled)
                error = cancelledText;
            else if (error.isEmpty() && !wholeStream && done < size)
                error = damaged();
            else if (error.isEmpty() && wholeStream && !decoder->finished())
                error = decoder->error().isEmpty() ? damaged() : decoder->error();
            else if (error.isEmpty() && entry.hasCrc && (entry.crc16 ? quint32(crc16.value()) : crc.value()) != entry.crc)
                error = tr("The unpacked content does not match its checksum: the archive is damaged.");
            if (error.isEmpty() && sinkFailed)
                error = tr("The file could not be written.");
            if (!error.isEmpty() && error != tr("The file could not be written."))
                decoder.reset(); // its position is no longer known
            end(index, error);
        }
    }
}

QByteArray unpackEntry(const ArchiveListing &listing, int entry, const Reader &read, qint64 fileSize, QString &error, qint64 limit)
{
    QByteArray out;
    bool tooLarge = false;
    const std::atomic_bool cancelled{false};
    error.clear();
    bool ended = false;
    unpackEntries(
        listing, {entry}, read, fileSize,
        [&](int) -> Sink {
            return [&](const char *bytes, qint64 length) {
                if (out.size() + length > limit) {
                    tooLarge = true;
                    return false;
                }
                out.append(bytes, qsizetype(length));
                return true;
            };
        },
        [&](int, const QString &message) {
            ended = true;
            error = tooLarge ? tr("The file is too large.") : message;
        },
        cancelled);
    if (!ended && error.isEmpty())
        error = damaged();
    return error.isEmpty() ? out : QByteArray();
}

} // namespace wplus::archives
