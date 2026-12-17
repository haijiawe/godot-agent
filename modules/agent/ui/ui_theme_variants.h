#pragma once

namespace agent {
namespace ui_theme_variants {

// Theme type variations registered by _make_agent_theme(). Each one bundles a
// colour role that used to be re-applied with add_theme_color_override at
// every call site; nodes pick the role with set_theme_type_variation().
inline constexpr const char *kMutedText = "AgentMutedText";
inline constexpr const char *kBodyText = "AgentBodyText";
inline constexpr const char *kGhostButton = "AgentGhostButton";

} // namespace ui_theme_variants
} // namespace agent
