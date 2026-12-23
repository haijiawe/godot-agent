/**************************************************************************/
/*  ui_theme_variants.h                                                   */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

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
