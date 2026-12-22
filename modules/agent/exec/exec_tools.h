#pragma once

#include "core/string/ustring.h"

namespace agent {

struct ToolContext;
struct ToolResult;

// `exec.run`: run one shell command line inside the confined-process sandbox,
// with a hard timeout, captured stdout/stderr and the real exit code. Commands
// that outlive the short inline wait return a job id (status="running"); later
// `exec.run` calls carrying that job_id wait for and collect the result.
ToolResult tool_exec_run(ToolContext &p_ctx);

// Kills and joins every exec job still alive and releases its staging
// directory. Called at module teardown.
void exec_jobs_cleanup();

// Releases finished jobs nobody collected once their time-to-live passed.
// Called once per frame by the host; cheap (a single emptiness check) when no
// job is registered.
void exec_jobs_reap();

} // namespace agent