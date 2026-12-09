#pragma once

#include "ArchiveList.h"

#include <QCoreApplication>

#include <functional>
#include <memory>
#include <vector>

// Unpacking: the content of entries from their PackedData, with our own
// decoders only. Runs on worker threads; the reader is the document's.
namespace wplus::archives {

// Stored bytes as a decoder: exactly `size` of them (-1: up to the input's end).
class CopyDecoder : public Decoder
{
public:
    CopyDecoder(ByteInput &input, qint64 size)
        : m_in(input)
        , m_left(size)
    {
    }
    qint64 read(char *out, qint64 max) override
    {
        const qint64 got = m_in.read(out, m_left < 0 ? max : std::min(max, m_left));
        if (m_left > 0)
            m_left -= got;
        if (got == 0 && m_left < 0)
            m_left = 0;
        return got;
    }
    bool finished() const override { return m_left == 0; }
    QString error() const override
    {
        return m_left <= 0 ? QString() : QCoreApplication::translate("wplus::archives", "The compressed data is damaged.");
    }

private:
    ByteInput &m_in;
    qint64 m_left;
};

// A decoder for coders that read from `input` (all but Gzip, Xz and OleStream, which read
// through a Reader): the first one reads the input, each further one the one before.
// Empty and `error` set when it cannot.
std::unique_ptr<Decoder> chainDecoder(const std::vector<PackedData::Coder> &coders, ByteInput &input, QString &error);

// The unpacked bytes of listing.data[data] from their start. Empty and `error` set when it
// cannot (PackedData::unsupported, damaged headers).
std::unique_ptr<Decoder> openData(const ArchiveListing &listing, int data, const Reader &read, qint64 fileSize, QString &error);

// Takes a piece of a file's content; false stops (a write failed).
using Sink = std::function<bool(const char *bytes, qint64 length)>;

// Unpacks entries (files) into the sinks `begin` gives for each (null: skip it), every packed
// stream once and front to back (a solid archive is not unpacked again for each file); then
// `end` with an error, empty if it worked (the content checked against its CRC where known).
// `progress` gets the bytes put out so far.
void unpackEntries(const ArchiveListing &listing, const std::vector<int> &entries, const Reader &read, qint64 fileSize,
                   const std::function<Sink(int entry)> &begin, const std::function<void(int entry, const QString &error)> &end,
                   const std::atomic_bool &cancelled, const std::function<void(qint64)> &progress = {});

// One entry into a byte array (at most `limit` bytes, else an error); for tests and small files.
QByteArray unpackEntry(const ArchiveListing &listing, int entry, const Reader &read, qint64 fileSize, QString &error,
                       qint64 limit = qint64(256) << 20);

// Why an entry cannot be unpacked by us; empty if it can.
QString whyNotUnpacked(const ArchiveListing &listing, int entry);

} // namespace wplus::archives
