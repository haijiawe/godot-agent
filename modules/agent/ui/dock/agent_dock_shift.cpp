/**************************************************************************/
/*  agent_dock_shift.cpp                                                  */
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

#include "ui/dock/agent_dock_shift_internal.h"

#ifdef TOOLS_ENABLED

namespace agent {

void AgentDock::_on_shift_subagents_pressed() {
	shift_ui.sub_popup_open = !shift_ui.sub_popup_open;
	_render_shift(nullptr, shift_ui.state_cache, shift_ui.cards_cache);
}

void AgentDock::_on_shift_sub_scrim_input(const Ref<InputEvent> &p_event) {
	Ref<InputEventMouseButton> mb = p_event;
	if (mb.is_valid() && mb->get_button_index() == MouseButton::LEFT && mb->is_pressed()) {
		_on_shift_sub_popup_close();
	}
}

void AgentDock::_on_shift_sub_popup_close() {
	if (!shift_ui.sub_popup_open) {
		return;
	}
	shift_ui.sub_popup_open = false;
	_render_shift(nullptr, shift_ui.state_cache, shift_ui.cards_cache);
}

void AgentDock::_open_shift_thread(const String &p_key) {
	shift_ui.view_key = p_key;
	shift_ui.sub_popup_open = false;
	_render_shift(nullptr, shift_ui.state_cache, shift_ui.cards_cache);
}

void AgentDock::_on_shift_back_pressed() {
	_open_shift_thread(String());
}

void AgentDock::_on_shift_task_toggle() {
	bool was_at_bottom = true;
	if (shift_ui.feed_scroll != nullptr) {
		if (VScrollBar *vbar = shift_ui.feed_scroll->get_v_scroll_bar()) {
			was_at_bottom = vbar->get_value() >= vbar->get_max() - vbar->get_page() - 24.0;
		}
	}
	shift_ui.tasks_open = !shift_ui.tasks_open;
	if (shift_ui.task_scroll != nullptr) {
		const int count = shift_ui.task_rows != nullptr ? shift_ui.task_rows->get_child_count() : 0;
		const bool show_rows = shift_ui.tasks_open && count > 0;
		shift_ui.task_scroll->set_visible(show_rows);
		if (show_rows) {
			const int visible_rows = MIN(count, 4);
			const int list_h = visible_rows * 46 + MAX(0, visible_rows - 1) * 6 + 8;
			shift_ui.task_scroll->set_custom_minimum_size(Size2(0, list_h));
		}
	}
	if (shift_ui.task_toggle_label != nullptr) {
		shift_ui.task_toggle_label->set_text(shift_ui.tasks_open ? TTR(String::utf8("收起 ▴")) : TTR(String::utf8("展开 ▾")));
	}
	if (shift_ui.task_toggle != nullptr) {
		shift_ui.task_toggle->set_tooltip_text(shift_ui.tasks_open ? TTR(String::utf8("收起任务列表")) : TTR(String::utf8("展开任务列表")));
	}
	// Signature includes the drawer state so the next periodic refresh does not
	// snap the drawer back to its previous state.
	shift_ui.last_signature = String();
	// Resizing the drawer changes the feed viewport height; keep the latest
	// message in view when the user was already reading at the bottom.
	if (was_at_bottom) {
		shift_ui.feed_pending_scroll = -1.0;
		shift_ui.feed_scroll_frames = 0;
	}
}

void AgentDock::_on_shift_thread_input(const Ref<InputEvent> &p_event, const String &p_key) {
	Ref<InputEventMouseButton> mb = p_event;
	if (mb.is_valid() && mb->get_button_index() == MouseButton::LEFT && mb->is_pressed()) {
		_open_shift_thread(p_key);
	}
}

void AgentDock::_on_shift_task_row_input(const Ref<InputEvent> &p_event, const String &p_key) {
	_on_shift_thread_input(p_event, p_key);
}

void AgentDock::_on_shift_starter_pressed(const String &p_text) {
	if (chat_ui.input == nullptr) {
		return;
	}
	chat_ui.input->set("text", p_text);
	chat_ui.input->call("grab_focus");
	if (chat_ui.send != nullptr && chat_ui.send->is_visible()) {
		_send_chat();
	}
}

void AgentDock::_on_shift_at_chip_pressed() {
	if (chat_ui.input == nullptr) {
		return;
	}
	chat_ui.input->call("grab_focus");
	String text = chat_ui.input->get_text();
	int pos = chat_ui.input->get_caret_column();
	if (pos < 0 || pos > text.length()) {
		pos = text.length();
	}
	String insert = String::utf8("@");
	if (pos > 0) {
		const String prev = text.substr(pos - 1, 1);
		if (prev != " " && prev != "\n" && prev != "\t") {
			insert = String::utf8(" @");
		}
	}
	text = text.substr(0, pos) + insert + text.substr(pos);
	chat_ui.input->set_text(text);
	chat_ui.input->set_caret_column(pos + insert.length());
	_open_chat_reference_popup(String(), pos + insert.length());
}

void AgentDock::_on_shift_auto_chip_pressed() {
	const String cur = shift_ui.tier_cache.is_empty() ? String("write") : shift_ui.tier_cache;
	if (cur == "read-only") {
		const String prev = (shift_ui.tier_before_readonly == "danger" || shift_ui.tier_before_readonly == "full")
				? shift_ui.tier_before_readonly
				: String("write");
		if (prev == "write") {
			_apply_shift_permission_tier("write");
		}
		_apply_shift_permission_tier("danger");
		return;
	}
	const String target = (cur == "danger" || cur == "full") ? String("write") : String("danger");
	_apply_shift_permission_tier(target);
}

void AgentDock::_on_shift_readonly_chip_pressed() {
	const String cur = shift_ui.tier_cache.is_empty() ? String("write") : shift_ui.tier_cache;
	if (cur == "read-only") {
		const String target = (shift_ui.tier_before_readonly.is_empty() || shift_ui.tier_before_readonly == "read-only")
				? String("write")
				: shift_ui.tier_before_readonly;
		_apply_shift_permission_tier(target);
		return;
	}
	shift_ui.tier_before_readonly = cur;
	_apply_shift_permission_tier("read-only");
}

void AgentDock::_apply_shift_permission_tier(const String &p_tier) {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || p_tier.is_empty()) {
		return;
	}
	const Dictionary result = host->set_host_tier(p_tier);
	if (!bool(result.get("ok", false))) {
		shift_ui.permission_error = String(result.get("message", String()));
		if (shift_ui.permission_error.is_empty()) {
			shift_ui.permission_error = TTR(String::utf8("当前无法切换权限"));
		}
		shift_ui.tier_cache = String(host->get_snapshot().get("tier", shift_ui.tier_cache));
		_refresh_shift_permission_chips(shift_ui.tier_cache);
		shift_ui.last_signature = String();
		_render_shift(host, host->llm_state(), host->llm_cards());
		return;
	}
	shift_ui.permission_error = String();
	shift_ui.tier_cache = String(result.get("tier", p_tier));
	_refresh_tier_button(shift_ui.tier_cache);
	_refresh_shift_permission_chips(shift_ui.tier_cache);
	shift_ui.last_signature = String();
	_render_shift(host, host->llm_state(), host->llm_cards());
	refresh(host->get_snapshot());
}

