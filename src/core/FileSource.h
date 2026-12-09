#pragma once

#include "core/wplus_core_export.h"

#include <QByteArray>
#include <QMutex>
#include <QString>

#include <atomic>

#include <list>
#include <memory>
#include <unordered_map>

namespace wplus {

// Read-only random access to a file on disk.
//
// The file is opened with full sharing (read, write and delete/rename), so a
// process that writes to the file, e.g. a logger that appends or rotates it,
// is never blocked by w+. Reads go through positioned reads and a small block
// cache. The file is never loaded completely.
//
// size() is a snapshot taken when the file is opened; refreshSize() lets it
// grow when the file was appended to. Thread-safe.
class WPLUS_CORE_EXPORT FileSource
{
public:
    ~FileSource();
    FileSource(const FileSource &) = delete;
    FileSource &operator=(const FileSource &) = delete;

    static std::shared_ptr<FileSource> open(const QString &path, QString *error = nullptr);

    QString path() const { return m_path; }
    qint64 size() const { return m_size; }
    // Takes a larger file size from the OS (the file was appended to). The size never shrinks.
    qint64 refreshSize();

    // Reads [offset, offset + length), clamped to size(). Returns fewer bytes on I/O errors.
    QByteArray read(qint64 offset, qint64 length) const;

    // Releases the OS handle, e.g. before the file is replaced on save. Reads return nothing afterwards.
    void close();
    bool reopen(QString *error = nullptr);

private:
    explicit FileSource(const QString &path);
    bool openHandle(QString *error);
    void closeHandle();
    qint64 readRaw(qint64 offset, char *destination, qint64 length) const;
    const QByteArray &cachedBlock(qint64 index) const;

    static constexpr qint64 kBlockSize = 64 * 1024;
    static constexpr size_t kMaxCachedBlocks = 256; // 16 MiB

    QString m_path;
    std::atomic<qint64> m_size{0};
#ifdef _WIN32
    void *m_handle = nullptr;
#else
    int m_fd = -1;
#endif
    mutable QMutex m_mutex;
    mutable std::list<qint64> m_lru; // most recently used block first
    struct CacheEntry
    {
        QByteArray data;
        std::list<qint64>::iterator lruPosition;
    };
    mutable std::unordered_map<qint64, CacheEntry> m_cache;
};

} // namespace wplus
