/**************************************************************************/
/*  agent_dock_core.cpp                                                   */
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

#include "ui/dock/agent_dock.h"
#include "ui/dock/dock_view_state.h"
#include "ui/shared/ui_detail.h"
#include "ui/shared/ui_names.h"
#include "ui/shared/ui_theme_variants.h"
#include "ui/shared/ui_tokens.h"
#include "ui/widgets/agent_atmosphere_control.h"
#include "ui/widgets/agent_composer_input.h"
#include "ui/widgets/agent_dock_resize_handle.h"

#ifdef TOOLS_ENABLED

#include "agent_host.h"
#include "llm/llm_providers.h"
#include "llm/message_content_util.h"
#include "visual/execution_presentation.h"
#include "visual/preview_service.h"

#include "core/agent_metrics.h"
#include "core/agent_prompt.h"
#include "core/config/project_settings.h"
#include "core/input/input_event.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/http_client.h"
#include "core/io/image.h"
#include "core/io/json.h"
#include "core/io/resource.h"
#include "core/io/resource_loader.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/object/message_queue.h"
#include "core/object/script_language.h"
#include "core/os/os.h"
#include "core/os/time.h"
#include "core/string/translation_server.h"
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
#include "scene/gui/tree.h"
#include "scene/main/canvas_layer.h"
#include "scene/main/http_request.h"
#include "scene/main/node.h"
#include "scene/main/scene_tree.h"
#include "scene/main/window.h"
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
		preview_ui.cache_hits++;
		preview_ui.last_width = (*cached)->get_width();
		preview_ui.last_height = (*cached)->get_height();
		return *cached;
	}
	preview_ui.cache_misses++;
	bool resized = false;
	const Ref<Texture2D> texture = _read_preview_texture(p_path, resized);
	if (texture.is_null()) {
		preview_ui.skipped++;
		return Ref<Texture2D>();
	}
	if (resized) {
		preview_ui.resized++;
	}
	preview_ui.last_width = texture->get_width();
	preview_ui.last_height = texture->get_height();
	if (preview_cache.size() >= kPreviewCacheMaxEntries) {
		preview_cache.clear();
		preview_ui.cache_evictions++;
	}
	preview_cache[key] = texture;
	return texture;
}

