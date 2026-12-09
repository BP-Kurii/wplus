#pragma once

#include "ArchiveList.h"

namespace wplus::archives {

// The files of a 7z archive from its header (also an encoded one: LZMA, LZMA2, BZIP2, Deflate,
// stored, after the x86 filter); an encrypted header only gives an error.
void listSevenZip(qint64 size, const Reader &read, ArchiveListing &listing, const std::atomic_bool &cancelled);

} // namespace wplus::archives
