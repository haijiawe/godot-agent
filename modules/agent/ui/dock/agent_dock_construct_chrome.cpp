/**************************************************************************/
/*  agent_dock_construct_chrome.cpp                                       */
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

#include "ui/dock/agent_dock_construct_internal.h"

#ifdef TOOLS_ENABLED

namespace agent {

void AgentDock::_build_dock_frame(DockBuildCtx &ctx) {
	ctx.box = memnew(VBoxContainer);
	ctx.box->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	ctx.box->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	ctx.box->set_theme_type_variation(ui_theme_variants::gap_variation(0));

	// Keep the page stack and the animated atmosphere in one regular child of
	// the dock. The atmosphere is painted above the box but below the artifact
	// drop and history overlays that are added later, so opening those layers
	// never leaves particles floating on top of their controls.
	ctx.content_root = memnew(MarginContainer);
	ctx.content_root->set_name(kAgentContentRoot);
	add_child(ctx.content_root);
	ctx.content_root->add_child(ctx.box);
}

void AgentDock::_build_header_identity(DockBuildCtx &ctx) {
	chrome_ui.header_panel = memnew(PanelContainer);
	chrome_ui.header_panel->set_name(kAgentHeader);
	Ref<StyleBoxFlat> header_style = _agent_stylebox_unique(kAgentBg, kAgentBorder, 0, 0, 0);
	header_style->set_border_width(SIDE_BOTTOM, 1);
	header_style->set_border_color(kAgentBorder);
	header_style->set_content_margin(SIDE_LEFT, 10);
	header_style->set_content_margin(SIDE_RIGHT, 8);
	header_style->set_content_margin(SIDE_TOP, 0);
	header_style->set_content_margin(SIDE_BOTTOM, 0);
	chrome_ui.header_panel->add_theme_style_override("panel", header_style);
	chrome_ui.header_panel->set_custom_minimum_size(Size2(0, 54));
	ctx.box->add_child(chrome_ui.header_panel);

	ctx.header_row = memnew(HBoxContainer);
	ctx.header_row->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	chrome_ui.header_panel->add_child(ctx.header_row);

	history_ui.button = memnew(Button);
	history_ui.button->set_name(kChatHistoryButton);
	history_ui.button->set_text(String::utf8("☰"));
	history_ui.button->set_flat(true);
	history_ui.button->set_focus_mode(Control::FOCUS_ALL);
	history_ui.button->set_tooltip_text(TTR("Chat History"));
	history_ui.button->set_custom_minimum_size(Size2(kControlMd, kControlMd));
	history_ui.button->set_theme_type_variation(ui_theme_variants::font_size_variation(16));
	history_ui.button->connect("pressed", callable_mp(this, &AgentDock::_toggle_chat_history));
	_agent_apply_ghost_button_styles(history_ui.button);
	ctx.header_row->add_child(history_ui.button);

	chrome_ui.new_chat_button = memnew(Button);
	chrome_ui.new_chat_button->set_name(kChatNewButton);
	chrome_ui.new_chat_button->set_text(String::utf8("＋"));
	chrome_ui.new_chat_button->set_flat(true);
	chrome_ui.new_chat_button->set_focus_mode(Control::FOCUS_ALL);
	chrome_ui.new_chat_button->set_tooltip_text(TTR("New Chat"));
	chrome_ui.new_chat_button->set_custom_minimum_size(Size2(kControlMd, kControlMd));
	chrome_ui.new_chat_button->set_theme_type_variation(ui_theme_variants::font_size_variation(17));
	chrome_ui.new_chat_button->connect("pressed", callable_mp(this, &AgentDock::_reset_chat));
	_agent_apply_ghost_button_styles(chrome_ui.new_chat_button);
	ctx.header_row->add_child(chrome_ui.new_chat_button);

	VBoxContainer *title_box = memnew(VBoxContainer);
	title_box->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	title_box->add_theme_constant_override("separation", -9);
	ctx.header_row->add_child(title_box);

	HBoxContainer *title_line = memnew(HBoxContainer);
	title_line->set_theme_type_variation(ui_theme_variants::gap_variation(6));
	title_box->add_child(title_line);

	chrome_ui.session_title_label = memnew(Label);
	chrome_ui.session_title_label->set_name(kChatSessionTitle);
	chrome_ui.session_title_label->set_text(TTR("New Chat"));
	// A shrunken Label reports almost no minimum width once ellipsis is enabled,
	// so the title was allocated 21 px and the overrun trimmer erased the text.
	// Reserve a real column and clip at the end instead.
	chrome_ui.session_title_label->set_custom_minimum_size(Size2(130, 0));
	chrome_ui.session_title_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chrome_ui.session_title_label->set_clip_text(true);
	chrome_ui.session_title_label->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
	chrome_ui.session_title_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	chrome_ui.session_title_label->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 14));
	title_line->add_child(chrome_ui.session_title_label);

	// A one-glance team status. It stays hidden until a team is active and
	// intentionally sits on the session title line instead of consuming a row.
	chat_ui.team_badge = memnew(Button);
	chat_ui.team_badge->set_name(kChatTeamBadge);
	chat_ui.team_badge->set_text(TTR("Team -"));
	chat_ui.team_badge->set_flat(true);
	chat_ui.team_badge->set_focus_mode(Control::FOCUS_NONE);
	chat_ui.team_badge->set_tooltip_text(TTR("Team running and queue status; click to open the workbench"));
	chat_ui.team_badge->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	chat_ui.team_badge->add_theme_color_override("font_color", kInfoBlueSoft);
	chat_ui.team_badge->set_custom_minimum_size(Size2(64, 20));
	// The badge sits on the same line as the title and the header meta group, so
	// it keeps a fixed column and clips instead of claiming its full text width
	// and pushing the jobs chip off the dock's right edge.
	chat_ui.team_badge->set_clip_text(true);
	chat_ui.team_badge->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	chat_ui.team_badge->set_visible(false);
	chat_ui.team_badge->connect("pressed", callable_mp(this, &AgentDock::_open_workbench));
	title_line->add_child(chat_ui.team_badge);

	chrome_ui.status_label = memnew(Label);
	chrome_ui.status_label->set_name(kAgentStatus);
	chrome_ui.status_label->set_text(TTR("Agent host initializing..."));
	chrome_ui.status_label->set_autowrap_mode(TextServer::AUTOWRAP_OFF);
	chrome_ui.status_label->set_text_overrun_behavior(TextServer::OVERRUN_NO_TRIMMING);
	// A clipped Label reports almost no minimum width, so the header meta group
	// (labels, settings, more) keeps its own column instead of being pushed past
	// the dock's right edge when the title and team badge are wide.
	chrome_ui.status_label->set_clip_text(true);
	chrome_ui.status_label->set_h_size_flags(Control::SIZE_SHRINK_END);
	chrome_ui.status_label->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	chrome_ui.status_label->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
	chrome_ui.status_label->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 11));
	chrome_ui.status_label->set_tooltip_text(TTR("Agent host status"));
	// Status reads as a quiet live pill on the meta line instead of competing
	// with the session title for the same baseline.
	PanelContainer *status_pill = memnew(PanelContainer);
	status_pill->set_name("AgentStatusPill");
	status_pill->set_h_size_flags(Control::SIZE_SHRINK_END);
	status_pill->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	Ref<StyleBoxFlat> status_pill_style = _agent_stylebox_unique(kAgentPanel2, kAgentBorder, kRadiusPill, 0, 1);
	status_pill_style->set_corner_radius_all(kRadiusPill);
	status_pill_style->set_content_margin(SIDE_LEFT, 7);
	status_pill_style->set_content_margin(SIDE_RIGHT, 7);
	status_pill_style->set_content_margin(SIDE_TOP, 1);
	status_pill_style->set_content_margin(SIDE_BOTTOM, 1);
	status_pill->add_theme_style_override("panel", status_pill_style);
	status_pill->set_mouse_filter(Control::MOUSE_FILTER_PASS);
	status_pill->add_child(chrome_ui.status_label);

	// The second line is the design's "where am I" line: current scene plus the
	// number of files this conversation has touched. It is deliberately quiet;
	// the title and the running state stay the primary scan targets.
	chrome_ui.session_meta_label = memnew(Label);
	chrome_ui.session_meta_label->set_name(kChatSessionMeta);
	chrome_ui.session_meta_label->set_text(TTR("No scene open | No changes"));
	chrome_ui.session_meta_label->set_clip_text(true);
	chrome_ui.session_meta_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	chrome_ui.session_meta_label->add_theme_constant_override("line_spacing", -4);
	chrome_ui.session_meta_label->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
	chrome_ui.session_meta_label->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	// The second line owns the whole width, so the background-work chip lives
	// here instead of competing with the title line for the header's right edge.
	HBoxContainer *meta_line = memnew(HBoxContainer);
	meta_line->set_theme_type_variation(ui_theme_variants::gap_variation(6));
	chrome_ui.session_meta_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	meta_line->add_child(chrome_ui.session_meta_label);
	meta_line->add_child(status_pill);
	title_box->add_child(meta_line);

	// Keep the old brand/tool labels for compatibility with layout probes and
	// existing status refreshes, but do not spend header space on them.
}

