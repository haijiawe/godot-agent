#pragma once

#include "core/string/ustring.h"
#include "core/templates/local_vector.h"
#include "skill/skill_scan.h"

namespace agent {

struct ToolContext;
struct ToolResult;

// The one `skill.load` tool: returns the roster, a skill body, or one auxiliary
// file inside a skill directory.
ToolResult tool_skill_load(ToolContext &p_ctx);

// One-line roster used to keep the tool description self-describing, so the
// model can discover a skill without spending a call on `list=true`.
String skill_roster_summary(const SkillScan &p_scan, int p_max_skills = 24);

} // namespace agent