void AgentDock::_refresh_shift_permission_chips(const String &p_tier) {
	shift_ui.tier_cache = p_tier.is_empty() ? String("read-only") : p_tier;
	const bool readonly = shift_ui.tier_cache == "read-only";
	const bool auto_on = shift_ui.tier_cache == "danger" || shift_ui.tier_cache == "full";
	const Color chip_bg(0.165f, 0.115f, 0.215f, 0.78f);
	const Color chip_hover(0.230f, 0.160f, 0.290f, 0.92f);
	if (shift_ui.at_chip != nullptr) {
		_shift_style_button(shift_ui.at_chip, Color(0.170f, 0.190f, 0.220f, 0.85f), chip_hover, kShiftBorderSoft, kShiftBlue, 7, 9, 3);
	}
	if (shift_ui.perm_chip != nullptr) {
		String label = TTR(String::utf8("每次询问"));
		String hint = TTR(String::utf8("每次写入都会先询问"));
		if (readonly) {
			label = TTR(String::utf8("只读"));
			hint = TTR(String::utf8("只允许读取和查询，不允许修改工程"));
		} else if (shift_ui.tier_cache == "full") {
			label = TTR(String::utf8("全部允许"));
			hint = TTR(String::utf8("不再确认任何写入或运行操作"));
		} else if (auto_on) {
			label = TTR(String::utf8("自动审批"));
			hint = TTR(String::utf8("常规写入自动执行，高风险操作仍需审批"));
		}
		shift_ui.perm_chip->set_text(label + String::utf8(" ⌄"));
		shift_ui.perm_chip->set_tooltip_text(TTR(String::utf8("当前权限：{label}。点击切换")).format(Dictionary({ { "label", label } })));
		if (readonly) {
			_shift_style_button(shift_ui.perm_chip, Color(kShiftAmber.r, kShiftAmber.g, kShiftAmber.b, 0.16f),
					Color(kShiftAmber.r, kShiftAmber.g, kShiftAmber.b, 0.24f),
					Color(kShiftAmber.r, kShiftAmber.g, kShiftAmber.b, 0.45f), kShiftAmberLight, 7, 9, 3);
		} else if (auto_on) {
			_shift_style_button(shift_ui.perm_chip, Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.16f),
					Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.24f),
					Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.45f), kShiftAccentLight, 7, 9, 3);
		} else {
			_shift_style_button(shift_ui.perm_chip, chip_bg, chip_hover, kShiftBorderSoft, kShiftSoft, 7, 9, 3);
		}
		shift_ui.perm_chip->set_tooltip_text(TTR(String::utf8("当前权限：{label}。点击切换")).format(Dictionary({ { "label", label } })));
	}
	_refresh_shift_permission_popup();
}

