#pragma once

#include "core/string/ustring.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"
#include "core/variant/variant.h"

namespace agent {

// Immutable per-refresh projection of what AgentDock::refresh() reads from the
// host snapshot and llm state. Built once after the ui_revision early-out so
// every render pass below sees the same parsed values instead of re-reading
// nested snapshot dictionaries ad hoc.
struct DockViewState {
	uint64_t ui_revision = 0;
	String tier_signature;
	String mode;
	String mode_label;
	String work_mode_label;
	Dictionary llm_state;
	Array cards;
	Variant task_value;
	Variant work_mode_value;
	Variant tools_value;
	bool streaming = false;
};

DockViewState build_dock_view_state(const Dictionary &p_snapshot, const Dictionary &p_llm_state, const Array &p_cards);

} // namespace agent