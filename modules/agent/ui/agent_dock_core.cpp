#include "ui/agent_dock.h"
#include "ui/ui_names.h"
#include "ui/ui_detail.h"
#include "ui/ui_theme_variants.h"
#include "ui/ui_tokens.h"
#include "ui/agent_composer_input.h"
#include "ui/agent_dock_resize_handle.h"
#include "ui/agent_atmosphere_control.h"

#ifdef TOOLS_ENABLED

#include "agent_host.h"
#include "llm/message_content_util.h"
#include "core/agent_prompt.h"
#include "llm/llm_providers.h"
#include "visual/execution_presentation.h"
#include "visual/preview_service.h"

#include "core/io/json.h"
#include "core/io/http_client.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/image.h"
#include "core/io/resource.h"
#include "core/io/resource_loader.h"
#include "core/input/input_event.h"
#include "core/os/os.h"
#include "core/os/time.h"
#include "core/string/translation_server.h"
#include "core/config/project_settings.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/object/message_queue.h"
#include "core/object/script_language.h"
#include "core/templates/hash_set.h"
#include "editor/docks/filesystem_dock.h"
#include "editor/editor_data.h"
#include "editor/editor_interface.h"
#include "editor/editor_node.h"
#include "editor/export/editor_export.h"
#include "editor/gui/editor_bottom_panel.h"
#include "editor/inspector/editor_inspector.h"
#include "editor/inspector/editor_property_name_processor.h"
#include "editor/inspector/editor_resource_picker.h"
#include "editor/script/script_editor_base.h"
#include "editor/script/script_editor_plugin.h"
#include "editor/settings/editor_settings.h"
#include "editor/themes/editor_atmosphere.h"
#include "scene/gui/box_container.h"
#include "scene/gui/button.h"
#include "scene/gui/center_container.h"
#include "scene/gui/check_box.h"
#include "scene/gui/check_button.h"
#include "scene/gui/color_rect.h"
#include "scene/gui/dialogs.h"
#include "scene/gui/grid_container.h"
#include "scene/gui/item_list.h"
#include "scene/gui/label.h"
#include "scene/gui/line_edit.h"
#include "scene/gui/margin_container.h"
#include "scene/gui/menu_button.h"
#include "scene/gui/option_button.h"
#include "scene/gui/panel.h"
#include "scene/gui/panel_container.h"
#include "scene/gui/popup.h"
#include "scene/gui/progress_bar.h"
#include "scene/gui/rich_text_label.h"
#include "scene/gui/scroll_container.h"
#include "scene/gui/separator.h"
#include "scene/gui/spin_box.h"
#include "scene/gui/split_container.h"
#include "scene/gui/tab_container.h"
#include "scene/gui/text_edit.h"
#include "scene/gui/texture_button.h"
#include "scene/gui/texture_rect.h"
#include "scene/resources/image_texture.h"
#include "scene/gui/tree.h"
#include "scene/main/window.h"
#include "scene/main/node.h"
#include "scene/main/scene_tree.h"
#include "scene/main/http_request.h"
#include "scene/main/canvas_layer.h"
#include "scene/resources/animation.h"
#include "scene/resources/gradient.h"
#include "scene/resources/gradient_texture.h"
#include "scene/resources/image_texture.h"
#include "scene/resources/style_box_flat.h"
#include "scene/resources/theme.h"
#include "servers/audio/audio_server.h"
#include "servers/display/display_server.h"