void AgentDock::_refresh_shift_permission_popup() {
	if (shift_ui.perm_rows.is_empty()) {
		return;
	}
	for (int i = 0; i < shift_ui.perm_rows.size(); i++) {
		Button *row = shift_ui.perm_rows[i];
		if (row == nullptr) {
			continue;
		}
		const String tier = String(row->get_meta("tier", String()));
		const bool active = tier == shift_ui.tier_cache;
		const String name = String(row->get_meta("label", String()));
		row->set_text((active ? String::utf8("✓ ") : String::utf8("　")) + name);
		if (active) {
			_shift_style_button(row, Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.16f),
					Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.24f),
					Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.35f), kShiftAccentLight, 7, 10, 0);
		} else {
			_shift_style_button(row, Color(0, 0, 0, 0), Color(1, 1, 1, 0.06f), Color(0, 0, 0, 0), kShiftSoft, 7, 10, 0);
			row->add_theme_color_override("font_hover_color", kShiftBright);
		}
	}
}

void AgentDock::_on_shift_permission_chip_pressed() {
	if (shift_ui.perm_panel != nullptr && shift_ui.perm_panel->is_visible()) {
		_close_shift_permission_popup();
		return;
	}
	_open_shift_permission_popup();
}

void AgentDock::_on_shift_permission_scrim_input(const Ref<InputEvent> &p_event) {
	Ref<InputEventMouseButton> mouse = p_event;
	if (mouse.is_valid() && mouse->is_pressed() && mouse->get_button_index() == MouseButton::LEFT) {
		_close_shift_permission_popup();
	}
}

void AgentDock::_on_shift_permission_pick(const String &p_tier) {
	_close_shift_permission_popup();
	_apply_shift_permission_tier(p_tier);
}

