#include "ui/dock/dock_view_state.h"

#include "core/string/translation_server.h"

namespace agent {

DockViewState build_dock_view_state(const Dictionary &p_snapshot, const Dictionary &p_llm_state, const Array &p_cards) {
	DockViewState view;
	view.ui_revision = uint64_t(int64_t(p_snapshot.get("ui_revision", 0)));
	view.tier_signature = String(p_snapshot.get("tier", "read-only"));
	view.llm_state = p_llm_state;
	view.cards = p_cards;
	view.streaming = String(p_llm_state.get("phase", "")) == "streaming";
	view.task_value = p_snapshot.get("task", Variant());
	view.mode = String(p_snapshot.get("mode", "unknown"));
	view.mode_label = view.mode == "editor" ? TTR("Editor") : view.mode == "game" ? TTR("Game") : TTR("Unknown Mode");
	view.work_mode_value = p_snapshot.get("work_mode", Variant());
	view.work_mode_label = TTR("Project Policy");
	if (view.work_mode_value.get_type() == Variant::DICTIONARY) {
		view.work_mode_label = String(Dictionary(view.work_mode_value).get("label", view.work_mode_label));
	}
	view.tools_value = p_snapshot.get("tools", Variant());
	return view;
}

} // namespace agent