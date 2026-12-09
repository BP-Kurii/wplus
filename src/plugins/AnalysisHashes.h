#pragma once

#include <QByteArray>
#include <QString>

#include <array>
#include <atomic>
#include <functional>

namespace wplus {

// Hashes for analysing programs and finding similar files, next to the checksums
// of Tools → Checksums. All work on any bytes; imphash and the Rich header hash need a PE file
// (else they are empty).
using ByteReader = std::function<QByteArray(qint64 offset, qint64 length)>;

// TLSH (Trend Micro's locality sensitive hash, 128 buckets, 1-byte checksum, "T1" prefix),
// fed piece by piece. Empty for fewer than 50 bytes or too uniform data, as the reference does.
class Tlsh
{
public:
    void add(QByteArrayView bytes);
    QString digest() const;

private:
    std::array<quint32, 256> m_buckets{};
    quint8 m_window[5]{};
    quint8 m_checksum = 0;
    quint32 m_length = 0;
};

// ssdeep (context triggered piecewise hash, "blocksize:hash1:hash2"); reads the data again
// with smaller block sizes while the hash is too short, as ssdeep does. Empty when cancelled.
QString ssdeepHash(const ByteReader &read, qint64 size, const std::atomic_bool &cancelled);

// MD5 of the imported functions ("kernel32.createfilew,...") as pefile computes it.
QString imphash(const ByteReader &read, qint64 size);
// MD5 of the decoded Rich header (the linker's build tools), as pefile computes it.
QString richHeaderHash(const ByteReader &read, qint64 size);

} // namespace wplus
