#pragma once

#include <wplus/PluginApi.h>

#include <QByteArray>
#include <QString>

#include <atomic>
#include <functional>

namespace wplus::binary {

// Collects the sections and fields of a binary file while a parser walks it, reads the
// file in small pieces, and returns the regions sorted (parents before children).
class RegionBuilder
{
public:
    using Reader = std::function<QByteArray(qint64, qint64)>;

    RegionBuilder(qint64 size, const Reader &read, const std::atomic_bool &cancelled)
        : m_size(size)
        , m_read(read)
        , m_cancelled(cancelled)
    {
    }

    qint64 size() const { return m_size; }
    bool stop() const { return m_cancelled || m_structure.regions.size() >= kMaxRegions; }
    // The structure has as many parts as it may (kMaxRegions): what follows is not analyzed.
    bool full() const { return m_structure.regions.size() >= kMaxRegions; }

    // A window (BinaryWindows): fields that start before `from` are not kept, and
    // sections that end there are dropped again when they are done (dropSection()).
    void setFrom(qint64 from) { m_from = std::clamp<qint64>(from, 0, m_size); }
    qint64 from() const { return m_from; }
    // Whether parts at `offset` are kept (it is in the window).
    bool keeps(qint64 offset) const { return offset >= m_from; }
    // Whether the section, ended at `end`, and everything made after it lie before the window.
    bool beforeWindow(int section, qint64 end) const;
    // Drops the section and everything made after it (only when beforeWindow()).
    void dropSection(int section) { m_structure.regions.resize(size_t(section)); }
    // A field over [start, start + length) that is kept whatever the window (its markers).
    void markerField(const QString &name, qint64 start, qint64 length, int parent);

    QByteArray bytes(qint64 offset, qint64 length) const;
    // An unsigned number of `count` bytes at `offset` (0 beyond the end).
    quint64 number(qint64 offset, int count, bool bigEndian) const;

    int section(const QString &name, BinaryCategory category, qint64 start, qint64 end, int parent = -1);
    int field(const QString &name, const QString &type, const QString &value, qint64 start, qint64 length, int parent);
    // A field holding an unsigned or signed number, with its value as text ("42 (0x2A)").
    quint64 numberField(const QString &name, qint64 offset, int count, bool bigEndian, int parent, bool isSigned = false,
                        const QString &meaning = {});
    // A field of ASCII text (trailing NULs are not shown in the value).
    QString textField(const QString &name, qint64 offset, qint64 length, int parent);
    // A field of raw bytes, shown as hex (the first 16).
    void bytesField(const QString &name, qint64 offset, qint64 length, int parent);
    void setEnd(int region, qint64 end);
    void setName(int region, const QString &name);
    void setCategory(int region, BinaryCategory category);
    void setDetails(int region, std::vector<std::pair<QString, QString>> details);

    // The regions sorted by start, parents first.
    BinaryStructure finish();

    static QString typeName(int count, bool bigEndian, bool isSigned);
    static QString numberText(quint64 value, int count, bool isSigned);

    static constexpr size_t kMaxRegions = 200000;

private:
    qint64 m_size;
    qint64 m_from = 0;
    const Reader &m_read;
    const std::atomic_bool &m_cancelled;
    BinaryStructure m_structure;
};

} // namespace wplus::binary
