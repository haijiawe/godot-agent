/**************************************************************************/
/*  agent_dock_construct_workbench.cpp                                    */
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

void AgentDock::_build_workbench_head(DockBuildCtx &ctx) {
	Ref<StyleBoxFlat> workbench_head_style = _agent_stylebox_unique(kAgentPanel, kAgentBorder, 0, 8, 0);
	workbench_head_style->set_border_width(SIDE_BOTTOM, 1);
	ctx.workbench_head->add_theme_style_override("panel", workbench_head_style);
	ctx.workbench_head->set_custom_minimum_size(Size2(0, 50));
	workbench_ui.surface->add_child(ctx.workbench_head);

	HBoxContainer *workbench_head_row = memnew(HBoxContainer);
	workbench_head_row->set_name(kWorkbenchHeadRow);
	workbench_head_row->set_theme_type_variation(ui_theme_variants::gap_variation(6));
	ctx.workbench_head->add_child(workbench_head_row);

	Button *workbench_back = memnew(Button);
	workbench_back->set_name(kWorkbenchBack);
	workbench_back->set_text(TTR("Back to Chat"));
	workbench_back->set_flat(true);
	workbench_back->set_focus_mode(Control::FOCUS_ALL);
	workbench_back->set_custom_minimum_size(Size2(56, 0));
	workbench_back->set_theme_type_variation(ui_theme_variants::font_size_variation(13));
	workbench_back->set_tooltip_text(TTR("Return to the chat and keep the input draft"));
	workbench_back->connect("pressed", callable_mp(this, &AgentDock::_close_workbench));
	workbench_head_row->add_child(workbench_back);

	VBoxContainer *workbench_title_box = memnew(VBoxContainer);
	workbench_title_box->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_title_box->add_theme_constant_override("separation", -2);
	workbench_head_row->add_child(workbench_title_box);

	HBoxContainer *workbench_title_line = memnew(HBoxContainer);
	workbench_title_line->set_name(kWorkbenchTitleLine);
	workbench_title_line->set_theme_type_variation(ui_theme_variants::gap_variation(6));
	workbench_title_box->add_child(workbench_title_line);

	Label *workbench_title = memnew(Label);
	workbench_title->set_name(kWorkbenchTitle);
	workbench_title->set_text(TTR("Workbench"));
	workbench_title->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 17));
	workbench_title_line->add_child(workbench_title);

	workbench_ui.head_badge = memnew(Label);
	workbench_ui.head_badge->set_name(kWorkbenchHeadBadge);
	workbench_ui.head_badge->set_text(TTR("Standby"));
	workbench_ui.head_badge->set_clip_text(true);
	workbench_ui.head_badge->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	workbench_ui.head_badge->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_ui.head_badge->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	workbench_title_line->add_child(workbench_ui.head_badge);

	workbench_ui.subtitle = memnew(Label);
	workbench_ui.subtitle->set_name(kWorkbenchSubtitle);
	workbench_ui.subtitle->set_text(TTR("Overview of the current task, team and review state."));
	workbench_ui.subtitle->set_clip_text(true);
	workbench_ui.subtitle->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	workbench_ui.subtitle->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	workbench_title_box->add_child(workbench_ui.subtitle);

	workbench_ui.auto_resume = memnew(CheckButton);
	workbench_ui.auto_resume->set_name(kWorkbenchAutoResume);
	workbench_ui.auto_resume->set_text(TTR("Auto-resume"));
	workbench_ui.auto_resume->set_focus_mode(Control::FOCUS_ALL);
	workbench_ui.auto_resume->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	workbench_ui.auto_resume->set_tooltip_text(TTR("Automatically resume queued team tasks after a restart"));
	workbench_ui.auto_resume->connect("toggled", callable_mp(this, &AgentDock::_on_workbench_auto_resume_toggled));
	workbench_head_row->add_child(workbench_ui.auto_resume);

	workbench_ui.more = memnew(MenuButton);
	workbench_ui.more->set_name(kWorkbenchMore);
	workbench_ui.more->set_text(String::utf8("⋯"));
	workbench_ui.more->set_flat(true);
	workbench_ui.more->set_focus_mode(Control::FOCUS_ALL);
	workbench_ui.more->set_tooltip_text(TTR("More Workbench Actions"));
	workbench_ui.more->get_popup()->add_item(TTR("View Chat History"), 0);
	workbench_ui.more->get_popup()->add_item(TTR("Refresh Workbench"), 1);
	workbench_ui.more->get_popup()->add_item(TTR("Back to Chat and Add a Goal"), 2);
	workbench_ui.more->get_popup()->connect("id_pressed", callable_mp(this, &AgentDock::_on_workbench_more));
	workbench_head_row->add_child(workbench_ui.more);

	MarginContainer *workbench_scope = memnew(MarginContainer);
	workbench_scope->set_name(kWorkbenchScope);
	workbench_scope->add_theme_constant_override("margin_left", 12);
	workbench_scope->add_theme_constant_override("margin_top", 4);
	workbench_scope->add_theme_constant_override("margin_right", 12);
	workbench_scope->add_theme_constant_override("margin_bottom", 4);
	workbench_ui.surface->add_child(workbench_scope);

	workbench_ui.scope_hint = memnew(Label);
	workbench_ui.scope_hint->set_name(kWorkbenchScopeHint);
	workbench_ui.scope_hint->set_text(TTR("Workbench") + String::utf8(" / ") + TTR("Overview"));
	workbench_ui.scope_hint->set_clip_text(true);
	workbench_ui.scope_hint->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	workbench_ui.scope_hint->set_theme_type_variation(ui_theme_variants::role_font_variation(true, kFontMeta));
	workbench_ui.scope_hint->add_theme_color_override("font_color", kAgentMuted);
	workbench_scope->add_child(workbench_ui.scope_hint);

	ScrollContainer *workbench_scroll = memnew(ScrollContainer);
	workbench_scroll->set_name(kWorkbenchScroll);
	workbench_scroll->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_scroll->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_scroll->set_horizontal_scroll_mode(ScrollContainer::SCROLL_MODE_DISABLED);
	workbench_ui.surface->add_child(workbench_scroll);

	ctx.workbench_margin = memnew(MarginContainer);
	ctx.workbench_margin->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	ctx.workbench_margin->add_theme_constant_override("margin_left", 12);
	ctx.workbench_margin->add_theme_constant_override("margin_top", 12);
	ctx.workbench_margin->add_theme_constant_override("margin_right", 12);
	ctx.workbench_margin->add_theme_constant_override("margin_bottom", 12);
	workbench_scroll->add_child(ctx.workbench_margin);
}

