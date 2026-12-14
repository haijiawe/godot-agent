#pragma once

#include "core/string/ustring.h"

namespace agent {

struct ToolContext;
struct ToolResult;

// `exec.run`: run one shell command line inside the confined-process sandbox,
// with a hard timeout, captured stdout/stderr and the real exit code.
ToolResult tool_exec_run(ToolContext &p_ctx);

} // namespace agent