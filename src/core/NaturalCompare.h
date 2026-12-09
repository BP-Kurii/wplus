#pragma once

#include "core/wplus_core_export.h"

#include <QStringView>

class QCollator;

namespace wplus {

// Natural order: runs of digits by their value ("file9" before "file10", numbers before
// letters), everything else by `collator` (its case sensitivity and language). Done here
// because QCollator's numeric mode needs ICU, which Qt on Linux often lacks: it then sorts
// "file10" before "file9". Ties (leading zeros) are decided by the collator on the whole text.
WPLUS_CORE_EXPORT int naturalCompare(QStringView a, QStringView b, const QCollator &collator);

} // namespace wplus
