#pragma once

#include "core/tool.h"

namespace agent {

ToolResult tool_audio_query(ToolContext &p_ctx);
ToolResult tool_audio_mutate(ToolContext &p_ctx);
ToolResult tool_audio_playback(ToolContext &p_ctx);

// Appends a snapshot of every AudioStreamPlayer node in the edited scene.
// Returns false and fills r_failure when there is no edited scene.
bool audio_collect_players(ToolContext &p_ctx, Array &r_players, bool &r_truncated, ToolResult &r_failure);

} // namespace agent
