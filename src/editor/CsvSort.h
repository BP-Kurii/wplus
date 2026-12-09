#pragma once

#include "editor/wplus_editor_export.h"

#include <QByteArray>
#include <QByteArrayView>

#include <optional>

namespace wplus::CsvSort {

// Sorts the records of a CSV text by one column, stable. The kind of the column
// decides the order: numbers by value ("1.234,50" too), dates by date (2026-11-18, 18.11.2026,
// 11/18/2026), text naturally ("Item 2" before "Item 10") without case. Empty cells go last
// in both directions. A header stays first; records may hold line breaks in quotes; the line
// endings and a missing last one are kept. nullopt if the text has no records to sort.
WPLUS_EDITOR_EXPORT std::optional<QByteArray> sort(QByteArrayView text, char separator, int column, bool descending,
                                                  bool header);

} // namespace wplus::CsvSort