void AgentDock::_build_workbench_content(DockBuildCtx &ctx) {
	ctx.workbench_content = memnew(VBoxContainer);
	ctx.workbench_content->set_name(kWorkbenchContent);
	ctx.workbench_content->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	ctx.workbench_content->set_theme_type_variation(ui_theme_variants::gap_variation(12));
	ctx.workbench_margin->add_child(ctx.workbench_content);

	// Team roster/log and Turn Journal sections now live inside the visible drawer content.
	ctx.workbench_content->add_child(ctx.agents_tab);
	ctx.workbench_content->add_child(ctx.activity_card);
	ctx.workbench_content->add_child(ctx.problems_card);
	ctx.workbench_content->add_child(ctx.resources_card);
	ctx.workbench_content->add_child(ctx.approvals_card);
	ctx.workbench_content->add_child(ctx.review_card);

	auto add_workbench_status = [](const String &p_name, bool p_expand, Control *p_parent) -> Label * {
		Label *status = memnew(Label);
		status->set_name(p_name + "Status");
		status->set_clip_text(true);
		status->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		if (p_expand) {
			status->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		} else {
			status->set_custom_minimum_size(Size2(96, 0));
			status->set_h_size_flags(Control::SIZE_SHRINK_END);
		}
		status->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
		p_parent->add_child(status);
		return status;
	};
	auto add_workbench_action = [](const String &p_name, Control *p_parent, const String &p_action_text) -> Button * {
		Button *action = memnew(Button);
		action->set_name(p_name + "Action");
		action->set_text(p_action_text);
		action->set_flat(true);
		action->set_focus_mode(Control::FOCUS_ALL);
		action->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
		p_parent->add_child(action);
		return action;
	};

	auto make_workbench_card = [this, &ctx, &add_workbench_status, &add_workbench_action](const String &p_name, const String &p_title, Label **r_title, Label **r_status, RichTextLabel **r_log, int p_min_height, Button **r_action, const String &p_action_text) -> void {
		PanelContainer *card = memnew(PanelContainer);
		card->set_name(p_name);
		card->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		card->add_theme_style_override("panel", _agent_stylebox(kAgentPanel2, kAgentBorder, 8, 12, 1));
		ctx.workbench_content->add_child(card);

		VBoxContainer *card_box = memnew(VBoxContainer);
		card_box->add_theme_constant_override("separation", 6);
		card->add_child(card_box);

		HBoxContainer *card_head = memnew(HBoxContainer);
		card_head->add_theme_constant_override("separation", 6);
		card_box->add_child(card_head);

		Label *title = memnew(Label);
		title->set_name(p_name + "Title");
		title->set_text(p_title);
		title->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		title->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 15));
		card_head->add_child(title);
		if (r_title != nullptr) {
			*r_title = title;
		}

		*r_status = add_workbench_status(p_name, false, card_head);
		if (r_action != nullptr && !p_action_text.is_empty()) {
			*r_action = add_workbench_action(p_name, card_head, p_action_text);
		}

		RichTextLabel *log = memnew(RichTextLabel);
		log->set_name(p_name + "Log");
		log->set_selection_enabled(true);
		log->set_fit_content(true);
		log->set_custom_minimum_size(Size2(0, p_min_height));
		log->add_theme_font_size_override("normal_font_size", 13);
		log->add_theme_color_override("default_color", kAgentText);
		card_box->add_child(log);
		*r_log = log;
	};

	// Section groups are quiet cards: one summary card, then team / queue /
	// activity as a single vertical work line. The hidden RichTextLabel stays as
	// the text mirror used by older acceptance probes.
	auto make_workbench_section = [this, &ctx, &add_workbench_status, &add_workbench_action](const String &p_name, const String &p_title, Label **r_status, RichTextLabel **r_log, VBoxContainer **r_rows, Button **r_action, const String &p_action_text) -> void {
		PanelContainer *section_panel = memnew(PanelContainer);
		section_panel->set_name(p_name + "SectionPanel");
		section_panel->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		section_panel->add_theme_style_override("panel", _agent_stylebox(kAgentPanel, kAgentBorder, 8, 12, 1));
		ctx.workbench_content->add_child(section_panel);

		VBoxContainer *section = memnew(VBoxContainer);
		section->set_name(p_name + "Section");
		section->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		section->set_theme_type_variation(ui_theme_variants::gap_variation(8));
		section_panel->add_child(section);

		HBoxContainer *head = memnew(HBoxContainer);
		head->set_name(p_name + "Head");
		head->set_theme_type_variation(ui_theme_variants::gap_variation(8));
		section->add_child(head);

		Label *title = memnew(Label);
		title->set_text(p_title);
		title->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 15));
		head->add_child(title);

		*r_status = add_workbench_status(p_name, true, head);
		if (r_action != nullptr && !p_action_text.is_empty()) {
			*r_action = add_workbench_action(p_name, head, p_action_text);
		}

		RichTextLabel *log = memnew(RichTextLabel);
		log->set_name(p_name + "Log");
		log->set_selection_enabled(true);
		log->set_fit_content(true);
		log->set_custom_minimum_size(Size2(0, 0));
		log->add_theme_font_size_override("normal_font_size", 12);
		log->add_theme_color_override("default_color", kAgentMuted);
		log->set_visible(false);
		section->add_child(log);
		*r_log = log;

		VBoxContainer *rows = memnew(VBoxContainer);
		String rows_name = p_name;
		if (rows_name.ends_with("Card")) {
			rows_name = rows_name.substr(0, rows_name.length() - 4);
		}
		rows->set_name(rows_name + "Rows");
		rows->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		rows->set_theme_type_variation(ui_theme_variants::gap_variation(4));
		section->add_child(rows);
		*r_rows = rows;
	};

	make_workbench_card("WorkbenchTaskCard", TTR("Current task"), &workbench_ui.task_title, &workbench_ui.task_status, &workbench_ui.task_log, 36, nullptr, String());
	workbench_ui.task_progress = memnew(ProgressBar);
	workbench_ui.task_progress->set_name(kWorkbenchTaskProgress);
	workbench_ui.task_progress->set_show_percentage(false);
	workbench_ui.task_progress->set_custom_minimum_size(Size2(0, 4));
	workbench_ui.task_progress->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_ui.task_progress->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	workbench_ui.task_progress->add_theme_style_override("background", _agent_stylebox(kAgentBg, kAgentBorder, 2, 0, 0));
	workbench_ui.task_progress->add_theme_style_override("fill", _agent_stylebox(kAgentAccent, kAgentAccent, 2, 0, 0));
	workbench_ui.task_progress->set_visible(false);
	workbench_ui.task_log->get_parent()->add_child(workbench_ui.task_progress);
	workbench_ui.task_log->get_parent()->move_child(workbench_ui.task_progress, 1);
	workbench_ui.task_steps = memnew(Button);
	workbench_ui.task_steps->set_name(kWorkbenchTaskSteps);
	workbench_ui.task_steps->set_text(TTR("Steps"));
	workbench_ui.task_steps->set_flat(true);
	workbench_ui.task_steps->set_focus_mode(Control::FOCUS_ALL);
	workbench_ui.task_steps->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	workbench_ui.task_steps->set_tooltip_text(TTR("Expand or collapse all steps"));
	workbench_ui.task_steps->connect("pressed", callable_mp(this, &AgentDock::_toggle_workbench_task_steps));
	HBoxContainer *task_head = Object::cast_to<HBoxContainer>(workbench_ui.task_log->get_parent()->get_child(0));
	if (task_head != nullptr) {
		task_head->add_child(workbench_ui.task_steps);
	}
	make_workbench_section("WorkbenchTeamCard", TTR("Current Team"), &workbench_ui.team_status, &workbench_ui.team_log, &workbench_ui.team_rows, nullptr, String());
	workbench_ui.team_rows->add_theme_constant_override("separation", kSpaceSm);
	make_workbench_section("WorkbenchQueueCard", TTR("Task Queue"), &workbench_ui.queue_status, &workbench_ui.queue_log, &workbench_ui.queue_rows, &workbench_ui.queue_all, "View all");
	make_workbench_section("WorkbenchActivityCard", TTR("Recent Activity"), &workbench_ui.activity_status, &workbench_ui.activity_log, &workbench_ui.activity_rows, &workbench_ui.activity_all, "View all");
	if (workbench_ui.activity_status != nullptr) {
		workbench_ui.activity_status->set_visible(false);
	}
	if (workbench_ui.queue_all != nullptr) {
		workbench_ui.queue_all->connect("pressed", callable_mp(this, &AgentDock::_toggle_workbench_queue));
	}
	if (workbench_ui.activity_all != nullptr) {
		workbench_ui.activity_all->connect("pressed", callable_mp(this, &AgentDock::_toggle_workbench_activity));
	}
}

