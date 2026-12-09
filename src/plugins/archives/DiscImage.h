#pragma once

#include "ArchiveList.h"

// Disc images: the files of an ISO 9660 file system (with Joliet's Unicode names or
// Rock Ridge's Unix names and links) or of UDF (1.02 to 2.01: Windows installation images,
// DVDs), which is preferred when both are there (Windows images show only a README in ISO
// 9660). Files are stored, so they unpack directly; files in pieces need another program.
namespace wplus::archives {

// The first bytes reach the volume descriptors at 32 KB: kDetectionHead of them.
bool isDiscImage(QByteArrayView head);

void listDiscImage(qint64 size, const Reader &read, ArchiveListing &listing, const std::atomic_bool &cancelled);

} // namespace wplus::archives
