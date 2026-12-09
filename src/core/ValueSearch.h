#pragma once

#include "core/wplus_core_export.h"

#include <QByteArray>
#include <QString>

#include <atomic>
#include <functional>
#include <optional>
#include <vector>

namespace wplus {

// Finding numbers in binary data: integers of 1, 2, 4 or 8 bytes (signed or not) and
// floats of 4 or 8 bytes in either byte order, one value or a range, at any offset or aligned.
namespace ValueSearch {

enum class Kind { Signed, Unsigned, Float };

struct Query
{
    Kind kind = Kind::Unsigned;
    int size = 4;           // 1, 2, 4, 8 (floats: 4, 8)
    bool bigEndian = false;
    bool aligned = false;   // only offsets that are multiples of `size`
    // The range wanted, inclusive. Integers in the fields of their kind; floats in min/maxFloat.
    qint64 minSigned = 0, maxSigned = 0;
    quint64 minUnsigned = 0, maxUnsigned = 0;
    double minFloat = 0, maxFloat = 0;
};

// "42", "-7", "0x2A", "10..20", "1.5" (floats: ± a small tolerance, "1.5 +- 0.01" for another),
// "> 100" / "< 0x10" / ">= 3" / "<= 3". nullopt and `error` if it is not a value of that kind and
// size. The other fields of `query` (kind, size, order) are taken as given.
WPLUS_CORE_EXPORT std::optional<Query> parse(const QString &text, Query query, QString *error = nullptr);

struct Hit
{
    qint64 offset = 0;
    QString value; // as found, e.g. "42" or "1.5"
};

struct Result
{
    std::vector<Hit> hits;
    bool truncated = false; // stopped after `maxHits`
    bool cancelled = false;
};

using Reader = std::function<QByteArray(qint64 offset, qint64 length)>;

// Searches [from, to) of a file. A single integer is searched as its bytes (fast); ranges and
// floats are read at every (aligned) offset. `progress` gets 0..100.
WPLUS_CORE_EXPORT Result find(const Reader &read, qint64 from, qint64 to, const Query &query, const std::atomic_bool &cancelled,
                              int maxHits = 100000, const std::function<void(int)> &progress = {});

// The value of `size` bytes as the query's kind reads it ("42", "-1", "3.25").
WPLUS_CORE_EXPORT QString format(QByteArrayView bytes, const Query &query);

} // namespace ValueSearch

} // namespace wplus