Dictionary AgentDock::preview_cache_stats() const {
	Dictionary out;
	out["entries"] = preview_cache.size();
	out["hits"] = int64_t(preview_ui.cache_hits);
	out["misses"] = int64_t(preview_ui.cache_misses);
	out["evictions"] = int64_t(preview_ui.cache_evictions);
	out["resized"] = int64_t(preview_ui.resized);
	out["skipped"] = int64_t(preview_ui.skipped);
	out["last_width"] = int64_t(preview_ui.last_width);
	out["last_height"] = int64_t(preview_ui.last_height);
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

void AgentDock::_toggle_chat_history() {
	if (history_ui.overlay == nullptr || chat_ui.sidebar_panel == nullptr) {
		return;
	}
	const bool show = !history_ui.overlay->is_visible();
	if (show) {
		// History belongs to the conversation; reveal it where the user can see
		// it instead of toggling an invisible strip behind another surface.
		_close_workbench();
	}
	history_ui.overlay->set_visible(show);
	chat_ui.sidebar_panel->set_visible(show);
}

void AgentDock::_close_chat_history() {
	if (history_ui.overlay != nullptr) {
		history_ui.overlay->set_visible(false);
	}
	if (chat_ui.sidebar_panel != nullptr) {
		chat_ui.sidebar_panel->set_visible(false);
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
	if (shift_ui.sub_popup_open) {
		_on_shift_sub_popup_close();
		get_viewport()->set_input_as_handled();
		return;
	}
	if (shift_ui.perm_open) {
		_close_shift_permission_popup();
		get_viewport()->set_input_as_handled();
		return;
	}
	if (chat_ui.model_popup != nullptr && chat_ui.model_popup->is_visible()) {
		_close_chat_model_popup();
		get_viewport()->set_input_as_handled();
		return;
	}
	if (history_ui.overlay != nullptr && history_ui.overlay->is_visible()) {
		_close_chat_history();
		get_viewport()->set_input_as_handled();
		return;
	}
	if (team_ui.overlay != nullptr && team_ui.overlay->is_visible()) {
		if (workbench_ui.active_page != 0) {
			_show_workbench_page(0);
		} else {
			_close_workbench();
		}
		get_viewport()->set_input_as_handled();
	}
}

void AgentDock::_refresh_session_meta() {
	if (chrome_ui.session_meta_label == nullptr) {
		return;
	}
	if (shift_ui.header_avatar != nullptr) {
		int reports = 0;
		for (int i = 0; i < shift_ui.entries_cache.size(); i++) {
			if (shift_ui.entries_cache[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const String status = String(Dictionary(shift_ui.entries_cache[i]).get("status", ""));
			if (status == "done" || status == "completed" || status == "success" || status == "failed" ||
					status == "error" || status == "timeout" || status == "cancelled" || status == "interrupted") {
				reports++;
			}
		}
		chrome_ui.session_meta_label->set_text(TTR(String::utf8("主助手 · {reports} 条回报")).format(Dictionary({ { "reports", reports } })));
		chrome_ui.session_meta_label->set_tooltip_text(chrome_ui.session_meta_label->get_text());
		return;
	}
	const String scene = game_ui.context_scene != nullptr
			? game_ui.context_scene->get_text()
			: TTR("No scene open");
	String changes;
	if (chat_ui.changes_label != nullptr) {
		changes = chat_ui.changes_label->get_text().strip_edges();
	}
	if (changes.is_empty()) {
		changes = TTR("No changes yet");
	}
	chrome_ui.session_meta_label->set_text(scene);
	chrome_ui.session_meta_label->set_tooltip_text(scene + String::utf8(" · ") + changes);
}

void AgentDock::_refresh_chat_view_button() {
	if (chat_ui.view_button == nullptr) {
		return;
	}
	const String view_label = chat_ui.view_mode == "compact" ? TTR("Compact")
			: chat_ui.view_mode == "detailed"				 ? TTR("Detailed")
			: chat_ui.view_mode == "verbose"				 ? TTR("Verbose")
															 : TTR("Standard");
	chat_ui.view_button->set_text(view_label);
	chat_ui.view_button->set_tooltip_text(TTR("Transcript detail: {view_label}. Click to cycle Compact, Standard, Detailed, Verbose. Verbose shows thinking and every tool step.").format(Dictionary({ { "view_label", view_label } })));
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
		// Theme cache invalidation point for language switches (D2): cached
		// StyleBox/Theme instances are rebuilt on next use.
		_ui_theme_cache_clear();
		// Reapply composed labels (tier button, view button, context bar) once the
		// switch settles, instead of polling TTR from the process callback.
		callable_mp(this, &AgentDock::_relocalize_static_chrome).call_deferred();
	}
	if (p_what == NOTIFICATION_PREDELETE) {
		// Release cached StyleBox/Theme refs with the dock so nothing survives
		// into ResourceCache teardown.
		_ui_theme_cache_clear();
	}
	if (p_what == NOTIFICATION_PROCESS) {
		// Relative queue/activity times are a live surface. Rebuild nothing;
		// only repaint the existing time labels once per second so scroll,
		// focus and open menus stay where the user left them.
		const uint64_t now_ms = OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_msec() : 0;
		// The running indicator's clock is the only part that must move while a
		// turn streams: repaint the elapsed suffix in place, never the transcript.
		if (chat_ui.status_live && chat_ui.status != nullptr && chat_ui.run_started_ms != 0 && now_ms >= chrome_ui.status_hold_ms &&
				(chat_ui.status_tick_ms == 0 || now_ms >= chat_ui.status_tick_ms + 1000)) {
			chat_ui.status_tick_ms = now_ms;
			chat_ui.status->set_text(chat_ui.status_base + String::utf8(" · ") +
					_run_elapsed_label(now_ms - chat_ui.run_started_ms));
		}
		if (workbench_ui.surface != nullptr && workbench_ui.surface->is_visible() &&
				(workbench_ui.time_refresh_ms == 0 || now_ms >= workbench_ui.time_refresh_ms + 1000)) {
			workbench_ui.time_refresh_ms = now_ms;
			_refresh_workbench_relative_times();
		}
		_update_dock_resize_handle_rect();
		_tick_shift_ui(now_ms);
		if (region_ui.labels_overlay != nullptr && region_ui.labels_overlay->is_visible() &&
				(region_ui.labels_refresh_ms == 0 || now_ms >= region_ui.labels_refresh_ms + 150)) {
			region_ui.labels_refresh_ms = now_ms;
			_update_region_labels();
		}
	}
	if (p_what == NOTIFICATION_RESIZED) {
		const bool compact = get_size().x < 320;
		if (chat_ui.model_button != nullptr) {
			chat_ui.model_button->set_visible(!compact);
		}
		if (game_ui.context_bar != nullptr) {
			game_ui.context_bar->set_visible(false);
		}
		Control *action_menu = Object::cast_to<Control>(find_child("ChatActionMenu", true, false));
		if (action_menu != nullptr) {
			action_menu->set_visible(!compact);
		}
		if (chat_ui.empty != nullptr) {
			Node *grid_node = chat_ui.empty->find_child("ChatEmptyGrid", true, false);
			GridContainer *empty_grid = Object::cast_to<GridContainer>(grid_node);
			if (empty_grid != nullptr) {
				empty_grid->set_columns(get_size().x < 460 ? 1 : 2);
			}
		}
		if (artifact_ui.drop_overlay != nullptr && artifact_ui.drop_overlay->is_visible()) {
			_update_artifact_drop_overlay();
		}
		if (chat_ui.model_popup != nullptr && chat_ui.model_popup->is_visible()) {
			callable_mp(this, &AgentDock::_place_chat_model_popup).call_deferred();
		}
		_layout_shift_overlays();
		if (region_ui.labels_overlay != nullptr && region_ui.labels_overlay->is_visible()) {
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
			if (_agent_theme_id(chrome_ui.ui_theme_id) != style_id) {
				_apply_ui_theme(_agent_theme_index(style_id), false);
			}
		}
	}
}

void AgentDock::_update_team_columns() {
	if (agents_ui.roster_cards == nullptr) {
		return;
	}
	// Two columns need 170px cards plus the 8px gap. Measure the team scroll
	// viewport width instead of the grid's own width: the grid's two-column
	// minimum (348px) would otherwise keep its size above the threshold and
	// leave the cards overhanging a 360px dock.
	int width = int(get_size().x);
	if (Control *team_scroll = Object::cast_to<Control>(find_child(kTeamScroll, true, false))) {
		const int scroll_width = int(team_scroll->get_size().x);
		if (scroll_width > 0) {
			width = scroll_width;
		}
	}
	const int columns = width >= 1000 ? 4 : (width >= 760 ? 3 : (width < 348 ? 1 : 2));
	if (agents_ui.roster_cards->get_columns() != columns) {
		agents_ui.roster_cards->set_columns(columns);
	}
}

void AgentDock::_update_dock_resize_handle_rect() {
	if (chrome_ui.dock_resize_handle == nullptr) {
		return;
	}
	const bool should_show = is_visible_in_tree();
	if (chrome_ui.dock_resize_handle->is_visible() != should_show) {
		chrome_ui.dock_resize_handle->set_visible(should_show);
	}
	if (!should_show) {
		return;
	}
	const Vector2 target_pos = get_global_rect().position;
	const Size2 target_size(6.0f, MAX(24.0f, get_size().y));
	if (chrome_ui.dock_resize_handle->get_position() != target_pos) {
		chrome_ui.dock_resize_handle->set_position(target_pos);
	}
	if (chrome_ui.dock_resize_handle->get_size() != target_size) {
		chrome_ui.dock_resize_handle->set_size(target_size);
	}
}

void AgentDock::_on_dock_resize_handle_input(const Ref<InputEvent> &p_event) {
	Ref<InputEventMouseButton> button = p_event;
	if (button.is_valid() && button->get_button_index() == MouseButton::LEFT) {
		AgentDockResizeHandle *handle = static_cast<AgentDockResizeHandle *>(chrome_ui.dock_resize_handle);
		if (button->is_pressed()) {
			if (button->is_double_click()) {
				chrome_ui.dock_resize_dragging = false;
				if (handle != nullptr) {
					handle->dragging = false;
					handle->queue_redraw();
				}
				_apply_dock_width(float(_preferred_dock_width()));
				return;
			}
			chrome_ui.dock_resize_dragging = true;
			chrome_ui.dock_resize_start_x = button->get_global_position().x;
			chrome_ui.dock_resize_start_width = get_size().x;
			if (handle != nullptr) {
				handle->dragging = true;
				handle->queue_redraw();
			}
		} else if (chrome_ui.dock_resize_dragging) {
			chrome_ui.dock_resize_dragging = false;
			if (handle != nullptr) {
				handle->dragging = false;
				handle->queue_redraw();
			}
		}
		return;
	}
	Ref<InputEventMouseMotion> motion = p_event;
	if (chrome_ui.dock_resize_dragging && motion.is_valid()) {
		const float moved = chrome_ui.dock_resize_start_x - motion->get_global_position().x;
		_apply_dock_width(chrome_ui.dock_resize_start_width + moved);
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
		Control *branch_control = Object::cast_to<Control>(branch);
		if (branch_control != nullptr) {
			Vector<Control *> columns;
			int branch_index = -1;
			for (int i = 0; i < main_hsplit->get_child_count(false); i++) {
				Control *column = Object::cast_to<Control>(main_hsplit->get_child(i, false));
				if (column == nullptr || !column->is_visible()) {
					continue;
				}
				if (column == branch_control) {
					branch_index = columns.size();
				}
				columns.push_back(column);
			}
			if (branch_index >= 0 && columns.size() >= 2) {
				Control *slot = Object::cast_to<Control>(get_parent());
				const int chrome = slot != nullptr ? MAX(0, int(Math::round(slot->get_size().x - get_size().x))) : 0;
				const int delta = target + chrome - int(Math::round(branch_control->get_size().x));
				PackedInt32Array offsets = main_hsplit->get_split_offsets();
				if (offsets.size() >= (int)columns.size() - 1) {
					// The Agent dock lives on the right side. Move the boundary on its left
					// edge (or the final dragger for the rightmost column) by the observed
					// delta so the column lands on the requested width regardless of
					// which skeleton placed it there.
					const int dragger = branch_index == (int)columns.size() - 1 ? offsets.size() - 1 : branch_index - 1;
					if (dragger >= 0) {
						offsets.write[dragger] -= delta;
						main_hsplit->set_split_offsets(offsets);
						main_hsplit->clamp_split_offset(dragger);
					}
				}
			}
		}
	}
	if (p_persist) {
		EditorSettings *settings = EditorSettings::get_singleton();
		if (settings != nullptr) {
			settings->set_setting("agent/ui/dock_width_shift_v2", target);
		}
	}
}

int AgentDock::_preferred_dock_width() const {
	// The right Agent column takes about a quarter of the editor viewport, so
	// the center 3D/2D viewport stays the dominant surface at 1600-2560 wide.
	float viewport_width = 1600.0f;
	if (is_inside_tree() && get_viewport() != nullptr) {
		viewport_width = get_viewport()->get_visible_rect().size.x;
	}
	const int preferred = int(Math::round(viewport_width * 0.24f));
	return CLAMP(preferred, kAgentDockWidthMin, kAgentDockWidthMax);
}

void AgentDock::_restore_dock_width() {
	int width = _preferred_dock_width();
	EditorSettings *settings = EditorSettings::get_singleton();
	if (settings != nullptr && settings->has_setting("agent/ui/dock_width_shift_v2")) {
		width = CLAMP(int(settings->get_setting("agent/ui/dock_width_shift_v2")), kAgentDockWidthMin, kAgentDockWidthMax);
	}
	_apply_dock_width(float(width), false);
	_update_dock_resize_handle_rect();
}

void AgentDock::_capture_run_resource_baseline(const Dictionary &p_state) {
	chrome_ui.run_resource_baseline.clear();
	const Array resources = p_state.get("resources", Array());
	for (int i = 0; i < resources.size(); i++) {
		if (resources[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary resource = resources[i];
		if (String(resource.get("action", "")) == "write") {
			chrome_ui.run_resource_baseline[String(resource.get("path", ""))] = int(resource.get("count", 1));
		}
	}
}

void AgentDock::refresh(const Dictionary &p_snapshot) {
	ScopedMetricTimer metric_timer("dock_refresh_ms");
	if (chrome_ui.status_label == nullptr) {
		return;
	}
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	// The permission label is built from TTR at refresh time, so it has to be
	// re-applied even when the snapshot itself is unchanged; otherwise a locale
	// switch leaves the first (possibly English) rendering in place forever.
	_refresh_tier_button(String(p_snapshot.get("tier", "read-only")));
	_refresh_external_badge();
	// The host bumps ui_revision for every refresh it requests (streaming ticks,
	// tool calls, chat/team/work-mode mutations), so comparing that integer
	// replaces hashing the whole cards, chats, subagents, team and history
	// snapshots on every pass. Check it BEFORE building llm_state/cards: those
	// walk the whole transcript and used to run on every early-return pass too.
	const uint64_t ui_revision = uint64_t(int64_t(p_snapshot.get("ui_revision", 0)));
	if (chrome_ui.has_snapshot && ui_revision != 0 && ui_revision == chrome_ui.shown_ui_revision) {
		return;
	}
	chrome_ui.has_snapshot = true;
	chrome_ui.shown_ui_revision = ui_revision;
	DockViewState view = build_dock_view_state(p_snapshot, host->llm_state(), host->llm_cards());
	// A streaming refresh only needs the transcript. Snapshotting the whole
	// edited scene every 100 ms would cost more than the tokens it displays.
	if (!view.streaming) {
		_refresh_game_context();
	}
	chrome_ui.status_label->set_text(TTR("Online | {mode_label} | {work_mode_label}").format(Dictionary({ { "mode_label", view.mode_label }, { "work_mode_label", view.work_mode_label } })));
	chrome_ui.status_label->add_theme_color_override("font_color", Color(0.48f, 0.84f, 0.60f));
	if (view.tools_value.get_type() == Variant::ARRAY) {
		const Array tools = view.tools_value;
		chrome_ui.tools_label->set_text(TTR("Tools {v}").format(Dictionary({ { "v", tools.size() } })));
	}
	if (chrome_ui.work_mode_badge != nullptr && view.work_mode_value.get_type() == Variant::DICTIONARY) {
		const Dictionary work_mode_info = view.work_mode_value;
		const String label = String(work_mode_info.get("label", TTR("Project Policy")));
		chrome_ui.work_mode_badge->set_text(label);
		const String description = String(work_mode_info.get("description", ""));
		chrome_ui.work_mode_badge->set_tooltip_text(description.is_empty() ? label : description);
	}

	_render_chat(host, &view.llm_state, &view.cards);
	_render_workbench_context(host);
	_render_approvals(host);
	_render_resources(host);
	_render_subagents(host);
	_render_context(host);
	_render_shift(host, view.llm_state, view.cards);

	if (chrome_ui.activity_view != nullptr) {
		chrome_ui.activity_view->clear();
		chrome_ui.activity_lines.clear();
		const Array journal_events = host->llm_journal(120, host->chat_active_id());
		const Dictionary journal_state = host->llm_journal_state(host->chat_active_id());
		if (!journal_events.is_empty()) {
			chrome_ui.activity_view->add_text(TTR("Turn Journal | {v} events | {v1} turns\n").format(Dictionary({ { "v", int(journal_state.get("records", journal_events.size())) }, { "v1", int(journal_state.get("latest_turn", 0)) } })));
			for (int i = 0; i < journal_events.size(); i++) {
				if (journal_events[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary record = journal_events[i];
				const String type = String(record.get("type", ""));
				const Dictionary entry_data = record.get("entry_data", Dictionary());
				String label = type;
				String detail;
				Color color = Color(0.68f, 0.72f, 0.78f);
				const String call_id = String(entry_data.get("call_id", ""));
				if (type == "turn/start") {
					label = TTR("Turn start");
					detail = TTR("prompt {v} chars | images {v1} | plan {v2}").format(Dictionary({ { "v", int(entry_data.get("prompt_chars", 0)) }, { "v1", int(entry_data.get("images", 0)) }, { "v2", bool(entry_data.get("plan_only", false)) ? TTR("yes") : TTR("no") } }));
				} else if (type == "request/start") {
					label = TTR("Request");
					detail = TTR("{v} | messages {v1} | tools {v2} | ~{v3} tokens").format(Dictionary({ { "v", String(entry_data.get("model", "?")) }, { "v1", int(entry_data.get("messages", 0)) }, { "v2", int(entry_data.get("tools", 0)) }, { "v3", int(Dictionary(entry_data.get("context", Dictionary())).get("used_tokens", 0)) } }));
					color = kInfoBlueMid;
				} else if (type == "assistant/message") {
					label = TTR("Assistant");
					detail = TTR("{v} chars | think {v1} | tool calls {v2}").format(Dictionary({ { "v", int(entry_data.get("chars", 0)) }, { "v1", int(entry_data.get("reasoning_chars", 0)) }, { "v2", int(entry_data.get("tool_calls", 0)) } }));
				} else if (type == "tool/call") {
					label = TTR("Tool call");
					detail = String(entry_data.get("name", "?"));
					const String preview = String(entry_data.get("args_preview", ""));
					if (!preview.is_empty()) {
						detail += " | " + _shorten(preview.replace("\n", " "), 120);
					}
					color = Color(0.62f, 0.84f, 0.68f);
				} else if (type == "tool/result") {
					label = TTR("Tool result");
					detail = TTR("{v} | {v1} | {v2} | {v3} ms").format(Dictionary({ { "v", String(entry_data.get("tool", "?")) }, { "v1", bool(entry_data.get("ok", false)) ? TTR("Success") : TTR("Failed") }, { "v2", String(entry_data.get("code", "-")) }, { "v3", int64_t(entry_data.get("elapsed_ms", 0)) } }));
					color = bool(entry_data.get("ok", false)) ? kOkGreenSoft : Color(1, 0.5f, 0.5f);
				} else if (type == "approval/asked") {
					label = TTR("Approval asked");
					detail = TTR("{v} | {v1} | expires {v2} ms").format(Dictionary({ { "v", String(entry_data.get("tool", "?")) }, { "v1", String(entry_data.get("action", "write")) }, { "v2", int(entry_data.get("expires_in_ms", 0)) } }));
					color = Color(1.0f, 0.75f, 0.35f);
				} else if (type == "approval/decided") {
					label = TTR("Approval decided");
					detail = TTR("{v} | {v1} | {v2}").format(Dictionary({ { "v", String(entry_data.get("tool", "?")) }, { "v1", bool(entry_data.get("approved", false)) ? TTR("approved") : TTR("rejected") }, { "v2", String(entry_data.get("actor", "user")) } }));
					color = bool(entry_data.get("approved", false)) ? kOkGreenSoft : Color(1, 0.5f, 0.5f);
				} else if (type == "retry/scheduled" || type == "retry/started") {
					label = type == "retry/scheduled" ? TTR("Retry scheduled") : TTR("Retry started");
					detail = type == "retry/scheduled"
							? TTR("attempt {v} | {v1} ms | {v2}").format(Dictionary({ { "v", int(entry_data.get("attempt", 0)) }, { "v1", int(entry_data.get("delay_ms", 0)) }, { "v2", _error_message_label(String(entry_data.get("reason", ""))) } }))
							: TTR("attempt {v} | {v1}").format(Dictionary({ { "v", int(entry_data.get("attempt", 0)) }, { "v1", String(entry_data.get("model", "?")) } }));
					color = Color(1.0f, 0.72f, 0.36f);
				} else if (type == "context/runtime") {
					label = TTR("Runtime context");
					detail = TTR("{v} chars | {v1} sections").format(Dictionary({ { "v", int(entry_data.get("chars", 0)) }, { "v1", Array(entry_data.get("sections", Array())).size() } }));
					color = Color(0.62f, 0.72f, 0.9f);
				} else if (type == "context/compacted") {
					label = TTR("Compacted");
					detail = TTR("{v} messages | {v1} pruned | {v2} pinned | digest {v3} chars").format(Dictionary({ { "v", int(entry_data.get("dropped_messages", 0)) }, { "v1", int(entry_data.get("pruned_tools", 0)) }, { "v2", int(entry_data.get("pinned_messages", 0)) }, { "v3", int(entry_data.get("digest_chars", 0)) } }));
					color = Color(0.72f, 0.64f, 0.92f);
				} else if (type == "step/end") {
					label = TTR("Step end");
					detail = TTR("{v} | {v1}/{v2} tokens | {v3} ms").format(Dictionary({ { "v", String(entry_data.get("status", "?")) }, { "v1", int(entry_data.get("prompt_tokens", 0)) }, { "v2", int(entry_data.get("completion_tokens", 0)) }, { "v3", int64_t(entry_data.get("latency_ms", 0)) } }));
				} else if (type == "turn/end") {
					label = TTR("Turn end");
					detail = TTR("{v} | {v1} steps | {v2} tools").format(Dictionary({ { "v", String(entry_data.get("status", "?")) }, { "v1", int(entry_data.get("steps", 0)) }, { "v2", int(entry_data.get("tool_calls", 0)) } }));
					color = Color(0.68f, 0.74f, 0.84f);
				} else if (type == "session/repair") {
					label = TTR("Recovered");
					detail = TTR("{v} tool results closed as outcome_unknown").format(Dictionary({ { "v", int(entry_data.get("results", 0)) } }));
					color = Color(1.0f, 0.65f, 0.35f);
				}
				const int line_start = chrome_ui.activity_view->get_line_count();
				chrome_ui.activity_view->push_color(color);
				chrome_ui.activity_view->add_text(TTR("#{v} T{v1}.S{v2} | {label} | {detail}\n").format(Dictionary({ { "v", int(record.get("seq", 0)) }, { "v1", int(record.get("turn", 0)) }, { "v2", int(record.get("step", 0)) }, { "label", label }, { "detail", detail } })));
				chrome_ui.activity_view->pop();
				if (!call_id.is_empty()) {
					chrome_ui.activity_lines[call_id] = line_start;
				}
			}
			chrome_ui.activity_view->add_text("\n");
		} else {
			chrome_ui.activity_view->add_text(TTR("Turn Journal | no events persisted yet\n\n"));
		}
		const Array trace = view.llm_state.get("trace", Array());
		const Dictionary cost = view.llm_state.get("cost", Dictionary());
		if (!trace.is_empty()) {
			chrome_ui.activity_view->add_text(TTR("Turn Trace | {turns} turns | tokens {prompt_tokens}/{completion_tokens} | cost ${cost}\n").format(Dictionary({ { "turns", trace.size() }, { "prompt_tokens", int(cost.get("prompt_tokens", 0)) }, { "completion_tokens", int(cost.get("completion_tokens", 0)) }, { "cost", String::num(double(cost.get("cost_usd", 0.0)), 6) } })));
			for (int i = 0; i < trace.size(); i++) {
				if (trace[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary entry = trace[i];
				chrome_ui.activity_view->add_text(TTR("  Turn {round} | {status} | {prompt_tokens}/{completion_tokens} tokens | tools {tool_calls} | {latency_ms} ms | ${cost}\n").format(Dictionary({ { "round", int(entry.get("round", i + 1)) }, { "status", _status_label(String(entry.get("status", "?"))) }, { "prompt_tokens", int(entry.get("prompt_tokens", 0)) }, { "completion_tokens", int(entry.get("completion_tokens", 0)) }, { "tool_calls", int(entry.get("tool_calls", 0)) }, { "latency_ms", int(entry.get("latency_ms", 0)) }, { "cost", String::num(double(entry.get("cost_usd", 0.0)), 6) } })));
			}
			chrome_ui.activity_view->add_text("\n");
		}
		const Array recent_calls = host->get_recent_calls(64, host->chat_active_id());
		chrome_ui.activity_view->add_text(TTR("{v} | calls {v1} | recent {v2}\n\n").format(Dictionary({ { "v", _session_display_label(String(p_snapshot.get("session_id", "?"))) }, { "v1", int(p_snapshot.get("call_count", 0)) }, { "v2", recent_calls.size() } })));
		if (!recent_calls.is_empty()) {
			for (int i = 0; i < recent_calls.size(); i++) {
				if (recent_calls[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary call = recent_calls[i];
				const String call_id = String(call.get("call_id", ""));
				const String external_call_id = String(call.get("external_call_id", ""));
				const int line_start = chrome_ui.activity_view->get_line_count();
				const String display_id = external_call_id.is_empty() ? call_id : external_call_id;
				const String code = String(call.get("code", ""));
				chrome_ui.activity_view->push_color(bool(call.get("ok", false)) ? kOkGreenSoft : Color(1, 0.5f, 0.5f));
				chrome_ui.activity_view->add_text(TTR("{v} | {v1} | {v2} | {v3} | {v4} ms\n").format(Dictionary({ { "v", display_id.is_empty() ? String("-") : display_id }, { "v1", String(call.get("name", "?")) }, { "v2", bool(call.get("ok", false)) ? TTR("Success") : TTR("Failed") }, { "v3", code.is_empty() || code == "ok" ? String("-") : code }, { "v4", int64_t(call.get("elapsed_ms", 0)) } })));
				chrome_ui.activity_view->pop();
				const String args_preview = String(call.get("args_preview", ""));
				if (!args_preview.is_empty()) {
					chrome_ui.activity_view->add_text(args_preview + "\n");
				}
				const String message = _error_message_label(String(call.get("message", "")));
				if (!message.is_empty()) {
					chrome_ui.activity_view->add_text(message + "\n");
				}
				chrome_ui.activity_view->add_text("\n");
				if (!call_id.is_empty()) {
					chrome_ui.activity_lines[call_id] = line_start;
				}
				if (!external_call_id.is_empty()) {
					chrome_ui.activity_lines[external_call_id] = line_start;
				}
			}
		} else {
			chrome_ui.activity_view->add_text(TTR("No tool calls yet.\n\n"));
		}
		const Variant runtime_value = p_snapshot.get("runtime", Variant());
		if (runtime_value.get_type() == Variant::DICTIONARY) {
			const Dictionary runtime = runtime_value;
			const Variant runs_value = runtime.get("runs", Variant());
			if (runs_value.get_type() == Variant::ARRAY) {
				const Array runs = runs_value;
				for (int i = 0; i < runs.size(); i++) {
					const Dictionary run = runs[i];
					chrome_ui.activity_view->push_color(Color(0.6f, 0.8f, 1.0f));
					chrome_ui.activity_view->add_text(TTR("Running {v} | {v1} | process {v2}\n").format(Dictionary({ { "v", String(run.get("run_id", "?")) }, { "v1", _status_label(String(run.get("status", "?"))) }, { "v2", int(run.get("pid", 0)) } })));
					chrome_ui.activity_view->pop();
				}
			}
		}
	}
	_update_workbench_surface(host, p_snapshot, view.task_value);
}

} // namespace agent

#endif // TOOLS_ENABLED