void AgentDock::_build_header_tools(DockBuildCtx &ctx) {
	Label *brand = memnew(Label);
	brand->set_name(kAgentBrand);
	brand->set_text(TTR("Agent"));
	brand->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 16));
	brand->set_visible(false);
	ctx.header_row->add_child(brand);

	Label *brand_kicker = memnew(Label);
	brand_kicker->set_name(kAgentKicker);
	brand_kicker->set_text(TTR("Game Development"));
	brand_kicker->set_visible(false);
	ctx.header_row->add_child(brand_kicker);

	chrome_ui.tools_label = memnew(Label);
	chrome_ui.tools_label->set_name(kAgentTools);
	chrome_ui.tools_label->set_text(String::utf8("—"));
	chrome_ui.tools_label->set_visible(false);
	ctx.header_row->add_child(chrome_ui.tools_label);

	HBoxContainer *header_meta = memnew(HBoxContainer);
	header_meta->set_alignment(BoxContainer::ALIGNMENT_CENTER);
	header_meta->set_h_size_flags(Control::SIZE_SHRINK_END);
	header_meta->set_theme_type_variation(ui_theme_variants::gap_variation(2));
	ctx.header_row->add_child(header_meta);

	// DSH ui-jobs trigger. dsh puts it on the session header; the local header is
	// already at its minimum width, so the chip lives in the composer toolbar
	// where the running count stays visible instead of being clipped.
	chat_ui.jobs_button = nullptr;

	region_ui.labels_toggle = memnew(Button);
	region_ui.labels_toggle->set_name(kRegionLabelsToggle);
	region_ui.labels_toggle->set_text(TTR("Labels"));
	region_ui.labels_toggle->set_flat(true);
	region_ui.labels_toggle->set_toggle_mode(true);
	region_ui.labels_toggle->set_focus_mode(Control::FOCUS_ALL);
	region_ui.labels_toggle->set_tooltip_text(TTR("Show region labels"));
	region_ui.labels_toggle->set_custom_minimum_size(Size2(36, kControlMd));
	region_ui.labels_toggle->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	region_ui.labels_toggle->add_theme_color_override("font_hover_color", kAgentText);
	region_ui.labels_toggle->add_theme_color_override("font_pressed_color", kAgentText);
	region_ui.labels_toggle->connect("pressed", callable_mp(this, &AgentDock::_toggle_region_labels));
	_agent_apply_ghost_button_styles(region_ui.labels_toggle);
	header_meta->add_child(region_ui.labels_toggle);

	chrome_ui.header_settings = memnew(Button);
	chrome_ui.header_settings->set_name(kAgentHeaderSettings);
	chrome_ui.header_settings->set_text(String::utf8("⚙"));
	chrome_ui.header_settings->set_flat(true);
	chrome_ui.header_settings->set_focus_mode(Control::FOCUS_ALL);
	chrome_ui.header_settings->set_tooltip_text(TTR("Settings"));
	chrome_ui.header_settings->set_custom_minimum_size(Size2(kControlMd, kControlMd));
	chrome_ui.header_settings->set_theme_type_variation(ui_theme_variants::font_size_variation(15));
	chrome_ui.header_settings->connect("pressed", callable_mp(this, &AgentDock::_open_settings));
	_agent_apply_ghost_button_styles(chrome_ui.header_settings);
	header_meta->add_child(chrome_ui.header_settings);

	chrome_ui.header_more = memnew(MenuButton);
	chrome_ui.header_more->set_name(kAgentHeaderMore);
	chrome_ui.header_more->set_text(String::utf8("⋯"));
	chrome_ui.header_more->set_flat(true);
	chrome_ui.header_more->set_focus_mode(Control::FOCUS_ALL);
	chrome_ui.header_more->set_tooltip_text(TTR("More"));
	chrome_ui.header_more->set_custom_minimum_size(Size2(kControlMd, kControlMd));
	chrome_ui.header_more->set_theme_type_variation(ui_theme_variants::font_size_variation(15));
	_agent_apply_ghost_button_styles(chrome_ui.header_more);
	PopupMenu *header_popup = chrome_ui.header_more->get_popup();
	header_popup->set_name(kAgentHeaderMorePopup);
	header_popup->add_item(TTR("New Chat"), 0);
	header_popup->add_item(TTR("Session History"), 1);
	header_popup->add_separator();
	header_popup->add_item(TTR("Team"), 2);
	header_popup->add_item(TTR("Approval Preferences"), 8);
	header_popup->add_item(TTR("Read-only Lock"), 10);
	header_popup->add_separator();
	header_popup->add_item(TTR("Context"), 6);
	header_popup->add_item(TTR("Source Text"), 7);
	header_popup->add_check_item(TTR("Region Labels"), 11);
	header_popup->add_separator();
	header_popup->add_item(TTR("Settings"), 5);
	header_popup->connect("id_pressed", callable_mp(this, &AgentDock::_on_header_more_pressed));
	header_meta->add_child(chrome_ui.header_more);

	// Single right-dock scheme: no workspace tab strip, no movable rail. The
	// hidden WorkbenchNav below remains only for legacy deep links and probes.
	chrome_ui.dock_body = memnew(HBoxContainer);
	chrome_ui.dock_body->set_name(kAgentDockBody);
	chrome_ui.dock_body->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chrome_ui.dock_body->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chrome_ui.dock_body->add_theme_constant_override("separation", 0);
}

