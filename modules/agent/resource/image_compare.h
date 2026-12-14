#pragma once

#include "core/tool.h"

namespace agent {

// Pixel-level comparison of two images, so a UI or theme change can be judged
// against a baseline instead of a person squinting at two screenshots.
ToolResult tool_image_compare(ToolContext &p_ctx);

} // namespace agent