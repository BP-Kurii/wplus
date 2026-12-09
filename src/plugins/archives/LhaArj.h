#pragma once

#include "ArchiveList.h"

// LZH/LHA (header levels 0 to 3) and ARJ archives: their files from the headers, each
// with its own packed data (stored, -lh4- to -lh7-, ARJ 1 to 4 unpack with our decoders, Lzh.h).
namespace wplus::archives {

// Whether the first bytes are an LZH header ("-lh5-" at offset 2 ...) or an ARJ main header
// (0x60 0xEA with a sound header CRC when `head` holds all of it).
bool isLzh(QByteArrayView head);
bool isArj(QByteArrayView head);

void listLzh(qint64 size, const Reader &read, ArchiveListing &listing, const std::atomic_bool &cancelled);
void listArj(qint64 size, const Reader &read, ArchiveListing &listing, const std::atomic_bool &cancelled);

} // namespace wplus::archives
