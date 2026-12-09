#pragma once

#include <QString>

namespace wplus {

// A structure or 010 template applied over a file in the hex view, as kept in the
// session: where its definition comes from and how it is applied.
struct AppliedStructure
{
    QString file;      // the definition's file (empty: `text`, typed in the dialog)
    QString text;      // the definition when it is not a file
    QString type;      // a type of it at `offset`; empty: the whole template run from `offset`
    qint64 offset = 0;
    bool bigEndian = false;
    bool aligned = false; // C layout: fields aligned (#pragma pack honored); 010 packs

    bool operator==(const AppliedStructure &) const = default;
};

} // namespace wplus