void AgentDock::_build_workbench_next_card(DockBuildCtx &ctx) {
	ctx.workbench_next = memnew(PanelContainer);
	ctx.workbench_next->set_name(kWorkbenchNextCard);
	ctx.workbench_next->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	ctx.workbench_next->add_theme_style_override("panel", _agent_stylebox(_agent_tinted_surface(kAgentAccent, 0.12f), _agent_tinted_border(kAgentAccent, 0.32f), 8, 12, 1));
	ctx.workbench_content->add_child(ctx.workbench_next);

	HBoxContainer *workbench_next_box = memnew(HBoxContainer);
	workbench_next_box->set_theme_type_variation(ui_theme_variants::gap_variation(8));
	ctx.workbench_next->add_child(workbench_next_box);

	Label *workbench_next_title = memnew(Label);
	workbench_next_title->set_name(kWorkbenchNextTitle);
	workbench_next_title->set_text(TTR("Next Step"));
	workbench_next_title->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	workbench_next_title->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 14));
	workbench_next_box->add_child(workbench_next_title);

	workbench_ui.next_log = memnew(RichTextLabel);
	workbench_ui.next_log->set_name(kWorkbenchNextLog);
	workbench_ui.next_log->set_selection_enabled(true);
	workbench_ui.next_log->set_fit_content(true);
	workbench_ui.next_log->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_ui.next_log->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	workbench_ui.next_log->set_custom_minimum_size(Size2(0, 28));
	workbench_ui.next_log->add_theme_font_size_override("normal_font_size", 13);
	workbench_ui.next_log->add_theme_color_override("default_color", kAgentText);
	workbench_next_box->add_child(workbench_ui.next_log);

	workbench_ui.next_action = memnew(Button);
	workbench_ui.next_action->set_name(kWorkbenchNextAction);
	workbench_ui.next_action->set_text(TTR("Run"));
	workbench_ui.next_action->set_focus_mode(Control::FOCUS_ALL);
	workbench_ui.next_action->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	workbench_ui.next_action->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	workbench_ui.next_action->set_tooltip_text(TTR("Send this suggestion now and start executing"));
	workbench_ui.next_action->connect("pressed", callable_mp(this, &AgentDock::_use_workbench_next_step));
	workbench_next_box->add_child(workbench_ui.next_action);

	// Workbench overview hub + drill-down pages. Existing cards keep their node
	// names and render functions; the hub only controls which page is shown.
}

