#pragma once

#include "core/wplus_core_export.h"

#include <QByteArray>
#include <QString>

namespace wplus {

// The number of tries and the first pause when the target cannot be replaced yet (Document::saveAs uses the same).
constexpr int kSaveAttempts = 5;
constexpr unsigned long kSaveRetryDelayMs = 100;

// Writes `bytes` to `path` through QSaveFile. On Windows a virus scanner or indexer that still holds the file
// just written makes the replacement fail with "access denied" for a moment, so the commit is tried again
// (100/200/400/800 ms). Creates the folder. Blocks for at most about 1.5 s.
WPLUS_CORE_EXPORT bool writeFileReplacing(const QString &path, const QByteArray &bytes, QString *error = nullptr);

} // namespace wplus