void AgentDock::_build_page_frame(DockBuildCtx &ctx) {
	ctx.box->add_child(chrome_ui.dock_body);

	chrome_ui.dock_page_column = memnew(VBoxContainer);
	chrome_ui.dock_page_column->set_name(kAgentDockPageColumn);
	chrome_ui.dock_page_column->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chrome_ui.dock_page_column->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chrome_ui.dock_page_column->add_theme_constant_override("separation", 0);
	chrome_ui.dock_body->add_child(chrome_ui.dock_page_column);

	// Non-chat pages get a one-line conversation ticker. The team page used to
	// replace the entire conversation with roster cards; this keeps the last
	// exchange visible without stealing the page from the team.
	workbench_ui.context_bar = memnew(PanelContainer);
	workbench_ui.context_bar->set_name(kWorkbenchContextBar);
	Ref<StyleBoxFlat> context_style = _agent_stylebox_unique(kAgentPanel2, kAgentBorder, 0, 4, 0);
	context_style->set_border_width(SIDE_BOTTOM, 1);
	workbench_ui.context_bar->add_theme_style_override("panel", context_style);
	workbench_ui.context_bar->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_ui.context_bar->set_visible(false);
	chrome_ui.dock_page_column->add_child(workbench_ui.context_bar);
	chrome_ui.dock_page_column->move_child(workbench_ui.context_bar, 0);

	HBoxContainer *context_row = memnew(HBoxContainer);
	context_row->set_name(kWorkbenchContextRow);
	context_row->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	context_row->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	workbench_ui.context_bar->add_child(context_row);

	workbench_ui.context_text = memnew(Label);
	workbench_ui.context_text->set_name(kWorkbenchContextText);
	workbench_ui.context_text->set_text(TTR("Recent chat: no messages in this session yet."));
	workbench_ui.context_text->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_ui.context_text->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	workbench_ui.context_text->set_max_lines_visible(2);
	workbench_ui.context_text->set_clip_text(true);
	workbench_ui.context_text->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	workbench_ui.context_text->set_custom_minimum_size(Size2(0, 26));
	workbench_ui.context_text->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	context_row->add_child(workbench_ui.context_text);

	Button *context_action = memnew(Button);
	context_action->set_name(kWorkbenchContextAction);
	context_action->set_text(TTR("Chat"));
	context_action->set_focus_mode(Control::FOCUS_ALL);
	context_action->set_custom_minimum_size(Size2(34, 0));
	context_action->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	context_action->set_tooltip_text(TTR("Back to Chat to see the full context"));
	context_action->connect("pressed", callable_mp(this, &AgentDock::_close_workbench));
	context_row->add_child(context_action);

	// Chat tab: a compact session sidebar plus the conversation surface. The
	// agent window should read as a workspace, not as a stack of form rows.
	ctx.chat_tab = memnew(VBoxContainer);
	ctx.chat_tab->set_name(kChat);
	ctx.chat_tab->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	ctx.chat_tab->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	ctx.chat_tab->set_theme_type_variation(ui_theme_variants::gap_variation(0));
}

} // namespace agent

#endif // TOOLS_ENABLED
