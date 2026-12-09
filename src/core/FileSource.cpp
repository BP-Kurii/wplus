#include "FileSource.h"

#include <QDir>
#include <QFile>

#include <algorithm>
#include <cstring>

#ifdef _WIN32
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#else
#  include <cerrno>
#  include <fcntl.h>
#  include <sys/stat.h>
#  include <unistd.h>
#endif

namespace wplus {

FileSource::FileSource(const QString &path)
    : m_path(path)
{
}

FileSource::~FileSource()
{
    closeHandle();
}

std::shared_ptr<FileSource> FileSource::open(const QString &path, QString *error)
{
    std::shared_ptr<FileSource> source(new FileSource(path));
    if (!source->openHandle(error))
        return {};
    return source;
}

bool FileSource::openHandle(QString *error)
{
#ifdef _WIN32
    const std::wstring nativePath = QDir::toNativeSeparators(m_path).toStdWString();
    HANDLE handle = CreateFileW(nativePath.c_str(), GENERIC_READ,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        if (error)
            *error = qt_error_string(int(GetLastError()));
        return false;
    }
    LARGE_INTEGER size;
    if (!GetFileSizeEx(handle, &size)) {
        if (error)
            *error = qt_error_string(int(GetLastError()));
        CloseHandle(handle);
        return false;
    }
    m_handle = handle;
    m_size = size.QuadPart;
#else
    const int fd = ::open(QFile::encodeName(m_path).constData(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        if (error)
            *error = qt_error_string(errno);
        return false;
    }
    struct stat info;
    if (::fstat(fd, &info) != 0) {
        if (error)
            *error = qt_error_string(errno);
        ::close(fd);
        return false;
    }
    m_fd = fd;
    m_size = info.st_size;
#endif
    return true;
}

void FileSource::closeHandle()
{
#ifdef _WIN32
    if (m_handle) {
        CloseHandle(static_cast<HANDLE>(m_handle));
        m_handle = nullptr;
    }
#else
    if (m_fd >= 0) {
        ::close(m_fd);
        m_fd = -1;
    }
#endif
}

void FileSource::close()
{
    QMutexLocker lock(&m_mutex);
    closeHandle();
    m_cache.clear();
    m_lru.clear();
}

bool FileSource::reopen(QString *error)
{
    QMutexLocker lock(&m_mutex);
    closeHandle();
    m_cache.clear();
    m_lru.clear();
    return openHandle(error);
}

qint64 FileSource::refreshSize()
{
    QMutexLocker lock(&m_mutex);
    qint64 size = m_size;
#ifdef _WIN32
    LARGE_INTEGER osSize;
    if (m_handle && GetFileSizeEx(static_cast<HANDLE>(m_handle), &osSize))
        size = osSize.QuadPart;
#else
    struct stat info;
    if (m_fd >= 0 && ::fstat(m_fd, &info) == 0)
        size = info.st_size;
#endif
    if (size > m_size) {
        // The cached last block may be partial.
        if (auto it = m_cache.find(m_size / kBlockSize); it != m_cache.end()) {
            m_lru.erase(it->second.lruPosition);
            m_cache.erase(it);
        }
        m_size = size;
    }
    return m_size;
}

qint64 FileSource::readRaw(qint64 offset, char *destination, qint64 length) const
{
    qint64 total = 0;
#ifdef _WIN32
    if (!m_handle)
        return 0;
    while (total < length) {
        const quint64 position = quint64(offset + total);
        OVERLAPPED overlapped = {};
        overlapped.Offset = DWORD(position & 0xFFFFFFFFu);
        overlapped.OffsetHigh = DWORD(position >> 32);
        const DWORD chunk = DWORD(std::min<qint64>(length - total, 1 << 30));
        DWORD bytesRead = 0;
        if (!ReadFile(static_cast<HANDLE>(m_handle), destination + total, chunk, &bytesRead, &overlapped)
            || bytesRead == 0)
            break;
        total += bytesRead;
    }
#else
    if (m_fd < 0)
        return 0;
    while (total < length) {
        const ssize_t n = ::pread(m_fd, destination + total, size_t(length - total), off_t(offset + total));
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            break;
        total += n;
    }
#endif
    return total;
}

const QByteArray &FileSource::cachedBlock(qint64 index) const
{
    if (auto it = m_cache.find(index); it != m_cache.end()) {
        m_lru.splice(m_lru.begin(), m_lru, it->second.lruPosition);
        return it->second.data;
    }
    const qint64 offset = index * kBlockSize;
    QByteArray data(int(std::min(kBlockSize, m_size.load() - offset)), Qt::Uninitialized);
    data.resize(readRaw(offset, data.data(), data.size()));

    if (m_cache.size() >= kMaxCachedBlocks) {
        m_cache.erase(m_lru.back());
        m_lru.pop_back();
    }
    m_lru.push_front(index);
    return m_cache.emplace(index, CacheEntry{std::move(data), m_lru.begin()}).first->second.data;
}

QByteArray FileSource::read(qint64 offset, qint64 length) const
{
    offset = std::max<qint64>(offset, 0);
    length = std::min(length, m_size.load() - offset);
    if (length <= 0)
        return {};

    QByteArray result(length, Qt::Uninitialized);
    QMutexLocker lock(&m_mutex);

    // Large sequential reads (indexing, saving) bypass the cache.
    if (length >= 4 * kBlockSize) {
        result.resize(readRaw(offset, result.data(), length));
        return result;
    }

    qint64 done = 0;
    while (done < length) {
        const qint64 position = offset + done;
        const qint64 index = position / kBlockSize;
        const QByteArray &block = cachedBlock(index);
        const qint64 inBlock = position - index * kBlockSize;
        if (inBlock >= block.size())
            break;
        const qint64 n = std::min<qint64>(block.size() - inBlock, length - done);
        std::memcpy(result.data() + done, block.constData() + inBlock, size_t(n));
        done += n;
    }
    result.resize(done);
    return result;
}

} // namespace wplus