void AgentDock::_open_shift_permission_popup() {
	if (shift_ui.perm_panel == nullptr || shift_ui.perm_chip == nullptr) {
		return;
	}
	_refresh_shift_permission_popup();
	shift_ui.perm_panel->set_visible(true);
	const Size2 panel_size = shift_ui.perm_panel->get_combined_minimum_size();
	const Vector2 chip_pos = shift_ui.perm_chip->get_global_transform().get_origin();
	const Size2 chip_size = shift_ui.perm_chip->get_size();
	Vector2 pos(chip_pos.x, chip_pos.y - panel_size.y - 6);
	if (pos.y < 8) {
		pos.y = chip_pos.y + chip_size.y + 6;
	}
	const Rect2 dock_rect = get_global_rect();
	if (dock_rect.size.x >= panel_size.x + 16) {
		pos.x = CLAMP(pos.x, dock_rect.position.x + 8.0f, dock_rect.position.x + dock_rect.size.x - panel_size.x - 8.0f);
	} else {
		pos.x = CLAMP(pos.x, 8.0f, MAX(8.0f, get_viewport_rect().size.x - panel_size.x - 8.0f));
	}
	shift_ui.perm_panel->set_position(pos);
	shift_ui.perm_panel->set_size(panel_size);
	if (shift_ui.perm_scrim != nullptr) {
		shift_ui.perm_scrim->set_visible(true);
	}
	shift_ui.perm_open = true;
}

void AgentDock::_close_shift_permission_popup() {
	if (shift_ui.perm_panel != nullptr) {
		shift_ui.perm_panel->set_visible(false);
	}
	if (shift_ui.perm_scrim != nullptr) {
		shift_ui.perm_scrim->set_visible(false);
	}
	shift_ui.perm_open = false;
}

void AgentDock::_on_shift_approval_toggle_pressed() {
	shift_ui.approval_expanded = !shift_ui.approval_expanded;
	shift_ui.last_signature = String();
	AgentHost *host = AgentHost::get_singleton();
	if (host != nullptr) {
		_render_shift(host, host->llm_state(), host->llm_cards());
	}
}

void AgentDock::_on_shift_tool_toggled(const String &p_key) {
	const bool was_expanded = shift_ui.expanded_tools.has(p_key) && bool(shift_ui.expanded_tools[p_key]);
	shift_ui.expanded_tools[p_key] = !was_expanded;
	shift_ui.last_signature = String();
	AgentHost *host = AgentHost::get_singleton();
	if (host != nullptr) {
		_render_shift(host, host->llm_state(), host->llm_cards());
	}
}

void AgentDock::_on_shift_queued_cancel(int p_index) {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	host->llm_steer_remove(host->chat_active_id(), p_index);
	shift_ui.last_signature = String();
	_render_shift(host, host->llm_state(), host->llm_cards());
}

// ---------------------------------------------------------------------------
// Layout / ticking
// ---------------------------------------------------------------------------

void AgentDock::_layout_shift_overlays() {
	if (shift_ui.sub_panel != nullptr) {
		const float dock_w = MAX(get_size().x, 320.0f);
		const float dock_h = MAX(get_size().y, 240.0f);
		const float pop_w = MIN(680.0f, dock_w - 24.0f);
		int rows = shift_ui.sub_rows != nullptr ? shift_ui.sub_rows->get_child_count() : 0;
		float content_h = 110.0f + float(MAX(1, rows)) * 68.0f;
		float pop_h = MIN(content_h, MAX(150.0f, dock_h - 140.0f));
		shift_ui.sub_panel->set_anchor(SIDE_LEFT, 1.0f, false, false);
		shift_ui.sub_panel->set_anchor(SIDE_RIGHT, 1.0f, false, false);
		shift_ui.sub_panel->set_anchor(SIDE_TOP, 0.0f, false, false);
		shift_ui.sub_panel->set_anchor(SIDE_BOTTOM, 0.0f, false, false);
		shift_ui.sub_panel->set_offset(SIDE_LEFT, -pop_w - 14.0f);
		shift_ui.sub_panel->set_offset(SIDE_RIGHT, -14.0f);
		shift_ui.sub_panel->set_offset(SIDE_TOP, 64.0f);
		shift_ui.sub_panel->set_offset(SIDE_BOTTOM, 64.0f + pop_h);
	}
	if (shift_ui.feed_scroll != nullptr) {
		// Keep the scroll container sized to the remaining transcript space.
		shift_ui.feed_scroll->set_custom_minimum_size(Size2(0, 0));
		if (shift_ui.feed != nullptr) {
			MarginContainer *feed_margin = Object::cast_to<MarginContainer>(shift_ui.feed->get_parent());
			if (feed_margin != nullptr) {
				const float h = MAX(0.0f, shift_ui.feed_scroll->get_size().y - 24.0f);
				feed_margin->set_custom_minimum_size(Size2(0, h));
			}
		}
	}
}

