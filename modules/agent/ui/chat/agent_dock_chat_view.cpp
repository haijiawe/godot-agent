/**************************************************************************/
/*  agent_dock_chat_view.cpp                                              */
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
#include "ui/shared/ui_detail.h"
#include "ui/shared/ui_keyed_list.h"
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

void AgentDock::_render_chat_list(AgentHost *p_host) {
	if (chat_ui.select == nullptr) {
		return;
	}
	const Dictionary chats_data = p_host->llm_chats();
	if (!bool(chats_data.get("ok", false))) {
		return;
	}
	const String filter = chat_ui.search != nullptr ? chat_ui.search->get_text().strip_edges().to_lower() : String();
	const String signature = JSON::stringify(chats_data) + "|" + filter;
	if (signature == render_ui.last_chat_list_signature) {
		return;
	}
	render_ui.last_chat_list_signature = signature;
	chat_ui.select->clear();
	struct HistoryRowSpec {
		String key;
		int kind = 0; // 0 = group label, 1 = chat row, 2 = empty hint
		String text;
		String tooltip;
		bool active = false;
		String chat_id;
	};
	Vector<HistoryRowSpec> history_rows;
	const Array chats = chats_data.get("chats", Array());
	const String active = String(chats_data.get("active_id", ""));
	if (chrome_ui.session_title_label != nullptr && shift_ui.header_avatar == nullptr) {
		String active_title = String(chats_data.get("active_title", "")).strip_edges();
		if (active_title.is_empty()) {
			active_title = "New Chat";
		}
		chrome_ui.session_title_label->set_text(active_title);
	}
	chat_ui.count = chats.size();
	int selected = -1;
	int row_count = 0;
	int finished_count = 0;
	String current_group;
	const int64_t now_sec = int64_t(Time::get_singleton()->get_unix_time_from_system());
	const Dictionary now_dt = Time::get_singleton()->get_datetime_dict_from_unix_time(now_sec);
	const Dictionary yesterday_dt = Time::get_singleton()->get_datetime_dict_from_unix_time(now_sec - 86400);
	for (int i = 0; i < chats.size(); i++) {
		if (chats[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary chat = chats[i];
		const String id = String(chat.get("id", ""));
		if (id.is_empty()) {
			continue;
		}
		String chat_title = String(chat.get("title", "New Chat")).strip_edges();
		if (chat_title.is_empty()) {
			chat_title = "New Chat";
		}
		// Keep the active chat visible even when it does not match the query, so
		// filtering never hides which conversation the next turn will use.
		if (!filter.is_empty() && id != active && chat_title.to_lower().find(filter) < 0) {
			continue;
		}
		chat_ui.select->add_item(_shorten(chat_title, 48) + (bool(chat.get("busy", false)) ? TTR(" | Running") : String()));
		const int index = chat_ui.select->get_item_count() - 1;
		chat_ui.select->set_item_metadata(index, id);
		if (id == active) {
			selected = index;
		}
		if (history_ui.list != nullptr) {
			const int64_t updated_ms = int64_t(chat.get("updated", 0));
			const Dictionary updated_dt = Time::get_singleton()->get_datetime_dict_from_unix_time(updated_ms / 1000);
			const String group = (updated_dt.get("year", 0) == now_dt.get("year", -1) &&
										 updated_dt.get("month", 0) == now_dt.get("month", -1) &&
										 updated_dt.get("day", 0) == now_dt.get("day", -1))
					? TTR("Today")
					: ((updated_dt.get("year", 0) == yesterday_dt.get("year", -1) &&
							   updated_dt.get("month", 0) == yesterday_dt.get("month", -1) &&
							   updated_dt.get("day", 0) == yesterday_dt.get("day", -1))
									  ? TTR("Yesterday")
									  : TTR("Earlier"));
			if (group != current_group) {
				current_group = group;
				HistoryRowSpec group_row;
				group_row.key = "group:" + group;
				group_row.kind = 0;
				group_row.text = group;
				history_rows.push_back(group_row);
			}
			const bool busy = bool(chat.get("busy", false));
			if (!busy && id != active) {
				finished_count++;
			}
			const int hour = int(updated_dt.get("hour", 0));
			const int minute = int(updated_dt.get("minute", 0));
			const int message_count = int(chat.get("message_count", 0));
			const int approval_count = int(chat.get("approval_count", 0));
			String detail = TTR("{hour}:{minute} | {message_count} messages").format(Dictionary({ { "hour", String::num_int64(hour).pad_zeros(2) }, { "minute", String::num_int64(minute).pad_zeros(2) }, { "message_count", message_count } }));
			if (approval_count > 0) {
				detail += TTR(" | {v} approvals").format(Dictionary({ { "v", approval_count } }));
			}
			if (busy) {
				detail = TTR("Running | ") + detail;
			}
			HistoryRowSpec chat_row;
			chat_row.key = "chat:" + id;
			chat_row.kind = 1;
			chat_row.text = String::utf8(id == active ? "● " : "   ") + _shorten(chat_title, 32) + "\n" + detail;
			chat_row.tooltip = chat_title;
			chat_row.active = id == active;
			chat_row.chat_id = id;
			history_rows.push_back(chat_row);
			row_count++;
		}
	}
	if (history_ui.list != nullptr) {
		if (row_count == 0) {
			HistoryRowSpec empty_row;
			empty_row.key = "empty";
			empty_row.kind = 2;
			empty_row.text = filter.is_empty() ? TTR("No chats yet") : TTR("No matching chats");
			history_rows.push_back(empty_row);
		}
		// Rows are keyed by chat id: filtering, renaming or switching chats only
		// updates the affected rows and reorders them instead of rebuilding the list.
		reconcile_keyed_rows<HistoryRowSpec>(history_ui.list, history_rows, [](const HistoryRowSpec &p_row) { return p_row.key; }, [this](const HistoryRowSpec &p_row) -> Node * {
					if (p_row.kind == 0) {
						Label *group_label = memnew(Label);
						group_label->set_name(kChatHistoryGroup);
						group_label->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
						group_label->set_custom_minimum_size(Size2(0, 18));
						return group_label;
					}
					if (p_row.kind == 2) {
						Label *empty = memnew(Label);
						empty->set_name(kChatHistoryEmpty);
						empty->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
						return empty;
					}
					Button *row = memnew(Button);
					row->set_name(kChatHistoryItem);
					row->set_flat(true);
					row->set_text_alignment(HORIZONTAL_ALIGNMENT_LEFT);
					row->set_clip_text(false);
					row->set_focus_mode(Control::FOCUS_ALL);
					row->set_custom_minimum_size(Size2(0, 44));
					row->set_theme_type_variation(ui_theme_variants::font_size_variation(13));
					row->connect("pressed", callable_mp(this, &AgentDock::_select_chat_by_id).bind(p_row.chat_id));
					return row; }, [](Node *p_node, const HistoryRowSpec &p_row) {
					if (p_row.kind == 0) {
						Label *group_label = Object::cast_to<Label>(p_node);
						if (group_label != nullptr) {
							group_label->set_text(p_row.text);
						}
					} else if (p_row.kind == 2) {
						Label *empty = Object::cast_to<Label>(p_node);
						if (empty != nullptr) {
							empty->set_text(p_row.text);
						}
					} else {
						Button *row = Object::cast_to<Button>(p_node);
						if (row != nullptr) {
							row->set_text(p_row.text);
							row->set_tooltip_text(p_row.tooltip);
							row->add_theme_color_override("font_color", p_row.active ? kAgentAccent : kAgentText);
							Ref<StyleBoxFlat> row_normal = _agent_stylebox_unique(
									p_row.active ? _agent_tinted_surface(kAgentAccent, 0.12f) : kTransparent,
									kTransparent, kRadiusSm, 8, 0);
							row_normal->set_content_margin(SIDE_TOP, 6);
							row_normal->set_content_margin(SIDE_BOTTOM, 6);
							if (p_row.active) {
								row_normal->set_border_width(SIDE_LEFT, 2);
								row_normal->set_border_color(kAgentAccent);
							}
							Ref<StyleBoxFlat> row_hover = _agent_stylebox_unique(kWashA06, kTransparent, kRadiusSm, 8, 0);
							row_hover->set_content_margin(SIDE_TOP, 6);
							row_hover->set_content_margin(SIDE_BOTTOM, 6);
							if (p_row.active) {
								row_hover->set_border_width(SIDE_LEFT, 2);
								row_hover->set_border_color(kAgentAccent);
							}
							Ref<StyleBoxFlat> row_pressed = _agent_stylebox_unique(kWashA10, kTransparent, kRadiusSm, 8, 0);
							row_pressed->set_content_margin(SIDE_TOP, 6);
							row_pressed->set_content_margin(SIDE_BOTTOM, 6);
							Ref<StyleBoxFlat> row_focus = _agent_stylebox_unique(kTransparent, kAgentAccent, kRadiusSm, 8, 1);
							row_focus->set_content_margin(SIDE_TOP, 6);
							row_focus->set_content_margin(SIDE_BOTTOM, 6);
							row->add_theme_style_override("normal", row_normal);
							row->add_theme_style_override("hover", row_hover);
							row->add_theme_style_override("pressed", row_pressed);
							row->add_theme_style_override("focus", row_focus);
						}
					} });
	}
	if (history_ui.clear_done != nullptr) {
		history_ui.clear_done->set_disabled(finished_count == 0);
		history_ui.clear_done->set_tooltip_text(finished_count == 0
						? TTR("No finished chats to clear")
						: TTR("Delete {v} chats that are not running or current; confirmation required").format(Dictionary({ { "v", finished_count } })));
	}
	if (selected >= 0) {
		chat_ui.select->select(selected);
	}
}

void AgentDock::_render_roles(AgentHost *p_host) {
	if (chat_ui.role_select == nullptr || chat_ui.role_status == nullptr) {
		return;
	}
	const Dictionary policy = p_host->team_policy_state();
	const String active_id = p_host->chat_active_id();
	const Array active_roles = p_host->chat_team_roles(active_id);
	const String signature = JSON::stringify(policy) + "|" + active_id + "|" + JSON::stringify(active_roles);
	if (signature == render_ui.last_role_signature) {
		return;
	}
	render_ui.last_role_signature = signature;
	chat_ui.role_select->clear();
	if (chat_ui.roles_menu != nullptr) {
		chat_ui.roles_menu->get_popup()->clear();
	}
	const bool loaded = bool(policy.get("loaded", false));
	const bool valid = bool(policy.get("valid", false));
	if (!loaded) {
		chat_ui.role_select->add_item(TTR("No team policy configured"));
		chat_ui.role_select->set_disabled(true);
		chat_ui.role_select->set_tooltip_text(TTR("The project root has no .agent/team_policy.json; tools are not restricted by role"));
		if (chat_ui.roles_menu != nullptr) {
			chat_ui.roles_menu->set_disabled(true);
			chat_ui.roles_menu->set_text(TTR("Multi-role"));
		}
		chat_ui.role_status->set_text(TTR("Unrestricted"));
		return;
	}
	if (!valid) {
		chat_ui.role_select->add_item(TTR("Invalid policy (deny all)"));
		chat_ui.role_select->set_disabled(true);
		chat_ui.role_select->set_tooltip_text(_error_message_label(String(policy.get("error", ""))));
		if (chat_ui.roles_menu != nullptr) {
			chat_ui.roles_menu->set_disabled(true);
			chat_ui.roles_menu->set_text(TTR("Multi-role"));
		}
		chat_ui.role_status->set_text(TTR("Deny All"));
		return;
	}
	chat_ui.role_select->set_disabled(false);
	if (chat_ui.roles_menu != nullptr) {
		chat_ui.roles_menu->set_disabled(false);
	}
	const Array roles = policy.get("roles", Array());
	const String default_role = String(policy.get("default_role", ""));
	int selected_index = 0;
	for (int i = 0; i < roles.size(); i++) {
		if (roles[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary role = roles[i];
		const String name = String(role.get("name", ""));
		if (name.is_empty()) {
			continue;
		}
		const bool is_default = name == default_role;
		const int allow_count = int(role.get("allow_count", 0));
		const int deny_count = int(role.get("deny_count", 0));
		const int tool_count = int(role.get("tool_count", allow_count));
		const int shared_count = int(role.get("shared_count", 0));
		const int bundle_count = int(role.get("bundle_count", 0));
		const int exclusive_count = int(role.get("exclusive_count", 0));
		const String label = String(role.get("label", _role_label(name)));
		const bool layered = shared_count > 0 || bundle_count > 0;
		const String scope = layered
				? TTR("Shared {shared_count} | domain {bundle_count} | exclusive {exclusive_count}").format(Dictionary({ { "shared_count", shared_count }, { "bundle_count", bundle_count }, { "exclusive_count", exclusive_count } }))
				: TTR("Allow {allow_count} / deny {deny_count}").format(Dictionary({ { "allow_count", allow_count }, { "deny_count", deny_count } }));
		chat_ui.role_select->add_item(vformat(String::utf8("%s%s · %s"),
				label, is_default ? TTR(" (default)") : String(), scope));
		const int index = chat_ui.role_select->get_item_count() - 1;
		chat_ui.role_select->set_item_metadata(index, name);
		const String description = String(role.get("description", ""));
		chat_ui.role_select->set_item_tooltip(index, description.is_empty() ? (layered ? TTR("{tool_count} tools; shared {shared_count}, domain {bundle_count}, exclusive {exclusive_count}; {deny_count} deny rules").format(Dictionary({ { "tool_count", tool_count }, { "shared_count", shared_count }, { "bundle_count", bundle_count }, { "exclusive_count", exclusive_count }, { "deny_count", deny_count } })) : TTR("{allow_count} allow rules; {deny_count} deny rules; deny wins").format(Dictionary({ { "allow_count", allow_count }, { "deny_count", deny_count } }))) : description);
		if (!active_roles.is_empty() && name == String(active_roles[0])) {
			selected_index = index;
		}
		if (chat_ui.roles_menu != nullptr) {
			chat_ui.roles_menu->get_popup()->add_check_item(vformat("%s%s",
					label, is_default ? TTR(" (default)") : String()));
			const int menu_index = chat_ui.roles_menu->get_popup()->get_item_count() - 1;
			chat_ui.roles_menu->get_popup()->set_item_metadata(menu_index, name);
			chat_ui.roles_menu->get_popup()->set_item_tooltip(menu_index, description.is_empty() ? (layered ? TTR("{tool_count} tools; shared {shared_count}, domain {bundle_count}, exclusive {exclusive_count}").format(Dictionary({ { "tool_count", tool_count }, { "shared_count", shared_count }, { "bundle_count", bundle_count }, { "exclusive_count", exclusive_count } })) : TTR("Allow {allow_count} / deny {deny_count}; deny wins").format(Dictionary({ { "allow_count", allow_count }, { "deny_count", deny_count } }))) : description);
			bool active = false;
			for (int r = 0; r < active_roles.size(); r++) {
				if (String(active_roles[r]) == name) {
					active = true;
					break;
				}
			}
			chat_ui.roles_menu->get_popup()->set_item_checked(menu_index, active);
		}
	}
	chat_ui.role_select->select(selected_index);
	String visible_roles;
	for (int i = 0; i < active_roles.size(); i++) {
		if (!visible_roles.is_empty()) {
			visible_roles += " + ";
		}
		visible_roles += _role_label(String(active_roles[i]));
	}
	if (active_roles.size() > 1) {
		chat_ui.role_status->set_text(TTR("Current {visible_roles} ({v1} roles)").format(Dictionary({ { "visible_roles", visible_roles }, { "v1", active_roles.size() } })));
	} else {
		chat_ui.role_status->set_text(TTR("Current {v}").format(Dictionary({ { "v", visible_roles } })));
	}
	if (chat_ui.role_select->get_item_count() > 0) {
		chat_ui.role_select->set_tooltip_text(TTR("Primary role: {visible_roles}\nPolicy file: {v1}\nDefault role: {v2}\nSwitching the primary role clears additional roles; use the Multi-role menu to add them").format(Dictionary({ { "visible_roles", visible_roles }, { "v1", String(policy.get("path", "")) }, { "v2", _role_label(default_role) } })));
	}
	if (chat_ui.roles_menu != nullptr) {
		if (active_roles.size() > 1) {
			chat_ui.roles_menu->set_text(TTR("Multi-role ({v})").format(Dictionary({ { "v", active_roles.size() } })));
		} else {
			chat_ui.roles_menu->set_text(TTR("Multi-role"));
		}
		chat_ui.roles_menu->set_tooltip_text(TTR("Current: {visible_roles}\nPolicy: {v1}\nAllow sets are combined; any role can deny").format(Dictionary({ { "visible_roles", visible_roles }, { "v1", String(policy.get("path", "")) } })));
	}
}

void AgentDock::_select_role(int p_index) {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || chat_ui.role_select == nullptr || p_index < 0) {
		return;
	}
	const String role = String(chat_ui.role_select->get_item_metadata(p_index));
	if (role.is_empty()) {
		return;
	}
	const Dictionary out = host->llm_set_role(host->chat_active_id(), role);
	if (!bool(out.get("ok", false))) {
		if (chat_ui.role_status != nullptr) {
			chat_ui.role_status->set_text(TTR("Switch failed: {v}").format(Dictionary({ { "v", _error_message_label(String(out.get("message", ""))) } })));
		}
		render_ui.last_role_signature = String();
		return;
	}
	render_ui.last_role_signature = String();
	_render_roles(host);
	if (chat_ui.status != nullptr) {
		chat_ui.status->set_text(TTR("Chat primary role switched to {v}; additional roles cleared.").format(Dictionary({ { "v", role } })));
	}
}

void AgentDock::_toggle_role(int p_index) {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || chat_ui.roles_menu == nullptr || p_index < 0) {
		return;
	}
	const String role = String(chat_ui.roles_menu->get_popup()->get_item_metadata(p_index));
	if (role.is_empty()) {
		return;
	}
	const String chat_id = host->chat_active_id();
	const Array current = host->chat_team_roles(chat_id);
	Array next;
	bool found = false;
	for (int i = 0; i < current.size(); i++) {
		if (String(current[i]) == role) {
			found = true;
		} else {
			next.push_back(current[i]);
		}
	}
	if (!found) {
		next.push_back(role);
	}
	if (next.is_empty()) {
		render_ui.last_role_signature = String();
		_render_roles(host);
		if (chat_ui.role_status != nullptr) {
			chat_ui.role_status->set_text(TTR("Keep at least one role"));
		}
		return;
	}
	const Dictionary out = host->llm_set_roles(chat_id, next);
	if (!bool(out.get("ok", false))) {
		render_ui.last_role_signature = String();
		_render_roles(host);
		if (chat_ui.role_status != nullptr) {
			chat_ui.role_status->set_text(TTR("Switch failed: {v}").format(Dictionary({ { "v", _error_message_label(String(out.get("message", ""))) } })));
		}
		return;
	}
	render_ui.last_role_signature = String();
	_render_roles(host);
	if (chat_ui.status != nullptr) {
		String joined;
		for (int i = 0; i < next.size(); i++) {
			if (!joined.is_empty()) {
				joined += " + ";
			}
			joined += _role_label(String(next[i]));
		}
		chat_ui.status->set_text(TTR("Chat roles set to {joined}; the next tool surface uses the combined set, with deny taking priority.").format(Dictionary({ { "joined", joined } })));
	}
}

void AgentDock::_toggle_chat_raw() {
	chat_ui.raw_visible = !chat_ui.raw_visible;
	if (chat_ui.view != nullptr) {
		chat_ui.view->set_visible(chat_ui.raw_visible);
	}
	if (chat_ui.cards != nullptr) {
		chat_ui.cards->set_visible(!chat_ui.raw_visible);
	}
	if (chat_ui.cards_margin != nullptr) {
		chat_ui.cards_margin->set_visible(!chat_ui.raw_visible && chat_ui.cards->get_child_count() > 0);
	}
	if (chat_ui.raw_toggle != nullptr) {
		chat_ui.raw_toggle->set_text(chat_ui.raw_visible ? TTR("Cards") : TTR("Raw"));
	}
}

void AgentDock::_close_card_details() {
	if (flow_ui.card_dialog != nullptr) {
		flow_ui.card_dialog->hide();
	}
}

void AgentDock::_show_artifact_preview(const String &p_path) {
	if (artifact_ui.preview == nullptr || artifact_ui.preview_image == nullptr) {
		return;
	}
	const Ref<Texture2D> texture = _load_preview_texture_cached(p_path);
	if (texture.is_null()) {
		if (chat_ui.status != nullptr) {
			chat_ui.status->set_text(TTR("Cannot preview {path}").format(Dictionary({ { "path", p_path } })));
		}
		return;
	}
	artifact_ui.preview_current_path = p_path;
	_apply_artifact_badge(artifact_ui.preview_kind, p_path);
	const String extension = p_path.get_extension().to_upper();
	const int64_t size = int64_t(FileAccess::get_size(p_path));
	String meta = size > 0 ? String::humanize_size(uint64_t(size)) : String();
	if (texture->get_width() > 0 && texture->get_height() > 0) {
		if (!meta.is_empty()) {
			meta += String::utf8("  ·  ");
		}
		meta += vformat("%d × %d", texture->get_width(), texture->get_height());
	}
	if (!extension.is_empty()) {
		if (!meta.is_empty()) {
			meta += String::utf8("  ·  ");
		}
		meta += extension;
	}
	artifact_ui.preview_title->set_text(p_path.get_file());
	artifact_ui.preview_meta->set_text(meta);
	artifact_ui.preview_path->set_text(p_path);
	artifact_ui.preview->set_tooltip_text(p_path);
	artifact_ui.preview_image->set_texture(texture);
	artifact_ui.preview->set_visible(true);
	if (artifact_ui.receipt_card != nullptr) {
		// The receipt repeats what the preview already shows; hiding it frees
		// transcript space while the image is open.
		artifact_ui.receipt_card->set_visible(false);
	}
	if (chat_ui.split != nullptr) {
		// Bias the split toward the transcript. The preview gets a stable
		// inspector-sized pane while the conversation keeps the majority.
		chat_ui.split->call_deferred("set_split_offset", 0);
	}
}

void AgentDock::_hide_artifact_preview() {
	if (artifact_ui.preview != nullptr) {
		artifact_ui.preview->set_visible(false);
	}
	if (artifact_ui.receipt_card != nullptr) {
		artifact_ui.receipt_card->set_visible(true);
	}
	if (artifact_ui.preview_expanded) {
		artifact_ui.preview_expanded = false;
		if (chat_ui.body_scroll != nullptr) {
			chat_ui.body_scroll->set_visible(true);
		}
		if (artifact_ui.preview_expand != nullptr) {
			artifact_ui.preview_expand->set_text(TTR("Expand"));
		}
	}
	chat_ui.follow_bottom = true;
}

void AgentDock::_toggle_artifact_expanded() {
	if (artifact_ui.preview == nullptr || artifact_ui.preview_expand == nullptr) {
		return;
	}
	artifact_ui.preview_expanded = !artifact_ui.preview_expanded;
	if (chat_ui.body_scroll != nullptr) {
		chat_ui.body_scroll->set_visible(!artifact_ui.preview_expanded);
	}
	artifact_ui.preview_expand->set_text(artifact_ui.preview_expanded ? TTR("Back to Chat") : "Expand");
	if (chat_ui.split != nullptr) {
		chat_ui.split->call_deferred("set_split_offset", 0);
	}
}

void AgentDock::_reveal_current_artifact() {
	if (!artifact_ui.preview_current_path.is_empty()) {
		_reveal_artifact(artifact_ui.preview_current_path);
	}
}

void AgentDock::_open_card_details(Dictionary p_card) {
	if (flow_ui.card_dialog == nullptr || flow_ui.card_detail == nullptr) {
		return;
	}
	const String kind = String(p_card.get("kind", "message"));
	const String status = String(p_card.get("status", "info"));
	const String card_title = String(p_card.get("title", TTR("Cards")));
	const String tool = String(p_card.get("tool", ""));
	const String call_id = String(p_card.get("call_id", ""));
	const String content = String(p_card.get("content", ""));
	const Dictionary args = p_card.get("args", Dictionary());

	String text = card_title + "\n";
	text += TTR("Type: {v}    Status: {v1}\n").format(Dictionary({ { "v", _card_kind_label(kind) }, { "v1", _status_label(status) } }));
	if (!tool.is_empty()) {
		text += TTR("Tool: {tool}\n").format(Dictionary({ { "tool", tool } }));
	}
	if (!call_id.is_empty()) {
		text += TTR("Call: {call_id}\n").format(Dictionary({ { "call_id", call_id } }));
	}
	if (!args.is_empty()) {
		text += TTR("\nArguments\n") + JSON::stringify(args, "  ") + "\n";
	}
	if (!content.is_empty()) {
		text += TTR("\nContent\n") + content + "\n";
	}
	const String result_text = String(p_card.get("result_text", ""));
	if (!result_text.is_empty() && result_text != content) {
		text += TTR("\nResult\n") + result_text + "\n";
	}
	flow_ui.card_detail->set_text(text);
	const String image_path = String(p_card.get("image_path", ""));
	if (!image_path.is_empty()) {
		const Ref<Texture2D> texture = _load_preview_texture_cached(image_path);
		if (texture.is_valid()) {
			const int width = texture->get_width();
			const int height = texture->get_height();
			const int max_width = 480;
			const int draw_width = MIN(width, max_width);
			const int draw_height = width > 0 ? MAX(1, height * draw_width / width) : height;
			flow_ui.card_detail->add_newline();
			flow_ui.card_detail->add_image(texture, draw_width, draw_height);
			flow_ui.card_detail->add_newline();
		}
	}
	flow_ui.card_detail_title->set_text(kind == "artifact" && !image_path.is_empty()
					? TTR("Artifact Preview: {v}").format(Dictionary({ { "v", _shorten(card_title, 40) } }))
					: TTR("Card Details | ") + _shorten(card_title, 40));
	const bool can_edit_args = kind == "tool" && bool(p_card.get("retryable", false)) && !call_id.is_empty();
	if (flow_ui.card_retry_edit != nullptr) {
		flow_ui.card_retry_edit->set_visible(can_edit_args);
	}
	flow_ui.card_retry_payload = can_edit_args ? p_card : Dictionary();
	flow_ui.card_dialog->set_visible(true);
	flow_ui.card_dialog->move_to_front();
}

void AgentDock::_apply_scroll(RichTextLabel *p_view, int p_line, const String &p_meta_key, const String &p_meta_value) {
	if (p_view == nullptr) {
		return;
	}
	p_view->scroll_to_line(p_line);
	p_view->set_meta(p_meta_key, p_meta_value);
}

void AgentDock::_retry_last_turn() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary out = host->llm_retry_chat(host->chat_active_id());
	if (!bool(out.get("ok", false)) && chat_ui.status != nullptr) {
		chat_ui.status->set_text(vformat(String::utf8("Retry failed: %s"),
				_error_message_label(String(out.get("message", "")))));
	}
}

void AgentDock::_jump_to_latest() {
	if (chat_ui.body_scroll == nullptr) {
		return;
	}
	VScrollBar *bar = chat_ui.body_scroll->get_v_scroll_bar();
	if (bar == nullptr) {
		return;
	}
	chat_ui.scroll_guard = true;
	bar->set_value(MAX(0.0, bar->get_max() - bar->get_page()));
	chat_ui.follow_bottom = true;
	chat_ui.scroll_guard = false;
	if (chat_ui.jump_row != nullptr) {
		chat_ui.jump_row->set_visible(false);
	}
}

void AgentDock::_copy_card_message(Button *p_button, const String &p_content) {
	// Clipboard is the only place this text is useful after the fact; the
	// button reports what happened and the next rebuild puts the label back.
	if (!p_content.is_empty()) {
		DisplayServer::get_singleton()->clipboard_set(p_content);
	}
	if (p_button != nullptr) {
		p_button->set_text(TTR("Copied"));
	}
}

void AgentDock::_locate_card(const String &p_kind, const String &p_call_id) {
	// Task and activity detail belong to the team drawer. Never switch to a
	// hidden legacy workspace tab from a transcript card.
	(void)p_kind;
	(void)p_call_id;
	_open_workbench();
}

String AgentDock::_first_content_line(const String &p_text) const {
	const PackedStringArray lines = p_text.replace("\r\n", "\n").split("\n");
	for (int i = 0; i < lines.size(); i++) {
		const String line = lines[i].strip_edges();
		if (!line.is_empty()) {
			return line;
		}
	}
	return String();
}

Array AgentDock::_markdown_blocks(const String &p_text, const Array &p_mentions) {
	// Prose and tables are separate blocks: a table is built through the
	// RichTextLabel table API so its columns can claim width by content, which
	// bbcode's fixed `[table=N]` equal split can not do in a narrow dock.
	const String text = p_text.replace("\r\n", "\n");
	const PackedStringArray lines = text.split("\n");
	Array blocks;
	String out;
	bool in_code = false;
	auto flush_text = [&]() {
		if (out.is_empty()) {
			return;
		}
		Dictionary block;
		block["type"] = "text";
		block["bbcode"] = out;
		blocks.push_back(block);
		out = String();
	};
	for (int line_index = 0; line_index < lines.size(); line_index++) {
		const String raw_line = lines[line_index];
		if (raw_line.strip_edges().begins_with("```")) {
			if (in_code) {
				out += "[/code]\n";
				in_code = false;
			} else {
				out += "[code]\n";
				in_code = true;
			}
			continue;
		}
		if (in_code) {
			out += raw_line.replace("[", "[lb]") + "\n";
			continue;
		}
		if (raw_line.find("|") >= 0 && line_index + 1 < lines.size() &&
				_md_table_separator(lines[line_index + 1])) {
			const PackedStringArray header = _md_table_cells(raw_line);
			const int cols = header.size();
			int end = line_index + 2;
			while (end < lines.size()) {
				const String row = lines[end];
				if (row.strip_edges().is_empty() || row.find("|") < 0) {
					break;
				}
				end++;
			}
			if (end > line_index + 2 && cols > 0) {
				flush_text();
				Array weights;
				for (int c = 0; c < cols; c++) {
					weights.push_back(4);
				}
				Array header_cells;
				for (int c = 0; c < cols; c++) {
					const String cell = c < header.size() ? header[c] : String();
					weights.set(c, MIN(28, MAX(int(weights[c]), _md_widest_token(cell))));
					header_cells.push_back(_markdown_inline_to_bbcode(cell, p_mentions, true));
				}
				Array rows;
				for (int r = line_index + 2; r < end; r++) {
					const PackedStringArray cells = _md_table_cells(lines[r]);
					Array row_cells;
					for (int c = 0; c < cols; c++) {
						const String cell = c < cells.size() ? cells[c] : String();
						weights.set(c, MIN(28, MAX(int(weights[c]), _md_widest_token(cell))));
						row_cells.push_back(_markdown_inline_to_bbcode(cell, p_mentions, false));
					}
					rows.push_back(row_cells);
				}
				Dictionary table;
				table["type"] = "table";
				table["cols"] = cols;
				table["header"] = header_cells;
				table["rows"] = rows;
				table["weights"] = weights;
				blocks.push_back(table);
				line_index = end - 1;
				continue;
			}
		}
		String line = raw_line;
		if (line.begins_with("### ") || line.begins_with("## ") || line.begins_with("# ")) {
			const int prefix = line.begins_with("### ") ? 4 : (line.begins_with("## ") ? 3 : 2);
			out += _markdown_inline_to_bbcode(line.substr(prefix), p_mentions, true) + "\n";
			continue;
		}
		if (line.begins_with("- ") || line.begins_with("* ")) {
			line = String::utf8("• ") + line.substr(2);
		}
		out += _markdown_inline_to_bbcode(line, p_mentions) + "\n";
	}
	if (in_code) {
		out += "[/code]\n";
	}
	flush_text();
	return blocks;
}

void AgentDock::_render_markdown(RichTextLabel *p_label, const String &p_text, const Array &p_mentions) {
	const Array blocks = _markdown_blocks(p_text, p_mentions);
	p_label->clear();
	for (int b = 0; b < blocks.size(); b++) {
		if (blocks[b].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary block = blocks[b];
		if (String(block.get("type", "")) == "text") {
			p_label->append_text(String(block.get("bbcode", "")));
			continue;
		}
		const int cols = int(block.get("cols", 0));
		if (cols <= 0) {
			continue;
		}
		const Array header = block.get("header", Array());
		const Array rows = block.get("rows", Array());
		const int available = chat_ui.body_scroll != nullptr ? int(chat_ui.body_scroll->get_size().x) : 520;
		if (cols >= 3 && available < 460) {
			// A three-column CJK table can not keep its columns apart in a narrow
			// dock; stacking each row as a labeled mini-card stays readable.
			for (int r = 0; r < rows.size(); r++) {
				const Array cells = rows[r];
				for (int c = 0; c < cols; c++) {
					const String cell = c < cells.size() ? String(cells[c]) : String();
					if (c == 0) {
						p_label->append_text(cell.is_empty() ? String("[b]—[/b]") : "[b]" + cell + "[/b]");
					} else {
						const String head = c < header.size() ? String(header[c]) : String();
						if (!head.is_empty()) {
							p_label->append_text("[color=#" + kAgentMuted.to_html() + "]" + head + "[/color] ");
						}
						p_label->append_text(cell);
					}
					p_label->add_newline();
				}
				p_label->add_newline();
			}
			continue;
		}
		p_label->push_table(cols);
		const Array weights = block.get("weights", Array());
		for (int c = 0; c < cols; c++) {
			p_label->set_table_column_expand(c, true, c < weights.size() ? MAX(1, int(weights[c])) : 1);
		}
		auto draw_cell = [&](const String &p_cell, bool p_header) {
			p_label->push_cell();
			p_label->set_cell_padding(Rect2(7, 4, 7, 4));
			p_label->set_cell_border_color(kAgentBorder);
			p_label->set_cell_row_background_color(p_header ? kWashA05 : Color(1, 1, 1, 0.025f),
					p_header ? kWashA05 : kTransparent);
			p_label->append_text(p_cell);
			p_label->pop();
		};
		for (int c = 0; c < cols; c++) {
			draw_cell(c < header.size() ? String(header[c]) : String(), true);
		}
		for (int r = 0; r < rows.size(); r++) {
			const Array cells = rows[r];
			for (int c = 0; c < cols; c++) {
				draw_cell(c < cells.size() ? String(cells[c]) : String(), false);
			}
		}
		p_label->pop();
		p_label->add_newline();
	}
}

String AgentDock::_markdown_inline_to_bbcode(const String &p_line, const Array &p_mentions, bool p_bold_all) {
	// Inline escaping is shared by prose and table cells: the model writes
	// markdown brackets literally, while the bubble speaks bbcode.
	String line = p_line;
	String formatted;
	bool bold = p_bold_all;
	if (p_bold_all) {
		formatted += "[b]";
	}
	bool code = false;
	bool mention = false;
	for (int i = 0; i < line.length(); i++) {
		const char32_t ch = line[i];
		if (ch == '`') {
			if (!code && !p_mentions.is_empty()) {
				// dsh ui-deliverables resolves an inline-code token only when
				// it is exactly a produced path, or exactly the basename of
				// exactly one produced path; a shared basename stays inert
				// rather than opening the wrong file. The bbcode carries an
				// index so no path character can break the markup.
				const int close = line.find(String("`"), i + 1);
				const String token = close > i ? line.substr(i + 1, close - i - 1) : String();
				const int target = _mention_target(token, p_mentions);
				if (target >= 0) {
					const int index = chat_ui.mention_targets.size();
					chat_ui.mention_targets.push_back(String(p_mentions[target]));
					formatted += "[url=" + itos(index) + "]";
					mention = true;
					code = true;
					continue;
				}
			}
			if (mention) {
				formatted += "[/url]";
				mention = false;
				code = false;
			} else {
				formatted += code ? String("[/code]") : String("[code]");
				code = !code;
			}
			continue;
		}
		if (!code && ch == '*' && i + 1 < line.length() && line[i + 1] == '*') {
			formatted += bold ? String("[/b]") : String("[b]");
			bold = !bold;
			i++;
			continue;
		}
		if (ch == '[') {
			formatted += "[lb]";
			continue;
		}
		formatted += String::chr(ch);
	}
	if (bold) {
		formatted += "[/b]";
	}
	if (mention) {
		formatted += "[/url]";
	} else if (code) {
		formatted += "[/code]";
	}
	return formatted;
}

int AgentDock::_mention_target(const String &p_token, const Array &p_paths) const {
	if (p_token.is_empty()) {
		return -1;
	}
	const int exact = p_paths.find(p_token);
	if (exact >= 0) {
		return exact;
	}
	int basename_match = -1;
	for (int i = 0; i < p_paths.size(); i++) {
		if (String(p_paths[i]).get_file() != p_token) {
			continue;
		}
		if (basename_match >= 0) {
			// Two produced paths share this basename; a mention that guessed
			// between them could open the wrong file, so it stays inert.
			return -1;
		}
		basename_match = i;
	}
	return basename_match;
}

void AgentDock::_on_chat_mention_clicked(const Variant &p_meta) {
	const int index = int(p_meta);
	if (index < 0 || index >= chat_ui.mention_targets.size()) {
		return;
	}
	_open_artifact(chat_ui.mention_targets[index]);
}

void AgentDock::_on_team_activity_input(const Ref<InputEvent> &p_event, const String &p_key) {
	const Ref<InputEventMouseButton> mouse = p_event;
	if (mouse.is_valid() && mouse->is_pressed() && mouse->get_button_index() == MouseButton::LEFT) {
		accept_event();
		_toggle_card_expanded(p_key);
	}
}

void AgentDock::_on_tool_row_pressed(const String &p_key, const Dictionary &p_card) {
	const String call_id = String(p_card.get("call_id", ""));
	// The grouped tool row keeps the historical CardDetails* name, so it also
	// stands in for the per-card details button: remember the failed call so the
	// "Edit Arguments and Retry" button in the card panel can act on it.
	if (bool(p_card.get("retryable", false)) && !call_id.is_empty()) {
		flow_ui.card_retry_payload = p_card;
		if (flow_ui.card_retry_edit != nullptr) {
			flow_ui.card_retry_edit->set_visible(true);
		}
	}
	_toggle_card_expanded(p_key);
}

void AgentDock::_toggle_card_expanded(const String &p_key) {
	const bool was_open = chat_ui.expanded_cards.has(p_key) && bool(chat_ui.expanded_cards[p_key]);
	chat_ui.expanded_cards[p_key] = !was_open;
	render_ui.last_cards_signature = String();
	AgentHost *host = AgentHost::get_singleton();
	if (host != nullptr) {
		_render_chat(host);
	}
}

void AgentDock::_toggle_think_row(const String &p_key, Label *p_body, Label *p_preview, Button *p_toggle) {
	if (p_body == nullptr) {
		return;
	}
	const bool open = !p_body->is_visible();
	p_body->set_visible(open);
	if (p_preview != nullptr) {
		p_preview->set_visible(!open);
	}
	if (p_toggle != nullptr) {
		String text = TTR("Think");
		if (bool(p_toggle->get_meta("live", false))) {
			text = TTR("thinking");
		}
		p_toggle->set_text(text);
	}
	chat_ui.expanded_cards[p_key] = open;
}

void AgentDock::_on_chat_scroll_value_changed(double p_value) {
	if (chat_ui.scroll_guard || chat_ui.body_scroll == nullptr) {
		return;
	}
	VScrollBar *bar = chat_ui.body_scroll->get_v_scroll_bar();
	if (bar == nullptr) {
		return;
	}
	const double max_scroll = bar->get_max() - bar->get_page();
	chat_ui.follow_bottom = max_scroll <= 0.0 || p_value >= max_scroll - 4.0;
	if (chat_ui.jump_row != nullptr) {
		chat_ui.jump_row->set_visible(!chat_ui.follow_bottom && max_scroll > 0.0);
	}
}

void AgentDock::_on_chat_scroll_changed() {
	if (chat_ui.body_scroll == nullptr) {
		return;
	}
	VScrollBar *bar = chat_ui.body_scroll->get_v_scroll_bar();
	if (bar == nullptr) {
		return;
	}
	const int max_value = int(bar->get_max());
	const int page = int(bar->get_page());
	if (max_value == chat_ui.scroll_last_max && page == chat_ui.scroll_last_page) {
		return;
	}
	chat_ui.scroll_last_max = max_value;
	chat_ui.scroll_last_page = page;
	if (chat_ui.follow_bottom) {
		_snap_chat_to_bottom();
	}
}

void AgentDock::_snap_chat_to_bottom() {
	if (chat_ui.body_scroll == nullptr) {
		return;
	}
	VScrollBar *bar = chat_ui.body_scroll->get_v_scroll_bar();
	if (bar == nullptr) {
		return;
	}
	const int target = MAX(0, int(bar->get_max() - bar->get_page()));
	chat_ui.scroll_guard = true;
	chat_ui.body_scroll->set_v_scroll(target);
	chat_ui.scroll_guard = false;
}

void AgentDock::_scroll_chat_to_bottom(bool p_force) {
	if (chat_ui.body_scroll == nullptr) {
		return;
	}
	if (!p_force && !chat_ui.follow_bottom) {
		// The user scrolled up to read history; a rebuild must not yank the
		// transcript back to the tail. Only a new turn, an explicit jump or
		// returning from the artifact preview re-enables following.
		return;
	}
	// Keep following layout changes until the new receipt/approval rows are
	// sized. If the user scrolls up, value_changed turns following off.
	chat_ui.follow_bottom = true;
	chat_ui.scroll_last_max = -1;
	chat_ui.scroll_last_page = -1;
	_snap_chat_to_bottom();
	chat_ui.body_scroll->set_deferred("scroll_vertical", 1000000);
}

} // namespace agent

#endif // TOOLS_ENABLED
