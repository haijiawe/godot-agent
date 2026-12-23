/**************************************************************************/
/*  agent_dock_shift_build.cpp                                            */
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

void AgentDock::_build_shift_ui() {
	// --- Header: avatar + title + "对话" tab + subagent button + status -----
	if (chrome_ui.header_panel != nullptr) {
		// One flat plum surface for header, feed, task bar and composer; hairline
		// dividers carry the structure instead of shifting background colors.
		chrome_ui.header_panel->add_theme_style_override("panel", _shift_box_side(kShiftBg, kShiftBorderSoft, 0, 16, 10, 0, 0, 1, SIDE_BOTTOM));
		chrome_ui.header_panel->set_custom_minimum_size(Size2(0, 58));
	}
	HBoxContainer *header_row = nullptr;
	if (chrome_ui.header_panel != nullptr && chrome_ui.header_panel->get_child_count() > 0) {
		header_row = Object::cast_to<HBoxContainer>(chrome_ui.header_panel->get_child(0));
	}
	if (header_row != nullptr) {
		// The SHIFT dock lives in a compact right column (about 24% of the
		// viewport), so the header keeps only the essential controls visible at
		// all times instead of letting labels push the column past 800px.
		header_row->add_theme_constant_override("separation", 3);

		if (history_ui.button != nullptr && history_ui.button->get_parent() != nullptr) {
			history_ui.button->get_parent()->remove_child(history_ui.button);
		}
		if (chrome_ui.new_chat_button != nullptr && chrome_ui.new_chat_button->get_parent() != nullptr) {
			chrome_ui.new_chat_button->get_parent()->remove_child(chrome_ui.new_chat_button);
		}
		if (chat_ui.team_badge != nullptr) {
			chat_ui.team_badge->set_visible(false);
		}
		if (chrome_ui.session_title_label != nullptr) {
			chrome_ui.session_title_label->set_custom_minimum_size(Size2(0, 0));
			chrome_ui.session_title_label->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 18));
			chrome_ui.session_title_label->add_theme_font_size_override("font_size", 18);
			chrome_ui.session_title_label->add_theme_color_override("font_color", kShiftBright);
			const Ref<Font> bold = _shift_bold_font();
			if (bold.is_valid()) {
				chrome_ui.session_title_label->add_theme_font_override("font", bold);
			}
			chrome_ui.session_title_label->set_text(TTR(String::utf8("值班台")));
			chrome_ui.session_title_label->set_clip_text(true);
			chrome_ui.session_title_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		}
		if (chrome_ui.session_meta_label != nullptr) {
			chrome_ui.session_meta_label->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
			chrome_ui.session_meta_label->add_theme_font_size_override("font_size", 13);
			chrome_ui.session_meta_label->add_theme_color_override("font_color", kShiftMuted);
			chrome_ui.session_meta_label->set_clip_text(true);
			chrome_ui.session_meta_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		}
		VBoxContainer *title_box = chrome_ui.session_title_label != nullptr
				? Object::cast_to<VBoxContainer>(chrome_ui.session_title_label->get_parent()->get_parent())
				: nullptr;
		if (title_box != nullptr) {
			title_box->add_theme_constant_override("separation", -3);
			title_box->set_custom_minimum_size(Size2(88, 0));
			title_box->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			Node *old_pill = title_box->find_child("AgentStatusPill", true, false);
			if (old_pill != nullptr) {
				Control *old_ctrl = Object::cast_to<Control>(old_pill);
				if (old_ctrl != nullptr) {
					old_ctrl->set_visible(false);
				}
			}
			// Drop legacy subtitle text such as "No session"; SHIFT owns it. The compact
			// header keeps only the single-line title so it stays crisp at ~460px.
			if (chrome_ui.session_meta_label != nullptr) {
				chrome_ui.session_meta_label->set_text(TTR(String::utf8("主助手 & 子代理")));
				chrome_ui.session_meta_label->set_visible(false);
			}
		}

		shift_ui.header_avatar = _shift_make_avatar(TTR(String::utf8("值")), kShiftAccent, 28, 13, "ShiftHeaderAvatar");
		header_row->add_child(shift_ui.header_avatar);
		header_row->move_child(shift_ui.header_avatar, 0);

		shift_ui.header_tab = memnew(PanelContainer);
		shift_ui.header_tab->set_name("ShiftHeaderTab");
		Ref<StyleBoxFlat> tab_box = _shift_box(Color(0, 0, 0, 0), Color(0, 0, 0, 0), 0, 2, 0, 0);
		tab_box->set_border_width(SIDE_BOTTOM, 2);
		tab_box->set_border_color(kShiftAccent);
		tab_box->set_content_margin(SIDE_TOP, 13);
		tab_box->set_content_margin(SIDE_BOTTOM, 12);
		shift_ui.header_tab->add_theme_style_override("panel", tab_box);
		shift_ui.header_tab->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
		Label *tab_label = _shift_make_label(TTR(String::utf8("对话")), 10, kShiftBright, true);
		shift_ui.header_tab->add_child(tab_label);
		header_row->add_child(shift_ui.header_tab);
		header_row->move_child(shift_ui.header_tab, MIN(2, header_row->get_child_count() - 1));

		shift_ui.subagents_button = memnew(Button);
		shift_ui.subagents_button->set_name("ShiftSubagentsButton");
		shift_ui.subagents_button->set_custom_minimum_size(Size2(58, 34));
		shift_ui.subagents_button->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
		shift_ui.subagents_button->set_tooltip_text(TTR(String::utf8("查看所有子代理")));
		shift_ui.subagents_button->connect("pressed", callable_mp(this, &AgentDock::_on_shift_subagents_pressed));
		_shift_style_button(shift_ui.subagents_button, Color(0, 0, 0, 0), Color(1, 1, 1, 0.055f), Color(0, 0, 0, 0), kShiftText, 6, 8, 5);
		MarginContainer *sub_overlay = memnew(MarginContainer);
		sub_overlay->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
		sub_overlay->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		sub_overlay->add_theme_constant_override("margin_left", 4);
		sub_overlay->add_theme_constant_override("margin_right", 4);
		HBoxContainer *sub_row = memnew(HBoxContainer);
		sub_row->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		sub_row->set_alignment(BoxContainer::ALIGNMENT_CENTER);
		sub_row->add_theme_constant_override("separation", 4);
		sub_overlay->add_child(sub_row);
		sub_row->add_child(memnew(ShiftBranchIcon));
		Label *sub_text = _shift_make_label(TTR(String::utf8("子代理")), 11, kShiftText, true);
		sub_text->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		sub_text->set_visible(false);
		sub_row->add_child(sub_text);
		PanelContainer *count_pill = memnew(PanelContainer);
		count_pill->set_name("ShiftSubagentsCountPill");
		count_pill->set_custom_minimum_size(Size2(22, 20));
		count_pill->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
		count_pill->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		count_pill->add_theme_style_override("panel", _shift_box(kShiftAccent, Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.55f), 10, 4, 1, 1));
		shift_ui.subagents_count_label = _shift_make_label("0", 10, kShiftAccentInk, true);
		shift_ui.subagents_count_label->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
		shift_ui.subagents_count_label->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		count_pill->add_child(shift_ui.subagents_count_label);
		sub_row->add_child(count_pill);
		Label *caret = _shift_make_label(String::utf8("▼"), 8, kShiftMuted, true);
		caret->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		caret->set_visible(false);
		sub_row->add_child(caret);
		shift_ui.subagents_button->add_child(sub_overlay);
		header_row->add_child(shift_ui.subagents_button);
		header_row->move_child(shift_ui.subagents_button, MIN(3, header_row->get_child_count() - 1));

		Control *spacer = memnew(Control);
		spacer->set_name("ShiftHeaderSpacer");
		spacer->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		spacer->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		header_row->add_child(spacer);
		// Keep header_meta as the trailing group (settings / more).
		Node *header_meta_node = header_row->find_child("AgentHeaderMeta", true, false);
		if (header_meta_node == nullptr && chrome_ui.header_settings != nullptr) {
			header_meta_node = chrome_ui.header_settings->get_parent();
		}
		if (header_meta_node != nullptr && header_meta_node->get_parent() == header_row) {
			header_row->move_child(header_meta_node, header_row->get_child_count() - 1);
		}

		shift_ui.header_status_pill = _shift_make_pill(TTR(String::utf8("● 待命")), "ok", &shift_ui.header_status_label, "ShiftHeaderStatusPill");
		shift_ui.header_status_label->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 10));
		shift_ui.header_status_label->add_theme_font_size_override("font_size", 13);
		header_row->add_child(shift_ui.header_status_pill);
		int pill_index = header_meta_node != nullptr && header_meta_node->get_parent() == header_row
				? header_meta_node->get_index()
				: header_row->get_child_count() - 1;
		header_row->move_child(shift_ui.header_status_pill, pill_index);

		// The header carries identity and status only. The model picker lives on the
		// composer card, so a narrow Agent column never grows a second row up here.
		if (chat_ui.plan_chip != nullptr) {
			HBoxContainer *composer_toolbar = Object::cast_to<HBoxContainer>(find_child("ChatComposerToolbar", true, false));
			if (composer_toolbar != nullptr && chat_ui.plan_chip->get_parent() != composer_toolbar) {
				chat_ui.plan_chip->reparent(composer_toolbar);
			}
			chat_ui.plan_chip->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
			chat_ui.plan_chip->set_custom_minimum_size(Size2(0, 28));
		}
		if (header_meta_node != nullptr && header_meta_node->get_parent() == header_row) {
			header_row->move_child(header_meta_node, header_row->get_child_count() - 1);
			if (BoxContainer *meta_box = Object::cast_to<BoxContainer>(header_meta_node)) {
				meta_box->add_theme_constant_override("separation", 0);
			}
		}

		if (region_ui.labels_toggle != nullptr) {
			region_ui.labels_toggle->set_visible(false);
		}
		if (chrome_ui.header_settings != nullptr) {
			chrome_ui.header_settings->set_custom_minimum_size(Size2(28, 28));
			chrome_ui.header_settings->set_tooltip_text(TTR(String::utf8("设置")));
			_shift_style_button(chrome_ui.header_settings, Color(0, 0, 0, 0), Color(1, 1, 1, 0.06f), Color(0, 0, 0, 0), kShiftMuted, 6, 4, 2);
		}
		if (chrome_ui.header_more != nullptr) {
			chrome_ui.header_more->set_custom_minimum_size(Size2(28, 28));
			chrome_ui.header_more->set_tooltip_text(TTR(String::utf8("更多")));
			_shift_style_button(chrome_ui.header_more, Color(0, 0, 0, 0), Color(1, 1, 1, 0.06f), Color(0, 0, 0, 0), kShiftMuted, 6, 4, 2);
		}
	}

	// Root background of the dock follows the prototype navy.
	VBoxContainer *chat_main = chat_ui.split != nullptr ? Object::cast_to<VBoxContainer>(chat_ui.split->get_parent()) : nullptr;
	VBoxContainer *chat_tab = chat_main != nullptr ? Object::cast_to<VBoxContainer>(chat_main->get_parent()->get_parent()) : nullptr;
	if (chat_tab != nullptr) {
		chat_tab->set_theme_type_variation(StringName());
	}

	// --- Thread bar is inserted above the transcript split -------------------
	if (chat_main != nullptr) {
		chat_main->add_theme_constant_override("separation", 0);
	}
	if (chat_main != nullptr && chat_ui.split != nullptr) {
		shift_ui.thread_bar = memnew(PanelContainer);
		shift_ui.thread_bar->set_name("ShiftThreadBar");
		shift_ui.thread_bar->add_theme_style_override("panel", _shift_box_side(kShiftBg, kShiftBorderSoft, 0, 16, 12, 0, 0, 1, SIDE_BOTTOM));
		shift_ui.thread_bar->set_custom_minimum_size(Size2(0, 52));
		HBoxContainer *tb = memnew(HBoxContainer);
		tb->add_theme_constant_override("separation", 8);
		shift_ui.thread_bar->add_child(tb);

		shift_ui.back_button = memnew(Button);
		shift_ui.back_button->set_name("ShiftBackButton");
		shift_ui.back_button->set_text(String::utf8("← 主对话"));
		shift_ui.back_button->set_tooltip_text(TTR(String::utf8("返回主对话")));
		shift_ui.back_button->set_custom_minimum_size(Size2(0, 32));
		shift_ui.back_button->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
		shift_ui.back_button->set_visible(false);
		_shift_style_button(shift_ui.back_button, Color(0, 0, 0, 0), Color(1, 1, 1, 0.06f), Color(0, 0, 0, 0), kShiftBlue, 6, 8, 3);
		shift_ui.back_button->add_theme_font_size_override("font_size", 13);
		shift_ui.back_button->connect("pressed", callable_mp(this, &AgentDock::_on_shift_back_pressed));
		tb->add_child(shift_ui.back_button);

		shift_ui.thread_avatar = _shift_make_avatar(TTR(String::utf8("值")), kShiftAccent, 26, 12, "ShiftThreadAvatar");
		tb->add_child(shift_ui.thread_avatar);
		shift_ui.thread_avatar_label = Object::cast_to<Label>(shift_ui.thread_avatar->get_child(0));

		VBoxContainer *thread_text = memnew(VBoxContainer);
		thread_text->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		thread_text->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
		thread_text->add_theme_constant_override("separation", -2);
		tb->add_child(thread_text);
		shift_ui.thread_title = _shift_make_label(TTR(String::utf8("主对话")), 12, kShiftBright, true, "ShiftThreadTitle");
		shift_ui.thread_title->set_clip_text(true);
		shift_ui.thread_title->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		thread_text->add_child(shift_ui.thread_title);
		shift_ui.thread_subtitle = _shift_make_label(String(), 10, kShiftMuted, false, "ShiftThreadSubtitle");
		shift_ui.thread_subtitle->set_clip_text(true);
		shift_ui.thread_subtitle->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		shift_ui.thread_subtitle->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		thread_text->add_child(shift_ui.thread_subtitle);

		shift_ui.thread_status_pill = _shift_make_pill(TTR(String::utf8("● 待命")), "ok", &shift_ui.thread_status_label, "ShiftThreadStatusPill");
		shift_ui.thread_status_label->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 12));
		shift_ui.thread_status_label->add_theme_font_size_override("font_size", 13);
		tb->add_child(shift_ui.thread_status_pill);

		HBoxContainer *thread_tools = memnew(HBoxContainer);
		thread_tools->set_name("ShiftThreadTools");
		thread_tools->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
		thread_tools->add_theme_constant_override("separation", 2);
		tb->add_child(thread_tools);
		if (history_ui.button != nullptr) {
			thread_tools->add_child(history_ui.button);
			history_ui.button->set_custom_minimum_size(Size2(32, 32));
			history_ui.button->set_tooltip_text(TTR(String::utf8("历史对话")));
			_shift_style_button(history_ui.button, Color(0, 0, 0, 0), Color(1, 1, 1, 0.07f), Color(0, 0, 0, 0), kShiftMuted, 6, 4, 2);
		}
		if (chrome_ui.new_chat_button != nullptr) {
			thread_tools->add_child(chrome_ui.new_chat_button);
			chrome_ui.new_chat_button->set_custom_minimum_size(Size2(26, 26));
			chrome_ui.new_chat_button->set_tooltip_text(TTR(String::utf8("新对话")));
			_shift_style_button(chrome_ui.new_chat_button, Color(0, 0, 0, 0), Color(1, 1, 1, 0.07f), Color(0, 0, 0, 0), kShiftMuted, 6, 4, 2);
		}
		// History / new chat live in the top header meta group so the main view
		// only needs one header row (the thread bar is reserved for subagent threads).
		Node *meta_group = header_row != nullptr ? header_row->find_child("AgentHeaderMeta", true, false) : nullptr;
		if (meta_group == nullptr && chrome_ui.header_settings != nullptr) {
			meta_group = chrome_ui.header_settings->get_parent();
		}
		if (meta_group != nullptr) {
			tb->remove_child(thread_tools);
			meta_group->add_child(thread_tools);
			// Switching back to the parent chat lives in the same header row:
			// the subagent view keeps the identical single-row header and only
			// swaps the transcript + meta/status below it.
			if (shift_ui.back_button != nullptr && shift_ui.back_button->get_parent() == tb) {
				tb->remove_child(shift_ui.back_button);
				meta_group->add_child(shift_ui.back_button);
			}
			if (shift_ui.back_button != nullptr && shift_ui.back_button->get_parent() == meta_group) {
				meta_group->move_child(shift_ui.back_button, 0);
				meta_group->move_child(thread_tools, 1);
			} else {
				meta_group->move_child(thread_tools, 0);
			}
		}

		chat_main->add_child(shift_ui.thread_bar);
		chat_main->move_child(shift_ui.thread_bar, chat_ui.split->get_index());
		// Legacy two-row thread bar is retired; the top header carries switching.
		shift_ui.thread_bar->set_visible(false);
	}

	// --- Transcript feed ------------------------------------------------------
	if (chat_ui.body_scroll != nullptr) {
		HBoxContainer *scroll_row = Object::cast_to<HBoxContainer>(chat_ui.body_scroll->get_parent());
		if (scroll_row != nullptr) {
			shift_ui.feed_scroll = memnew(ScrollContainer);
			shift_ui.feed_scroll->set_name("ShiftFeedScroll");
			shift_ui.feed_scroll->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			shift_ui.feed_scroll->set_v_size_flags(Control::SIZE_EXPAND_FILL);
			shift_ui.feed_scroll->set_horizontal_scroll_mode(ScrollContainer::SCROLL_MODE_DISABLED);
			shift_ui.feed_scroll->set_vertical_scroll_mode(ScrollContainer::SCROLL_MODE_AUTO);
			shift_ui.feed_scroll->set_follow_focus(false);
			MarginContainer *feed_margin = memnew(MarginContainer);
			feed_margin->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			feed_margin->add_theme_constant_override("margin_left", 12);
			feed_margin->add_theme_constant_override("margin_right", 10);
			feed_margin->add_theme_constant_override("margin_top", 8);
			feed_margin->add_theme_constant_override("margin_bottom", 8);
			shift_ui.feed_scroll->add_child(feed_margin);
			shift_ui.feed = memnew(VBoxContainer);
			shift_ui.feed->set_name("ShiftFeed");
			shift_ui.feed->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			shift_ui.feed->set_v_size_flags(Control::SIZE_EXPAND_FILL);
			shift_ui.feed->add_theme_constant_override("separation", 0);
			feed_margin->add_child(shift_ui.feed);
			scroll_row->add_child(shift_ui.feed_scroll);
			scroll_row->move_child(shift_ui.feed_scroll, chat_ui.body_scroll->get_index() + 1);
			chat_ui.body_scroll->set_visible(false);
			_shift_style_scrollbars(shift_ui.feed_scroll);
		}
	}
	// Hide duplicate rails/legacy strips that SHIFT replaces.
	if (chat_ui.turn_rail != nullptr) {
		chat_ui.turn_rail->set_visible(false);
	}
	if (game_ui.context_bar != nullptr) {
		game_ui.context_bar->set_visible(false);
	}
	if (chat_ui.team_strip != nullptr) {
		chat_ui.team_strip->set_visible(false);
	}
	if (chat_ui.status != nullptr) {
		chat_ui.status->set_visible(false);
	}
	Control *status_bar_node = Object::cast_to<Control>(find_child("ChatStatusBar", true, false));
	if (status_bar_node != nullptr) {
		status_bar_node->set_visible(false);
	}
	// SHIFT paints a flat navy surface instead of the editor atmosphere layer.
	if (chrome_ui.atmosphere != nullptr) {
		chrome_ui.atmosphere->set_visible(false);
	}
	if (chat_tab != nullptr && chat_tab->get_parent() != nullptr) {
		Node *content_root = chat_tab->get_parent()->get_parent();
		if (content_root != nullptr) {
			ColorRect *bg = memnew(ColorRect);
			bg->set_name("ShiftBackground");
			bg->set_color(kShiftBg);
			bg->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
			content_root->add_child(bg);
			int box_index = 0;
			for (int i = 0; i < content_root->get_child_count(); i++) {
				if (content_root->get_child(i)->is_ancestor_of(chat_tab)) {
					box_index = i;
					break;
				}
			}
			content_root->move_child(bg, box_index);
		}
	}

	// --- Approval bar (rebuilt as the SHIFT pending-approval strip) ----------
	if (approval_ui.card != nullptr) {
		approval_ui.card->add_theme_style_override("panel", _shift_box(Color(0, 0, 0, 0), Color(0, 0, 0, 0), 0, 12, 6, 0));
		approval_ui.card->set_custom_minimum_size(Size2(0, 64));
	}
	PanelContainer *approval_inner = memnew(PanelContainer);
	approval_inner->set_name("ShiftApprovalInner");
	// Warm plum card with an amber leading rail: it must read as the one
	// blocking decision on screen without shouting over the transcript.
	Ref<StyleBoxFlat> approval_box = _shift_box(Color(0.15f, 0.15f, 0.17f, 0.98f), Color(kShiftAmber.r, kShiftAmber.g, kShiftAmber.b, 0.50f), 12, 12, 10, 1);
	approval_box->set_border_width(SIDE_LEFT, 3);
	approval_box->set_shadow_color(Color(0.010f, 0.012f, 0.020f, 0.45f));
	approval_box->set_shadow_size(12);
	approval_box->set_shadow_offset(Vector2(0, 3));
	approval_inner->add_theme_style_override("panel", approval_box);
	if (approval_ui.card != nullptr && approval_ui.card->get_child_count() > 0) {
		// Detach the reusable widgets from the legacy row before replacing it.
		if (approval_ui.label != nullptr && approval_ui.label->get_parent() != nullptr) {
			approval_ui.label->get_parent()->remove_child(approval_ui.label);
		}
		approval_ui.approve = Object::cast_to<Button>(approval_ui.card->find_child("ApprovalAllow", true, false));
		approval_ui.reject = Object::cast_to<Button>(approval_ui.card->find_child("ApprovalReject", true, false));
		approval_ui.allow_always = Object::cast_to<Button>(approval_ui.card->find_child("ApprovalAllowAlways", true, false));
		approval_ui.reject_always = Object::cast_to<Button>(approval_ui.card->find_child("ApprovalRejectAlways", true, false));
		if (approval_ui.approve != nullptr && approval_ui.approve->get_parent() != nullptr) {
			approval_ui.approve->get_parent()->remove_child(approval_ui.approve);
		}
		if (approval_ui.reject != nullptr && approval_ui.reject->get_parent() != nullptr) {
			approval_ui.reject->get_parent()->remove_child(approval_ui.reject);
		}
		if (approval_ui.allow_always != nullptr && approval_ui.allow_always->get_parent() != nullptr) {
			approval_ui.allow_always->get_parent()->remove_child(approval_ui.allow_always);
		}
		if (approval_ui.reject_always != nullptr && approval_ui.reject_always->get_parent() != nullptr) {
			approval_ui.reject_always->get_parent()->remove_child(approval_ui.reject_always);
		}
		_shift_clear_children(approval_ui.card);
		if (approval_ui.row != nullptr) {
			approval_ui.row = nullptr;
		}
		approval_ui.card->add_child(approval_inner);
		if (approval_ui.allow_always != nullptr) {
			approval_ui.card->add_child(approval_ui.allow_always);
			approval_ui.allow_always->set_visible(false);
		}
		if (approval_ui.reject_always != nullptr) {
			approval_ui.card->add_child(approval_ui.reject_always);
			approval_ui.reject_always->set_visible(false);
		}

		VBoxContainer *approval_col = memnew(VBoxContainer);
		approval_col->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		approval_col->add_theme_constant_override("separation", 6);
		approval_inner->add_child(approval_col);

		approval_ui.row = memnew(HBoxContainer);
		approval_ui.row->set_name("ApprovalRow");
		approval_ui.row->add_theme_constant_override("separation", 10);
		approval_col->add_child(approval_ui.row);

		PanelContainer *tag = memnew(PanelContainer);
		tag->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
		tag->add_theme_style_override("panel", _shift_box(Color(kShiftAmber.r, kShiftAmber.g, kShiftAmber.b, 0.14f), Color(kShiftAmber.r, kShiftAmber.g, kShiftAmber.b, 0.38f), 99, 9, 4, 1));
		shift_ui.approval_tag = _shift_make_label(TTR(String::utf8("待审批 01")), 10, kShiftAmberLight, true);
		tag->add_child(shift_ui.approval_tag);
		approval_ui.row->add_child(tag);

		VBoxContainer *approval_text_box = memnew(VBoxContainer);
		approval_text_box->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		approval_text_box->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
		approval_text_box->add_theme_constant_override("separation", 0);
		approval_ui.row->add_child(approval_text_box);

		if (approval_ui.label != nullptr) {
			approval_ui.label->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 14));
			approval_ui.label->add_theme_font_size_override("font_size", 14);
			const Ref<Font> approval_bold = _shift_bold_font();
			if (approval_bold.is_valid()) {
				approval_ui.label->add_theme_font_override("font", approval_bold);
			}
			approval_ui.label->add_theme_color_override("font_color", kShiftBright);
			approval_ui.label->set_clip_text(true);
			approval_ui.label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
			approval_ui.label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			approval_text_box->add_child(approval_ui.label);
		}
		shift_ui.approval_meta = _shift_make_label(String(), 10, kShiftMuted, false, "ShiftApprovalMeta");
		shift_ui.approval_meta->set_clip_text(true);
		shift_ui.approval_meta->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		shift_ui.approval_meta->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		approval_text_box->add_child(shift_ui.approval_meta);

		shift_ui.approval_toggle = memnew(Button);
		shift_ui.approval_toggle->set_name("ShiftApprovalToggle");
		shift_ui.approval_toggle->set_text(TTR(String::utf8("查看改动 ▾")));
		shift_ui.approval_toggle->set_tooltip_text(TTR(String::utf8("展开或收起将要写入的改动")));
		shift_ui.approval_toggle->set_custom_minimum_size(Size2(0, 32));
		shift_ui.approval_toggle->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
		shift_ui.approval_toggle->set_focus_mode(Control::FOCUS_ALL);
		_shift_style_button(shift_ui.approval_toggle, Color(kShiftBlue.r, kShiftBlue.g, kShiftBlue.b, 0.08f), Color(kShiftBlue.r, kShiftBlue.g, kShiftBlue.b, 0.16f), Color(kShiftBlue.r, kShiftBlue.g, kShiftBlue.b, 0.30f), kShiftBlue, 7, 9, 4);
		shift_ui.approval_toggle->add_theme_font_size_override("font_size", 12);
		shift_ui.approval_toggle->connect("pressed", callable_mp(this, &AgentDock::_on_shift_approval_toggle_pressed));
		approval_ui.row->add_child(shift_ui.approval_toggle);

		shift_ui.approval_countdown = _shift_make_label(String(), 10, kShiftAmberLight, false, "ShiftApprovalCountdown");
		shift_ui.approval_countdown->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
		approval_ui.row->add_child(shift_ui.approval_countdown);

		if (approval_ui.approve != nullptr) {
			approval_ui.approve->set_text(TTR(String::utf8("允许写入 ⏎")));
			approval_ui.approve->set_custom_minimum_size(Size2(104, 34));
			approval_ui.approve->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
			approval_ui.approve->add_theme_font_size_override("font_size", 13);
			_shift_style_button(approval_ui.approve, kShiftAccent, kShiftAccentHover, kShiftAccent.lightened(0.12f), kShiftAccentInk, 8, 12, 5);
			if (Ref<StyleBoxFlat> approve_box = approval_ui.approve->get_theme_stylebox("normal"); approve_box.is_valid()) {
				approve_box->set_shadow_color(Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.24f));
				approve_box->set_shadow_size(6);
				approve_box->set_shadow_offset(Vector2(0, 2));
			}
			approval_ui.row->add_child(approval_ui.approve);
		}
		if (approval_ui.reject != nullptr) {
			approval_ui.reject->set_text(TTR(String::utf8("拒绝")));
			approval_ui.reject->set_custom_minimum_size(Size2(64, 34));
			approval_ui.reject->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
			approval_ui.reject->add_theme_font_size_override("font_size", 13);
			_shift_style_button(approval_ui.reject, Color(0.130f, 0.140f, 0.160f), Color(0.200f, 0.220f, 0.250f), kShiftBorder, kShiftText, 8, 12, 5);
			approval_ui.row->add_child(approval_ui.reject);
		}

		shift_ui.approval_detail_scroll = memnew(ScrollContainer);
		shift_ui.approval_detail_scroll->set_name("ShiftApprovalDetailScroll");
		shift_ui.approval_detail_scroll->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		shift_ui.approval_detail_scroll->set_custom_minimum_size(Size2(0, 120));
		shift_ui.approval_detail_scroll->set_horizontal_scroll_mode(ScrollContainer::SCROLL_MODE_DISABLED);
		shift_ui.approval_detail_scroll->set_vertical_scroll_mode(ScrollContainer::SCROLL_MODE_AUTO);
		shift_ui.approval_detail_scroll->set_visible(false);
		approval_col->add_child(shift_ui.approval_detail_scroll);
		_shift_style_scrollbars(shift_ui.approval_detail_scroll);
		PanelContainer *detail_surface = memnew(PanelContainer);
		detail_surface->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		detail_surface->add_theme_style_override("panel", _shift_box(Color(0.055f, 0.060f, 0.070f), kShiftBorderSoft, 8, 12, 10, 1));
		shift_ui.approval_detail_scroll->add_child(detail_surface);
		shift_ui.approval_detail = memnew(RichTextLabel);
		shift_ui.approval_detail->set_name("ShiftApprovalDetail");
		shift_ui.approval_detail->set_use_bbcode(true);
		shift_ui.approval_detail->set_fit_content(true);
		shift_ui.approval_detail->set_scroll_active(false);
		shift_ui.approval_detail->set_selection_enabled(true);
		shift_ui.approval_detail->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
		shift_ui.approval_detail->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		_shift_apply_rich_mono(shift_ui.approval_detail, 10, kShiftSoft);
		detail_surface->add_child(shift_ui.approval_detail);
	}

	// --- Collapsible task drawer above the approval bar / composer ------------
	if (chat_main != nullptr) {
		// The task drawer floats as its own rounded card, inset like the composer
		// beneath it instead of reading as a full-bleed table.
		MarginContainer *task_wrap = memnew(MarginContainer);
		task_wrap->set_name("ShiftTaskWrap");
		task_wrap->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		task_wrap->add_theme_constant_override("margin_left", 12);
		task_wrap->add_theme_constant_override("margin_right", 12);
		task_wrap->add_theme_constant_override("margin_top", 0);
		task_wrap->add_theme_constant_override("margin_bottom", 8);
		shift_ui.task_panel = memnew(PanelContainer);
		shift_ui.task_panel->set_name("ShiftTaskPanel");
		shift_ui.task_panel->add_theme_style_override("panel", _shift_box(Color(0.118f, 0.126f, 0.141f, 0.94f), kShiftBorderSoft, 12, 0, 0, 1));
		shift_ui.task_panel->set_visible(false);
		VBoxContainer *task_col = memnew(VBoxContainer);
		task_col->add_theme_constant_override("separation", 0);
		shift_ui.task_panel->add_child(task_col);

		shift_ui.task_toggle = memnew(Button);
		shift_ui.task_toggle->set_name("ShiftTaskToggle");
		shift_ui.task_toggle->set_custom_minimum_size(Size2(0, 40));
		shift_ui.task_toggle->set_tooltip_text(TTR(String::utf8("收起或展开任务列表")));
		_shift_style_button(shift_ui.task_toggle, Color(0, 0, 0, 0), Color(1, 1, 1, 0.04f), Color(0, 0, 0, 0), kShiftText, 12, 0, 0);
		shift_ui.task_toggle->connect("pressed", callable_mp(this, &AgentDock::_on_shift_task_toggle));
		// Its header overlay lives inside a Button (not a Container), so it only
		// picks up the button's real width when the button reports a resize.
		shift_ui.task_toggle->connect("resized", callable_mp(this, &AgentDock::_shift_fit_button_overlays));
		task_col->add_child(shift_ui.task_toggle);
		MarginContainer *task_head_margin = memnew(MarginContainer);
		task_head_margin->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
		task_head_margin->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		task_head_margin->add_theme_constant_override("margin_left", 14);
		task_head_margin->add_theme_constant_override("margin_right", 12);
		shift_ui.task_toggle->add_child(task_head_margin);
		HBoxContainer *task_head = memnew(HBoxContainer);
		task_head->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		task_head->add_theme_constant_override("separation", 8);
		task_head_margin->add_child(task_head);
		Label *task_icon = _shift_make_label(String::utf8("▤"), 11, kShiftBlue, true);
		task_head->add_child(task_icon);
		shift_ui.task_title = _shift_make_label(TTR(String::utf8("任务 0")), 12, kShiftBright, true, "ShiftTaskTitle");
		task_head->add_child(shift_ui.task_title);
		shift_ui.task_summary = _shift_make_label(String(), 11, kShiftMuted, false, "ShiftTaskSummary");
		shift_ui.task_summary->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		shift_ui.task_summary->set_clip_text(true);
		shift_ui.task_summary->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		task_head->add_child(shift_ui.task_summary);
		shift_ui.task_current = _shift_make_label(String(), 10, kShiftAmberLight, false, "ShiftTaskCurrent");
		shift_ui.task_current->set_clip_text(true);
		shift_ui.task_current->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		task_head->add_child(shift_ui.task_current);
		shift_ui.task_toggle_label = _shift_make_label(TTR(String::utf8("收起 ▴")), 11, kShiftBlue, false, "ShiftTaskToggleLabel");
		task_head->add_child(shift_ui.task_toggle_label);
		_shift_ignore_mouse_recursive(task_head_margin);

		shift_ui.task_scroll = memnew(ScrollContainer);
		shift_ui.task_scroll->set_name("ShiftTaskScroll");
		shift_ui.task_scroll->set_horizontal_scroll_mode(ScrollContainer::SCROLL_MODE_DISABLED);
		shift_ui.task_scroll->set_vertical_scroll_mode(ScrollContainer::SCROLL_MODE_AUTO);
		shift_ui.task_scroll->set_custom_minimum_size(Size2(0, 0));
		task_col->add_child(shift_ui.task_scroll);
		_shift_style_scrollbars(shift_ui.task_scroll);
		MarginContainer *task_list_margin = memnew(MarginContainer);
		task_list_margin->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		task_list_margin->add_theme_constant_override("margin_left", 8);
		task_list_margin->add_theme_constant_override("margin_right", 8);
		task_list_margin->add_theme_constant_override("margin_top", 0);
		task_list_margin->add_theme_constant_override("margin_bottom", 8);
		shift_ui.task_scroll->add_child(task_list_margin);
		shift_ui.task_rows = memnew(VBoxContainer);
		shift_ui.task_rows->set_name("ShiftTaskRows");
		shift_ui.task_rows->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		shift_ui.task_rows->add_theme_constant_override("separation", 6);
		task_list_margin->add_child(shift_ui.task_rows);

		task_wrap->add_child(shift_ui.task_panel);
		chat_main->add_child(task_wrap);
		if (approval_ui.card != nullptr && approval_ui.card->get_parent() == chat_main) {
			chat_main->move_child(task_wrap, approval_ui.card->get_index());
		}
	}

	// --- Composer restyle -----------------------------------------------------
	if (chat_ui.composer != nullptr) {
		// Float the composer as a rounded card inset inside the dock. It reads as
		// an input surface instead of a full-bleed footer and shares the elevated
		// plum language of the menus. The wrapper is only created once.
		Node *composer_parent = chat_ui.composer->get_parent();
		if (composer_parent != nullptr && composer_parent->get_name() != StringName("ShiftComposerWrap")) {
			MarginContainer *composer_wrap = memnew(MarginContainer);
			composer_wrap->set_name("ShiftComposerWrap");
			composer_wrap->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			composer_wrap->add_theme_constant_override("margin_left", 12);
			composer_wrap->add_theme_constant_override("margin_right", 12);
			composer_wrap->add_theme_constant_override("margin_top", 0);
			composer_wrap->add_theme_constant_override("margin_bottom", 12);
			const int composer_index = chat_ui.composer->get_index();
			composer_parent->remove_child(chat_ui.composer);
			composer_parent->add_child(composer_wrap);
			composer_parent->move_child(composer_wrap, composer_index);
			composer_wrap->add_child(chat_ui.composer);
		}
		Ref<StyleBoxFlat> composer_box = _shift_elevated_box(kShiftCardAlt, kShiftInputBorder, 14, 12, 8);
		composer_box->set_shadow_color(Color(0.010f, 0.012f, 0.020f, 0.45f));
		composer_box->set_shadow_size(10);
		composer_box->set_shadow_offset(Vector2(0, 3));
		chat_ui.composer->add_theme_style_override("panel", composer_box);
	}
	if (chat_ui.input != nullptr) {
		chat_ui.input->add_theme_font_size_override("font_size", _shift_sp(13));
		chat_ui.input->add_theme_color_override("font_color", kShiftBright);
		chat_ui.input->add_theme_color_override("font_placeholder_color", kShiftMuted);
		chat_ui.input->add_theme_color_override("caret_color", kShiftAccent);
		chat_ui.input->add_theme_color_override("selection_color", Color(1.0f, 0.165f, 0.592f, 0.30f));
		Ref<StyleBoxEmpty> input_bg;
		input_bg.instantiate();
		// Both states use zero text margins (the empty normal box has none), so
		// focusing never nudges the text; only a slim pink underline appears.
		Ref<StyleBoxFlat> input_focus = _shift_box_side(Color(0, 0, 0, 0), Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.75f), 0, 0, 0, 0, 0, 1, SIDE_BOTTOM);
		chat_ui.input->add_theme_style_override("normal", input_bg);
		chat_ui.input->add_theme_style_override("focus", input_focus);
		chat_ui.input->add_theme_style_override("read_only", input_bg);
		chat_ui.input->set("placeholder_text", TTR(String::utf8("交给主助手一件事，子代理的回报会出现在这里…")));
		chat_ui.input->set_custom_minimum_size(Size2(0, 50));
	}
	if (chat_ui.composer != nullptr && chat_ui.composer->get_child_count() > 0) {
		VBoxContainer *composer_col = Object::cast_to<VBoxContainer>(chat_ui.composer->get_child(0));
		if (composer_col != nullptr) {
			// Top line of the composer card: who the message goes to on the left,
			// the model picker on the right. Keeping the picker on this line gives
			// it the full card width instead of fighting the chip row below.
			HBoxContainer *composer_top_row = Object::cast_to<HBoxContainer>(composer_col->find_child("ShiftComposerTopRow", true, false));
			if (composer_top_row == nullptr) {
				composer_top_row = memnew(HBoxContainer);
				composer_top_row->set_name("ShiftComposerTopRow");
				composer_top_row->add_theme_constant_override("separation", 6);
				composer_col->add_child(composer_top_row);
				composer_col->move_child(composer_top_row, 0);
				Label *send_to_label = _shift_make_label(TTR(String::utf8("发给主助手")), 10, kShiftMuted, true, "ShiftComposerHeader");
				composer_top_row->add_child(send_to_label);
				Control *top_spacer = memnew(Control);
				top_spacer->set_name("ShiftComposerTopSpacer");
				top_spacer->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				top_spacer->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				composer_top_row->add_child(top_spacer);
			}
			if (chat_ui.model_button != nullptr) {
				if (chat_ui.model_button->get_parent() != composer_top_row) {
					chat_ui.model_button->reparent(composer_top_row);
				}
				composer_top_row->move_child(chat_ui.model_button, composer_top_row->get_child_count() - 1);
				chat_ui.model_button->set_h_size_flags(Control::SIZE_SHRINK_END);
				chat_ui.model_button->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
				chat_ui.model_button->set_flat(false);
				chat_ui.model_button->set_clip_text(true);
				chat_ui.model_button->set_custom_minimum_size(Size2(96, 20));
				chat_ui.model_button->set_tooltip_text(TTR(String::utf8("选择模型与推理等级")));
				// Outlined pill instead of a bare text whisper: the picker now reads
				// as a control sitting on the composer's top line.
				_shift_style_button(chat_ui.model_button, Color(0.160f, 0.170f, 0.200f, 0.78f), Color(0.220f, 0.240f, 0.280f, 0.92f), kShiftBorderSoft, kShiftSoft, 6, 7, 2);
				// The name/effort/chevron row is anchored inside this Button, which is
				// not a Container: re-fit it whenever the chip gets its real size.
				chat_ui.model_button->connect("resized", callable_mp(this, &AgentDock::_shift_fit_button_overlays));
				callable_mp(this, &AgentDock::_shift_fit_button_overlays).call_deferred();
				if (chat_ui.model_chip_name != nullptr) {
					chat_ui.model_chip_name->add_theme_color_override("font_color", kShiftSoft);
					chat_ui.model_chip_name->add_theme_font_size_override("font_size", 11);
					chat_ui.model_chip_name->set_clip_text(true);
					chat_ui.model_chip_name->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
					chat_ui.model_chip_name->set_custom_minimum_size(Size2(0, 0));
				}
				if (chat_ui.model_button->get_child_count() > 0) {
					if (MarginContainer *model_pad = Object::cast_to<MarginContainer>(chat_ui.model_button->get_child(0))) {
						model_pad->add_theme_constant_override("margin_left", 7);
						model_pad->add_theme_constant_override("margin_right", 6);
						model_pad->add_theme_constant_override("margin_top", 0);
						model_pad->add_theme_constant_override("margin_bottom", 0);
					}
				}
				if (chat_ui.model_chip_name != nullptr) {
					if (HBoxContainer *model_line = Object::cast_to<HBoxContainer>(chat_ui.model_chip_name->get_parent())) {
						model_line->add_theme_constant_override("separation", 2);
						for (int i = 0; i < model_line->get_child_count(); i++) {
							Label *part = Object::cast_to<Label>(model_line->get_child(i));
							if (part != nullptr && part != chat_ui.model_chip_name && part != chat_ui.model_chip_effort) {
								part->add_theme_font_size_override("font_size", 10);
								part->add_theme_color_override("font_color", kShiftMuted);
							}
						}
					}
				}
				if (chat_ui.model_chip_effort != nullptr) {
					chat_ui.model_chip_effort->add_theme_color_override("font_color", kShiftMuted);
					chat_ui.model_chip_effort->add_theme_font_size_override("font_size", 10);
					chat_ui.model_chip_effort->set_text("Default");
					chat_ui.model_chip_effort->set_visible(false);
				}
			}
			if (chat_ui.model_search != nullptr) {
				chat_ui.model_search->set_custom_minimum_size(Size2(0, 26));
				chat_ui.model_search->add_theme_font_size_override("font_size", 12);
				chat_ui.model_search->add_theme_color_override("font_color", kShiftBright);
				chat_ui.model_search->add_theme_color_override("font_placeholder_color", kShiftMuted);
				chat_ui.model_search->add_theme_style_override("normal", _shift_box(kShiftCardAlt, kShiftBorderSoft, 6, 8, 3));
				chat_ui.model_search->add_theme_style_override("focus", _shift_box(kShiftCardAlt, Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.55f), 6, 8, 3));
			}
			if (chat_ui.model_menu_model_value != nullptr) {
				chat_ui.model_menu_model_value->add_theme_color_override("font_color", kShiftMuted);
				chat_ui.model_menu_model_value->add_theme_font_size_override("font_size", 12);
			}
			if (chat_ui.model_menu_effort_value != nullptr) {
				chat_ui.model_menu_effort_value->add_theme_color_override("font_color", kShiftMuted);
				chat_ui.model_menu_effort_value->add_theme_font_size_override("font_size", 12);
			}
			// The list pane's count line sits right above the provider group title;
			// as a quiet caption it stops reading like a second heading.
			if (chat_ui.model_status != nullptr) {
				chat_ui.model_status->add_theme_color_override("font_color", kShiftMuted);
				chat_ui.model_status->add_theme_font_size_override("font_size", 10);
			}
			if (chat_ui.model_popup != nullptr) {
				Ref<StyleBoxFlat> shift_model_box = _shift_box(kShiftCard, kShiftBorder, 12, 4, 1);
				shift_model_box->set_shadow_color(Color(0.010f, 0.012f, 0.020f, 0.55f));
				shift_model_box->set_shadow_size(14);
				chat_ui.model_popup->add_theme_style_override("panel", shift_model_box);
				if (ScrollContainer *model_scroll = Object::cast_to<ScrollContainer>(chat_ui.model_popup->find_child("ChatModelMenuScroll", true, false))) {
					_shift_style_scrollbars(model_scroll);
				}
				// Root pane: two rounded picker rows plus a quiet action link and
				// hairline separator, matching the popup shell instead of the
				// stock flat editor rows.
				const Color menu_hover(0.230f, 0.160f, 0.290f, 0.92f);
				if (chat_ui.model_menu_root != nullptr) {
					for (int i = 0; i < chat_ui.model_menu_root->get_child_count(); i++) {
						Node *child = chat_ui.model_menu_root->get_child(i);
						if (Button *menu_row = Object::cast_to<Button>(child)) {
							_shift_style_button(menu_row, Color(0, 0, 0, 0), menu_hover, Color(0, 0, 0, 0), kShiftSoft, 9, 0, 0);
							MarginContainer *pad = menu_row->get_child_count() > 0 ? Object::cast_to<MarginContainer>(menu_row->get_child(0)) : nullptr;
							HBoxContainer *line = pad != nullptr && pad->get_child_count() > 0 ? Object::cast_to<HBoxContainer>(pad->get_child(0)) : nullptr;
							if (line != nullptr) {
								for (int c = 0; c < line->get_child_count(); c++) {
									Label *part = Object::cast_to<Label>(line->get_child(c));
									if (part == nullptr || part == chat_ui.model_menu_model_value || part == chat_ui.model_menu_effort_value) {
										continue;
									}
									if (c == 0) {
										part->add_theme_font_size_override("font_size", 13);
										part->add_theme_color_override("font_color", kShiftSoft);
									} else {
										part->add_theme_font_size_override("font_size", 14);
										part->add_theme_color_override("font_color", kShiftMuted);
									}
								}
							}
						} else if (HSeparator *sep = Object::cast_to<HSeparator>(child)) {
							Ref<StyleBoxLine> line_style;
							line_style.instantiate();
							line_style->set_color(Color(kShiftBorderSoft.r, kShiftBorderSoft.g, kShiftBorderSoft.b, 0.85f));
							line_style->set_thickness(1);
							sep->add_theme_style_override("separator", line_style);
						}
					}
				}
				if (chat_ui.manage_models != nullptr) {
					chat_ui.manage_models->set_custom_minimum_size(Size2(0, 36));
					_shift_style_button(chat_ui.manage_models, Color(0, 0, 0, 0), menu_hover, Color(0, 0, 0, 0), kShiftBlue, 9, 10, 8);
					chat_ui.manage_models->add_theme_font_size_override("font_size", 13);
				}
				const char *popup_back_names[2] = { "ChatModelMenuBack", "ChatEffortMenuBack" };
				for (const char *back_name : popup_back_names) {
					Button *back = Object::cast_to<Button>(chat_ui.model_popup->find_child(back_name, true, false));
					if (back == nullptr) {
						continue;
					}
					back->set_custom_minimum_size(Size2(28, 28));
					back->add_theme_font_size_override("font_size", 16);
					_shift_style_button(back, Color(0, 0, 0, 0), menu_hover, Color(0, 0, 0, 0), kShiftSoft, 7, 4, 2);
					Node *head = back->get_parent();
					if (head != nullptr && head->get_child_count() > 1) {
						if (Label *pane_title = Object::cast_to<Label>(head->get_child(1))) {
							pane_title->add_theme_font_size_override("font_size", 13);
							pane_title->add_theme_color_override("font_color", kShiftBright);
							const Ref<Font> pane_bold = _shift_bold_font();
							if (pane_bold.is_valid()) {
								pane_title->add_theme_font_override("font", pane_bold);
							}
						}
					}
				}
				if (chat_ui.reasoning_hint != nullptr) {
					chat_ui.reasoning_hint->add_theme_font_size_override("font_size", 10);
					chat_ui.reasoning_hint->add_theme_color_override("font_color", kShiftMuted);
				}
			}
			if (chat_ui.command_popup != nullptr) {
				Ref<StyleBoxFlat> shift_cmd_box = _shift_box(kShiftCard, kShiftBorder, 12, 6, 1);
				shift_cmd_box->set_shadow_color(Color(0.010f, 0.012f, 0.020f, 0.55f));
				shift_cmd_box->set_shadow_size(14);
				chat_ui.command_popup->add_theme_style_override("panel", shift_cmd_box);
			}
		}
	}
	if (chat_ui.view_button != nullptr) {
		chat_ui.view_button->set_visible(false);
	}
	if (chat_ui.jobs_button != nullptr) {
		chat_ui.jobs_button->set_visible(false);
	}
	Control *composer_hint_node = Object::cast_to<Control>(find_child("ComposerHint", true, false));
	if (composer_hint_node != nullptr) {
		composer_hint_node->set_visible(false);
	}
	if (chat_ui.jump_row != nullptr) {
		chat_ui.jump_row->set_visible(false);
	}
	if (chat_ui.send != nullptr) {
		chat_ui.send->set_text(TTR(String::utf8("发送 ↑")));
		chat_ui.send->set_custom_minimum_size(Size2(70, 32));
		chat_ui.send->add_theme_font_size_override("font_size", 13);
		_shift_style_button(chat_ui.send, kShiftAccent, kShiftAccentHover, kShiftAccent, kShiftAccentInk, 16, 12, 5);
		// The send pill is the single filled control in the composer, so it gets
		// a soft pink halo that brightens on hover.
		Ref<StyleBoxFlat> send_normal = _shift_box(kShiftAccent, kShiftAccent.lightened(0.12f), 16, 12, 5, 1);
		send_normal->set_shadow_color(Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.26f));
		send_normal->set_shadow_size(8);
		send_normal->set_shadow_offset(Vector2(0, 2));
		Ref<StyleBoxFlat> send_hover = _shift_box(kShiftAccentHover, kShiftAccentLight, 16, 12, 5, 1);
		send_hover->set_shadow_color(Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.42f));
		send_hover->set_shadow_size(12);
		send_hover->set_shadow_offset(Vector2(0, 3));
		Ref<StyleBoxFlat> send_pressed = _shift_box(kShiftAccent.darkened(0.12f), kShiftAccent, 16, 12, 5, 1);
		chat_ui.send->add_theme_style_override("normal", send_normal);
		chat_ui.send->add_theme_style_override("hover", send_hover);
		chat_ui.send->add_theme_style_override("pressed", send_pressed);
	}
	if (chat_ui.cancel != nullptr) {
		chat_ui.cancel->set_text(TTR(String::utf8("■ 停止")));
		chat_ui.cancel->set_tooltip_text(TTR(String::utf8("停止当前运行")));
		chat_ui.cancel->set_custom_minimum_size(Size2(72, 32));
		chat_ui.cancel->add_theme_font_size_override("font_size", 13);
		_shift_style_button(chat_ui.cancel, Color(0.22f, 0.08f, 0.12f), Color(0.33f, 0.10f, 0.16f), Color(0.50f, 0.16f, 0.24f), kShiftRedLight, 16, 9, 4);
	}
	if (chrome_ui.tier_button != nullptr) {
		chrome_ui.tier_button->set_visible(false);
	}
	if (game_ui.context_attach != nullptr) {
		game_ui.context_attach->set_visible(false);
	}
	if (game_ui.context_attach != nullptr) {
		game_ui.context_attach->set_custom_minimum_size(Size2(30, 30));
		_shift_style_button(game_ui.context_attach, Color(0, 0, 0, 0), Color(1, 1, 1, 0.07f), Color(0, 0, 0, 0), kShiftMuted, 6, 4, 2);
	}
	MenuButton *action_menu = Object::cast_to<MenuButton>(find_child("ChatActionMenu", true, false));
	if (action_menu != nullptr) {
		action_menu->set_custom_minimum_size(Size2(28, 28));
		action_menu->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
		action_menu->add_theme_font_size_override("font_size", 16);
		_shift_style_button(action_menu, Color(0, 0, 0, 0), Color(0.220f, 0.240f, 0.280f, 0.92f), Color(0, 0, 0, 0), kShiftSoft, 7, 6, 2);
	}
	if (chrome_ui.tier_button != nullptr) {
		chrome_ui.tier_button->add_theme_font_size_override("font_size", 12);
	}
	if (chat_ui.plan_chip != nullptr) {
		_shift_style_button(chat_ui.plan_chip, Color(kShiftBlueDeep.r, kShiftBlueDeep.g, kShiftBlueDeep.b, 0.12f),
				Color(kShiftBlueDeep.r, kShiftBlueDeep.g, kShiftBlueDeep.b, 0.22f),
				Color(kShiftBlueDeep.r, kShiftBlueDeep.g, kShiftBlueDeep.b, 0.35f), kShiftBlue, 6, 9, 3);
		chat_ui.plan_chip->add_theme_font_size_override("font_size", 13);
	}
	if (HBoxContainer *toolbar_row = Object::cast_to<HBoxContainer>(find_child("ChatComposerToolbar", true, false))) {
		toolbar_row->add_theme_constant_override("separation", 6);
		if (toolbar_row->find_child("ShiftComposerHint", true, false) == nullptr) {
			Label *composer_hint = _shift_make_label(TTR(String::utf8("Enter 发送 / Shift+Enter 换行")), 10, kShiftMuted, false, "ShiftComposerHint");
			composer_hint->set_visible(false);
			composer_hint->set_tooltip_text(TTR(String::utf8("Enter 发送 / Shift+Enter 换行")));
			composer_hint->set_mouse_filter(Control::MOUSE_FILTER_PASS);
			toolbar_row->add_child(composer_hint);
			if (chat_ui.send != nullptr && chat_ui.send->get_parent() == toolbar_row) {
				toolbar_row->move_child(composer_hint, chat_ui.send->get_index());
			}
		}
		const Color chip_bg(0.165f, 0.115f, 0.215f, 0.78f);
		const Color chip_hover(0.230f, 0.160f, 0.290f, 0.92f);
		shift_ui.at_chip = memnew(Button);
		shift_ui.at_chip->set_name("ShiftAtChip");
		shift_ui.at_chip->set_text(TTR(String::utf8("@ 引用")));
		shift_ui.at_chip->set_tooltip_text(TTR(String::utf8("引用工程文件或历史会话")));
		shift_ui.at_chip->set_focus_mode(Control::FOCUS_ALL);
		shift_ui.at_chip->set_custom_minimum_size(Size2(0, 28));
		shift_ui.at_chip->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
		shift_ui.at_chip->add_theme_font_size_override("font_size", 12);
		_shift_style_button(shift_ui.at_chip, chip_bg, chip_hover, kShiftBorderSoft, kShiftSoft, 7, 9, 3);
		shift_ui.at_chip->connect("pressed", callable_mp(this, &AgentDock::_on_shift_at_chip_pressed));
		toolbar_row->add_child(shift_ui.at_chip);
		toolbar_row->move_child(shift_ui.at_chip, 0);

		shift_ui.perm_chip = memnew(Button);
		shift_ui.perm_chip->set_name("ShiftPermissionChip");
		shift_ui.perm_chip->set_text(TTR(String::utf8("自动审批 ⌄")));
		shift_ui.perm_chip->set_tooltip_text(TTR(String::utf8("当前权限：自动审批。点击切换权限")));
		shift_ui.perm_chip->set_focus_mode(Control::FOCUS_ALL);
		shift_ui.perm_chip->set_custom_minimum_size(Size2(0, 28));
		shift_ui.perm_chip->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
		shift_ui.perm_chip->add_theme_font_size_override("font_size", 12);
		_shift_style_button(shift_ui.perm_chip, chip_bg, chip_hover, kShiftBorderSoft, kShiftSoft, 7, 9, 3);
		shift_ui.perm_chip->connect("pressed", callable_mp(this, &AgentDock::_on_shift_permission_chip_pressed));
		toolbar_row->add_child(shift_ui.perm_chip);
		toolbar_row->move_child(shift_ui.perm_chip, 1);
	}

	// One permission picker instead of two toggle chips: the chip shows the
	// current level, and the list opens above it with the four levels, the
	// active one checked. A transparent scrim closes it on any outside click.
	shift_ui.perm_layer = memnew(CanvasLayer);
	shift_ui.perm_layer->set_name("ShiftPermissionLayer");
	shift_ui.perm_layer->set_layer(99);
	add_child(shift_ui.perm_layer);

	shift_ui.perm_scrim = memnew(ColorRect);
	shift_ui.perm_scrim->set_name("ShiftPermissionScrim");
	shift_ui.perm_scrim->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	shift_ui.perm_scrim->set_color(Color(0, 0, 0, 0.0f));
	shift_ui.perm_scrim->set_mouse_filter(Control::MOUSE_FILTER_STOP);
	shift_ui.perm_scrim->set_visible(false);
	shift_ui.perm_scrim->connect("gui_input", callable_mp(this, &AgentDock::_on_shift_permission_scrim_input));
	shift_ui.perm_layer->add_child(shift_ui.perm_scrim);

	shift_ui.perm_panel = memnew(PanelContainer);
	shift_ui.perm_panel->set_name("ShiftPermissionPanel");
	shift_ui.perm_panel->set_visible(false);
	shift_ui.perm_panel->set_mouse_filter(Control::MOUSE_FILTER_STOP);
	shift_ui.perm_panel->add_theme_style_override("panel", _shift_elevated_box(kShiftCard, kShiftBorder, 12));
	shift_ui.perm_layer->add_child(shift_ui.perm_panel);

	MarginContainer *perm_margin = memnew(MarginContainer);
	perm_margin->add_theme_constant_override("margin_left", 6);
	perm_margin->add_theme_constant_override("margin_right", 6);
	perm_margin->add_theme_constant_override("margin_top", 6);
	perm_margin->add_theme_constant_override("margin_bottom", 6);
	shift_ui.perm_panel->add_child(perm_margin);

	VBoxContainer *perm_col = memnew(VBoxContainer);
	perm_col->add_theme_constant_override("separation", 2);
	perm_margin->add_child(perm_col);

	MarginContainer *perm_title_pad = memnew(MarginContainer);
	perm_title_pad->add_theme_constant_override("margin_left", 8);
	perm_title_pad->add_theme_constant_override("margin_right", 8);
	perm_col->add_child(perm_title_pad);
	Label *perm_title = _shift_make_label(TTR(String::utf8("权限")), 10, kShiftMuted, true);
	perm_title->set_custom_minimum_size(Size2(0, 24));
	perm_title->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
	perm_title_pad->add_child(perm_title);

	const char *perm_names[4] = { "每次询问", "自动审批", "全部允许", "只读" };
	const char *perm_hints[4] = { "每次写入都先询问", "常规写入自动执行，高风险仍询问", "不再确认任何操作", "只能读取和查询，不允许修改" };
	const String perm_tiers[4] = { "write", "danger", "full", "read-only" };
	shift_ui.perm_rows.clear();
	for (int i = 0; i < 4; i++) {
		Button *row = memnew(Button);
		row->set_name(String("ShiftPermissionRow") + itos(i));
		row->set_text(String::utf8("　") + TTR(String::utf8(perm_names[i])));
		row->set_meta("tier", perm_tiers[i]);
		row->set_meta("label", TTR(String::utf8(perm_names[i])));
		row->set_text_alignment(HORIZONTAL_ALIGNMENT_LEFT);
		row->set_focus_mode(Control::FOCUS_ALL);
		row->set_custom_minimum_size(Size2(0, 32));
		row->set_tooltip_text(TTR(String::utf8(perm_hints[i])));
		row->add_theme_font_size_override("font_size", 12);
		_shift_style_button(row, Color(0, 0, 0, 0), Color(1, 1, 1, 0.06f), Color(0, 0, 0, 0), kShiftSoft, 7, 10, 0);
		row->connect("pressed", callable_mp(this, &AgentDock::_on_shift_permission_pick).bind(perm_tiers[i]));
		perm_col->add_child(row);
		shift_ui.perm_rows.push_back(row);
	}
	if (shift_ui.perm_panel != nullptr) {
		shift_ui.perm_panel->set_custom_minimum_size(Size2(176, 0));
	}
	if (flow_ui.approval_card != nullptr) {
		flow_ui.approval_card->set_visible(false);
	}

	// --- Subagent overlay -----------------------------------------------------
	shift_ui.sub_popup = memnew(Control);
	shift_ui.sub_popup->set_name("ShiftSubagentsPopup");
	shift_ui.sub_popup->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	shift_ui.sub_popup->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	shift_ui.sub_popup->set_visible(false);
	add_child(shift_ui.sub_popup);

	shift_ui.sub_scrim = memnew(ColorRect);
	shift_ui.sub_scrim->set_name("ShiftSubagentsScrim");
	shift_ui.sub_scrim->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	shift_ui.sub_scrim->set_color(Color(10.0f / 255.0f, 6.0f / 255.0f, 15.0f / 255.0f, 0.55f));
	shift_ui.sub_scrim->set_mouse_filter(Control::MOUSE_FILTER_STOP);
	shift_ui.sub_scrim->connect("gui_input", callable_mp(this, &AgentDock::_on_shift_sub_scrim_input));
	shift_ui.sub_popup->add_child(shift_ui.sub_scrim);

	shift_ui.sub_panel = memnew(PanelContainer);
	shift_ui.sub_panel->set_name("ShiftSubagentsPanel");
	shift_ui.sub_panel->add_theme_style_override("panel", _shift_elevated_box(kShiftCard, kShiftBorder, 12));
	shift_ui.sub_panel->set_mouse_filter(Control::MOUSE_FILTER_STOP);
	shift_ui.sub_popup->add_child(shift_ui.sub_panel);
	VBoxContainer *pop_col = memnew(VBoxContainer);
	pop_col->add_theme_constant_override("separation", 0);
	shift_ui.sub_panel->add_child(pop_col);

	PanelContainer *pop_head = memnew(PanelContainer);
	Ref<StyleBoxFlat> pop_head_box = _shift_box_side(Color(0.145f, 0.155f, 0.175f), kShiftBorder, 12, 14, 12, 10, 9, 1, SIDE_BOTTOM);
	pop_head_box->set_corner_radius(CORNER_BOTTOM_LEFT, 0);
	pop_head_box->set_corner_radius(CORNER_BOTTOM_RIGHT, 0);
	pop_head->add_theme_style_override("panel", pop_head_box);
	pop_col->add_child(pop_head);
	HBoxContainer *pop_head_row = memnew(HBoxContainer);
	pop_head_row->add_theme_constant_override("separation", 8);
	pop_head->add_child(pop_head_row);
	Label *pop_title = _shift_make_label(TTR(String::utf8("子代理")), 13, kShiftBright, true);
	pop_head_row->add_child(pop_title);
	shift_ui.sub_count_label = _shift_make_label("0", 10, kShiftAccentInk, true, "ShiftSubCountLabel");
	PanelContainer *pop_count_pill = memnew(PanelContainer);
	pop_count_pill->add_theme_style_override("panel", _shift_box(kShiftAccent, kShiftAccent, 9, 7, 2, 0));
	pop_count_pill->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	shift_ui.sub_count_label->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	pop_count_pill->add_child(shift_ui.sub_count_label);
	pop_head_row->add_child(pop_count_pill);
	shift_ui.sub_summary_label = _shift_make_label(String(), 10, kShiftMuted, false, "ShiftSubSummaryLabel");
	shift_ui.sub_summary_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	pop_head_row->add_child(shift_ui.sub_summary_label);
	Button *pop_close = memnew(Button);
	pop_close->set_name("ShiftSubCloseButton");
	pop_close->set_text(String::utf8("✕"));
	pop_close->set_custom_minimum_size(Size2(28, 28));
	pop_close->set_tooltip_text(TTR(String::utf8("关闭")));
	pop_close->add_theme_font_size_override("font_size", 12);
	_shift_style_button(pop_close, Color(0, 0, 0, 0), Color(1, 1, 1, 0.08f), Color(0, 0, 0, 0), kShiftMuted, 7, 4, 2);
	pop_close->connect("pressed", callable_mp(this, &AgentDock::_on_shift_sub_popup_close));
	pop_head_row->add_child(pop_close);

	PanelContainer *pop_hint_bar = memnew(PanelContainer);
	pop_hint_bar->add_theme_style_override("panel", _shift_box_side(Color(0.110f, 0.118f, 0.133f, 0.55f), kShiftBorderSoft, 0, 14, 14, 7, 7, 1, SIDE_BOTTOM));
	pop_col->add_child(pop_hint_bar);
	HBoxContainer *pop_hint_row = memnew(HBoxContainer);
	pop_hint_bar->add_child(pop_hint_row);
	Label *pop_hint = _shift_make_label(TTR(String::utf8("点击任意子代理，打开它的对话")), 10, kShiftMuted, false);
	pop_hint->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	pop_hint_row->add_child(pop_hint);

	ScrollContainer *pop_scroll = memnew(ScrollContainer);
	pop_scroll->set_name("ShiftSubListScroll");
	pop_scroll->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	pop_scroll->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	pop_scroll->set_horizontal_scroll_mode(ScrollContainer::SCROLL_MODE_DISABLED);
	pop_scroll->set_vertical_scroll_mode(ScrollContainer::SCROLL_MODE_AUTO);
	pop_col->add_child(pop_scroll);
	_shift_style_scrollbars(pop_scroll);
	MarginContainer *pop_margin = memnew(MarginContainer);
	pop_margin->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	pop_margin->add_theme_constant_override("margin_left", 10);
	pop_margin->add_theme_constant_override("margin_right", 10);
	pop_margin->add_theme_constant_override("margin_top", 8);
	pop_margin->add_theme_constant_override("margin_bottom", 10);
	pop_scroll->add_child(pop_margin);
	shift_ui.sub_rows = memnew(VBoxContainer);
	shift_ui.sub_rows->set_name("ShiftSubRows");
	shift_ui.sub_rows->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	shift_ui.sub_rows->add_theme_constant_override("separation", 6);
	pop_margin->add_child(shift_ui.sub_rows);

	// Start on the main thread.
	shift_ui.view_key = String();
	shift_ui.tasks_open = true;
	shift_ui.sub_popup_open = false;
}

} // namespace agent

#endif // TOOLS_ENABLED