void AgentDock::_tick_shift_ui(uint64_t p_now_ms) {
	// ScrollContainer max-scroll is only known after the rebuilt transcript has
	// been laid out; keep applying the pending target for a few frames so long
	// answers always land fully in view.
	if (shift_ui.feed_pending_scroll > -1.5 && shift_ui.feed_scroll != nullptr && shift_ui.feed != nullptr) {
		VScrollBar *bar = shift_ui.feed_scroll->get_v_scroll_bar();
		if (bar != nullptr) {
			const double max_scroll = MAX(0.0, bar->get_max() - bar->get_page());
			const double target = shift_ui.feed_pending_scroll < 0.0 ? max_scroll : MIN(shift_ui.feed_pending_scroll, max_scroll);
			shift_ui.feed_scroll->set_v_scroll(int(ceil(target - 0.5)));
		}
		shift_ui.feed_scroll_frames++;
		if (shift_ui.feed_scroll_frames >= 8) {
			shift_ui.feed_pending_scroll = -2.0;
		}
	}
	if (approval_ui.card == nullptr || !approval_ui.card->is_visible() || shift_ui.approval_countdown == nullptr) {
		return;
	}
	const double now_sec = OS::get_singleton() != nullptr ? double(p_now_ms) / 1000.0 : 0.0;
	if (shift_ui.approval_deadline > 0.0) {
		const int remaining = MAX(0, int(ceil(shift_ui.approval_deadline - now_sec)));
		if (remaining > 0) {
			shift_ui.approval_countdown->set_text(TTR(String::utf8("{remaining} 秒后自动拒绝")).format(Dictionary({ { "remaining", remaining } })));
		} else {
			shift_ui.approval_countdown->set_text(TTR(String::utf8("即将自动拒绝")));
		}
	}
}

// ---------------------------------------------------------------------------
// Rendering
// ---------------------------------------------------------------------------

// The SHIFT header overlays (chat chip row, task bar row) are anchored inside
// Buttons, which are not Containers: Godot never re-runs the anchor preset when
// the button's own size changes, so do it from the "resized" signal instead.
void AgentDock::_shift_fit_button_overlays() {
	const Button *buttons[2] = { chat_ui.model_button, shift_ui.task_toggle };
	for (const Button *button : buttons) {
		if (button == nullptr) {
			continue;
		}
		for (int i = 0; i < button->get_child_count(); i++) {
			MarginContainer *pad = Object::cast_to<MarginContainer>(button->get_child(i));
			if (pad != nullptr) {
				pad->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
			}
		}
	}
}

