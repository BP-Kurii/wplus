#pragma once

#include "ArchiveList.h"

#include <vector>

namespace wplus::archives {

// An OLE compound file (Microsoft's "structured storage": MSI, MSP, MSM, old Office files,
// Outlook .msg): sectors, the FAT and mini FAT, the directory of storages and streams.
class CompoundFile
{
public:
    struct Entry
    {
        QString name;
        int type = 0; // 1 storage, 2 stream, 5 root
        quint32 left = 0xFFFFFFFF, right = 0xFFFFFFFF, child = 0xFFFFFFFF;
        quint32 start = 0;
        quint64 size = 0;
        quint64 modified = 0; // FILETIME
    };

    CompoundFile(Reader read, qint64 size);
    bool open(); // false: error()
    QString error() const { return m_error; }

    const std::vector<Entry> &entries() const { return m_entries; }
    // The children of a storage, in the directory's order (sorted as the file sorts them).
    std::vector<quint32> children(quint32 storage) const;
    // A stream's bytes (at most `limit`); empty and error() set if its sectors are damaged.
    QByteArray stream(const Entry &entry, qint64 limit);
    // Reads any part of a stream (thread-safe, also after this object is gone).
    Reader streamReader(const Entry &entry) const;
    // Where a stream's first byte is in the file; -1 if it has none.
    qint64 offsetOf(const Entry &entry) const;

private:
    std::vector<quint32> chain(quint32 start, const std::vector<quint32> &table) const;
    qint64 sectorOffset(quint32 sector) const { return (qint64(sector) + 1) << m_shift; }

    Reader m_read;
    qint64 m_size;
    int m_shift = 9;
    quint32 m_miniCutoff = 4096;
    std::vector<quint32> m_fat;
    std::vector<quint32> m_miniFat;
    std::vector<quint32> m_miniContainer; // the sectors of the root's mini stream
    std::vector<Entry> m_entries;
    QString m_error;
};

// Lists a compound file: an MSI package (MSM, MSP) as the files it installs (from its File,
// Component, Directory and Media tables), any other one as its storages and streams.
void listCompoundFile(qint64 size, const Reader &read, ArchiveListing &listing, const std::atomic_bool &cancelled);

} // namespace wplus::archives