void AgentDock::_build_workbench_pages(DockBuildCtx &ctx) {
	VBoxContainer *workbench_home = memnew(VBoxContainer);
	workbench_home->set_name(kWorkbenchHome);
	workbench_home->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_home->set_theme_type_variation(ui_theme_variants::gap_variation(10));
	ctx.workbench_content->add_child(workbench_home);
	ctx.workbench_content->move_child(workbench_home, 0);

	PanelContainer *hub_summary_card = memnew(PanelContainer);
	hub_summary_card->set_name("WorkbenchHubSummaryCard");
	hub_summary_card->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	hub_summary_card->add_theme_style_override("panel", _agent_stylebox(kAgentPanel2, kAgentBorder, kRadiusMd, 12, 1));
	workbench_home->add_child(hub_summary_card);

	VBoxContainer *hub_summary_box = memnew(VBoxContainer);
	hub_summary_box->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	hub_summary_box->add_theme_constant_override("separation", 2);
	hub_summary_card->add_child(hub_summary_box);

	Label *hub_caption = memnew(Label);
	hub_caption->set_text(TTR("Session overview"));
	hub_caption->set_theme_type_variation(ui_theme_variants::role_font_variation(true, kFontMeta));
	hub_caption->add_theme_color_override("font_color", kAgentMuted);
	hub_summary_box->add_child(hub_caption);

	workbench_ui.hub_summary = memnew(Label);
	workbench_ui.hub_summary->set_name(kWorkbenchHubSummary);
	workbench_ui.hub_summary->set_text(TTR("Standby"));
	workbench_ui.hub_summary->set_clip_text(true);
	workbench_ui.hub_summary->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	workbench_ui.hub_summary->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 13));
	hub_summary_box->add_child(workbench_ui.hub_summary);

	ctx.workbench_next->reparent(workbench_home, false);
	workbench_home->move_child(ctx.workbench_next, 1);

	auto make_workbench_page = [this, &ctx](const String &p_name, const String &p_title, const String &p_subtitle) -> VBoxContainer * {
		VBoxContainer *page = memnew(VBoxContainer);
		page->set_name(p_name);
		page->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		page->set_theme_type_variation(ui_theme_variants::gap_variation(10));
		page->set_visible(false);
		ctx.workbench_content->add_child(page);

		PanelHeaderParts parts;
		PanelContainer *header = _make_panel_header(p_title, p_subtitle, p_name + "Title", p_name + "Back", &parts);
		page->add_child(header);
		if (parts.back != nullptr) {
			parts.back->connect("pressed", callable_mp(this, &AgentDock::_show_workbench_page).bind(0));
		}
		return page;
	};
	auto add_page_child = [](Node *p_node, VBoxContainer *p_page) {
		if (p_node == nullptr || p_page == nullptr) {
			return;
		}
		if (p_node->get_parent() != p_page) {
			p_node->reparent(p_page, false);
		}
		Control *control = Object::cast_to<Control>(p_node);
		if (control != nullptr && control->get_parent() == p_page) {
			control->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		}
		// Drop the old in-card page banner; the page header above replaces it.
		Node *banner = p_node->find_child("PageHeader_*", true, false);
		if (banner != nullptr) {
			CanvasItem *item = Object::cast_to<CanvasItem>(banner);
			if (item != nullptr) {
				item->set_visible(false);
			}
		}
	};

	VBoxContainer *page_tasks = make_workbench_page("WorkbenchPageTasks", TTR("Tasks"), String());
	add_page_child(ctx.workbench_content->find_child("WorkbenchTaskCard", false, false), page_tasks);
	add_page_child(ctx.workbench_content->find_child("WorkbenchQueueCardSectionPanel", false, false), page_tasks);

	VBoxContainer *page_team = make_workbench_page("WorkbenchPageTeam", TTR("Team"), String());
	add_page_child(ctx.workbench_content->find_child("WorkbenchTeamCardSectionPanel", false, false), page_team);
	add_page_child(ctx.agents_tab, page_team);

	VBoxContainer *page_activity = make_workbench_page("WorkbenchPageActivity", TTR("Recent Activity"), String());
	add_page_child(ctx.activity_card, page_activity);
	add_page_child(ctx.workbench_content->find_child("WorkbenchActivityCardSectionPanel", false, false), page_activity);

	VBoxContainer *page_problems = make_workbench_page("WorkbenchPageProblems", TTR("Project Check"), String());
	add_page_child(ctx.problems_card, page_problems);

	VBoxContainer *page_resources = make_workbench_page("WorkbenchPageResources", TTR("Chat Resources"), String());
	add_page_child(ctx.resources_card, page_resources);

	VBoxContainer *page_approvals = make_workbench_page("WorkbenchPageApprovals", TTR("Approval Inbox"), String());
	add_page_child(ctx.approvals_card, page_approvals);

	VBoxContainer *page_review = make_workbench_page("WorkbenchPageReview", TTR("Review Changes"), String());
	add_page_child(ctx.review_card, page_review);

	auto make_hub_entry = [this, workbench_home](const String &p_name, const String &p_label, int p_page, Label **r_meta) -> Button * {
		Button *entry = memnew(Button);
		entry->set_name(p_name);
		entry->set_text(String());
		entry->set_tooltip_text(p_label);
		entry->set_focus_mode(Control::FOCUS_ALL);
		entry->set_custom_minimum_size(Size2(0, kListRowMinHeight));
		entry->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		entry->add_theme_style_override("normal", _agent_stylebox(kAgentPanel2, kAgentBorder, kRadiusSm, 0, 1));
		entry->add_theme_style_override("hover", _agent_stylebox(kPanelRaised, kAgentBorder, kRadiusSm, 0, 1));
		entry->add_theme_style_override("pressed", _agent_stylebox(_agent_tinted_surface(kAgentAccent, 0.12f), kAgentAccent, kRadiusSm, 0, 1));
		entry->add_theme_style_override("focus", _agent_stylebox(kTransparent, kAgentAccent, kRadiusSm, 0, 2));
		entry->connect("pressed", callable_mp(this, &AgentDock::_show_workbench_page).bind(p_page));
		workbench_home->add_child(entry);

		MarginContainer *pad = memnew(MarginContainer);
		pad->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
		pad->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		pad->add_theme_constant_override("margin_left", kSpaceMd);
		pad->add_theme_constant_override("margin_right", kSpaceMd);
		entry->add_child(pad);

		HBoxContainer *line = memnew(HBoxContainer);
		line->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		line->add_theme_constant_override("separation", kSpaceSm);
		pad->add_child(line);

		Label *title = memnew(Label);
		title->set_text(p_label);
		title->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		title->set_clip_text(true);
		title->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		title->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
		title->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		title->set_theme_type_variation(ui_theme_variants::role_font_variation(false, kFontBody));
		line->add_child(title);

		Label *meta = memnew(Label);
		meta->set_name(p_name + "Meta");
		meta->set_text(TTR("None"));
		meta->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_RIGHT);
		meta->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
		meta->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		meta->set_theme_type_variation(ui_theme_variants::role_font_variation(true, kFontMeta));
		meta->add_theme_color_override("font_color", kAgentMuted);
		line->add_child(meta);
		if (r_meta != nullptr) {
			*r_meta = meta;
		}

		Label *chevron = memnew(Label);
		chevron->set_text(String::utf8("›"));
		chevron->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
		chevron->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		chevron->set_theme_type_variation(ui_theme_variants::role_font_variation(true, kFontBody));
		chevron->add_theme_color_override("font_color", kAgentMuted);
		line->add_child(chevron);
		return entry;
	};
	make_hub_entry("WorkbenchHubTasks", TTR("Current task"), 1, &workbench_ui.hub_tasks_meta);
	make_hub_entry("WorkbenchHubTeam", TTR("Current Team"), 2, &workbench_ui.hub_team_meta);
	make_hub_entry("WorkbenchHubActivity", TTR("Recent Activity"), 3, &workbench_ui.hub_activity_meta);
	make_hub_entry("WorkbenchHubProblems", TTR("Project Check"), 4, &workbench_ui.hub_problems_meta);
	make_hub_entry("WorkbenchHubResources", TTR("Chat Resources"), 5, &workbench_ui.hub_resources_meta);
	make_hub_entry("WorkbenchHubApprovals", TTR("Approval Inbox"), 6, &workbench_ui.hub_approvals_meta);
	make_hub_entry("WorkbenchHubReview", TTR("Review Changes"), 7, &workbench_ui.hub_review_meta);

	ctx.workbench_empty_log_style = Ref<StyleBoxEmpty>();
	ctx.workbench_empty_log_style.instantiate();
	workbench_ui.task_log->set_focus_mode(Control::FOCUS_NONE);
	workbench_ui.team_log->set_focus_mode(Control::FOCUS_NONE);
}