void AgentDock::_shift_fit_model_chip() {
	if (chat_ui.model_button == nullptr || chat_ui.model_chip_name == nullptr) {
		return;
	}
	const Ref<Font> name_font = chat_ui.model_chip_name->get_theme_font("font");
	const int name_font_size = chat_ui.model_chip_name->get_theme_font_size("font_size");
	float width = name_font.is_valid()
			? name_font->get_string_size(chat_ui.model_chip_name->get_text(), HORIZONTAL_ALIGNMENT_LEFT, -1, name_font_size).x
			: chat_ui.model_chip_name->get_combined_minimum_size().x;
	// Name label is clipped, so the line's own minimum size is exactly the
	// effort caption + gaps + chevron (hidden effort is excluded).
	if (Container *line = Object::cast_to<Container>(chat_ui.model_chip_name->get_parent())) {
		width += line->get_combined_minimum_size().x;
		if (Container *pad = Object::cast_to<Container>(line->get_parent())) {
			width += pad->get_theme_constant("margin_left") + pad->get_theme_constant("margin_right");
		}
	}
	chat_ui.model_button->set_custom_minimum_size(Size2(CLAMP(ceil(width) + 2.0f, 96.0f, 240.0f), 20));
}

void AgentDock::_shift_style_model_popup_rows() {
	if (chat_ui.model_group_list == nullptr && chat_ui.model_effort_list == nullptr) {
		return;
	}
	const Color row_hover(0.230f, 0.160f, 0.290f, 0.92f);
	const Color row_selected_bg(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.13f);
	const Color row_selected_border(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.36f);
	const Ref<Font> bold = _shift_bold_font();

	// Shared row skin for both the model list and the reasoning-effort list:
	// rounded rows with a pink-tinted selected state and an accent check mark.
	auto style_options = [&](VBoxContainer *p_list) {
		if (p_list == nullptr) {
			return;
		}
		for (int i = 0; i < p_list->get_child_count(); i++) {
			Node *child = p_list->get_child(i);
			if (Button *row = Object::cast_to<Button>(child)) {
				const String row_name = row->get_name();
				if (!row_name.begins_with("ChatModelMenuItem") && !row_name.begins_with("ChatEffortMenuItem")) {
					continue;
				}
				MarginContainer *pad = row->get_child_count() > 0 ? Object::cast_to<MarginContainer>(row->get_child(0)) : nullptr;
				HBoxContainer *line = pad != nullptr && pad->get_child_count() > 0 ? Object::cast_to<HBoxContainer>(pad->get_child(0)) : nullptr;
				if (line == nullptr) {
					continue;
				}
				Label *title = line->get_child_count() > 0 ? Object::cast_to<Label>(line->get_child(0)) : nullptr;
				Label *check = line->get_child_count() > 1 ? Object::cast_to<Label>(line->get_child(1)) : nullptr;
				const bool selected = check != nullptr && !check->get_text().is_empty();
				row->set_custom_minimum_size(Size2(0, 36));
				_shift_style_button(row, selected ? row_selected_bg : Color(0, 0, 0, 0), row_hover, selected ? row_selected_border : Color(0, 0, 0, 0),
						selected ? kShiftAccentLight : kShiftSoft, 9, 0, 0);
				if (title != nullptr) {
					title->add_theme_font_size_override("font_size", 13);
					title->add_theme_color_override("font_color", selected ? kShiftAccentLight : kShiftSoft);
					if (selected && bold.is_valid()) {
						title->add_theme_font_override("font", bold);
					}
				}
				if (check != nullptr) {
					check->add_theme_font_size_override("font_size", 13);
					check->add_theme_color_override("font_color", kShiftAccentLight);
				}
			} else if (Label *label = Object::cast_to<Label>(child)) {
				const String label_name = label->get_name();
				if (label_name.begins_with("ChatModelGroupTitle")) {
					label->add_theme_font_size_override("font_size", 10);
					label->add_theme_color_override("font_color", kShiftMuted);
				} else if (label_name.begins_with("ChatModelGroupBlocked")) {
					label->add_theme_font_size_override("font_size", 10);
					label->add_theme_color_override("font_color", kShiftAmberLight);
				} else {
					label->add_theme_color_override("font_color", kShiftMuted);
				}
			}
		}
	};
	style_options(chat_ui.model_group_list);
	style_options(chat_ui.model_effort_list);
}

} // namespace agent

#endif // TOOLS_ENABLED
