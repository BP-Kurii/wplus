#pragma once

#include "core/wplus_core_export.h"

#include <QByteArray>
#include <QJsonValue>
#include <QString>

namespace wplus {

// Reads YAML into JSON values (OpenAPI files are often YAML). Covers
// what configuration and API description files use: block mappings and sequences (also
// "- key: value"), plain, quoted and block scalars (| and > with - and +), flow
// collections ([a, b], {a: 1}), comments, anchors and aliases (& and *), the merge key
// (<<), core types (null, booleans, integers, floats). Only the first document is read.
// Tags (!!str ...) are ignored. Returns null with `error` set for text it cannot read.
WPLUS_CORE_EXPORT QJsonValue readYaml(const QByteArray &text, QString *error = nullptr);

} // namespace wplus
