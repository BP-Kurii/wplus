#pragma once

// Runs a parsed binary template over a file. Internal to wplus_core.

#include "core/BinaryTemplate.h"
#include "core/template/Ast.h"

namespace wplus::bt {

TemplateResult execute(const Program &program, qint64 size, const BinaryTemplate::Reader &read,
                       const std::atomic_bool &cancelled, const TemplateRunOptions &options);

} // namespace wplus::bt
