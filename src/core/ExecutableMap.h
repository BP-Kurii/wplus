#pragma once

#include "core/wplus_core_export.h"

#include <QList>
#include <QString>

#include <functional>
#include <optional>

namespace wplus {

// Where the parts of a program file (PE, ELF, Mach-O) lie in memory once it is loaded: the
// address calculator of Search → Go To (virtual address ↔ RVA ↔ file offset). Read
// from the headers only (a few KB), never from the whole file.
struct ExecutableRegion
{
    QString name;          // ".text", "__TEXT,__text", "LOAD", "headers"
    quint64 address = 0;   // virtual address of the first byte
    quint64 size = 0;      // size in memory
    qint64 fileOffset = 0; // where its bytes start in the file
    qint64 fileSize = 0;   // bytes in the file; the rest of `size` is zero-filled (.bss)
    bool code = false;     // executable (for the disassembly)
};

struct WPLUS_CORE_EXPORT ExecutableMap
{
    enum class Kind { Pe, Elf, MachO };
    Kind kind = Kind::Pe;
    QString format;         // "PE32", "PE32+", "ELF64", "Mach-O 64-bit", ...
    quint64 imageBase = 0;  // PE: the preferred base (RVA = address − image base); else the lowest address
    QString machine;        // "x86", "x64", "ARM", "ARM64", else the header's number ("machine 0xF3")
    std::optional<quint64> entryPoint; // address of the first instruction run
    QList<ExecutableRegion> regions; // sections and segments; lookups prefer the smallest containing one

    struct Place
    {
        std::optional<qint64> fileOffset; // none: not in the file (outside every region, or zero-filled)
        QString region;                   // empty: outside every region
    };
    Place locate(quint64 address) const;

    struct Address
    {
        std::optional<quint64> address; // none: the bytes are not loaded (overlay, debug info, headers of ELF)
        QString region;
    };
    Address addressOf(qint64 fileOffset) const;
};

// The map of a program file, or nothing for anything else. `read(position, length)` returns
// the file's bytes there (fewer at its end).
WPLUS_CORE_EXPORT std::optional<ExecutableMap> readExecutableMap(
    const std::function<QByteArray(qint64, qint64)> &read, qint64 size);

// An address typed by the user: hexadecimal with or without "0x"/"h", also with WinDbg's
// "00000001`40001000" or "_" between digit groups; a leading "#" makes it decimal.
WPLUS_CORE_EXPORT std::optional<quint64> parseAddress(const QString &text);

} // namespace wplus
