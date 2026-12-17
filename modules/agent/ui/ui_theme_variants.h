#pragma once

#include "core/string/string_name.h"
#include "core/string/ustring.h"

namespace agent {
namespace ui_theme_variants {

// Theme type variations registered by _make_agent_theme(). Each one bundles a
// colour role that used to be re-applied with add_theme_color_override at
// every call site; nodes pick the role with set_theme_type_variation().
inline constexpr const char *kMutedText = "AgentMutedText";
inline constexpr const char *kBodyText = "AgentBodyText";
inline constexpr const char *kGhostButton = "AgentGhostButton";

// Combined role + font size variation ("AgentMuted12", "AgentBody15"), for
// nodes that used to set both a role colour and a font size override.
inline StringName role_font_variation(bool p_muted, int p_size) {
	return StringName(String(p_muted ? "AgentMuted" : "AgentBody") + itos(p_size));
}

// Font-size-only variation ("AgentSize12"), for nodes that only overrode font_size.
inline StringName font_size_variation(int p_size) {
	return StringName(String("AgentSize") + itos(p_size));
}

// BoxContainer spacing variation ("AgentGap8"), for separation overrides.
inline StringName gap_variation(int p_size) {
	return StringName(String("AgentGap") + itos(p_size));
}

} // namespace ui_theme_variants
} // namespace agent