void AgentDock::_build_workbench_footer(DockBuildCtx &ctx) {
	workbench_ui.queue_log->set_focus_mode(Control::FOCUS_NONE);
	workbench_ui.activity_log->set_focus_mode(Control::FOCUS_NONE);
	workbench_ui.next_log->set_focus_mode(Control::FOCUS_NONE);
	workbench_ui.task_log->add_theme_style_override("normal", ctx.workbench_empty_log_style);
	workbench_ui.team_log->add_theme_style_override("normal", ctx.workbench_empty_log_style);
	workbench_ui.queue_log->add_theme_style_override("normal", ctx.workbench_empty_log_style);
	workbench_ui.activity_log->add_theme_style_override("normal", ctx.workbench_empty_log_style);
	workbench_ui.next_log->add_theme_style_override("normal", ctx.workbench_empty_log_style);

	PanelContainer *workbench_footer = memnew(PanelContainer);
	workbench_footer->set_name(kWorkbenchFooter);
	Ref<StyleBoxFlat> footer_style = _agent_stylebox_unique(kAgentBg, kAgentBorder, 0, 5, 0);
	footer_style->set_border_width(SIDE_TOP, 1);
	workbench_footer->add_theme_style_override("panel", footer_style);
	workbench_footer->set_custom_minimum_size(Size2(0, 40));
	workbench_ui.surface->add_child(workbench_footer);

	HBoxContainer *workbench_footer_row = memnew(HBoxContainer);
	workbench_footer_row->set_theme_type_variation(ui_theme_variants::gap_variation(6));
	workbench_footer->add_child(workbench_footer_row);

	workbench_ui.footer_hint = memnew(Label);
	workbench_ui.footer_hint->set_name(kWorkbenchFooterHint);
	workbench_ui.footer_hint->set_text(TTR("Team state comes from the current chat; return to chat to add more goals."));
	workbench_ui.footer_hint->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_ui.footer_hint->set_clip_text(true);
	workbench_ui.footer_hint->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	workbench_ui.footer_hint->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	workbench_footer_row->add_child(workbench_ui.footer_hint);

	Button *workbench_chat = memnew(Button);
	workbench_chat->set_name(kWorkbenchOpenChat);
	workbench_chat->set_text(TTR("Back to Chat and Add a Goal"));
	workbench_chat->set_focus_mode(Control::FOCUS_ALL);
	workbench_chat->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	workbench_chat->connect("pressed", callable_mp(this, &AgentDock::_close_workbench));
	workbench_footer_row->add_child(workbench_chat);

	workbench_ui.queue_menu = memnew(PopupMenu);
	workbench_ui.queue_menu->set_name(kWorkbenchQueueMenu);
	workbench_ui.queue_menu->add_item(TTR("View Details"), 0);
	workbench_ui.queue_menu->add_item(TTR("Move Up"), 1);
	workbench_ui.queue_menu->add_item(TTR("Move Down"), 2);
	workbench_ui.queue_menu->add_separator();
	workbench_ui.queue_menu->add_item(TTR("Cancel Task"), 3);
	workbench_ui.queue_menu->connect("id_pressed", callable_mp(this, &AgentDock::_on_workbench_queue_menu));
	workbench_ui.surface->add_child(workbench_ui.queue_menu);

	workbench_ui.row_details = memnew(AcceptDialog);
	workbench_ui.row_details->set_name(kWorkbenchRowDetails);
	workbench_ui.row_details->set_title(TTR("Workbench details"));
	workbench_ui.row_details->set_min_size(Size2i(460, 300));
	workbench_ui.row_details->add_cancel_button("Close");
	workbench_ui.surface->add_child(workbench_ui.row_details);

	workbench_ui.row_details_text = memnew(RichTextLabel);
	workbench_ui.row_details_text->set_name(kWorkbenchRowDetailsText);
	workbench_ui.row_details_text->set_selection_enabled(true);
	workbench_ui.row_details_text->set_custom_minimum_size(Size2(420, 240));
	workbench_ui.row_details_text->add_theme_font_size_override("normal_font_size", 14);
	workbench_ui.row_details_text->add_theme_color_override("default_color", kAgentText);
	workbench_ui.row_details->add_child(workbench_ui.row_details_text);

	// Settings dialog.
	chrome_ui.settings_dialog = memnew(AcceptDialog);
	chrome_ui.settings_dialog->set_name(kLLMSettings);
	chrome_ui.settings_dialog->set_title(TTR("Models"));
	chrome_ui.settings_dialog->get_ok_button()->set_text(TTR("Save"));
	chrome_ui.settings_dialog->add_cancel_button(TTR("Cancel"));
	chrome_ui.settings_dialog->connect("confirmed", callable_mp(this, &AgentDock::_save_settings));
	add_child(chrome_ui.settings_dialog);
}

} // namespace agent

#endif // TOOLS_ENABLED
