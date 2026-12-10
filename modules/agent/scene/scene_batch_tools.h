#pragma once

#include "core/tool.h"

namespace agent {

// Cross-scene tile/grid edits, dispatched by scene.mutate when scenes[] is
// present. The editor UndoRedo stack is scoped to one edited scene, so this
// helper saves each scene resource independently (or atomically when asked).
ToolResult scene_batch_apply(ToolContext &p_ctx);

} // namespace agent
