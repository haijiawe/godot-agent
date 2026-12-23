/**************************************************************************/
/*  agent_dock_shift_render.cpp                                           */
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

void AgentDock::_render_shift(AgentHost *p_host, const Dictionary &p_state, const Array &p_cards) {
	if (shift_ui.feed == nullptr) {
		return;
	}
	if (p_host != nullptr) {
		shift_ui.state_cache = p_state;
		shift_ui.cards_cache = p_cards;
		shift_ui.entries_cache = _shift_collect_entries(p_host);
	}
	// Legacy SHIFT replacements stay hidden even when _render_chat runs first.
	if (chat_ui.team_badge != nullptr) {
		chat_ui.team_badge->set_visible(false);
	}
	if (chat_ui.team_strip != nullptr) {
		chat_ui.team_strip->set_visible(false);
	}
	if (game_ui.context_bar != nullptr) {
		game_ui.context_bar->set_visible(false);
	}
	if (chat_ui.turn_rail != nullptr) {
		chat_ui.turn_rail->set_visible(false);
	}
	Control *shift_status_bar = Object::cast_to<Control>(find_child("ChatStatusBar", true, false));
	if (shift_status_bar != nullptr) {
		shift_status_bar->set_visible(false);
	}
	// The model chip shows the model id verbatim plus the upstream effort token
	// when the model exposes reasoning levels (_render_chat_model fills both just
	// before this runs); here we only size the chip to that text.
	if (chat_ui.model_chip_name != nullptr) {
		_shift_fit_model_chip();
	}
	if (Label *shift_composer_hint = Object::cast_to<Label>(find_child("ShiftComposerHint", true, false))) {
		const String model_name = chat_ui.model_chip_name != nullptr ? chat_ui.model_chip_name->get_text().strip_edges() : String();
		const String hint_tail = TTR(String::utf8("Enter 发送 / Shift+Enter 换行"));
		shift_composer_hint->set_text(model_name.is_empty() ? hint_tail : model_name + String::utf8(" · ") + hint_tail);
	}
	const Dictionary state = shift_ui.state_cache;
	const Array raw_cards = shift_ui.cards_cache;
	Array entries = shift_ui.entries_cache;

	// Validate the selected thread against live entries.
	if (!shift_ui.view_key.is_empty() && _shift_find_entry(entries, shift_ui.view_key).is_empty()) {
		shift_ui.view_key = String();
	}
	const bool in_thread = !shift_ui.view_key.is_empty();
	Dictionary view_entry = in_thread ? _shift_find_entry(entries, shift_ui.view_key) : Dictionary();

	// Merge live assistant delta exactly like the legacy transcript so SHIFT
	// never duplicates or drops the streaming bubble. Done before the signature
	// so the structural signature below can see (and deliberately ignore) the
	// streamed text of the bubble that is rendered in place.
	Array cards = raw_cards;
	const String phase = String(state.get("phase", "idle"));
	const String streaming_text = String(state.get("assistant_text", String()));
	if (phase == "streaming" && !streaming_text.is_empty()) {
		int last_user = -1;
		for (int i = cards.size() - 1; i >= 0; i--) {
			if (cards[i].get_type() == Variant::DICTIONARY && String(Dictionary(cards[i]).get("role", String())) == "user") {
				last_user = i;
				break;
			}
		}
		bool merged = false;
		for (int i = cards.size() - 1; i > last_user; i--) {
			if (cards[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			Dictionary card = cards[i];
			if (String(card.get("kind", String())) != "message" || String(card.get("role", String())) != "assistant") {
				continue;
			}
			const String committed = String(card.get("content", String())).strip_edges();
			const String live = streaming_text.strip_edges();
			if (live.begins_with(committed) || committed.begins_with(live)) {
				if (live.length() > committed.length()) {
					card["content"] = streaming_text;
				}
				card["status"] = "streaming";
				cards[i] = card;
				merged = true;
			}
			break;
		}
		if (!merged) {
			Dictionary streaming_card;
			streaming_card["kind"] = "message";
			streaming_card["role"] = "assistant";
			streaming_card["content"] = streaming_text;
			streaming_card["status"] = "streaming";
			streaming_card["unix_time"] = 0.0;
			cards.push_back(streaming_card);
		}
	}

	// S3-A3: structural signature. In the main feed the body of the assistant
	// bubble marked "streaming" is re-rendered in place (shift_stream_body), so
	// its text is left out of the signature; any other change (new card, tool
	// status, task list, expansion toggle, view switch, width) still rebuilds.
	Dictionary sig_state = state;
	Array sig_cards = cards;
	if (!in_thread) {
		sig_state["assistant_text"] = String();
		for (int i = 0; i < sig_cards.size(); i++) {
			if (sig_cards[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			Dictionary sig_card = sig_cards[i];
			if (String(sig_card.get("kind", String())) == "message" && String(sig_card.get("role", String())) == "assistant" &&
					String(sig_card.get("status", String())) == "streaming") {
				sig_card["content"] = String();
				sig_cards[i] = sig_card;
			}
		}
	}
	Dictionary sig_data;
	sig_data["view"] = shift_ui.view_key;
	sig_data["tasks"] = shift_ui.tasks_open;
	sig_data["popup"] = shift_ui.sub_popup_open;
	sig_data["width"] = int(get_size().x);
	sig_data["state"] = sig_state;
	sig_data["cards"] = sig_cards;
	sig_data["entries"] = entries;
	const String full_sig = JSON::stringify(sig_data);
	const String signature = uitos((uint64_t)full_sig.hash());
	if (p_host != nullptr && signature == shift_ui.last_signature) {
		// Streaming fast path: structure unchanged, only the live text of the
		// streaming assistant bubble may have grown. Re-render that one label and
		// keep the feed (and its scroll position) untouched. Zero new nodes.
		RichTextLabel *stream_body = Object::cast_to<RichTextLabel>(ObjectDB::get_instance(shift_ui.stream_body_id));
		if (!in_thread && !streaming_text.is_empty() && stream_body != nullptr &&
				stream_body->is_inside_tree() && streaming_text != shift_ui.stream_text_last) {
			_render_markdown(stream_body, streaming_text, Array());
			shift_ui.stream_text_last = streaming_text;
			if (shift_ui.feed_scroll != nullptr) {
				if (VScrollBar *vbar = shift_ui.feed_scroll->get_v_scroll_bar()) {
					if (vbar->get_value() >= vbar->get_max() - vbar->get_page() - 24.0) {
						shift_ui.feed_pending_scroll = -1.0;
						shift_ui.feed_scroll_frames = 0;
					}
				}
			}
		}
		return;
	}
	shift_ui.last_signature = signature;
	shift_ui.stream_body_id = ObjectID();

	// Counts for chrome + task drawer.
	int running_count = 0;
	int done_count = 0;
	int paused_count = 0;
	int idle_count = 0;
	int report_count = 0;
	int64_t total_elapsed = 0;
	String first_running_role;
	int64_t first_running_steps = 0;
	int64_t first_running_max = 0;
	for (int i = 0; i < entries.size(); i++) {
		if (entries[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary e = entries[i];
		const String status = String(e.get("status", String()));
		if (_shift_is_running(status)) {
			running_count++;
			if (first_running_role.is_empty()) {
				first_running_role = String(e.get("role_label", String()));
				first_running_steps = int64_t(e.get("steps", 0));
				first_running_max = int64_t(e.get("max_steps", 0));
			}
		} else if (status == "paused" || status == "waiting_approval") {
			paused_count++;
		} else if (_shift_is_terminal(status)) {
			done_count++;
			report_count++;
		} else {
			idle_count++;
		}
		const int64_t elapsed = int64_t(e.get("elapsed_ms", 0));
		if (elapsed > 0) {
			total_elapsed += elapsed;
		}
	}

	const Variant approval_value = state.get("pending_approval", Variant());
	Dictionary approval;
	if (approval_value.get_type() == Variant::DICTIONARY) {
		approval = approval_value;
	}
	const bool has_approval = !approval.is_empty();

	// Auto-expand the task drawer while work is active or waiting; collapse it
	// to a slim summary row once every task is finished. Manual toggles win
	// until the next active/completed transition.
	const bool all_tasks_done = !entries.is_empty() && running_count == 0 && paused_count == 0 && idle_count == 0;
	const int tasks_auto_mode = entries.is_empty() ? -1 : (all_tasks_done ? 1 : 0);
	if (tasks_auto_mode != shift_ui.tasks_auto_mode) {
		if (tasks_auto_mode >= 0) {
			shift_ui.tasks_open = !all_tasks_done;
		}
		shift_ui.tasks_auto_mode = tasks_auto_mode;
	}

	// Permission chips mirror the host tier so users can see and change the
	// current guardrails right next to the composer.
	String tier_now = String(state.get("tier", String()));
	if (tier_now.is_empty() && p_host != nullptr) {
		tier_now = String(p_host->get_snapshot().get("tier", "write"));
	}
	if (tier_now.is_empty()) {
		tier_now = shift_ui.tier_cache.is_empty() ? String("write") : shift_ui.tier_cache;
	}
	_refresh_shift_permission_chips(tier_now);
	const bool busy_now = phase == "streaming" || phase == "waiting_approval" || running_count > 0;
	const Array steer_pending_now = state.get("steer_pending_items", Array());
	const bool has_steer_pending_now = !steer_pending_now.is_empty() || !chat_ui.steer_queue.is_empty();
	if (chat_ui.cancel != nullptr) {
		chat_ui.cancel->set_visible(busy_now);
	}
	if (Label *composer_header = Object::cast_to<Label>(find_child("ShiftComposerHeader", true, false))) {
		if (!shift_ui.permission_error.is_empty()) {
			composer_header->set_text(TTR(String::utf8("权限切换失败：")) + _shift_clean_text(shift_ui.permission_error, 46));
		} else if (busy_now) {
			composer_header->set_text(has_steer_pending_now
							? TTR(String::utf8("运行中 · 下一条已排队"))
							: TTR(String::utf8("运行中 · 发送将插话到下一步")));
		} else {
			composer_header->set_text(TTR(String::utf8("发给主助手")));
		}
	}
	if (chat_ui.input != nullptr) {
		const String placeholder = busy_now
				? TTR(String::utf8("运行中…可继续输入下一步，发送后插话到当前步骤之后"))
				: TTR(String::utf8("描述你想做的事，@ 引用文件…"));
		chat_ui.input->set("placeholder_text", placeholder);
	}

	// --- Header chrome -------------------------------------------------------
	const int sub_count = entries.size();
	if (shift_ui.subagents_count_label != nullptr) {
		shift_ui.subagents_count_label->set_text(itos(sub_count));
	}
	// An idle "0" badge is pure noise; the branch glyph alone stays as the entry
	// point and the badge only appears once there is something to look at.
	Control *sub_count_pill = Object::cast_to<Control>(find_child("ShiftSubagentsCountPill", true, false));
	if (sub_count_pill != nullptr) {
		sub_count_pill->set_visible(sub_count > 0);
	}
	if (shift_ui.subagents_button != nullptr) {
		const bool active = shift_ui.sub_popup_open || !shift_ui.view_key.is_empty();
		shift_ui.subagents_button->set_custom_minimum_size(Size2(sub_count > 0 ? 58 : 34, 34));
		_shift_style_button(shift_ui.subagents_button,
				active ? Color(1.0f, 0.165f, 0.592f, 0.20f) : Color(0, 0, 0, 0),
				Color(1, 1, 1, 0.06f),
				active ? Color(1.0f, 0.165f, 0.592f, 0.45f) : Color(0, 0, 0, 0),
				active ? kShiftAccentLight : kShiftText, 7, 6, 5);
	}
	if (shift_ui.header_status_pill != nullptr && shift_ui.header_status_label != nullptr) {
		String text = TTR(String::utf8("● 待命"));
		String cls = "ok";
		if (in_thread) {
			const String sub_status = String(view_entry.get("status", "running"));
			text = String::utf8("● ") + _shift_status_label(sub_status);
			cls = _shift_status_class(sub_status);
		} else if (has_approval || phase == "waiting_approval") {
			text = TTR(String::utf8("● 待审批"));
			cls = "run";
		} else if (phase == "streaming" || running_count > 0) {
			text = TTR(String::utf8("● 运行中"));
			cls = "run";
		} else if (phase == "error" || phase == "failed") {
			text = TTR(String::utf8("● 需关注"));
			cls = "hold";
		} else if (phase == "done" || phase == "completed" || report_count > 0) {
			text = TTR(String::utf8("● 已完成"));
			cls = "ok";
		}
		_shift_style_status_plain(shift_ui.header_status_pill, shift_ui.header_status_label, text, cls);
		// Compact dot-only pill: the full status stays in the tooltip and in the
		// task/status surfaces, while the header keeps its narrow footprint.
		shift_ui.header_status_label->set_text(String::utf8("●"));
		shift_ui.header_status_pill->set_tooltip_text(text);
		shift_ui.header_status_pill->set_visible(true);
	}
	if (chrome_ui.session_title_label != nullptr) {
		chrome_ui.session_title_label->set_text(TTR(String::utf8("值班台")));
	}
	if (chrome_ui.session_meta_label != nullptr) {
		if (in_thread) {
			const String role_label = String(view_entry.get("role_label", TTR(String::utf8("子代理"))));
			chrome_ui.session_meta_label->set_text(TTR(String::utf8("{role} · 子代理")).format(Dictionary({ { "role", role_label } })));
		} else {
			chrome_ui.session_meta_label->set_text(TTR(String::utf8("主助手 · {report_count} 条回报")).format(Dictionary({ { "report_count", report_count } })));
		}
	}

	// --- Thread bar ----------------------------------------------------------
	if (shift_ui.thread_bar != nullptr) {
		// One header row for both parent and subagent conversations; switching
		// between them swaps the header meta/status and the transcript feed.
		shift_ui.thread_bar->set_visible(false);
	}
	if (shift_ui.back_button != nullptr) {
		shift_ui.back_button->set_visible(in_thread);
	}
	if (shift_ui.thread_avatar != nullptr && shift_ui.thread_avatar_label != nullptr) {
		if (in_thread) {
			const String role = String(view_entry.get("role", String()));
			const String role_label = String(view_entry.get("role_label", String()));
			const Color bg = _shift_avatar_bg(role);
			shift_ui.thread_avatar->add_theme_style_override("panel", _shift_box(bg, Color(1, 1, 1, 0.08f), 9, 0, 0, 1));
			shift_ui.thread_avatar_label->set_text(role_label.is_empty() ? TTR(String::utf8("子")) : role_label.substr(0, 1));
		} else {
			shift_ui.thread_avatar->add_theme_style_override("panel", _shift_box(kShiftAccent, Color(1, 1, 1, 0.08f), 9, 0, 0, 1));
			shift_ui.thread_avatar_label->set_text(TTR(String::utf8("值")));
		}
	}
	if (in_thread) {
		const String status = String(view_entry.get("status", "running"));
		const String status_cls = _shift_status_class(status);
		if (shift_ui.thread_title != nullptr) {
			shift_ui.thread_title->set_text(TTR(String::utf8("{role} 子代理")).format(Dictionary({ { "role", String(view_entry.get("role_label", TTR(String::utf8("子代理")))) } })));
		}
		if (shift_ui.thread_subtitle != nullptr) {
			// Status already lives in the pill; the subtitle carries context only.
			shift_ui.thread_subtitle->set_text(TTR(String::utf8("子代理对话 · 步骤 {steps}")).format(Dictionary({ { "steps", _shift_steps_text(view_entry) } })));
		}
		if (shift_ui.thread_status_pill != nullptr && shift_ui.thread_status_label != nullptr) {
			String text = String::utf8("● ") + _shift_status_label(status);
			if (status == "running" || status == "paused" || status == "waiting_approval") {
				text += String::utf8(" · ") + _shift_steps_text(view_entry);
			} else if (int(view_entry.get("max_steps", 0)) > 0) {
				text += String::utf8(" · ") + _shift_steps_text(view_entry);
			}
			_shift_style_status_plain(shift_ui.thread_status_pill, shift_ui.thread_status_label, text, status_cls);
		}
	} else {
		if (shift_ui.thread_title != nullptr) {
			shift_ui.thread_title->set_text(TTR(String::utf8("主对话")));
		}
		if (shift_ui.thread_subtitle != nullptr) {
			String sub = TTR(String::utf8("与主助手对话 · {report_count} 条回报")).format(Dictionary({ { "report_count", report_count } }));
			if (has_approval) {
				sub += TTR(String::utf8(" · 待批准"));
			}
			shift_ui.thread_subtitle->set_text(sub);
		}
		if (shift_ui.thread_status_pill != nullptr && shift_ui.thread_status_label != nullptr) {
			String text = TTR(String::utf8("● 待命"));
			String cls = "ok";
			if (has_approval || phase == "waiting_approval") {
				text = TTR(String::utf8("● 待审批"));
				cls = "run";
			} else if (phase == "streaming" || running_count > 0) {
				text = TTR(String::utf8("● 运行中"));
				cls = "run";
			} else if (phase == "error" || phase == "failed") {
				text = TTR(String::utf8("● 需关注"));
				cls = "hold";
			} else if (phase == "done" || phase == "completed" || report_count > 0) {
				text = TTR(String::utf8("● 已完成"));
				cls = "ok";
			}
			_shift_style_status_plain(shift_ui.thread_status_pill, shift_ui.thread_status_label, text, cls);
		}
	}
	Node *thread_tools_node = find_child("ShiftThreadTools", true, false);
	if (thread_tools_node != nullptr) {
		Control *thread_tools = Object::cast_to<Control>(thread_tools_node);
		if (thread_tools != nullptr) {
			// Quick history/new-chat buttons stay in the header "More" menu so the
			// compact header never grows past ~460px; hide the inline duplicates.
			thread_tools->set_visible(false);
		}
	}

	// --- Task drawer rows ----------------------------------------------------
	if (shift_ui.task_panel != nullptr) {
		const bool has_tasks = !entries.is_empty();
		shift_ui.task_panel->set_visible(has_tasks);
	}
	if (shift_ui.task_title != nullptr) {
		shift_ui.task_title->set_text(TTR(String::utf8("任务 {count}")).format(Dictionary({ { "count", entries.size() } })));
	}
	if (shift_ui.task_summary != nullptr) {
		if (entries.is_empty()) {
			shift_ui.task_summary->set_text(TTR(String::utf8("暂无委派任务")));
		} else if (all_tasks_done) {
			shift_ui.task_summary->set_text(TTR(String::utf8("已完成")));
		} else {
			PackedStringArray stats;
			if (done_count > 0) {
				stats.push_back(TTR(String::utf8("{done_count} 完成")).format(Dictionary({ { "done_count", done_count } })));
			}
			if (running_count > 0) {
				stats.push_back(TTR(String::utf8("{running_count} 运行")).format(Dictionary({ { "running_count", running_count } })));
			}
			if (paused_count > 0) {
				stats.push_back(TTR(String::utf8("{paused_count} 暂停")).format(Dictionary({ { "paused_count", paused_count } })));
			}
			if (idle_count > 0) {
				stats.push_back(TTR(String::utf8("{idle_count} 待命")).format(Dictionary({ { "idle_count", idle_count } })));
			}
			shift_ui.task_summary->set_text(String(String::utf8(" · ")).join(stats));
		}
	}
	if (shift_ui.task_current != nullptr) {
		if (!first_running_role.is_empty()) {
			if (first_running_max > 0) {
				shift_ui.task_current->set_text(TTR(String::utf8("● 当前：{role} {steps}/{max_steps}")).format(Dictionary({ { "role", first_running_role }, { "steps", int(first_running_steps) }, { "max_steps", int(first_running_max) } })));
			} else {
				shift_ui.task_current->set_text(TTR(String::utf8("● 当前：{role} {steps} 步")).format(Dictionary({ { "role", first_running_role }, { "steps", int(first_running_steps) } })));
			}
			shift_ui.task_current->set_visible(true);
		} else {
			shift_ui.task_current->set_visible(false);
		}
	}
	if (shift_ui.task_toggle_label != nullptr) {
		shift_ui.task_toggle_label->set_text(shift_ui.tasks_open ? TTR(String::utf8("收起 ▴")) : TTR(String::utf8("展开 ▾")));
	}
	if (shift_ui.task_rows != nullptr) {
		_shift_clear_children(shift_ui.task_rows);
		for (int i = 0; i < entries.size(); i++) {
			if (entries[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary e = entries[i];
			const String key = String(e.get("key", String()));
			const String status = String(e.get("status", String()));
			const String cls = _shift_status_class(status);
			const bool active_row = key == shift_ui.view_key;
			Button *row = memnew(Button);
			row->set_name("ShiftTaskRow");
			row->set_custom_minimum_size(Size2(0, 46));
			row->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			row->set_focus_mode(Control::FOCUS_ALL);
			row->set_tooltip_text(String(e.get("task_title", String())));
			// Each task is a soft rounded row inside the drawer card; active row
			// picks up the pink accent, hover lifts the plum surface.
			Ref<StyleBoxFlat> row_normal;
			if (active_row) {
				row_normal = _shift_box(Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.12f), Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.38f), 10, 0, 0, 1);
			} else {
				row_normal = _shift_box(Color(0.160f, 0.170f, 0.200f, 0.55f), kShiftBorderSoft, 10, 0, 0, 1);
			}
			Ref<StyleBoxFlat> row_hover = _shift_box(Color(0.210f, 0.230f, 0.270f, 0.95f), active_row ? Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.55f) : kShiftBorder, 10, 0, 0, 1);
			Ref<StyleBoxFlat> row_pressed = _shift_box(Color(0.180f, 0.195f, 0.230f, 0.98f), active_row ? Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.55f) : kShiftBorder, 10, 0, 0, 1);
			Ref<StyleBoxFlat> row_focus = _shift_box(Color(0, 0, 0, 0), Color(kShiftBlue.r, kShiftBlue.g, kShiftBlue.b, 0.85f), 10, 0, 0, 2);
			row->add_theme_style_override("normal", row_normal);
			row->add_theme_style_override("hover", row_hover);
			row->add_theme_style_override("pressed", row_pressed);
			row->add_theme_style_override("focus", row_focus);
			row->connect("pressed", callable_mp(this, &AgentDock::_open_shift_thread).bind(key));
			// Inset rounded status rail: green done, amber running, red paused, blue idle.
			const Color rail_color = cls == "ok" ? Color(kShiftGreen.r, kShiftGreen.g, kShiftGreen.b, 0.80f) : (cls == "run" ? kShiftAmber : (cls == "hold" ? kShiftRed : kShiftBlueDeep));
			PanelContainer *rail = memnew(PanelContainer);
			rail->set_name("ShiftTaskRail");
			rail->set_anchors_and_offsets_preset(Control::PRESET_LEFT_WIDE);
			rail->set_offset(SIDE_LEFT, 0);
			rail->set_offset(SIDE_RIGHT, 3);
			rail->set_offset(SIDE_TOP, 9);
			rail->set_offset(SIDE_BOTTOM, -9);
			rail->add_theme_style_override("panel", _shift_box(rail_color, Color(0, 0, 0, 0), 2, 0, 0, 0));
			rail->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
			row->add_child(rail);
			MarginContainer *rm = memnew(MarginContainer);
			rm->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
			rm->add_theme_constant_override("margin_left", 14);
			rm->add_theme_constant_override("margin_right", 10);
			rm->add_theme_constant_override("margin_top", 4);
			rm->add_theme_constant_override("margin_bottom", 4);
			rm->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
			row->add_child(rm);
			HBoxContainer *rh = memnew(HBoxContainer);
			rh->add_theme_constant_override("separation", 7);
			rh->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
			rm->add_child(rh);
			const String role_label = String(e.get("role_label", TTR(String::utf8("子代理"))));
			PanelContainer *role_badge = memnew(PanelContainer);
			role_badge->set_name("ShiftTaskRole");
			role_badge->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
			role_badge->add_theme_style_override("panel", _shift_box(_shift_avatar_bg(String(e.get("role", String()))), Color(1, 1, 1, 0.08f), 7, 6, 3, 1));
			Label *role_text = _shift_make_label(role_label, 10, Color(0.040f, 0.055f, 0.080f), true);
			role_text->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
			role_badge->add_child(role_text);
			rh->add_child(role_badge);
			Label *task = _shift_make_label(String(e.get("task_title", String())), 12, kShiftSoft, false);
			task->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			task->set_clip_text(true);
			task->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
			rh->add_child(task);
			rh->add_child(_shift_make_progress(cls, _shift_progress_fraction(e), 36.0f));
			Label *steps = _shift_make_label(_shift_steps_text(e), 10, kShiftMuted, false);
			steps->set_custom_minimum_size(Size2(26, 0));
			steps->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_RIGHT);
			rh->add_child(steps);
			if (_shift_is_terminal(status)) {
				Label *done_label = _shift_make_label(String::utf8("✓ ") + _shift_status_label(status), 10, cls == "ok" ? kShiftGreenLight : kShiftMuted, false);
				done_label->set_tooltip_text(String::utf8("● ") + _shift_status_label(status));
				rh->add_child(done_label);
			} else {
				rh->add_child(_shift_make_pill(String::utf8("● ") + _shift_status_label(status), cls, nullptr, String(), 6));
			}
			Label *chev = _shift_make_label(String::utf8("›"), 14, kShiftMuted, false);
			rh->add_child(chev);
			_shift_ignore_mouse_recursive(rm);
			shift_ui.task_rows->add_child(row);
		}
		if (shift_ui.task_scroll != nullptr) {
			const int count = shift_ui.task_rows->get_child_count();
			const bool show_rows = shift_ui.tasks_open && count > 0;
			shift_ui.task_scroll->set_visible(show_rows);
			if (show_rows) {
				const int visible_rows = MIN(count, 4);
				const int list_h = visible_rows * 46 + MAX(0, visible_rows - 1) * 6 + 8;
				shift_ui.task_scroll->set_custom_minimum_size(Size2(0, list_h));
			}
		}
	}

	// --- Approval bar --------------------------------------------------------
	const bool approval_present = has_approval && !chat_ui.raw_visible;
	if (approval_ui.card != nullptr) {
		approval_ui.card->set_visible(approval_present);
	}
	if (flow_ui.approval_card != nullptr) {
		flow_ui.approval_card->set_visible(false);
	}
	if (approval_present) {
		const String a_tool = String(approval.get("tool", TTR(String::utf8("工具"))));
		const String a_args = JSON::stringify(approval.get("args", approval.get("arguments", Dictionary())));
		const String a_sig = a_tool + "|" + a_args + "|" + String(approval.get("call_id", String()));
		const int timeout_ms = int(approval.get("timeout_ms", approval.get("expires_in_ms", 0)));
		const double now_sec = OS::get_singleton() != nullptr ? double(OS::get_singleton()->get_ticks_msec()) / 1000.0 : 0.0;
		if (a_sig != shift_ui.approval_signature) {
			shift_ui.approval_signature = a_sig;
			shift_ui.approval_deadline = timeout_ms > 0 ? now_sec + double(timeout_ms) / 1000.0 : 0.0;
			shift_ui.approval_expanded = false;
			shift_ui.approval_detail_sig = String();
		}
		const String diff_text = _shift_approval_diff_text(approval);
		if (shift_ui.approval_toggle != nullptr) {
			shift_ui.approval_toggle->set_text(shift_ui.approval_expanded ? TTR(String::utf8("收起改动 ▴")) : TTR(String::utf8("查看改动 ▾")));
			shift_ui.approval_toggle->set_tooltip_text(shift_ui.approval_expanded
							? TTR(String::utf8("收起改动预览"))
							: TTR(String::utf8("展开将要写入的改动")));
		}
		if (shift_ui.approval_detail_scroll != nullptr) {
			shift_ui.approval_detail_scroll->set_visible(shift_ui.approval_expanded);
			if (shift_ui.approval_expanded) {
				const int diff_lines = diff_text.split("\n").size();
				const int detail_h = CLAMP(diff_lines * 18 + 26, 96, 224);
				shift_ui.approval_detail_scroll->set_custom_minimum_size(Size2(0, detail_h));
			}
		}
		if (shift_ui.approval_detail != nullptr && shift_ui.approval_detail_sig != a_sig) {
			shift_ui.approval_detail->clear();
			shift_ui.approval_detail->append_text(_shift_diff_bbcode(diff_text));
			shift_ui.approval_detail_sig = a_sig;
		}
		if (shift_ui.approval_tag != nullptr) {
			shift_ui.approval_tag->set_text(String::utf8("● ") + TTR(String::utf8("待审批 01")));
		}
		if (approval_ui.label != nullptr) {
			approval_ui.label->set_text(a_tool);
		}
		if (shift_ui.approval_meta != nullptr) {
			String meta = _approval_summary(approval);
			if (meta.is_empty()) {
				meta = _shift_clean_text(a_args, 72);
			}
			meta = _shift_clean_text(meta, 82);
			meta += TTR(String::utf8(" · 请求者：")) + String(approval.get("requester", TTR(String::utf8("主助手"))));
			shift_ui.approval_meta->set_text(meta);
		}
		if (approval_ui.approve != nullptr) {
			const String label = a_tool.contains("save") || a_tool.contains("write") || a_tool.contains("apply") ? TTR(String::utf8("允许写入 ⏎")) : TTR(String::utf8("允许 ⏎"));
			approval_ui.approve->set_text(label);
		}
		if (approval_ui.reject != nullptr) {
			approval_ui.reject->set_text(TTR(String::utf8("拒绝")));
		}
		if (shift_ui.approval_countdown != nullptr) {
			if (timeout_ms > 0) {
				const int remaining = MAX(0, int(ceil(shift_ui.approval_deadline - now_sec)));
				shift_ui.approval_countdown->set_text(remaining > 0
								? TTR(String::utf8("{remaining} 秒后自动拒绝")).format(Dictionary({ { "remaining", remaining } }))
								: TTR(String::utf8("即将自动拒绝")));
			} else {
				shift_ui.approval_countdown->set_text(TTR(String::utf8("等待确认")));
			}
		}
	} else {
		shift_ui.approval_signature = String();
		shift_ui.approval_deadline = 0.0;
		shift_ui.approval_expanded = false;
		shift_ui.approval_detail_sig = String();
		if (shift_ui.approval_detail_scroll != nullptr) {
			shift_ui.approval_detail_scroll->set_visible(false);
		}
	}

	// --- Subagent popup rows -------------------------------------------------
	if (shift_ui.sub_popup != nullptr) {
		shift_ui.sub_popup->set_visible(shift_ui.sub_popup_open);
	}
	if (shift_ui.sub_popup_open && shift_ui.sub_rows != nullptr) {
		_shift_clear_children(shift_ui.sub_rows);
		int pop_running = 0;
		int pop_done = 0;
		int pop_paused = 0;
		int pop_idle = 0;
		for (int i = 0; i < entries.size(); i++) {
			if (entries[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary e = entries[i];
			const String status = String(e.get("status", String()));
			if (_shift_is_running(status)) {
				pop_running++;
			} else if (status == "paused" || status == "waiting_approval") {
				pop_paused++;
			} else if (_shift_is_terminal(status)) {
				pop_done++;
			} else {
				pop_idle++;
			}
		}
		if (shift_ui.sub_count_label != nullptr) {
			shift_ui.sub_count_label->set_text(itos(entries.size()));
		}
		if (shift_ui.sub_summary_label != nullptr) {
			shift_ui.sub_summary_label->set_text(TTR(String::utf8("{done} 完成 · {running} 运行 · {paused} 暂停 · {idle} 待命")).format(Dictionary({ { "done", pop_done }, { "running", pop_running }, { "paused", pop_paused }, { "idle", pop_idle } })));
		}
		if (entries.is_empty()) {
			Label *empty = _shift_make_label(TTR(String::utf8("暂无子代理")), 12, kShiftMuted, false);
			empty->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
			empty->set_custom_minimum_size(Size2(0, 58));
			shift_ui.sub_rows->add_child(empty);
		}
		for (int i = 0; i < entries.size(); i++) {
			if (entries[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary e = entries[i];
			const String key = String(e.get("key", String()));
			const String status = String(e.get("status", String()));
			const String cls = _shift_status_class(status);
			const bool active_row = key == shift_ui.view_key;
			const String role_label = String(e.get("role_label", TTR(String::utf8("子代理"))));
			Button *row = memnew(Button);
			row->set_name("ShiftSubagentRow");
			row->set_custom_minimum_size(Size2(0, 64));
			row->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			row->set_focus_mode(Control::FOCUS_ALL);
			row->set_tooltip_text(TTR(String::utf8("打开子代理对话")));
			// Rounded cards stacked in the popup; active thread wears the pink tint.
			Ref<StyleBoxFlat> row_normal;
			if (active_row) {
				row_normal = _shift_box(Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.13f), Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.40f), 10, 0, 0, 1);
			} else {
				row_normal = _shift_box(Color(0.160f, 0.170f, 0.200f, 0.52f), kShiftBorderSoft, 10, 0, 0, 1);
			}
			Ref<StyleBoxFlat> row_hover = _shift_box(Color(0.210f, 0.230f, 0.270f, 0.95f), active_row ? Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.58f) : kShiftBorder, 10, 0, 0, 1);
			Ref<StyleBoxFlat> row_pressed = _shift_box(Color(0.180f, 0.195f, 0.230f, 0.98f), active_row ? Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.58f) : kShiftBorder, 10, 0, 0, 1);
			row->add_theme_style_override("normal", row_normal);
			row->add_theme_style_override("hover", row_hover);
			row->add_theme_style_override("pressed", row_pressed);
			row->add_theme_style_override("focus", _shift_box(Color(0, 0, 0, 0), Color(kShiftBlue.r, kShiftBlue.g, kShiftBlue.b, 0.85f), 10, 0, 0, 2));
			row->connect("pressed", callable_mp(this, &AgentDock::_open_shift_thread).bind(key));
			MarginContainer *rm = memnew(MarginContainer);
			rm->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
			rm->add_theme_constant_override("margin_left", 10);
			rm->add_theme_constant_override("margin_right", 10);
			rm->add_theme_constant_override("margin_top", 6);
			rm->add_theme_constant_override("margin_bottom", 6);
			rm->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
			row->add_child(rm);
			HBoxContainer *rh = memnew(HBoxContainer);
			rh->add_theme_constant_override("separation", 10);
			rh->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
			rm->add_child(rh);
			PanelContainer *avatar = _shift_make_avatar(role_label.substr(0, 1), _shift_avatar_bg(String(e.get("role", String()))), 28, 12);
			rh->add_child(avatar);
			VBoxContainer *mid = memnew(VBoxContainer);
			mid->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			mid->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
			mid->add_theme_constant_override("separation", 0);
			mid->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
			rh->add_child(mid);
			HBoxContainer *line1 = memnew(HBoxContainer);
			line1->add_theme_constant_override("separation", 6);
			line1->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
			mid->add_child(line1);
			Label *name = _shift_make_label(role_label, 13, kShiftBright, true);
			line1->add_child(name);
			Label *task = _shift_make_label(String(e.get("task_title", String())), 12, kShiftSoft, false);
			task->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			task->set_clip_text(true);
			task->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
			line1->add_child(task);
			HBoxContainer *line2 = memnew(HBoxContainer);
			line2->add_theme_constant_override("separation", 7);
			line2->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
			mid->add_child(line2);
			line2->add_child(_shift_make_progress(cls, _shift_progress_fraction(e), 72.0f));
			Label *steps = _shift_make_label(_shift_steps_text(e), 11, kShiftMuted, false);
			line2->add_child(steps);
			String recent = _shift_recent_tool_text(e);
			if (!recent.is_empty()) {
				Label *tool = _shift_make_label(recent, 11, kShiftMuted, false);
				tool->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				tool->set_clip_text(true);
				tool->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
				line2->add_child(tool);
			}
			VBoxContainer *right = memnew(VBoxContainer);
			right->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
			right->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
			right->add_theme_constant_override("separation", 2);
			rh->add_child(right);
			if (_shift_is_terminal(status)) {
				Label *done_label = _shift_make_label(String::utf8("✓ ") + _shift_status_label(status), 10, cls == "ok" ? kShiftGreenLight : kShiftMuted, false);
				done_label->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_RIGHT);
				right->add_child(done_label);
			} else {
				right->add_child(_shift_make_pill(String::utf8("● ") + _shift_status_label(status), cls));
			}
			Label *chev = _shift_make_label(String::utf8("›"), 14, kShiftMuted, false);
			chev->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_RIGHT);
			right->add_child(chev);
			_shift_ignore_mouse_recursive(rm);
			shift_ui.sub_rows->add_child(row);
		}
	}
	_layout_shift_overlays();

	// --- Feed ----------------------------------------------------------------
	ScrollContainer *feed_scroll = shift_ui.feed_scroll;
	const bool view_changed = shift_ui.rendered_view_key != shift_ui.view_key;
	bool at_bottom = true;
	double old_scroll = 0.0;
	if (feed_scroll != nullptr) {
		if (VScrollBar *vbar = feed_scroll->get_v_scroll_bar()) {
			old_scroll = vbar->get_value();
			at_bottom = vbar->get_value() >= vbar->get_max() - vbar->get_page() - 24.0;
		}
	}
	_shift_clear_children(shift_ui.feed);

	Array feed_cards = cards;
	Array feed_entries = entries;
	if (in_thread) {
		// Subagent conversations render through the same transcript stream as
		// the parent chat: the delegated prompt is a normal user row, replies use
		// the same assistant row and tools use the same list rows. Only the
		// header meta/status and the feed data change when switching.
		feed_entries = Array();
		const Array sub_cards = view_entry.get("cards", Array());
		if (!sub_cards.is_empty()) {
			feed_cards = sub_cards;
		} else {
			feed_cards = Array();
			Dictionary task_card;
			task_card["kind"] = "message";
			task_card["role"] = "user";
			String task_tail = _team_task_tail(String(view_entry.get("task_full", String()))).strip_edges();
			if (task_tail.is_empty()) {
				task_tail = String(view_entry.get("task_title", String()));
			}
			if (task_tail.is_empty()) {
				task_tail = TTR(String::utf8("未提供任务说明"));
			}
			task_card["content"] = task_tail;
			const int64_t created_ms = int64_t(view_entry.get("created_ms", 0));
			if (created_ms > 0) {
				task_card["unix_time"] = double(created_ms) / 1000.0;
			}
			feed_cards.push_back(task_card);
			const String fallback_status = String(view_entry.get("status", String()));
			String body = String(view_entry.get("text", String())).strip_edges();
			const String error_text = String(view_entry.get("error", String())).strip_edges();
			if (body.is_empty()) {
				if (!error_text.is_empty()) {
					body = error_text;
				} else if (_shift_is_running(fallback_status)) {
					body = TTR(String::utf8("正在执行任务…"));
				} else if (fallback_status == "queued") {
					body = TTR(String::utf8("等待空闲子代理槽位…"));
				} else {
					body = TTR(String::utf8("任务已结束，没有返回文本结果。"));
				}
			}
			if (!body.is_empty()) {
				Dictionary reply_card;
				reply_card["kind"] = "message";
				reply_card["role"] = "assistant";
				reply_card["content"] = body;
				const int64_t ended_ms = int64_t(view_entry.get("ended_ms", 0));
				if (ended_ms > 0) {
					reply_card["unix_time"] = double(ended_ms) / 1000.0;
				}
				feed_cards.push_back(reply_card);
			}
		}
	}

	// Empty conversation state --------------------------------------------
	if (!in_thread) {
		bool has_conversation = false;
		for (int i = 0; i < cards.size(); i++) {
			if (cards[i].get_type() == Variant::DICTIONARY) {
				const String kind = String(Dictionary(cards[i]).get("kind", String()));
				if (kind == "message") {
					has_conversation = true;
					break;
				}
			}
		}
		for (int i = 0; i < entries.size() && !has_conversation; i++) {
			if (entries[i].get_type() == Variant::DICTIONARY && _shift_is_terminal(String(Dictionary(entries[i]).get("status", String())))) {
				has_conversation = true;
			}
		}
		if (!has_conversation) {
			Control *top_spacer = memnew(Control);
			top_spacer->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			top_spacer->set_v_size_flags(Control::SIZE_EXPAND_FILL);
			shift_ui.feed->add_child(top_spacer);
			VBoxContainer *empty = memnew(VBoxContainer);
			empty->set_name("ShiftEmptyState");
			empty->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			empty->add_theme_constant_override("separation", 10);
			PanelContainer *logo = _shift_make_avatar(TTR(String::utf8("值")), kShiftAccent, 42, 19);
			logo->set_h_size_flags(Control::SIZE_SHRINK_CENTER);
			// Focused halo behind the hero mark: one focal point before any text.
			Ref<StyleBoxFlat> logo_box = _shift_box(kShiftAccent, Color(0.60f, 0.78f, 1.0f, 0.55f), 12, 0, 0, 1);
			logo_box->set_shadow_color(Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.36f));
			logo_box->set_shadow_size(20);
			logo_box->set_shadow_offset(Vector2(0, 4));
			logo->add_theme_style_override("panel", logo_box);
			empty->add_child(logo);
			Label *title_label = _shift_make_label(TTR(String::utf8("值班台")), 20, kShiftBright, true);
			title_label->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
			empty->add_child(title_label);
			Label *sub = _shift_make_label(TTR(String::utf8("告诉主助手要做什么，子代理的回报会出现在这段对话里。")), 12, kShiftSoft, false);
			sub->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
			sub->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
			sub->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			empty->add_child(sub);
			Control *gap = memnew(Control);
			gap->set_custom_minimum_size(Size2(0, 4));
			empty->add_child(gap);
			// Starters are card rows, not bare text lines: card surface + hairline
			// + pink hover border make the three first moves obviously clickable.
			VBoxContainer *starter_col = memnew(VBoxContainer);
			starter_col->set_name("ShiftStarterList");
			starter_col->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			starter_col->add_theme_constant_override("separation", 8);
			empty->add_child(starter_col);
			Label *starter_caption = _shift_make_label(TTR(String::utf8("快速开始")), 10, kShiftMuted, true, "ShiftStarterCaption");
			starter_caption->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_LEFT);
			starter_col->add_child(starter_caption);
			const String starters[3] = {
				TTR(String::utf8("检查当前场景结构并说明节点和风险")),
				TTR(String::utf8("读取最近一次运行报错并给出修复")),
				TTR(String::utf8("运行项目并验证当前改动")),
			};
			for (int s = 0; s < 3; s++) {
				Button *starter = memnew(Button);
				starter->set_name("ShiftStarterButton");
				starter->set_custom_minimum_size(Size2(0, 48));
				starter->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				starter->set_focus_mode(Control::FOCUS_ALL);
				starter->set_tooltip_text(starters[s]);
				const Color starter_bg(0.149f, 0.106f, 0.204f, 0.78f);
				const Color starter_hover(0.212f, 0.145f, 0.278f, 0.96f);
				_shift_style_button(starter, starter_bg, starter_hover, kShiftBorderSoft, kShiftText, 11, 12, 8);
				starter->add_theme_style_override("hover", _shift_box(starter_hover, kShiftAccent, 11, 12, 8, 1));
				starter->add_theme_style_override("pressed", _shift_box(starter_hover.darkened(0.16f), kShiftAccent, 11, 12, 8, 1));
				starter->connect("pressed", callable_mp(this, &AgentDock::_on_shift_starter_pressed).bind(starters[s]));
				MarginContainer *starter_pad = memnew(MarginContainer);
				starter_pad->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
				starter_pad->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				starter_pad->add_theme_constant_override("margin_left", 14);
				starter_pad->add_theme_constant_override("margin_right", 14);
				starter_pad->add_theme_constant_override("margin_top", 0);
				starter_pad->add_theme_constant_override("margin_bottom", 0);
				HBoxContainer *starter_row = memnew(HBoxContainer);
				starter_row->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				starter_row->add_theme_constant_override("separation", 10);
				starter_pad->add_child(starter_row);
				Label *starter_lead = _shift_make_label(String::utf8("›"), 16, kShiftAccent, true);
				starter_lead->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
				starter_lead->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				starter_row->add_child(starter_lead);
				Label *starter_text = _shift_make_label(starters[s], 13, kShiftText, false);
				starter_text->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				starter_text->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
				starter_text->set_clip_text(true);
				starter_text->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
				starter_text->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				starter_row->add_child(starter_text);
				Label *starter_arrow = _shift_make_label(String::utf8("→"), 12, kShiftMuted, false);
				starter_arrow->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
				starter_arrow->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				starter_row->add_child(starter_arrow);
				starter->add_child(starter_pad);
				starter_col->add_child(starter);
			}
			shift_ui.feed->add_child(empty);
			Control *bottom_spacer = memnew(Control);
			bottom_spacer->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			bottom_spacer->set_v_size_flags(Control::SIZE_EXPAND_FILL);
			shift_ui.feed->add_child(bottom_spacer);
			callable_mp(this, &AgentDock::_layout_shift_overlays).call_deferred();
		}
	}

	// Interleave feed_cards and terminal subagent report bubbles -------------- //
	struct FeedItem {
		double sort_key = 0.0;
		int order = 0;
		String type;
		Dictionary card;
		Dictionary entry;
	};
	Vector<FeedItem> items;
	int order = 0;
	double last_assistant_t = 0.0;
	double last_user_t = 0.0;
	auto normalize_card_time = [](const Variant &p_value) -> double {
		const double t = double(p_value);
		if (t <= 1000.0) {
			return 0.0;
		}
		return t > 1e11 ? t / 1000.0 : t;
	};
	// Tool/reasoning feed_cards carry no timestamp; anchor them to the closest
	// preceding message (or the first following one) so they interleave with
	// the transcript instead of all piling up at the top.
	Vector<double> card_base_t;
	card_base_t.resize(feed_cards.size());
	double anchor_t = 0.0;
	for (int i = 0; i < feed_cards.size(); i++) {
		double t = 0.0;
		if (feed_cards[i].get_type() == Variant::DICTIONARY) {
			t = normalize_card_time(Dictionary(feed_cards[i]).get("unix_time", 0.0));
		}
		if (t > 0.0) {
			anchor_t = t;
		}
		card_base_t.write[i] = t > 0.0 ? t : anchor_t;
	}
	double next_t = 0.0;
	for (int i = feed_cards.size() - 1; i >= 0; i--) {
		double t = 0.0;
		if (feed_cards[i].get_type() == Variant::DICTIONARY) {
			t = normalize_card_time(Dictionary(feed_cards[i]).get("unix_time", 0.0));
		}
		if (t > 0.0) {
			next_t = t;
		} else if (card_base_t[i] <= 0.0 && next_t > 0.0) {
			card_base_t.write[i] = next_t - 0.002;
		}
	}
	for (int i = 0; i < feed_cards.size(); i++) {
		if (feed_cards[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary card = feed_cards[i];
		if (String(card.get("kind", String())) != "message") {
			continue;
		}
		const double t = normalize_card_time(card.get("unix_time", 0.0));
		if (t <= 0.0) {
			continue;
		}
		const String role = String(card.get("role", String()));
		if (role == "assistant") {
			last_assistant_t = MAX(last_assistant_t, t);
		} else if (role == "user") {
			last_user_t = MAX(last_user_t, t);
		}
	}
	int report_seq = 0;
	bool feed_has_plan = false;
	for (int i = 0; i < feed_cards.size(); i++) {
		if (feed_cards[i].get_type() == Variant::DICTIONARY &&
				String(Dictionary(feed_cards[i]).get("kind", String())) == "plan") {
			feed_has_plan = true;
			break;
		}
	}
	double plan_tool_sort_key = 0.0;
	for (int i = 0; i < feed_cards.size(); i++) {
		if (feed_cards[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary card = feed_cards[i];
		const String kind = String(card.get("kind", String()));
		if (kind == "approval" || kind == "team" || kind == "artifacts" || kind == "context" ||
				kind == "queued") {
			continue;
		}
		if (kind == "message") {
			const String content = String(card.get("content", String()));
			if (content.strip_edges().is_empty() && String(card.get("role", String())) != "assistant") {
				continue;
			}
		}
		FeedItem item;
		item.type = "card";
		item.card = card;
		item.order = order++;
		const double raw_t = normalize_card_time(card.get("unix_time", 0.0));
		const double base_t = i < card_base_t.size() ? card_base_t[i] : raw_t;
		item.sort_key = base_t > 0.0
				? base_t + (raw_t > 0.0 ? 0.0 : double(item.order) * 0.000001)
				: (-1.0e9 + double(item.order) * 0.001);
		const String card_tool = String(card.get("tool", card.get("title", String()))).replace("_", ".");
		if (kind == "tool" && card_tool == "task.plan") {
			plan_tool_sort_key = item.sort_key;
		} else if (kind == "plan" && plan_tool_sort_key > 0.0) {
			// The plan card is emitted last by the presenter. Put the
			// checklist where task.plan was called, right after the user's
			// request, rather than after the closing answer.
			item.sort_key = plan_tool_sort_key + 0.0000005;
		}
		items.push_back(item);
	}
	for (int i = 0; i < feed_entries.size(); i++) {
		if (feed_entries[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary e = feed_entries[i];
		const String status = String(e.get("status", String()));
		if (!_shift_is_terminal(status)) {
			continue;
		}
		FeedItem item;
		item.type = "report";
		item.entry = e;
		item.order = order++;
		const int64_t ended_ms = int64_t(e.get("ended_ms", 0));
		if (ended_ms > 0) {
			item.sort_key = double(ended_ms) / 1000.0;
		} else if (last_assistant_t > 0.0) {
			// Host subagent records carry no timestamp; slot unattributed
			// reports right before the closing assistant message.
			item.sort_key = last_assistant_t - 0.002 + double(report_seq++) * 0.00001;
		} else if (last_user_t > 0.0) {
			item.sort_key = last_user_t + 0.002 + double(report_seq++) * 0.00001;
		} else {
			item.sort_key = 1.0e12 + double(item.order) * 0.001;
		}
		items.push_back(item);
	}
	for (int i = 1; i < items.size(); i++) {
		FeedItem key = items[i];
		int j = i - 1;
		while (j >= 0 && (items[j].sort_key > key.sort_key || (items[j].sort_key == key.sort_key && items[j].order > key.order))) {
			items.write[j + 1] = items[j];
			j--;
		}
		items.write[j + 1] = key;
	}

	for (int i = 0; i < items.size(); i++) {
		const FeedItem &item = items[i];
		if (item.type == "report") {
			// Subagent report bubble -------------------------------------
			const Dictionary e = item.entry;
			const String key = String(e.get("key", String()));
			const String status = String(e.get("status", String()));
			const String cls = _shift_status_class(status);
			const String role_label = String(e.get("role_label", TTR(String::utf8("子代理"))));
			const String task_title = String(e.get("task_title", String()));
			PanelContainer *bubble = memnew(PanelContainer);
			bubble->set_name("ShiftReportBubble");
			// Quiet secondary source: a flat list row with a trailing hairline, so the
			// main assistant answer stays the visual lead.
			bubble->add_theme_style_override("panel", _shift_list_box(Color(0, 0, 0, 0), 8, 6, 6, 8));
			bubble->set_mouse_filter(Control::MOUSE_FILTER_STOP);
			bubble->set_default_cursor_shape(Control::CURSOR_POINTING_HAND);
			bubble->set_tooltip_text(TTR(String::utf8("点击查看完整对话")));
			bubble->connect("gui_input", callable_mp(this, &AgentDock::_on_shift_thread_input).bind(key));
			VBoxContainer *v = memnew(VBoxContainer);
			v->add_theme_constant_override("separation", 5);
			v->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
			bubble->add_child(v);
			HBoxContainer *head = memnew(HBoxContainer);
			head->add_theme_constant_override("separation", 7);
			head->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
			v->add_child(head);
			head->add_child(_shift_make_avatar(role_label.substr(0, 1), _shift_avatar_bg(String(e.get("role", String()))), 20, 9));
			Label *head_role = _shift_make_label(role_label, 12, kShiftBright, true);
			head->add_child(head_role);
			Label *head_title = _shift_make_label(TTR(String::utf8("子代理回报")), 11, kShiftMuted, false);
			head_title->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			head_title->set_clip_text(true);
			head_title->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
			head->add_child(head_title);
			if (_shift_is_terminal(status)) {
				head->add_child(_shift_make_label(String::utf8("✓ ") + _shift_status_label(status), 10, cls == "ok" ? kShiftGreenLight : kShiftMuted, false));
			} else {
				head->add_child(_shift_make_pill(String::utf8("● ") + _shift_status_label(status), cls));
			}
			const int64_t ended_ms = int64_t(e.get("ended_ms", 0));
			if (ended_ms > 0) {
				Label *clock = _shift_make_label(_format_message_clock(double(ended_ms) / 1000.0), 10, kShiftMuted, false);
				head->add_child(clock);
			}
			String body_text = String(e.get("text", String())).strip_edges();
			const String error_text = String(e.get("error", String())).strip_edges();
			if (body_text.is_empty()) {
				body_text = !error_text.is_empty() ? error_text : TTR(String::utf8("任务已结束，没有返回文本结果。"));
			}
			const String preview_text = _shift_report_preview(body_text, 120);
			MarginContainer *body_margin = memnew(MarginContainer);
			body_margin->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			body_margin->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
			body_margin->add_theme_constant_override("margin_left", 27);
			RichTextLabel *body = memnew(RichTextLabel);
			body->set_use_bbcode(true);
			body->set_fit_content(true);
			body->set_scroll_active(false);
			body->set_selection_enabled(false);
			body->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
			body->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			body->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
			_shift_apply_rich(body, 12, error_text == body_text && !error_text.is_empty() ? kShiftRedLight : kShiftSoft);
			_render_markdown(body, preview_text, Array());
			body_margin->add_child(body);
			v->add_child(body_margin);
			MarginContainer *foot_margin = memnew(MarginContainer);
			foot_margin->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			foot_margin->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
			foot_margin->add_theme_constant_override("margin_left", 27);
			v->add_child(foot_margin);
			HBoxContainer *foot = memnew(HBoxContainer);
			foot->add_theme_constant_override("separation", 8);
			foot->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
			foot_margin->add_child(foot);
			PackedStringArray bits;
			String recent = _shift_recent_tool_text(e);
			if (!recent.is_empty()) {
				bits.push_back(String::utf8("✓ ") + recent);
			}
			if (int(e.get("max_steps", 0)) > 0) {
				bits.push_back(TTR(String::utf8("步骤 {steps}")).format(Dictionary({ { "steps", _shift_steps_text(e) } })));
			}
			const int64_t elapsed = int64_t(e.get("elapsed_ms", 0));
			if (elapsed > 0) {
				bits.push_back(_shift_elapsed_short(elapsed));
			}
			Label *meta = _shift_make_label(String(String::utf8(" · ")).join(bits), 11, kShiftMuted, false);
			meta->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			meta->set_clip_text(true);
			meta->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
			foot->add_child(meta);
			Button *view_btn = memnew(Button);
			view_btn->set_name("ShiftReportViewThread");
			view_btn->set_text(TTR(String::utf8("查看对话 →")));
			view_btn->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
			view_btn->add_theme_font_size_override("font_size", _shift_sp(10));
			_shift_style_button(view_btn, Color(0, 0, 0, 0), Color(kShiftBlue.r, kShiftBlue.g, kShiftBlue.b, 0.12f), Color(0, 0, 0, 0), kShiftBlue, 4, 6, 2);
			view_btn->connect("pressed", callable_mp(this, &AgentDock::_open_shift_thread).bind(key));
			foot->add_child(view_btn);
			_shift_ignore_mouse_recursive(v);
			shift_ui.feed->add_child(bubble);
			continue;
		}

		const Dictionary card = item.card;
		const String kind = String(card.get("kind", String()));
		const String role = String(card.get("role", String()));
		if (kind == "message" && role == "user") {
			// User turn: one flat tinted list row in the transcript, no rounded bubble.
			MarginContainer *wrap = memnew(MarginContainer);
			wrap->set_name("ShiftUserBubbleWrap");
			wrap->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			wrap->add_theme_constant_override("margin_top", 0);
			wrap->add_theme_constant_override("margin_bottom", 0);
			PanelContainer *bubble = memnew(PanelContainer);
			bubble->set_name("ShiftUserBubble");
			bubble->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			bubble->add_theme_style_override("panel", _shift_list_box(Color(0.190f, 0.210f, 0.250f, 0.30f), 10, 8, 7, 8));
			VBoxContainer *bv = memnew(VBoxContainer);
			bv->add_theme_constant_override("separation", 3);
			bubble->add_child(bv);
			HBoxContainer *user_head = memnew(HBoxContainer);
			user_head->add_theme_constant_override("separation", 8);
			bv->add_child(user_head);
			const String user_role = in_thread ? TTR(String::utf8("主助手")) : TTR(String::utf8("你"));
			user_head->add_child(_shift_make_label(user_role, 11, kShiftAccentLight, true));
			const double t = double(card.get("unix_time", 0.0));
			const String clock = _format_message_clock(t > 1000.0 && t > 1e11 ? t / 1000.0 : t);
			if (!clock.is_empty()) {
				user_head->add_child(_shift_make_label(clock, 10, kShiftMuted, false));
			}
			const String content = String(card.get("content", String()));
			Label *body = _shift_make_label(content, 13, kShiftBright, false);
			body->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
			body->add_theme_constant_override("line_spacing", 3);
			body->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			bv->add_child(body);
			wrap->add_child(bubble);
			shift_ui.feed->add_child(wrap);
		} else if (kind == "message" && role == "assistant") {
			// Assistant turn: avatar gutter + plain text on the list surface,
			// closed by a hairline instead of a bubble card.
			PanelContainer *row_wrap = memnew(PanelContainer);
			row_wrap->set_name("ShiftAssistantBubbleWrap");
			row_wrap->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			row_wrap->add_theme_style_override("panel", _shift_list_box(Color(0, 0, 0, 0), 8, 6, 6, 8));
			HBoxContainer *row = memnew(HBoxContainer);
			row->set_name("ShiftAssistantBubbleRow");
			row->add_theme_constant_override("separation", 8);
			row->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			const String sub_role_label = in_thread ? String(view_entry.get("role_label", TTR(String::utf8("子代理")))) : String();
			PanelContainer *assistant_avatar = in_thread
					? _shift_make_avatar(sub_role_label.substr(0, 1), _shift_avatar_bg(String(view_entry.get("role", String()))), 20, 9)
					: _shift_make_avatar(TTR(String::utf8("值")), kShiftAccent, 20, 9);
			assistant_avatar->set_v_size_flags(Control::SIZE_SHRINK_BEGIN);
			row->add_child(assistant_avatar);
			VBoxContainer *col = memnew(VBoxContainer);
			col->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			col->add_theme_constant_override("separation", 3);
			row->add_child(col);
			HBoxContainer *head = memnew(HBoxContainer);
			head->add_theme_constant_override("separation", 6);
			col->add_child(head);
			head->add_child(_shift_make_label(in_thread ? sub_role_label : TTR(String::utf8("值班台")), 12, kShiftBright, true));
			head->add_child(_shift_make_label(in_thread ? TTR(String::utf8("子代理")) : TTR(String::utf8("主助手")), 10, kShiftMuted, false));
			const double t = double(card.get("unix_time", 0.0));
			const String clock = _format_message_clock(t > 1000.0 && t > 1e11 ? t / 1000.0 : t);
			if (!clock.is_empty()) {
				head->add_child(_shift_make_label(clock, 10, kShiftMuted, false));
			}
			if (String(card.get("status", String())) == "streaming") {
				head->add_child(_shift_make_pill(TTR(String::utf8("● 生成中")), "run"));
			}
			PanelContainer *bubble = memnew(PanelContainer);
			bubble->set_name("ShiftAssistantBubble");
			bubble->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			bubble->add_theme_style_override("panel", _shift_box(Color(0, 0, 0, 0), Color(0, 0, 0, 0), 0, 0, 0, 0));
			col->add_child(bubble);
			RichTextLabel *body = memnew(RichTextLabel);
			body->set_use_bbcode(true);
			body->set_fit_content(true);
			body->set_scroll_active(false);
			body->set_selection_enabled(true);
			body->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
			body->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			_shift_apply_rich(body, 13, kShiftText);
			_render_markdown(body, String(card.get("content", String())), Array());
			bubble->add_child(body);
			row_wrap->add_child(row);
			shift_ui.feed->add_child(row_wrap);
			if (String(card.get("status", String())) == "streaming") {
				// S3-A3: remember the live label so later frames only re-render
				// this body instead of rebuilding the whole feed.
				shift_ui.stream_body_id = body->get_instance_id();
				shift_ui.stream_text_last = String(card.get("content", String()));
			}
		} else if (kind == "plan") {
			const String task_id = String(card.get("task_id", String()));
			const String plan_key = "plan|" + (task_id.is_empty() ? vformat("card:%d", i) : task_id);
			if (!shift_ui.expanded_tools.has(plan_key)) {
				shift_ui.expanded_tools[plan_key] = true;
			}
			const bool plan_expanded = bool(shift_ui.expanded_tools[plan_key]);
			const Callable plan_toggle = callable_mp(this, &AgentDock::_on_shift_tool_toggled).bind(plan_key);
			shift_ui.feed->add_child(_shift_make_plan_block(card, plan_toggle, plan_expanded));
		} else if (kind == "retry") {
			const String retry_body = String(card.get("content", card.get("title", String()))).strip_edges();
			MarginContainer *retry_wrap = memnew(MarginContainer);
			retry_wrap->set_name("ShiftRetryRowWrap");
			retry_wrap->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			retry_wrap->add_theme_constant_override("margin_left", 0);
			retry_wrap->add_theme_constant_override("margin_top", 0);
			retry_wrap->add_theme_constant_override("margin_bottom", 0);
			PanelContainer *retry_row = memnew(PanelContainer);
			retry_row->set_name("ShiftRetryRow");
			retry_row->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			retry_row->add_theme_style_override("panel", _shift_list_box(Color(kShiftAmber.r, kShiftAmber.g, kShiftAmber.b, 0.045f), 10, 6, 5, 6));
			HBoxContainer *rh = memnew(HBoxContainer);
			rh->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			rh->add_theme_constant_override("separation", 7);
			retry_row->add_child(rh);
			rh->add_child(_shift_make_label(String::utf8("↻"), 11, kShiftAmber, true));
			Label *rl = _shift_make_label(TTR(String::utf8("重试 · {body}")).format(Dictionary({ { "body", _shift_clean_text(retry_body, 100) } })), 11, kShiftAmberLight, false);
			rl->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			rl->set_clip_text(true);
			rl->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
			rl->set_tooltip_text(retry_body);
			rh->add_child(rl);
			retry_wrap->add_child(retry_row);
			shift_ui.feed->add_child(retry_wrap);
		} else if (kind == "note") {
			const String note_text = String(card.get("content", String())).strip_edges();
			if (!note_text.is_empty() && !_shift_is_internal_plan_note(note_text)) {
				MarginContainer *note_wrap = memnew(MarginContainer);
				note_wrap->set_name("ShiftNoteRowWrap");
				note_wrap->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				note_wrap->add_theme_constant_override("margin_left", 0);
				note_wrap->add_theme_constant_override("margin_top", 0);
				note_wrap->add_theme_constant_override("margin_bottom", 0);
				PanelContainer *note_row = memnew(PanelContainer);
				note_row->set_name("ShiftNoteRow");
				note_row->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				note_row->add_theme_style_override("panel", _shift_list_box(Color(0, 0, 0, 0), 10, 6, 5, 7));
				HBoxContainer *nh = memnew(HBoxContainer);
				nh->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				nh->add_theme_constant_override("separation", 8);
				note_row->add_child(nh);
				Label *ng = _shift_make_label(String::utf8("·"), 11, kShiftMuted, true);
				ng->set_custom_minimum_size(Size2(12, 0));
				ng->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
				nh->add_child(ng);
				Label *nl = _shift_make_label(note_text, 11, kShiftSoft, false);
				nl->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
				nl->add_theme_constant_override("line_spacing", 3);
				nl->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				nh->add_child(nl);
				note_wrap->add_child(note_row);
				shift_ui.feed->add_child(note_wrap);
			}
		} else if (kind == "error" || String(card.get("status", String())) == "failed") {
			MarginContainer *err_wrap = memnew(MarginContainer);
			err_wrap->set_name("ShiftErrorCardWrap");
			err_wrap->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			err_wrap->add_theme_constant_override("margin_left", 0);
			err_wrap->add_theme_constant_override("margin_top", 0);
			err_wrap->add_theme_constant_override("margin_bottom", 0);
			PanelContainer *err = memnew(PanelContainer);
			err->set_name("ShiftErrorCard");
			err->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			err->add_theme_style_override("panel", _shift_list_box(Color(kShiftRed.r, kShiftRed.g, kShiftRed.b, 0.045f), 10, 6, 6, 7));
			HBoxContainer *eh = memnew(HBoxContainer);
			eh->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			eh->add_theme_constant_override("separation", 8);
			err->add_child(eh);
			Label *eg = _shift_make_label(String::utf8("✕"), 11, kShiftRed, true);
			eg->set_v_size_flags(Control::SIZE_SHRINK_BEGIN);
			eh->add_child(eg);
			Label *et = _shift_make_label(String(card.get("content", card.get("title", TTR(String::utf8("执行失败"))))), 12, kShiftRedLight, false);
			et->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
			et->add_theme_constant_override("line_spacing", 4);
			et->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			eh->add_child(et);
			err_wrap->add_child(err);
			shift_ui.feed->add_child(err_wrap);
		} else if (kind == "tool") {
			// The task.plan tool row is redundant once the checklist itself
			// is rendered at the same spot.
			if (feed_has_plan && _shift_card_tool_name(card).replace("_", ".") == "task.plan") {
				continue;
			}
			const String tcall = String(card.get("call_id", String()));
			const String tkey = "card|" + (tcall.is_empty() ? vformat("%d|%s", i, _shift_card_tool_name(card)) : tcall);
			const bool texpanded = shift_ui.expanded_tools.has(tkey) && bool(shift_ui.expanded_tools[tkey]);
			const Callable ttoggle = callable_mp(this, &AgentDock::_on_shift_tool_toggled).bind(tkey);
			shift_ui.feed->add_child(_shift_make_tool_row(card, tkey, ttoggle, texpanded));
		} else if (kind == "reasoning") {
			// Keep reasoning folded to a quiet, indented hint line tucked under the
			// assistant answer instead of a stray full-width paragraph.
			const String content = String(card.get("content", String())).strip_edges();
			if (!content.is_empty()) {
				MarginContainer *think_wrap = memnew(MarginContainer);
				think_wrap->set_name("ShiftReasoningRow");
				think_wrap->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				think_wrap->add_theme_constant_override("margin_left", 10);
				think_wrap->add_theme_constant_override("margin_right", 6);
				think_wrap->add_theme_constant_override("margin_top", 3);
				think_wrap->add_theme_constant_override("margin_bottom", 3);
				HBoxContainer *th = memnew(HBoxContainer);
				th->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				th->add_theme_constant_override("separation", 6);
				think_wrap->add_child(th);
				Label *think_glyph = _shift_make_label(String::utf8("◇"), 10, kShiftMuted, false);
				th->add_child(think_glyph);
				Label *think = _shift_make_label(TTR(String::utf8("思考 · {content}")).format(Dictionary({ { "content", _shift_clean_text(content, 74) } })), 10, kShiftMuted, false);
				think->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				think->set_clip_text(true);
				think->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
				think->set_tooltip_text(content);
				th->add_child(think);
				shift_ui.feed->add_child(think_wrap);
			}
		}
	}

	if (!in_thread) {
		// Context compaction notice: a quiet process row, never an error card.
		const Dictionary context_state = state.get("context", Dictionary());
		const int dropped_messages = int(context_state.get("dropped_messages", 0));
		if (dropped_messages > 0) {
			MarginContainer *ctx_wrap = memnew(MarginContainer);
			ctx_wrap->set_name("ShiftContextRowWrap");
			ctx_wrap->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			ctx_wrap->add_theme_constant_override("margin_left", 0);
			ctx_wrap->add_theme_constant_override("margin_right", 0);
			ctx_wrap->add_theme_constant_override("margin_top", 0);
			ctx_wrap->add_theme_constant_override("margin_bottom", 0);
			PanelContainer *ctx_row = memnew(PanelContainer);
			ctx_row->set_name("ShiftContextRow");
			ctx_row->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			ctx_row->add_theme_style_override("panel", _shift_list_box(Color(0, 0, 0, 0), 10, 6, 5, 5));
			HBoxContainer *ch = memnew(HBoxContainer);
			ch->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			ch->add_theme_constant_override("separation", 7);
			ctx_row->add_child(ch);
			ch->add_child(_shift_make_label(String::utf8("▤"), 10, kShiftMuted, false));
			Label *cl = _shift_make_label(TTR(String::utf8("上下文已压缩 · 折叠 {dropped} 条早期消息")).format(Dictionary({ { "dropped", dropped_messages } })), 11, kShiftMuted, false);
			cl->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			cl->set_clip_text(true);
			cl->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
			ch->add_child(cl);
			ctx_wrap->add_child(ctx_row);
			shift_ui.feed->add_child(ctx_wrap);
		}

		// Artifacts from this run: files written in the session, as flat rows
		// under the answer. Reverted writes are hidden; staged writes say so.
		const Array resources = state.get("resources", Array());
		Array written_files;
		int staged_total = 0;
		for (int r = 0; r < resources.size(); r++) {
			if (resources[r].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary res = resources[r];
			if (String(res.get("action", String())) != "write" || bool(res.get("reverted", false))) {
				continue;
			}
			const String path = String(res.get("path", String()));
			if (path.is_empty()) {
				continue;
			}
			bool duplicate = false;
			for (int k = 0; k < written_files.size(); k++) {
				if (String(Dictionary(written_files[k]).get("path", String())) == path) {
					duplicate = true;
					break;
				}
			}
			if (duplicate) {
				continue;
			}
			written_files.push_back(res);
			if (bool(res.get("staged", false))) {
				staged_total++;
			}
		}
		if (!written_files.is_empty()) {
			MarginContainer *section = memnew(MarginContainer);
			section->set_name("ShiftArtifactsSection");
			section->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			section->add_theme_constant_override("margin_left", 0);
			section->add_theme_constant_override("margin_right", 0);
			section->add_theme_constant_override("margin_top", 0);
			section->add_theme_constant_override("margin_bottom", 0);
			PanelContainer *files_card = memnew(PanelContainer);
			files_card->set_name("ShiftArtifactsCard");
			files_card->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			files_card->add_theme_style_override("panel", _shift_box(Color(0, 0, 0, 0), Color(0, 0, 0, 0), 0, 0, 0, 0));
			section->add_child(files_card);
			VBoxContainer *list = memnew(VBoxContainer);
			list->set_name("ShiftArtifactsList");
			list->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			list->add_theme_constant_override("separation", 0);
			files_card->add_child(list);
			PanelContainer *head_panel = memnew(PanelContainer);
			head_panel->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			head_panel->add_theme_style_override("panel", _shift_list_box(Color(0, 0, 0, 0), 10, 6, 6, 5));
			list->add_child(head_panel);
			HBoxContainer *head = memnew(HBoxContainer);
			head->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			head->add_theme_constant_override("separation", 7);
			head_panel->add_child(head);
			head->add_child(_shift_make_label(String::utf8("◆"), 10, kShiftBlue, true));
			head->add_child(_shift_make_label(TTR(String::utf8("改动文件")), 11, kShiftBlue, true));
			String summary = TTR(String::utf8("{count} 个文件")).format(Dictionary({ { "count", written_files.size() } }));
			if (staged_total > 0) {
				summary += TTR(String::utf8(" · {count} 待审")).format(Dictionary({ { "count", staged_total } }));
			}
			Label *summary_label = _shift_make_label(summary, 11, staged_total > 0 ? kShiftAmberLight : kShiftMuted, false);
			summary_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			head->add_child(summary_label);
			const int shown_limit = MIN(written_files.size(), 6);
			for (int f = 0; f < shown_limit; f++) {
				const Dictionary res = written_files[f];
				const String path = String(res.get("path", String()));
				const Callable open_cb = callable_mp(this, &AgentDock::_open_artifact).bind(path);
				const Callable reveal_cb = callable_mp(this, &AgentDock::_reveal_artifact).bind(path);
				list->add_child(_shift_make_artifact_row(res, open_cb, reveal_cb));
			}
			if (written_files.size() > shown_limit) {
				PanelContainer *more_row = memnew(PanelContainer);
				more_row->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				more_row->add_theme_style_override("panel", _shift_list_box(Color(0, 0, 0, 0), 10, 6, 4, 5));
				Label *more = _shift_make_label(TTR(String::utf8("还有 {count} 个文件")).format(Dictionary({ { "count", written_files.size() - shown_limit } })), 10, kShiftMuted, false);
				more_row->add_child(more);
				list->add_child(more_row);
			}
			shift_ui.feed->add_child(section);
		}

		// Next-step steering queue: user input accepted while the turn is still
		// running. Rendered at the bottom so it reads as pending composer input.
		const Array queued_items = state.get("steer_pending_items", Array());
		for (int q = 0; q < queued_items.size(); q++) {
			if (queued_items[q].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Callable cancel_cb = callable_mp(this, &AgentDock::_on_shift_queued_cancel).bind(q);
			shift_ui.feed->add_child(_shift_make_queued_row(Dictionary(queued_items[q]), cancel_cb));
		}
	}

	shift_ui.rendered_view_key = shift_ui.view_key;

	// Scroll management: stick to bottom for new messages; opening a subagent
	// thread starts at the top (dispatch card first). The actual scroll is
	// applied over the next few process frames in _tick_shift_ui once layout of
	// the freshly rebuilt feed (including fit-content rich text) has settled.
	if (feed_scroll != nullptr) {
		if (view_changed) {
			shift_ui.feed_pending_scroll = -1.0;
		} else if (at_bottom) {
			shift_ui.feed_pending_scroll = -1.0;
		} else {
			shift_ui.feed_pending_scroll = MAX(0.0, old_scroll);
		}
		shift_ui.feed_scroll_frames = 0;
		if (shift_ui.feed_pending_scroll == 0.0) {
			feed_scroll->set_v_scroll(0);
		}
	}
}

} // namespace agent

#endif // TOOLS_ENABLED