namespace agent {

using namespace ui_names;
using namespace ui_tokens;
using namespace ui_detail;


Ref<Texture2D> AgentDock::_load_preview_texture_cached(const String &p_path) {
	const uint64_t mtime = FileAccess::get_modified_time(p_path);
	const int64_t size = FileAccess::get_size(p_path);
	const String key = p_path + "|" + itos(mtime) + "|" + itos(size);
	const Ref<Texture2D> *cached = preview_cache.getptr(key);
	if (cached != nullptr) {
		preview_cache_hits++;
		preview_last_width = (*cached)->get_width();
		preview_last_height = (*cached)->get_height();
		return *cached;
	}
	preview_cache_misses++;
	bool resized = false;
	const Ref<Texture2D> texture = _read_preview_texture(p_path, resized);
	if (texture.is_null()) {
		preview_skipped++;
		return Ref<Texture2D>();
	}
	if (resized) {
		preview_resized++;
	}
	preview_last_width = texture->get_width();
	preview_last_height = texture->get_height();
	if (preview_cache.size() >= kPreviewCacheMaxEntries) {
		preview_cache.clear();
		preview_cache_evictions++;
	}
	preview_cache[key] = texture;
	return texture;
}

Dictionary AgentDock::preview_cache_stats() const {
	Dictionary out;
	out["entries"] = preview_cache.size();
	out["hits"] = int64_t(preview_cache_hits);
	out["misses"] = int64_t(preview_cache_misses);
	out["evictions"] = int64_t(preview_cache_evictions);
	out["resized"] = int64_t(preview_resized);
	out["skipped"] = int64_t(preview_skipped);
	out["last_width"] = int64_t(preview_last_width);
	out["last_height"] = int64_t(preview_last_height);
	out["max_entries"] = kPreviewCacheMaxEntries;
	out["max_dimension"] = kPreviewMaxDimension;
	return out;
}

String AgentDock::_role_label(const String &p_role) {
	if (p_role == "viewer") {
		return TTR("Inspector Role");
	}
	if (p_role == "orchestrator") {
		return TTR("Orchestrator");
	}
	if (p_role == "engine-core") {
		return TTR("Engine Core");
	}
	if (p_role == "renderer") {
		return TTR("Rendering");
	}
	if (p_role == "physics") {
		return TTR("Physics");
	}
	if (p_role == "build") {
		return TTR("Build");
	}
	if (p_role == "module") {
		return TTR("Modules");
	}
	if (p_role == "patch-docs") {
		return TTR("Patch Docs");
	}
	if (p_role == "designer") {
		return TTR("Lead Designer");
	}
	if (p_role == "level") {
		return TTR("Level Designer");
	}
	if (p_role == "narrative") {
		return TTR("Narrative Designer");
	}
	if (p_role == "art") {
		return TTR("Art Lead");
	}
	if (p_role == "audio") {
		return TTR("Audio Designer");
	}
	if (p_role == "engineer") {
		return TTR("Lead Programmer");
	}
	if (p_role == "scene") {
		return TTR("Scene");
	}
	if (p_role == "script") {
		return TTR("Script");
	}
	if (p_role == "resource") {
		return TTR("Resource");
	}
	if (p_role == "ui") {
		return TTR("UI and UX Design");
	}
	if (p_role == "qa") {
		return TTR("QA");
	}
	if (p_role == "docs") {
		return TTR("Docs");
	}
	if (p_role == "combat") {
		return TTR("Combat Designer");
	}
	if (p_role == "numeric") {
		return TTR("Numeric Designer");
	}
	if (p_role == "concept") {
		return TTR("Concept Art");
	}
	if (p_role == "model-3d") {
		return TTR("3D Character");
	}
	if (p_role == "environment") {
		return TTR("3D Environment");
	}
	if (p_role == "animation") {
		return TTR("Animation");
	}
	if (p_role == "vfx") {
		return TTR("VFX");
	}
	if (p_role == "tech-art") {
		return TTR("Technical Art (TA)");
	}
	if (p_role == "performance") {
		return TTR("Performance and Compatibility QA");
	}
	if (p_role == "release") {
		return TTR("Build and Release");
	}
	if (p_role == "localization") {
		return TTR("Localization");
	}
	if (p_role == "program-lead") {
		return TTR("Lead Programmer");
	}
	if (p_role == "godot") {
		return TTR("Godot Game Development");
	}
	if (p_role == "engine-dev") {
		return TTR("Engine and Graphics Development");
	}
	if (p_role == "server") {
		return TTR("Server Development");
	}
	if (p_role == "admin") {
		return TTR("Admin");
	}
	if (p_role == "editor") {
		return TTR("Editor Role");
	}
	return p_role;
}

String AgentDock::_status_label(const String &p_status) {
	if (p_status == "queued") {
		return TTR("Queued");
	}
	if (p_status == "running") {
		return TTR("Running");
	}
	if (p_status == "planning") {
		return TTR("Planning");
	}
	if (p_status == "executing") {
		return TTR("Executing");
	}
	if (p_status == "verifying") {
		return TTR("Verifying");
	}
	if (p_status == "repairing") {
		return TTR("Repairing");
	}
	if (p_status == "streaming") {
		return TTR("Streaming");
	}
	if (p_status == "pausing") {
		return TTR("Pausing");
	}
	if (p_status == "paused") {
		return TTR("Paused");
	}
	if (p_status == "retrying") {
		return TTR("Retrying");
	}
	if (p_status == "rate_limited") {
		return TTR("Rate Limited");
	}
	if (p_status == "starting") {
		return TTR("Starting");
	}
	if (p_status == "exited") {
		return TTR("Exited");
	}
	if (p_status == "stopped") {
		return TTR("Stopped");
	}
	if (p_status == "done" || p_status == "ok" || p_status == "completed") {
		return TTR("Done");
	}
	if (p_status == "failed" || p_status == "error") {
		return TTR("Failed");
	}
	if (p_status == "timeout") {
		return TTR("Timed Out");
	}
	if (p_status == "cancelled") {
		return TTR("Cancelled");
	}
	if (p_status == "interrupted") {
		return TTR("Interrupted");
	}
	if (p_status == "waiting") {
		return TTR("Waiting");
	}
	if (p_status == "waiting_approval") {
		return TTR("Waiting for Approval");
	}
	if (p_status == "idle") {
		return TTR("Idle");
	}
	if (p_status == "pending") {
		return TTR("Pending");
	}
	if (p_status == "approved") {
		return TTR("Approved");
	}
	if (p_status == "rejected") {
		return TTR("Rejected");
	}
	if (p_status == "expired") {
		return TTR("Expired");
	}
	if (p_status == "skipped") {
		return TTR("Skipped");
	}
	if (p_status == "paused") {
		return TTR("Paused");
	}
	if (p_status == "blocked") {
		return TTR("Blocked");
	}
	if (p_status == "info") {
		return TTR("Info");
	}
	if (p_status == "unknown") {
		return TTR("Unknown");
	}
	return TTR("Unknown");
}

void AgentDock::_bind_methods() {
	ClassDB::bind_method(D_METHOD("refresh", "snapshot"), &AgentDock::refresh);
}

void AgentDock::_select_workbench_tab(int p_index) {
	if (tabs == nullptr || p_index < 0 || p_index >= tabs->get_tab_count()) {
		return;
	}
	if (card_dialog != nullptr) {
		card_dialog->hide();
	}
	_hide_artifact_preview();
	_close_workbench();
	tabs->set_current_tab(p_index);
}

void AgentDock::_on_workbench_tab_changed(int p_index) {
	for (int i = 0; i < workbench_nav_buttons.size(); i++) {
		Button *button = workbench_nav_buttons[i];
		if (button != nullptr) {
			button->set_pressed_no_signal(i == p_index);
		}
	}
	if (workbench_context_bar != nullptr) {
		workbench_context_bar->set_visible(p_index != 0);
		if (p_index != 0) {
			// The bar is hidden on the chat tab. Container layout skips hidden
			// children and does not re-sort on show, so force one sort pass;
			// otherwise the bar keeps its minimum width instead of filling the dock.
			Container *parent_container = Object::cast_to<Container>(workbench_context_bar->get_parent_control());
			if (parent_container != nullptr) {
				parent_container->notification(Container::NOTIFICATION_SORT_CHILDREN);
			}
		}
	}
	if (p_index == 0) {
		_refresh_game_context();
	}
}

void AgentDock::_toggle_chat_history() {
	if (history_overlay == nullptr || chat_sidebar_panel == nullptr) {
		return;
	}
	const bool show = !history_overlay->is_visible();
	if (show) {
		// History belongs to the conversation; reveal it where the user can see
		// it instead of toggling an invisible strip behind another surface.
		_close_workbench();
		_select_workbench_tab(0);
	}
	history_overlay->set_visible(show);
	chat_sidebar_panel->set_visible(show);
}

void AgentDock::_close_chat_history() {
	if (history_overlay != nullptr) {
		history_overlay->set_visible(false);
	}
	if (chat_sidebar_panel != nullptr) {
		chat_sidebar_panel->set_visible(false);
	}
}

void AgentDock::_on_history_scrim_input(const Ref<InputEvent> &p_event) {
	Ref<InputEventMouseButton> mouse_button = p_event;
	if (mouse_button.is_valid() && mouse_button->is_pressed() &&
			mouse_button->get_button_index() == MouseButton::LEFT) {
		_close_chat_history();
	}
}

void AgentDock::_on_team_scrim_input(const Ref<InputEvent> &p_event) {
	Ref<InputEventMouseButton> mouse_button = p_event;
	if (mouse_button.is_valid() && mouse_button->is_pressed() &&
			mouse_button->get_button_index() == MouseButton::LEFT) {
		_close_workbench();
	}
}

void AgentDock::unhandled_key_input(const Ref<InputEvent> &p_event) {
	Ref<InputEventKey> key = p_event;
	if (!key.is_valid() || !key->is_pressed() || key->is_echo() ||
			key->get_keycode() != Key::ESCAPE) {
		return;
	}
	if (history_overlay != nullptr && history_overlay->is_visible()) {
		_close_chat_history();
		get_viewport()->set_input_as_handled();
		return;
	}
	if (team_overlay != nullptr && team_overlay->is_visible()) {
		_close_workbench();
		get_viewport()->set_input_as_handled();
	}
}

void AgentDock::_refresh_session_meta() {
	if (session_meta_label == nullptr) {
		return;
	}
	const String scene = game_context_scene != nullptr
			? game_context_scene->get_text()
			: TTR("No scene open");
	String changes;
	if (changes_label != nullptr) {
		changes = changes_label->get_text().strip_edges();
	}
	if (changes.is_empty()) {
		changes = TTR("No changes yet");
	}
	session_meta_label->set_text(scene);
	session_meta_label->set_tooltip_text(scene + String::utf8(" · ") + changes);
}

void AgentDock::_refresh_chat_view_button() {
	if (chat_view_button == nullptr) {
		return;
	}
	const String view_label = chat_view_mode == "compact" ? TTR("Compact")
			: chat_view_mode == "detailed" ? TTR("Detailed")
			: chat_view_mode == "verbose" ? TTR("Verbose")
										 : TTR("Standard");
	chat_view_button->set_text(view_label);
	chat_view_button->set_tooltip_text(vformat(
			TTR("Transcript detail: %s. Click to cycle Compact, Standard, Detailed, Verbose. Verbose shows thinking and every tool step."),
			view_label));
}

void AgentDock::_relocalize_static_chrome() {
	// Some labels are created before the editor translation catalog is ready.
	// Reapply the composed labels once the dock is in the tree so they do not
	// stay in English while the rest of the editor is Chinese.
	_refresh_chat_view_button();
	AgentHost *host = AgentHost::get_singleton();
	if (host != nullptr) {
		Dictionary snapshot = host->get_snapshot();
		_refresh_tier_button(String(snapshot.get("tier", "read-only")));
	}
	_refresh_game_context();
	_refresh_session_meta();
}

void AgentDock::_notification(int p_what) {
	EditorDock::_notification(p_what);
	if (p_what == NOTIFICATION_READY) {
		callable_mp(this, &AgentDock::_relocalize_static_chrome).call_deferred();
		callable_mp(this, &AgentDock::_restore_dock_width).call_deferred();
	}
	if (p_what == NOTIFICATION_TRANSLATION_CHANGED) {
		// Reapply composed labels (tier button, view button, context bar) once the
		// switch settles, instead of polling TTR from the process callback.
		callable_mp(this, &AgentDock::_relocalize_static_chrome).call_deferred();
	}
	if (p_what == NOTIFICATION_PROCESS) {
		// Relative queue/activity times are a live surface. Rebuild nothing;
		// only repaint the existing time labels once per second so scroll,
		// focus and open menus stay where the user left them.
		const uint64_t now_ms = OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_msec() : 0;
		// The running indicator's clock is the only part that must move while a
		// turn streams: repaint the elapsed suffix in place, never the transcript.
		if (chat_status_live && chat_status != nullptr && chat_run_started_ms != 0 && now_ms >= status_hold_ms &&
				(chat_status_tick_ms == 0 || now_ms >= chat_status_tick_ms + 1000)) {
			chat_status_tick_ms = now_ms;
			chat_status->set_text(chat_status_base + String::utf8(" · ") +
					_run_elapsed_label(now_ms - chat_run_started_ms));
		}
		if (workbench_surface != nullptr && workbench_surface->is_visible() &&
				(workbench_time_refresh_ms == 0 || now_ms >= workbench_time_refresh_ms + 1000)) {
			workbench_time_refresh_ms = now_ms;
			_refresh_workbench_relative_times();
		}
		_update_dock_resize_handle_rect();
		if (region_labels_overlay != nullptr && region_labels_overlay->is_visible() &&
				(region_labels_refresh_ms == 0 || now_ms >= region_labels_refresh_ms + 150)) {
			region_labels_refresh_ms = now_ms;
			_update_region_labels();
		}
	}
	if (p_what == NOTIFICATION_RESIZED) {
		const bool compact = get_size().x < 320;
		if (chat_model_button != nullptr) {
			chat_model_button->set_visible(!compact);
		}
		if (game_context_bar != nullptr) {
			game_context_bar->set_visible(!compact);
		}
		Control *action_menu = Object::cast_to<Control>(find_child("ChatActionMenu", true, false));
		if (action_menu != nullptr) {
			action_menu->set_visible(!compact);
		}
		if (chat_empty != nullptr) {
			Node *grid_node = chat_empty->find_child("ChatEmptyGrid", true, false);
			GridContainer *empty_grid = Object::cast_to<GridContainer>(grid_node);
			if (empty_grid != nullptr) {
				empty_grid->set_columns(get_size().x < 460 ? 1 : 2);
			}
		}
		if (artifact_drop_overlay != nullptr && artifact_drop_overlay->is_visible()) {
			_update_artifact_drop_overlay();
		}
		if (chat_model_popup != nullptr && chat_model_popup->is_visible()) {
			callable_mp(this, &AgentDock::_place_chat_model_popup).call_deferred();
		}
		if (region_labels_overlay != nullptr && region_labels_overlay->is_visible()) {
			_update_region_labels();
		}
	}
	if (p_what == NOTIFICATION_DRAG_BEGIN) {
		const Variant drag_data = get_viewport() != nullptr ? get_viewport()->gui_get_drag_data() : Variant();
		_show_artifact_drop_overlay(_can_drop_artifact(Vector2(), drag_data), drag_data);
	}
	if (p_what == NOTIFICATION_DRAG_END) {
		_show_artifact_drop_overlay(false);
	}
	if (p_what == EditorSettings::NOTIFICATION_EDITOR_SETTINGS_CHANGED) {
		EditorSettings *settings = EditorSettings::get_singleton();
		if (settings != nullptr &&
				settings->check_changed_settings_in_group("interface/theme/atmosphere")) {
			// Changing the global theme in Editor Settings must also release the
			// legacy agent-only key, otherwise the migration fallback would keep
			// restoring the old animated theme on the next launch.
			const String global_style = EditorAtmosphere::normalize_style(
					String(settings->get_setting("interface/theme/atmosphere")));
			if (global_style == "graphite") {
				settings->set_setting("agent/ui/theme", "graphite");
			}
		}
		if (settings != nullptr &&
				(settings->check_changed_settings_in_group("interface/theme/atmosphere") ||
						settings->check_changed_settings_in_group("agent/ui/theme"))) {
			const String style_id = EditorAtmosphere::current_style();
			if (_agent_theme_id(ui_theme_id) != style_id) {
				_apply_ui_theme(_agent_theme_index(style_id), false);
			}
		}
	}
}

void AgentDock::_update_team_columns() {
	if (agents_roster_cards == nullptr) {
		return;
	}
	// Two columns keep the dock readable; a large/free window has enough room
	// for four, otherwise every role card turns into a mostly empty strip.
	const int width = int(agents_roster_cards->get_size().x);
	const int columns = width >= 1000 ? 4 : (width >= 760 ? 3 : 2);
	if (agents_roster_cards->get_columns() != columns) {
		agents_roster_cards->set_columns(columns);
	}
}

void AgentDock::_update_dock_resize_handle_rect() {
	if (dock_resize_handle == nullptr) {
		return;
	}
	const bool should_show = is_visible_in_tree();
	if (dock_resize_handle->is_visible() != should_show) {
		dock_resize_handle->set_visible(should_show);
	}
	if (!should_show) {
		return;
	}
	const Vector2 target_pos = get_global_rect().position;
	const Size2 target_size(6.0f, MAX(24.0f, get_size().y));
	if (dock_resize_handle->get_position() != target_pos) {
		dock_resize_handle->set_position(target_pos);
	}
	if (dock_resize_handle->get_size() != target_size) {
		dock_resize_handle->set_size(target_size);
	}
}

void AgentDock::_on_dock_resize_handle_input(const Ref<InputEvent> &p_event) {
	Ref<InputEventMouseButton> button = p_event;
	if (button.is_valid() && button->get_button_index() == MouseButton::LEFT) {
		AgentDockResizeHandle *handle = static_cast<AgentDockResizeHandle *>(dock_resize_handle);
		if (button->is_pressed()) {
			if (button->is_double_click()) {
				dock_resize_dragging = false;
				if (handle != nullptr) {
					handle->dragging = false;
					handle->queue_redraw();
				}
				_apply_dock_width(float(kAgentDockWidthDefault));
				return;
			}
			dock_resize_dragging = true;
			dock_resize_start_x = button->get_global_position().x;
			dock_resize_start_width = get_size().x;
			if (handle != nullptr) {
				handle->dragging = true;
				handle->queue_redraw();
			}
		} else if (dock_resize_dragging) {
			dock_resize_dragging = false;
			if (handle != nullptr) {
				handle->dragging = false;
				handle->queue_redraw();
			}
		}
		return;
	}
	Ref<InputEventMouseMotion> motion = p_event;
	if (dock_resize_dragging && motion.is_valid()) {
		const float moved = dock_resize_start_x - motion->get_global_position().x;
		_apply_dock_width(dock_resize_start_width + moved);
	}
}

void AgentDock::_apply_dock_width(float p_width, bool p_persist) {
	const int target = CLAMP(int(Math::round(p_width)), kAgentDockWidthMin, kAgentDockWidthMax);
	SplitContainer *main_hsplit = nullptr;
	Node *cursor = get_parent();
	while (cursor != nullptr) {
		if (String(cursor->get_name()) == "DockHSplitMain") {
			main_hsplit = Object::cast_to<SplitContainer>(cursor);
			break;
		}
		cursor = cursor->get_parent();
	}
	if (main_hsplit != nullptr) {
		Node *branch = this;
		while (branch->get_parent() != nullptr && branch->get_parent() != main_hsplit) {
			branch = branch->get_parent();
		}
		int dragger = -1;
		Control *branch_control = Object::cast_to<Control>(branch);
		if (branch_control != nullptr) {
			PackedInt32Array offsets = main_hsplit->get_split_offsets();
			// The right dock column is the final slot; its split offset is always
			// the last boundary, even when the left dock column is hidden.
			dragger = offsets.size() - 1;
			if (dragger >= 0) {
				// Move the boundary by the observed delta so the right column lands
				// on the requested width regardless of the other dock slots.
				Control *slot = Object::cast_to<Control>(get_parent());
				const int chrome = slot != nullptr ? MAX(0, int(Math::round(slot->get_size().x - get_size().x))) : 0;
				const int current_column = int(Math::round(branch_control->get_size().x));
				const int delta = (target + chrome) - current_column;
				offsets.write[dragger] = offsets[dragger] - delta;
				main_hsplit->set_split_offsets(offsets);
				main_hsplit->clamp_split_offset(dragger);
			}
		}
	}
	if (p_persist) {
		EditorSettings *settings = EditorSettings::get_singleton();
		if (settings != nullptr) {
			settings->set_setting("agent/ui/dock_width", target);
		}
	}
}

void AgentDock::_restore_dock_width() {
	int width = kAgentDockWidthDefault;
	EditorSettings *settings = EditorSettings::get_singleton();
	if (settings != nullptr && settings->has_setting("agent/ui/dock_width")) {
		width = int(settings->get_setting("agent/ui/dock_width"));
	}
	_apply_dock_width(float(width), false);
	_update_dock_resize_handle_rect();
}

void AgentDock::_ensure_region_labels_overlay() {
	if (region_labels_overlay != nullptr) {
		return;
	}
	EditorNode *editor = EditorNode::get_singleton();
	if (editor == nullptr || editor->get_gui_base() == nullptr) {
		return;
	}
	Control *gui = editor->get_gui_base();
	Control *overlay = memnew(Control);
	overlay->set_name(kAgentRegionLabelsOverlay);
	overlay->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	overlay->set_z_index(50);
	gui->add_child(overlay);
	overlay->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	overlay->set_visible(false);
	region_labels_overlay = overlay;

	const String panel_names[4] = {
		"RegionLabelEditorLeft",
		"RegionLabelEditorCenter",
		"RegionLabelEditorBottom",
		"RegionLabelAgentRight",
	};
	const String badge_names[4] = {
		"RegionLabelTextEditorLeft",
		"RegionLabelTextEditorCenter",
		"RegionLabelTextEditorBottom",
		"RegionLabelTextAgentRight",
	};
	const String badge_texts[4] = {
		TTR("Editor region - Scene / Files"),
		TTR("Editor region - 3D / Script / Game"),
		TTR("Editor region - Output / Debugger"),
		TTR("Agent dock - Chat / Approval / Input"),
	};
	const Color outline = Color(0.36f, 0.61f, 1.0f);
	const Color agent_outline(0.89f, 0.29f, 0.49f);
	for (int i = 0; i < 4; i++) {
		const Color tint = i == 3 ? agent_outline : outline;
		Panel *panel = memnew(Panel);
		panel->set_name(panel_names[i]);
		panel->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		panel->add_theme_style_override("panel",
				_agent_stylebox(Color(tint.r, tint.g, tint.b, 0.045f), Color(tint.r, tint.g, tint.b, 0.72f), 0, 0, 2));
		overlay->add_child(panel);
		region_label_panels.push_back(panel);

		Panel *badge_bg = memnew(Panel);
		badge_bg->set_name(badge_names[i] + "Bg");
		badge_bg->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		badge_bg->add_theme_style_override("panel",
				_agent_stylebox(Color(0.045f, 0.052f, 0.065f, 0.92f), Color(tint.r, tint.g, tint.b, 0.86f), 4, 0, 1));
		overlay->add_child(badge_bg);
		region_label_badge_bgs.push_back(badge_bg);

		Label *badge = memnew(Label);
		badge->set_name(badge_names[i]);
		badge->set_text(badge_texts[i]);
		badge->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		badge->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		badge->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
		badge->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
		badge->add_theme_color_override("font_color", Color(tint.r, tint.g, tint.b, 0.98f).lerp(kWhite, 0.55f));
		overlay->add_child(badge);
		region_label_badges.push_back(badge);
	}
}

void AgentDock::_set_region_labels_visible(bool p_visible) {
	if (p_visible) {
		_ensure_region_labels_overlay();
		if (region_labels_overlay == nullptr) {
			return;
		}
	}
	region_labels_visible = p_visible;
	if (region_labels_overlay != nullptr) {
		region_labels_overlay->set_visible(p_visible);
		if (p_visible) {
			region_labels_refresh_ms = 0;
			_update_region_labels();
		}
	}
	if (region_labels_toggle != nullptr) {
		region_labels_toggle->set_pressed_no_signal(p_visible);
		region_labels_toggle->set_tooltip_text(p_visible ? TTR("Hide region labels") : TTR("Show region labels"));
	}
	if (header_more != nullptr) {
		PopupMenu *popup = header_more->get_popup();
		const int index = popup->get_item_index(11);
		if (index >= 0) {
			popup->set_item_checked(index, p_visible);
		}
	}
}

void AgentDock::_toggle_region_labels() {
	_set_region_labels_visible(!region_labels_visible);
}

void AgentDock::_update_region_labels() {
	if (region_labels_overlay == nullptr || !region_labels_overlay->is_visible()) {
		return;
	}
	Control *parent = Object::cast_to<Control>(region_labels_overlay->get_parent());
	if (parent == nullptr) {
		return;
	}
	region_labels_overlay->set_position(Vector2());
	region_labels_overlay->set_size(parent->get_size());
	const Vector2 origin = region_labels_overlay->get_global_position();

	Rect2 rects[4];
	bool has_rect[4] = { false, false, false, false };

	Node *main_hsplit = parent->find_child("DockHSplitMain", true, false);
	if (main_hsplit != nullptr) {
		Rect2 left_union;
		bool left_any = false;
		const char *left_names[2] = { "DockVSplitLeftL", "DockVSplitLeftR" };
		for (int i = 0; i < 2; i++) {
			Control *left = Object::cast_to<Control>(main_hsplit->find_child(left_names[i], true, false));
			if (left == nullptr || !left->is_visible_in_tree()) {
				continue;
			}
			const Rect2 r = left->get_global_rect();
			if (r.size.x < 20.0f || r.size.y < 20.0f) {
				continue;
			}
			if (!left_any) {
				left_union = r;
				left_any = true;
			} else {
				const float min_x = MIN(left_union.position.x, r.position.x);
				const float min_y = MIN(left_union.position.y, r.position.y);
				const float max_x = MAX(left_union.position.x + left_union.size.x, r.position.x + r.size.x);
				const float max_y = MAX(left_union.position.y + left_union.size.y, r.position.y + r.size.y);
				left_union = Rect2(min_x, min_y, max_x - min_x, max_y - min_y);
			}
		}
		if (left_any) {
			rects[0] = Rect2(left_union.position - origin, left_union.size);
			has_rect[0] = true;
		}

		Control *center = Object::cast_to<Control>(main_hsplit->find_child("DockVSplitCenter", true, false));
		Control *bottom = nullptr;
		if (EditorNode::get_singleton() != nullptr && EditorNode::get_singleton()->get_bottom_panel() != nullptr) {
			bottom = Object::cast_to<Control>(EditorNode::get_singleton()->get_bottom_panel());
		}
		Rect2 bottom_rect;
		bool bottom_valid = bottom != nullptr && bottom->is_visible_in_tree() &&
				bottom->get_global_rect().size.y > 20.0f && bottom->get_global_rect().size.x > 20.0f;
		if (bottom_valid) {
			bottom_rect = bottom->get_global_rect();
			rects[2] = Rect2(bottom_rect.position - origin, bottom_rect.size);
			has_rect[2] = true;
		}
		if (center != nullptr && center->is_visible_in_tree()) {
			Rect2 center_rect = center->get_global_rect();
			if (bottom_valid && bottom_rect.position.y > center_rect.position.y &&
					bottom_rect.position.y < center_rect.position.y + center_rect.size.y) {
				center_rect.size.y = bottom_rect.position.y - center_rect.position.y;
			}
			if (center_rect.size.x > 20.0f && center_rect.size.y > 20.0f) {
				rects[1] = Rect2(center_rect.position - origin, center_rect.size);
				has_rect[1] = true;
			}
		}
	}
	if (is_visible_in_tree()) {
		const Rect2 self_rect = get_global_rect();
		rects[3] = Rect2(self_rect.position - origin, self_rect.size);
		has_rect[3] = self_rect.size.x > 20.0f && self_rect.size.y > 20.0f;
	}

	for (int i = 0; i < 4 && i < region_label_panels.size() && i < region_label_badges.size() && i < region_label_badge_bgs.size(); i++) {
		Control *panel = region_label_panels[i];
		Control *badge_bg = region_label_badge_bgs[i];
		Label *badge = region_label_badges[i];
		if (panel == nullptr || badge_bg == nullptr || badge == nullptr) {
			continue;
		}
		if (!has_rect[i] || rects[i].size.x < 30.0f || rects[i].size.y < 24.0f) {
			panel->set_visible(false);
			badge_bg->set_visible(false);
			badge->set_visible(false);
			continue;
		}
		panel->set_visible(true);
		panel->set_position(rects[i].position);
		panel->set_size(rects[i].size);
		const Ref<Font> badge_font = badge->get_theme_font("font");
		const float text_width = badge_font.is_valid()
				? badge_font->get_string_size(badge->get_text(), HORIZONTAL_ALIGNMENT_LEFT, -1, 10).x
				: 180.0f;
		const float max_width = MAX(60.0f, rects[i].size.x - 20.0f);
		const float badge_width = MIN(MAX(140.0f, text_width * 1.2f + 24.0f), max_width);
		const Vector2 badge_pos = rects[i].position + Vector2(10, 8);
		badge_bg->set_visible(true);
		badge_bg->set_position(badge_pos);
		badge_bg->set_size(Size2(badge_width, 24.0f));
		badge->set_visible(true);
		badge->set_position(badge_pos + Vector2(8, 2));
		badge->set_size(Size2(badge_width - 16.0f, 20.0f));
	}
}


void AgentDock::_capture_run_resource_baseline(const Dictionary &p_state) {
	run_resource_baseline.clear();
	const Array resources = p_state.get("resources", Array());
	for (int i = 0; i < resources.size(); i++) {
		if (resources[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary resource = resources[i];
		if (String(resource.get("action", "")) == "write") {
			run_resource_baseline[String(resource.get("path", ""))] = int(resource.get("count", 1));
		}
	}
}

void AgentDock::refresh(const Dictionary &p_snapshot) {
	if (status_label == nullptr) {
		return;
	}
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary llm_state = host->llm_state();
	const Dictionary context_state = llm_state.get("context", Dictionary());
	// A streaming refresh only needs the transcript. Snapshotting the whole
	// edited scene every 100 ms would cost more than the tokens it displays.
	const bool streaming_refresh = String(llm_state.get("phase", "")) == "streaming";
	if (!streaming_refresh && (tabs == nullptr || tabs->get_current_tab() == 0)) {
		_refresh_game_context();
	}
	const Array cards = host->llm_cards();
	const Array pending_approvals = host->llm_pending_approvals();
	const String chats_signature = String::num_uint64(_variant_fingerprint(host->llm_chats()));
	const String subagents_signature = String::num_uint64(_variant_fingerprint(host->llm_subagents(host->chat_active_id())));
	const String team_signature = String::num_uint64(_variant_fingerprint(host->team_policy_state())) + "|" +
			String::num_uint64(_variant_fingerprint(host->chat_team_roles(host->chat_active_id())));
	const String work_mode_signature = String::num_uint64(_variant_fingerprint(host->work_mode_state()));
	// The "Recent chat" line is read from llm_history(), but nothing in the state
	// counters tracks a committed message: the assistant reply lands in history
	// after the run flips to idle, so a signature built from phase/counters alone
	// can miss it and leave the bar showing the user's goal forever. Length of the
	// tail message is enough to notice the append without hashing the transcript.
	const Array history_now = host->llm_history();
	int history_tail_chars = 0;
	if (!history_now.is_empty() && history_now[history_now.size() - 1].get_type() == Variant::DICTIONARY) {
		history_tail_chars = String(Dictionary(history_now[history_now.size() - 1]).get("content", "")).length();
	}
	const String history_signature = vformat("%d|%d", history_now.size(), history_tail_chars);
	const String tier_signature = String(p_snapshot.get("tier", "read-only"));
	const String signature = vformat("%s|%d|%d|%d|%d|%d|%s|%s|%s|%d|%d|%d|%s|%s|%s|%s|%s|%s|%s|%s",
			String(llm_state.get("phase", "")),
			int(llm_state.get("step_count", 0)),
			int(llm_state.get("tool_call_count", 0)),
			String(llm_state.get("assistant_text", "")).length(),
			int(llm_state.get("messages", 0)),
			int(llm_state.get("retry_count", 0)),
			String(llm_state.get("status", "")),
			String(llm_state.get("chat_id", "")),
			String::num_uint64(_variant_fingerprint(llm_state.get("pending_approval", Dictionary()))),
			int(context_state.get("used_tokens", 0)),
			int(context_state.get("dropped_messages", 0)),
			int(context_state.get("budget_tokens", 0)),
			String::num_uint64(_cards_fingerprint(cards)),
			String::num_uint64(_variant_fingerprint(llm_state.get("trace", Array()))),
			String::num_uint64(_variant_fingerprint(llm_state.get("cost", Dictionary()))),
			String::num_uint64(_variant_fingerprint(pending_approvals)),
			chats_signature,
			team_signature,
			subagents_signature,
			work_mode_signature) + "|" + tier_signature + "|" + history_signature;
	// The permission label is built from TTR at refresh time, so it has to be
	// re-applied even when the snapshot itself is unchanged; otherwise a locale
	// switch leaves the first (possibly English) rendering in place forever.
	_refresh_tier_button(tier_signature);
	const uint64_t calls = uint64_t(int64_t(p_snapshot.get("call_count", 0)));
	const Variant task_value = p_snapshot.get("task", Variant());
	const String task_signature = task_value.get_type() == Variant::DICTIONARY ? String::num_uint64(_variant_fingerprint(task_value)) : String();
	if (has_snapshot && calls == shown_calls && signature == last_llm_signature && task_signature == last_task_signature) {
		return;
	}
	has_snapshot = true;
	shown_calls = calls;
	last_llm_signature = signature;
	last_task_signature = task_signature;

	const String mode = p_snapshot.get("mode", "unknown");
	const String mode_label = mode == "editor" ? TTR("Editor") : mode == "game" ? TTR("Game") : TTR("Unknown Mode");
	const Variant work_mode_value = p_snapshot.get("work_mode", Variant());
	String work_mode_label = TTR("Project Policy");
	if (work_mode_value.get_type() == Variant::DICTIONARY) {
		work_mode_label = String(Dictionary(work_mode_value).get("label", work_mode_label));
	}
	status_label->set_text(vformat(TTR("Online | %s | %s"), mode_label, work_mode_label));
	status_label->add_theme_color_override("font_color", Color(0.48f, 0.84f, 0.60f));
	const Variant tools_value = p_snapshot.get("tools", Variant());
	if (tools_value.get_type() == Variant::ARRAY) {
		const Array tools = tools_value;
		tools_label->set_text(vformat(TTR("Tools %d"), tools.size()));
	}
	if (work_mode_badge != nullptr && work_mode_value.get_type() == Variant::DICTIONARY) {
		const Dictionary work_mode_info = work_mode_value;
		const String label = String(work_mode_info.get("label", TTR("Project Policy")));
		work_mode_badge->set_text(label);
		const String description = String(work_mode_info.get("description", ""));
		work_mode_badge->set_tooltip_text(description.is_empty() ? label : description);
	}

	_render_chat(host);
	_render_workbench_context(host);
	_render_approvals(host);
	_render_resources(host);
	_render_subagents(host);
	_render_context(host);
	if (task_value.get_type() == Variant::DICTIONARY) {
		const Dictionary task = task_value;
		_render_tasks(task);
	} else {
		_render_tasks(Dictionary());
	}

	if (activity_view != nullptr) {
		activity_view->clear();
		activity_lines.clear();
		const Array journal_events = host->llm_journal(120, host->chat_active_id());
		const Dictionary journal_state = host->llm_journal_state(host->chat_active_id());
		if (!journal_events.is_empty()) {
			activity_view->add_text(vformat(TTR("Turn Journal | %d events | %d turns\n"),
					int(journal_state.get("records", journal_events.size())),
					int(journal_state.get("latest_turn", 0))));
			for (int i = 0; i < journal_events.size(); i++) {
				if (journal_events[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary record = journal_events[i];
				const String type = String(record.get("type", ""));
				const Dictionary data = record.get("data", Dictionary());
				String label = type;
				String detail;
				Color color = Color(0.68f, 0.72f, 0.78f);
				const String call_id = String(data.get("call_id", ""));
				if (type == "turn/start") {
					label = TTR("Turn start");
					detail = vformat(TTR("prompt %d chars | images %d | plan %s"),
							int(data.get("prompt_chars", 0)), int(data.get("images", 0)),
							bool(data.get("plan_only", false)) ? TTR("yes") : TTR("no"));
				} else if (type == "request/start") {
					label = TTR("Request");
					detail = vformat(TTR("%s | messages %d | tools %d | ~%d tokens"),
							String(data.get("model", "?")), int(data.get("messages", 0)),
							int(data.get("tools", 0)),
							int(Dictionary(data.get("context", Dictionary())).get("used_tokens", 0)));
					color = kInfoBlueMid;
				} else if (type == "assistant/message") {
					label = TTR("Assistant");
					detail = vformat(TTR("%d chars | think %d | tool calls %d"),
							int(data.get("chars", 0)), int(data.get("reasoning_chars", 0)),
							int(data.get("tool_calls", 0)));
				} else if (type == "tool/call") {
					label = TTR("Tool call");
					detail = String(data.get("name", "?"));
					const String preview = String(data.get("args_preview", ""));
					if (!preview.is_empty()) {
						detail += " | " + _shorten(preview.replace("\n", " "), 120);
					}
					color = Color(0.62f, 0.84f, 0.68f);
				} else if (type == "tool/result") {
					label = TTR("Tool result");
					detail = vformat(TTR("%s | %s | %s | %d ms"),
							String(data.get("tool", "?")),
							bool(data.get("ok", false)) ? TTR("Success") : TTR("Failed"),
							String(data.get("code", "-")), int64_t(data.get("elapsed_ms", 0)));
					color = bool(data.get("ok", false)) ? kOkGreenSoft : Color(1, 0.5f, 0.5f);
				} else if (type == "approval/asked") {
					label = TTR("Approval asked");
					detail = vformat(TTR("%s | %s | expires %d ms"), String(data.get("tool", "?")),
							String(data.get("action", "write")), int(data.get("expires_in_ms", 0)));
					color = Color(1.0f, 0.75f, 0.35f);
				} else if (type == "approval/decided") {
					label = TTR("Approval decided");
					detail = vformat(TTR("%s | %s | %s"), String(data.get("tool", "?")),
							bool(data.get("approved", false)) ? TTR("approved") : TTR("rejected"),
							String(data.get("actor", "user")));
					color = bool(data.get("approved", false)) ? kOkGreenSoft : Color(1, 0.5f, 0.5f);
				} else if (type == "retry/scheduled" || type == "retry/started") {
					label = type == "retry/scheduled" ? TTR("Retry scheduled") : TTR("Retry started");
					detail = type == "retry/scheduled"
							? vformat(TTR("attempt %d | %d ms | %s"), int(data.get("attempt", 0)),
									int(data.get("delay_ms", 0)), _error_message_label(String(data.get("reason", ""))))
							: vformat(TTR("attempt %d | %s"), int(data.get("attempt", 0)), String(data.get("model", "?")));
					color = Color(1.0f, 0.72f, 0.36f);
				} else if (type == "context/runtime") {
					label = TTR("Runtime context");
					detail = vformat(TTR("%d chars | %d sections"), int(data.get("chars", 0)),
							Array(data.get("sections", Array())).size());
					color = Color(0.62f, 0.72f, 0.9f);
				} else if (type == "context/compacted") {
					label = TTR("Compacted");
					detail = vformat(TTR("%d messages | %d pruned | %d pinned | digest %d chars"),
							int(data.get("dropped_messages", 0)), int(data.get("pruned_tools", 0)),
							int(data.get("pinned_messages", 0)), int(data.get("digest_chars", 0)));
					color = Color(0.72f, 0.64f, 0.92f);
				} else if (type == "step/end") {
					label = TTR("Step end");
					detail = vformat(TTR("%s | %d/%d tokens | %d ms"), String(data.get("status", "?")),
							int(data.get("prompt_tokens", 0)), int(data.get("completion_tokens", 0)),
							int64_t(data.get("latency_ms", 0)));
				} else if (type == "turn/end") {
					label = TTR("Turn end");
					detail = vformat(TTR("%s | %d steps | %d tools"), String(data.get("status", "?")),
							int(data.get("steps", 0)), int(data.get("tool_calls", 0)));
					color = Color(0.68f, 0.74f, 0.84f);
				} else if (type == "session/repair") {
					label = TTR("Recovered");
					detail = vformat(TTR("%d tool results closed as outcome_unknown"), int(data.get("results", 0)));
					color = Color(1.0f, 0.65f, 0.35f);
				}
				const int line_start = activity_view->get_line_count();
				activity_view->push_color(color);
				activity_view->add_text(vformat(TTR("#%d T%d.S%d | %s | %s\n"),
						int(record.get("seq", 0)), int(record.get("turn", 0)),
						int(record.get("step", 0)), label, detail));
				activity_view->pop();
				if (!call_id.is_empty()) {
					activity_lines[call_id] = line_start;
				}
			}
			activity_view->add_text("\n");
		} else {
			activity_view->add_text(TTR("Turn Journal | no events persisted yet\n\n"));
		}
		const Array trace = llm_state.get("trace", Array());
		const Dictionary cost = llm_state.get("cost", Dictionary());
		if (!trace.is_empty()) {
			activity_view->add_text(vformat(TTR("Turn Trace | %d turns | tokens %d/%d | cost $%.6f\n"),
					trace.size(), int(cost.get("prompt_tokens", 0)), int(cost.get("completion_tokens", 0)),
					double(cost.get("cost_usd", 0.0))));
			for (int i = 0; i < trace.size(); i++) {
				if (trace[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary entry = trace[i];
				activity_view->add_text(vformat(TTR("  Turn %d | %s | %d/%d tokens | tools %d | %d ms | $%.6f\n"),
						int(entry.get("round", i + 1)), _status_label(String(entry.get("status", "?"))),
						int(entry.get("prompt_tokens", 0)), int(entry.get("completion_tokens", 0)),
						int(entry.get("tool_calls", 0)), int(entry.get("latency_ms", 0)),
						double(entry.get("cost_usd", 0.0))));
			}
			activity_view->add_text("\n");
		}
		const Array recent_calls = host->get_recent_calls(64, host->chat_active_id());
		activity_view->add_text(vformat(TTR("%s | calls %d | recent %d\n\n"),
				_session_display_label(String(p_snapshot.get("session_id", "?"))), int(p_snapshot.get("call_count", 0)), recent_calls.size()));
		if (!recent_calls.is_empty()) {
			for (int i = 0; i < recent_calls.size(); i++) {
				if (recent_calls[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary call = recent_calls[i];
				const String call_id = String(call.get("call_id", ""));
				const String external_call_id = String(call.get("external_call_id", ""));
				const int line_start = activity_view->get_line_count();
				const String display_id = external_call_id.is_empty() ? call_id : external_call_id;
				const String code = String(call.get("code", ""));
				activity_view->push_color(bool(call.get("ok", false)) ? kOkGreenSoft : Color(1, 0.5f, 0.5f));
				activity_view->add_text(vformat(TTR("%s | %s | %s | %s | %d ms\n"),
						display_id.is_empty() ? String("-") : display_id,
						String(call.get("name", "?")),
						bool(call.get("ok", false)) ? TTR("Success") : TTR("Failed"),
						code.is_empty() || code == "ok" ? String("-") : code,
						int64_t(call.get("elapsed_ms", 0))));
				activity_view->pop();
				const String args_preview = String(call.get("args_preview", ""));
				if (!args_preview.is_empty()) {
					activity_view->add_text(args_preview + "\n");
				}
				const String message = _error_message_label(String(call.get("message", "")));
				if (!message.is_empty()) {
					activity_view->add_text(message + "\n");
				}
				activity_view->add_text("\n");
				if (!call_id.is_empty()) {
					activity_lines[call_id] = line_start;
				}
				if (!external_call_id.is_empty()) {
					activity_lines[external_call_id] = line_start;
				}
			}
		} else {
			activity_view->add_text(TTR("No tool calls yet.\n\n"));
		}
		const Variant runtime_value = p_snapshot.get("runtime", Variant());
		if (runtime_value.get_type() == Variant::DICTIONARY) {
			const Dictionary runtime = runtime_value;
			const Variant runs_value = runtime.get("runs", Variant());
			if (runs_value.get_type() == Variant::ARRAY) {
				const Array runs = runs_value;
				for (int i = 0; i < runs.size(); i++) {
					const Dictionary run = runs[i];
					activity_view->push_color(Color(0.6f, 0.8f, 1.0f));
					activity_view->add_text(vformat(TTR("Running %s | %s | process %d\n"),
							String(run.get("run_id", "?")),
							_status_label(String(run.get("status", "?"))),
							int(run.get("pid", 0))));
					activity_view->pop();
				}
			}
		}
	}
	_update_workbench_surface(host, p_snapshot, task_value);
}

} // namespace agent

#endif // TOOLS_ENABLED
