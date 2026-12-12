#pragma once

#include "core/wplus_core_export.h"

#include <QString>

namespace wplus {

// Paths on other computers. Reading \\server\share\x.png makes Windows sign in to that
// server with the user's account (NTLM), so a file from elsewhere could learn the user's
// password hash just by being shown. w+ reads such paths by itself (images, schemas,
// HTML export) only where the document itself lies on that computer.

// The computer of a path or file: URL when it is another one: "server" for \\server\share\x,
// \\?\UNC\server\share\x, file://server/share/x and, on Windows, //server/share/x.
// Empty for local paths (also localhost and the device paths \\?\C:\ and \\.\).
WPLUS_CORE_EXPORT QString networkHost(const QString &pathOrUrl);

// May w+ read `path` by itself for a document at `documentPath` (may be empty: not saved)?
// Local paths yes; a path on another computer only when the document lies on the same one.
WPLUS_CORE_EXPORT bool mayReadBySelf(const QString &path, const QString &documentPath);

} // namespace wplus
