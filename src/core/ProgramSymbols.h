#pragma once

#include "core/wplus_core_export.h"

#include <QByteArray>
#include <QString>

#include <functional>
#include <optional>
#include <vector>

namespace wplus {

struct ExecutableMap;

// Names of functions and data from the exports of disassemblers: IDA's and the
// Microsoft linker's .map files, IDA's .lst listings, Ghidra's symbol table as CSV, and plain
// "address name" lists (nm, radare2, x64dbg). Shown as labels in the hex view.
struct ProgramSymbol
{
    quint64 address = 0; // virtual address
    QString name;
};

struct SymbolFile
{
    QString format; // "map", "lst", "csv", "list"
    std::vector<ProgramSymbol> symbols; // by address, one per address (the first name wins)
};

// Reads such a file. `map` resolves "0001:00000400" (section:offset in .map files without
// addresses) through the program's sections; without it those lines are skipped. Nullopt
// when nothing in the text looks like a symbol.
WPLUS_CORE_EXPORT std::optional<SymbolFile> readSymbolFile(const QByteArray &text, const ExecutableMap *map);

// The names a program file brings itself, for the disassembly: PE exports and the
// import address table ("KERNEL32.dll!CreateFileW" at each slot), ELF symbol tables (.symtab,
// .dynsym) and the GOT slots of dynamic relocations ("puts@got"), and "entry" at the entry
// point. By address, one per address. `read(position, length)` as for readExecutableMap.
WPLUS_CORE_EXPORT std::vector<ProgramSymbol> readProgramSymbols(
    const std::function<QByteArray(qint64, qint64)> &read, qint64 size, const ExecutableMap &map);

} // namespace wplus
