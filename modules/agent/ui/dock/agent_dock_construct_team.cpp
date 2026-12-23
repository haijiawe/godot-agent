/**************************************************************************/
/*  agent_dock_construct_team.cpp                                         */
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

void AgentDock::_build_team_tab(DockBuildCtx &ctx) {
	ctx.agents_tab = memnew(VBoxContainer);
	ctx.agents_tab->set_name(kAgents);
	ctx.agents_tab->set_theme_type_variation(ui_theme_variants::gap_variation(6));
	ctx.agents_tab->set_h_size_flags(Control::SIZE_EXPAND_FILL);

	// The team hero is the first thing the eye lands on: what team this is,
	// what the lead is doing, and how many members are busy. The cards below
	// are the roster, not the whole page.
	PanelContainer *team_hero = memnew(PanelContainer);
	team_hero->set_name(kPageHeader_Team);
	Ref<StyleBoxFlat> team_hero_style = _agent_stylebox_unique(kAgentPanel, kAgentAccent, 8, 12, 0);
	team_hero_style->set_border_width(SIDE_LEFT, 3);
	team_hero->add_theme_style_override("panel", team_hero_style);
	ctx.agents_tab->add_child(team_hero);

	VBoxContainer *team_hero_box = memnew(VBoxContainer);
	team_hero_box->set_name(kPageHeaderBody);
	team_hero_box->set_theme_type_variation(ui_theme_variants::gap_variation(2));
	team_hero->add_child(team_hero_box);

	Label *team_title = memnew(Label);
	team_title->set_name(kPageTitle_Team);
	team_title->set_text(TTR("Team Workbench"));
	team_title->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 17));
	team_hero_box->add_child(team_title);

	Label *team_subtitle = memnew(Label);
	team_subtitle->set_name(kPageSubtitle_Team);
	team_subtitle->set_text(TTR("Lead orchestrates | members have separate contexts | every write is approved"));
	team_subtitle->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	team_subtitle->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
	team_hero_box->add_child(team_subtitle);

	agents_ui.status = memnew(Label);
	agents_ui.status->set_name(kAgentsStatus);
	agents_ui.status->set_text(TTR("Team is not ready yet."));
	agents_ui.status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	agents_ui.status->set_theme_type_variation(ui_theme_variants::font_size_variation(13));
	agents_ui.status->add_theme_color_override("font_color", Color(0.82f, 0.90f, 1.0f));
	team_hero_box->add_child(agents_ui.status);

	agents_ui.roster = memnew(Label);
	agents_ui.roster->set_name(kAgentsRoster);
	agents_ui.roster->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	agents_ui.roster->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
	team_hero_box->add_child(agents_ui.roster);

	HFlowContainer *agents_actions = memnew(HFlowContainer);
	agents_actions->set_name(kAgentsActions);
	agents_actions->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	agents_actions->add_theme_constant_override("h_separation", 6);
	agents_actions->add_theme_constant_override("v_separation", 6);
	ctx.agents_tab->add_child(agents_actions);

	agents_ui.auto_resume = memnew(CheckBox);
	agents_ui.auto_resume->set_name(kAgentsAutoResume);
	agents_ui.auto_resume->set_text(TTR("Auto-resume"));
	agents_ui.auto_resume->set_focus_mode(Control::FOCUS_ALL);
	agents_ui.auto_resume->set_custom_minimum_size(Size2(0, kControlMd));
	agents_ui.auto_resume->set_tooltip_text(TTR("When enabled, idle members automatically pick up queued tasks; after an editor restart, interrupted tasks are requeued. Turning it off only stops automatic pickup; existing queues are kept."));
	agents_ui.auto_resume->connect("toggled", callable_mp(this, &AgentDock::_set_team_auto_resume));
	agents_actions->add_child(agents_ui.auto_resume);

	agents_ui.roster_toggle = memnew(Button);
	agents_ui.roster_toggle->set_name(kAgentsRosterToggle);
	agents_ui.roster_toggle->set_text(TTR("Role catalog"));
	agents_ui.roster_toggle->set_toggle_mode(true);
	agents_ui.roster_toggle->set_focus_mode(Control::FOCUS_ALL);
	agents_ui.roster_toggle->set_custom_minimum_size(Size2(0, kControlMd));
	agents_ui.roster_toggle->set_tooltip_text(TTR("By default only running or recently finished members are shown; expand to see all roles"));
	agents_ui.roster_toggle->connect("toggled", callable_mp(this, &AgentDock::_toggle_agents_roster));
	agents_actions->add_child(agents_ui.roster_toggle);

	agents_ui.report = memnew(Button);
	agents_ui.report->set_name(kAgentsReport);
	agents_ui.report->set_text(TTR("Summary report"));
	agents_ui.report->set_focus_mode(Control::FOCUS_ALL);
	agents_ui.report->set_custom_minimum_size(Size2(0, kControlMd));
	agents_ui.report->set_tooltip_text(TTR("Summarize team conclusions, evidence, and errors; read-only, no files changed"));
	agents_ui.report->set_disabled(true);
	agents_ui.report->connect("pressed", callable_mp(this, &AgentDock::_show_team_report));
	agents_actions->add_child(agents_ui.report);

	agents_ui.cancel = memnew(Button);
	agents_ui.cancel->set_name(kAgentsCancel);
	agents_ui.cancel->set_text(TTR("Cancel Selected"));
	agents_ui.cancel->set_focus_mode(Control::FOCUS_ALL);
	agents_ui.cancel->set_custom_minimum_size(Size2(0, kControlMd));
	agents_ui.cancel->set_tooltip_text(TTR("Cancel the selected running team member; the lead and finished members are unaffected"));
	agents_ui.cancel->set_disabled(true);
	agents_ui.cancel->connect("pressed", callable_mp(this, &AgentDock::_cancel_selected_subagent));
	agents_actions->add_child(agents_ui.cancel);

	// Human takeover for child writes. The team lead can still approve through
	// agent.team; this strip is the visible escape hatch for the person at the
	// keyboard when the lead is blocked waiting for a decision.
}

void AgentDock::_build_team_roster_panel(DockBuildCtx &ctx) {
	team_ui.approval_bar = memnew(VBoxContainer);
	team_ui.approval_bar->set_name(kTeamApprovalBar);
	team_ui.approval_bar->add_theme_constant_override("separation", 3);
	team_ui.approval_bar->set_visible(false);
	ctx.agents_tab->add_child(team_ui.approval_bar);

	team_ui.approval_status = memnew(Label);
	team_ui.approval_status->set_name(kTeamApprovalStatus);
	team_ui.approval_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	team_ui.approval_status->set_theme_type_variation(ui_theme_variants::font_size_variation(13));
	team_ui.approval_status->add_theme_color_override("font_color", kWarnAmber);
	team_ui.approval_bar->add_child(team_ui.approval_status);

	HBoxContainer *team_approval_actions = memnew(HBoxContainer);
	team_approval_actions->set_name(kTeamApprovalActions);
	team_approval_actions->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	team_ui.approval_bar->add_child(team_approval_actions);

	team_ui.approval_allow = memnew(Button);
	team_ui.approval_allow->set_name(kTeamWriteApprove);
	team_ui.approval_allow->set_text(TTR("Approve Write"));
	team_ui.approval_allow->set_focus_mode(Control::FOCUS_ALL);
	team_ui.approval_allow->set_custom_minimum_size(Size2(0, kControlMd));
	team_ui.approval_allow->set_tooltip_text(TTR("Approve this member's pending write as the current user; affects one call only"));
	team_ui.approval_allow->connect("pressed", callable_mp(this, &AgentDock::_decide_team_write).bind(true));
	team_approval_actions->add_child(team_ui.approval_allow);

	team_ui.approval_deny = memnew(Button);
	team_ui.approval_deny->set_name(kTeamWriteReject);
	team_ui.approval_deny->set_text(TTR("Reject Write"));
	team_ui.approval_deny->set_focus_mode(Control::FOCUS_ALL);
	team_ui.approval_deny->set_custom_minimum_size(Size2(0, kControlMd));
	team_ui.approval_deny->set_tooltip_text(TTR("Reject this member's pending write as the current user; the member continues but nothing is written"));
	team_ui.approval_deny->connect("pressed", callable_mp(this, &AgentDock::_decide_team_write).bind(false));
	team_approval_actions->add_child(team_ui.approval_deny);

	ScrollContainer *team_scroll = memnew(ScrollContainer);
	team_scroll->set_name(kTeamScroll);
	team_scroll->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	team_scroll->set_custom_minimum_size(Size2(0, 360));
	team_scroll->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	team_scroll->set_horizontal_scroll_mode(ScrollContainer::SCROLL_MODE_DISABLED);
	ctx.agents_tab->add_child(team_scroll);

	VBoxContainer *team_content = memnew(VBoxContainer);
	team_content->set_name(kTeamContent);
	team_content->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	team_content->set_theme_type_variation(ui_theme_variants::gap_variation(10));
	MarginContainer *team_margin = memnew(MarginContainer);
	team_margin->set_name(kTeamMargin);
	team_margin->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	team_margin->add_theme_constant_override("margin_left", 12);
	team_margin->add_theme_constant_override("margin_top", 12);
	team_margin->add_theme_constant_override("margin_right", 12);
	team_margin->add_theme_constant_override("margin_bottom", 12);
	team_margin->add_child(team_content);
	team_scroll->add_child(team_margin);

	agents_ui.active = memnew(VBoxContainer);
	agents_ui.active->set_name(kAgentsActive);
	agents_ui.active->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	agents_ui.active->add_theme_constant_override("separation", 2);
	team_content->add_child(agents_ui.active);

	agents_ui.roster_cards = memnew(GridContainer);
	agents_ui.roster_cards->set_name(kAgentsRosterCards);
	agents_ui.roster_cards->set_columns(2);
	agents_ui.roster_cards->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	agents_ui.roster_cards->add_theme_constant_override("h_separation", 8);
	agents_ui.roster_cards->add_theme_constant_override("v_separation", 8);
	agents_ui.roster_cards->set_visible(false);
	agents_ui.roster_cards->connect("resized", callable_mp(this, &AgentDock::_update_team_columns));
	team_content->add_child(agents_ui.roster_cards);

	agents_ui.list = memnew(ItemList);
	agents_ui.list->set_name(kAgentsList);
	agents_ui.list->set_allow_reselect(true);
	agents_ui.list->set_custom_minimum_size(Size2(0, kListRowMinHeight));
	agents_ui.list->add_theme_style_override("panel", _agent_stylebox(kAgentPanel, kAgentBorder, kRadiusSm, 6, 1));
	agents_ui.list->add_theme_style_override("selected",
			_agent_stylebox(_agent_tinted_surface(kAgentAccent, 0.14f),
					_agent_tinted_border(kAgentAccent, 0.35f), kRadiusSm, 6, 1));
	agents_ui.list->add_theme_style_override("selected_focus",
			_agent_stylebox(_agent_tinted_surface(kAgentAccent, 0.14f),
					_agent_tinted_border(kAgentAccent, 0.35f), kRadiusSm, 6, 1));
	agents_ui.list->add_theme_style_override("hovered", _agent_stylebox(kAgentPanel2, kAgentBorder, kRadiusSm, 6, 1));
	agents_ui.list->add_theme_color_override("font_color", kAgentText);
	agents_ui.list->add_theme_color_override("font_selected_color", kAgentText);
	agents_ui.list->add_theme_font_size_override("font_size", kFontMeta);
	agents_ui.list->connect("item_selected", callable_mp(this, &AgentDock::_on_subagent_selected));
	team_content->add_child(agents_ui.list);

	agents_ui.log_section = memnew(VBoxContainer);
	agents_ui.log_section->set_name(kAgentsLogSection);
	agents_ui.log_section->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	agents_ui.log_section->add_theme_constant_override("separation", kSpaceXs);
	team_content->add_child(agents_ui.log_section);

	HBoxContainer *agents_log_header = memnew(HBoxContainer);
	agents_log_header->add_theme_constant_override("separation", kSpaceXs);
	agents_ui.log_section->add_child(agents_log_header);

	Label *agents_log_title = memnew(Label);
	agents_log_title->set_text(TTR("Team log"));
	agents_log_title->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	agents_log_title->set_theme_type_variation(ui_theme_variants::role_font_variation(true, kFontMeta));
	agents_log_header->add_child(agents_log_title);

	agents_ui.log_toggle = memnew(Button);
	agents_ui.log_toggle->set_name(kAgentsLogToggle);
	agents_ui.log_toggle->set_text(TTR("Expand log"));
	agents_ui.log_toggle->set_flat(true);
	agents_ui.log_toggle->set_focus_mode(Control::FOCUS_ALL);
	agents_ui.log_toggle->set_custom_minimum_size(Size2(0, kControlMd));
	agents_ui.log_toggle->set_tooltip_text(TTR("Show or hide the selected member's task, steps, and recent output"));
	agents_ui.log_toggle->set_theme_type_variation(ui_theme_variants::font_size_variation(kFontMeta));
	agents_ui.log_toggle->connect("pressed", callable_mp(this, &AgentDock::_toggle_agents_log));
	agents_log_header->add_child(agents_ui.log_toggle);

	agents_ui.view = memnew(RichTextLabel);
	agents_ui.view->set_name(kAgentsLog);
	agents_ui.view->set_selection_enabled(true);
	agents_ui.view->set_scroll_follow(false);
	agents_ui.view->set_custom_minimum_size(Size2(0, 160));
	Ref<StyleBoxEmpty> agents_log_style;
	agents_log_style.instantiate();
	agents_ui.view->add_theme_style_override("normal", agents_log_style);
	agents_ui.view->add_theme_color_override("default_color", kAgentText);
	agents_ui.view->set_visible(false);
	agents_ui.log_section->add_child(agents_ui.view);

	// Approval Inbox section: migrated from the hidden Approvals tab into the
	// visible workbench drawer content (attached after workbench_content exists).
}

void AgentDock::_build_team_cards(DockBuildCtx &ctx) {
	ctx.approvals_card = memnew(PanelContainer);
	ctx.approvals_card->set_name("WorkbenchApprovalsCard");
	ctx.approvals_card->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	ctx.approvals_card->add_theme_style_override("panel", _agent_stylebox(kAgentPanel2, kAgentBorder, 8, 12, 1));
	VBoxContainer *approvals_tab = memnew(VBoxContainer);
	approvals_tab->set_name(kApprovals);
	approvals_tab->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	ctx.approvals_card->add_child(approvals_tab);

	approvals_tab->add_child(_make_page_header(
			TTR("Approval Inbox"),
			TTR("Handle write requests from background chats here without switching back."),
			"Approvals"));

	approval_ui.tray_status = memnew(Label);
	approval_ui.tray_status->set_name(kApprovalsStatus);
	approval_ui.tray_status->set_text(TTR("No calls waiting for approval."));
	approval_ui.tray_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	approval_ui.tray_status->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	approval_ui.tray_status->set_modulate(Color(1, 1, 1, 0.76f));
	approvals_tab->add_child(approval_ui.tray_status);

	approval_ui.tray_list = memnew(ItemList);
	approval_ui.tray_list->set_name(kApprovalsList);
	approval_ui.tray_list->set_custom_minimum_size(Size2(0, 120));
	approval_ui.tray_list->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	approval_ui.tray_list->set_allow_reselect(true);
	approval_ui.tray_list->connect("item_selected", callable_mp(this, &AgentDock::_on_approval_selected));
	approval_ui.tray_list->connect("item_activated", callable_mp(this, &AgentDock::_on_approval_selected));
	approvals_tab->add_child(approval_ui.tray_list);

	HBoxContainer *approval_tray_actions = memnew(HBoxContainer);
	approval_tray_actions->set_name(kApprovalsActions);
	approval_tray_actions->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	approvals_tab->add_child(approval_tray_actions);

	approval_ui.tray_allow = memnew(Button);
	approval_ui.tray_allow->set_name(kApprovalsAllow);
	approval_ui.tray_allow->set_text(TTR("Allow"));
	approval_ui.tray_allow->set_focus_mode(Control::FOCUS_ALL);
	approval_ui.tray_allow->set_tooltip_text(TTR("Approve the selected chat's pending call without switching chats"));
	approval_ui.tray_allow->connect("pressed", callable_mp(this, &AgentDock::_approve_selected_approval));
	approval_tray_actions->add_child(approval_ui.tray_allow);

	approval_ui.tray_reject = memnew(Button);
	approval_ui.tray_reject->set_name(kApprovalsReject);
	approval_ui.tray_reject->set_text(TTR("Reject"));
	approval_ui.tray_reject->set_focus_mode(Control::FOCUS_ALL);
	approval_ui.tray_reject->set_tooltip_text(TTR("Reject the selected chat's pending call without switching chats"));
	approval_ui.tray_reject->connect("pressed", callable_mp(this, &AgentDock::_reject_selected_approval));
	approval_tray_actions->add_child(approval_ui.tray_reject);

	approval_ui.tray_open = memnew(Button);
	approval_ui.tray_open->set_name(kApprovalsOpen);
	approval_ui.tray_open->set_text(TTR("Open Chat"));
	approval_ui.tray_open->set_focus_mode(Control::FOCUS_ALL);
	approval_ui.tray_open->set_tooltip_text(TTR("Switch to the selected chat and return to the conversation"));
	approval_ui.tray_open->connect("pressed", callable_mp(this, &AgentDock::_open_selected_approval));
	approval_tray_actions->add_child(approval_ui.tray_open);
	_set_approval_tray_buttons_enabled(false);

	// Chat Resources section: migrated from the hidden Resources tab into the
	// visible workbench drawer content (attached after workbench_content exists).
	ctx.resources_card = memnew(PanelContainer);
	ctx.resources_card->set_name("WorkbenchResourcesCard");
	ctx.resources_card->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	ctx.resources_card->add_theme_style_override("panel", _agent_stylebox(kAgentPanel2, kAgentBorder, 8, 12, 1));
	VBoxContainer *resources_tab = memnew(VBoxContainer);
	resources_tab->set_name(kResources);
	resources_tab->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	ctx.resources_card->add_child(resources_tab);

	resources_tab->add_child(_make_page_header(
			TTR("Chat Resources"),
			TTR("Files read, written, opened, or exported by tools, sorted by recent use."),
			"Resources"));

	chrome_ui.resources_status = memnew(Label);
	chrome_ui.resources_status->set_name(kResourcesStatus);
	chrome_ui.resources_status->set_text(TTR("This chat has not touched any files yet."));
	chrome_ui.resources_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	chrome_ui.resources_status->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	chrome_ui.resources_status->set_modulate(kWashA75);
	resources_tab->add_child(chrome_ui.resources_status);

	chrome_ui.resources_list = memnew(ItemList);
	chrome_ui.resources_list->set_name(kResourcesList);
	chrome_ui.resources_list->set_allow_reselect(true);
	chrome_ui.resources_list->set_custom_minimum_size(Size2(0, 180));
	chrome_ui.resources_list->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chrome_ui.resources_list->connect("item_activated", callable_mp(this, &AgentDock::_open_resource));
	resources_tab->add_child(chrome_ui.resources_list);

	// Task plan lives in the visible workbench drawer (WorkbenchTaskCard); the
	// hidden legacy Tasks tab was removed once the drawer covered its content.
	// Turn Journal / Turn Trace section: migrated from the hidden Activity tab into
	// the visible workbench drawer content (attached after workbench_content exists).
	ctx.activity_card = memnew(PanelContainer);
	ctx.activity_card->set_name("WorkbenchJournalCard");
	ctx.activity_card->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	ctx.activity_card->add_theme_style_override("panel", _agent_stylebox(kAgentPanel2, kAgentBorder, 8, 12, 1));
	VBoxContainer *activity_tab = memnew(VBoxContainer);
	activity_tab->set_name(kActivity);
	activity_tab->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	ctx.activity_card->add_child(activity_tab);

	activity_tab->add_child(_make_page_header(
			TTR("Activity"),
			TTR("Review tool calls, results, and key state changes over time."),
			"Activity"));

	chrome_ui.activity_view = memnew(RichTextLabel);
	chrome_ui.activity_view->set_name(kActivityLog);
	chrome_ui.activity_view->set_selection_enabled(true);
	chrome_ui.activity_view->set_scroll_follow(true);
	chrome_ui.activity_view->set_custom_minimum_size(Size2(0, 240));
	activity_tab->add_child(chrome_ui.activity_view);

	// Project Check section: migrated from the hidden Problems tab into the visible
	// workbench drawer content (attached after workbench_content exists).
	ctx.problems_card = memnew(PanelContainer);
	ctx.problems_card->set_name("WorkbenchProblemsCard");
	ctx.problems_card->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	ctx.problems_card->add_theme_style_override("panel", _agent_stylebox(kAgentPanel2, kAgentBorder, 8, 12, 1));
	VBoxContainer *problems_tab = memnew(VBoxContainer);
	problems_tab->set_name(kProblems);
	problems_tab->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	ctx.problems_card->add_child(problems_tab);

	problems_tab->add_child(_make_page_header(
			TTR("Project Check"),
			TTR("Scan scripts in the current scene for errors; click an item to jump to it."),
			"Problems"));

	HBoxContainer *problems_row = memnew(HBoxContainer);
	problems_tab->add_child(problems_row);

	review_ui.problems_scan = memnew(Button);
	review_ui.problems_scan->set_name(kProblemsScan);
	review_ui.problems_scan->set_text(TTR("Scan Current Scene Scripts"));
	review_ui.problems_scan->set_focus_mode(Control::FOCUS_ALL);
	review_ui.problems_scan->connect("pressed", callable_mp(this, &AgentDock::_scan_problems));
	problems_row->add_child(review_ui.problems_scan);

	review_ui.problems_status = memnew(Label);
	review_ui.problems_status->set_name(kProblemsStatus);
	review_ui.problems_status->set_text(String::utf8("—"));
	review_ui.problems_status->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	review_ui.problems_status->set_modulate(kWashA75);
	problems_row->add_child(review_ui.problems_status);

	review_ui.problems_view = memnew(RichTextLabel);
	review_ui.problems_view->set_name(kProblemsLog);
	review_ui.problems_view->set_selection_enabled(true);
	review_ui.problems_view->set_meta_underline(true);
	review_ui.problems_view->set_custom_minimum_size(Size2(0, 180));
	review_ui.problems_view->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	review_ui.problems_view->connect("meta_clicked", callable_mp(this, &AgentDock::_on_problem_clicked));
	problems_tab->add_child(review_ui.problems_view);

	// Diff tab.
	ctx.diff_tab = memnew(VBoxContainer);
	ctx.diff_tab->set_name(kDiff);
	ctx.diff_tab->set_theme_type_variation(ui_theme_variants::gap_variation(4));
}

void AgentDock::_build_review_card(DockBuildCtx &ctx) {
	ctx.review_card = memnew(PanelContainer);
	ctx.review_card->set_name("WorkbenchReviewCard");
	ctx.review_card->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	ctx.review_card->add_theme_style_override("panel", _agent_stylebox(kAgentPanel2, kAgentBorder, 8, 12, 1));
	ctx.review_card->add_child(ctx.diff_tab);

	ctx.diff_tab->add_child(_make_page_header(
			TTR("Review Changes"),
			TTR("Start with files written in this chat; paste a patch when you need precise control."),
			"Diff"));

	review_ui.banner = memnew(PanelContainer);
	review_ui.banner->set_name(kReviewBanner);
	Ref<StyleBoxFlat> review_banner_style = _agent_stylebox(
			Color(0.16f, 0.17f, 0.14f), Color(0.52f, 0.46f, 0.25f), 8, 8, 1);
	review_ui.banner->add_theme_style_override("panel", review_banner_style);
	review_ui.banner->set_custom_minimum_size(Size2(0, 54));
	ctx.diff_tab->add_child(review_ui.banner);

	VBoxContainer *review_banner_box = memnew(VBoxContainer);
	review_banner_box->set_name(kReviewBannerBox);
	review_banner_box->set_theme_type_variation(ui_theme_variants::gap_variation(1));
	review_ui.banner->add_child(review_banner_box);

	review_ui.banner_title = memnew(Label);
	review_ui.banner_title->set_name(kReviewBannerTitle);
	review_ui.banner_title->set_text(TTR("Changes in this chat"));
	review_ui.banner_title->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	review_ui.banner_title->add_theme_color_override("font_color", kWarnGoldLight);
	review_banner_box->add_child(review_ui.banner_title);

	review_ui.status = memnew(Label);
	review_ui.status->set_name(kReviewStatus);
	review_ui.status->set_text(TTR("No files have been written in this chat yet."));
	review_ui.status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	review_ui.status->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	review_banner_box->add_child(review_ui.status);

	Label *review_files_title = memnew(Label);
	review_files_title->set_name(kReviewFileBarTitle);
	review_files_title->set_text(TTR("Changed Files"));
	review_files_title->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	ctx.diff_tab->add_child(review_files_title);

	ScrollContainer *review_file_scroll = memnew(ScrollContainer);
	review_file_scroll->set_name(kReviewFileScroll);
	review_file_scroll->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	review_file_scroll->set_custom_minimum_size(Size2(0, 34));
	review_file_scroll->set_horizontal_scroll_mode(ScrollContainer::SCROLL_MODE_AUTO);
	review_file_scroll->set_vertical_scroll_mode(ScrollContainer::SCROLL_MODE_DISABLED);
	ctx.diff_tab->add_child(review_file_scroll);

	review_ui.file_bar = memnew(HBoxContainer);
	review_ui.file_bar->set_name(kReviewFileBar);
	review_ui.file_bar->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	review_ui.file_bar->add_theme_constant_override("separation", 4);
	review_file_scroll->add_child(review_ui.file_bar);

	// Review view: one narrow column. The stable HSplit node remains for probes
	// and old callers, but the file pane is hidden and the diff gets the width.
	// Files are selected from the horizontal bar above, matching the cockpit
	// design; the hidden ItemList keeps the existing data contract.
	ctx.review_split = memnew(HSplitContainer);
	ctx.review_split->set_name(kReviewSplit);
	ctx.review_split->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	ctx.review_split->set_custom_minimum_size(Size2(0, 300));
	ctx.diff_tab->add_child(ctx.review_split);

	VBoxContainer *review_left = memnew(VBoxContainer);
	review_left->set_name(kReviewFilePane);
	review_left->set_custom_minimum_size(Size2(190, 0));
	review_left->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	review_left->set_visible(false);
	ctx.review_split->add_child(review_left);

	review_ui.files = memnew(ItemList);
	review_ui.files->set_name(kReviewFiles);
	review_ui.files->set_allow_reselect(true);
	review_ui.files->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	review_ui.files->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	review_ui.files->set_custom_minimum_size(Size2(180, 220));
	review_ui.files->set_tooltip_text(TTR("Files written or modified in this chat; double-click to reveal in the file system"));
	review_ui.files->connect("item_selected", callable_mp(this, &AgentDock::_select_review_file));
	review_ui.files->connect("item_activated", callable_mp(this, &AgentDock::_open_review_file));
	review_left->add_child(review_ui.files);

	review_ui.selected = memnew(Label);
	review_ui.selected->set_name(kReviewSelected);
	review_ui.selected->set_text(TTR("Select a file to show its path"));
	review_ui.selected->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	review_ui.selected->set_custom_minimum_size(Size2(0, 34));
	review_ui.selected->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	review_left->add_child(review_ui.selected);
}

void AgentDock::_build_review_diff_pane(DockBuildCtx &ctx) {
	VBoxContainer *review_right = memnew(VBoxContainer);
	review_right->set_name(kReviewDiffPane);
	review_right->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	review_right->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	ctx.review_split->add_child(review_right);

	Label *review_diff_hint = memnew(Label);
	review_diff_hint->set_name(kReviewDiffHint);
	review_diff_hint->set_text(TTR("Select a file above to see the real diff; changes are staged and only written to project files after you apply them."));
	review_diff_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	review_diff_hint->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	review_right->add_child(review_diff_hint);

	Button *manual_toggle_button = memnew(Button);
	manual_toggle_button->set_name(kDiffManualToggle);
	manual_toggle_button->set_text(TTR("Manual Patch (down)"));
	manual_toggle_button->set_flat(true);
	manual_toggle_button->set_focus_mode(Control::FOCUS_ALL);
	manual_toggle_button->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	manual_toggle_button->set_tooltip_text(TTR("Paste a patch to preview, then accept or reject it"));
	review_right->add_child(manual_toggle_button);
	this->review_ui.manual_toggle = manual_toggle_button;

	VBoxContainer *review_manual = memnew(VBoxContainer);
	review_manual->set_name(kReviewManualPatch);
	review_manual->set_visible(false);
	review_manual->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	review_right->add_child(review_manual);
	review_ui.manual_patch = review_manual;
	manual_toggle_button->connect("pressed", callable_mp(this, &AgentDock::_toggle_review_manual_patch));

	review_ui.diff_input = memnew(TextEdit);
	review_ui.diff_input->set_name(kDiffInput);
	review_ui.diff_input->set_placeholder(TTR("Paste a patch diff"));
	review_ui.diff_input->set_custom_minimum_size(Size2(0, 80));
	review_manual->add_child(review_ui.diff_input);

	HBoxContainer *diff_row = memnew(HBoxContainer);
	diff_row->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	review_manual->add_child(diff_row);

	review_ui.diff_preview = memnew(Button);
	review_ui.diff_preview->set_name(kDiffPreview);
	review_ui.diff_preview->set_text(TTR("Preview"));
	review_ui.diff_preview->set_focus_mode(Control::FOCUS_ALL);
	review_ui.diff_preview->connect("pressed", callable_mp(this, &AgentDock::_preview_diff));
	diff_row->add_child(review_ui.diff_preview);

	review_ui.diff_accept = memnew(Button);
	review_ui.diff_accept->set_name(kDiffAccept);
	review_ui.diff_accept->set_text(TTR("Accept"));
	review_ui.diff_accept->set_focus_mode(Control::FOCUS_ALL);
	review_ui.diff_accept->connect("pressed", callable_mp(this, &AgentDock::_accept_diff));
	diff_row->add_child(review_ui.diff_accept);

	review_ui.diff_reject = memnew(Button);
	review_ui.diff_reject->set_name(kDiffReject);
	review_ui.diff_reject->set_text(TTR("Reject"));
	review_ui.diff_reject->set_focus_mode(Control::FOCUS_ALL);
	review_ui.diff_reject->connect("pressed", callable_mp(this, &AgentDock::_reject_diff));
	diff_row->add_child(review_ui.diff_reject);

	review_ui.diff_status = memnew(Label);
	review_ui.diff_status->set_name(kDiffStatus);
	review_ui.diff_status->set_text(String::utf8("—"));
	review_ui.diff_status->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	review_ui.diff_status->set_modulate(kWashA75);
	diff_row->add_child(review_ui.diff_status);

	review_ui.diff_view = memnew(RichTextLabel);
	review_ui.diff_view->set_name(kDiffLog);
	review_ui.diff_view->set_selection_enabled(true);
	review_ui.diff_view->set_use_bbcode(true);
	review_ui.diff_view->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	review_ui.diff_view->set_custom_minimum_size(Size2(0, 180));
	review_ui.diff_view->append_text(vformat("[center][color=#8f98a6]%s\n%s[/color][/center]",
			TTR("No files have been written in this chat yet."),
			TTR("Select a file above to see the real diff; changes are staged and only written to project files after you apply them.")));
	review_right->add_child(review_ui.diff_view);

	review_ui.meta = memnew(Label);
	review_ui.meta->set_name(kReviewMeta);
	review_ui.meta->set_text(TTR("Changes are staged; they are written to project files only after Apply. Revert discards the staging."));
	review_ui.meta->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	review_ui.meta->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	review_right->add_child(review_ui.meta);

	HFlowContainer *review_actions = memnew(HFlowContainer);
	review_actions->set_name(kReviewActions);
	review_actions->set_theme_type_variation(ui_theme_variants::gap_variation(5));
	ctx.diff_tab->add_child(review_actions);

	Button *review_back = memnew(Button);
	review_back->set_name(kReviewBack);
	review_back->set_text(TTR("Back to Chat"));
	review_back->set_flat(true);
	review_back->set_focus_mode(Control::FOCUS_ALL);
	review_back->connect("pressed", callable_mp(this, &AgentDock::_close_workbench));
	review_actions->add_child(review_back);

	Control *review_actions_spacer = memnew(Control);
	review_actions_spacer->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	review_actions->add_child(review_actions_spacer);

	Button *review_revert = memnew(Button);
	review_revert->set_name(kReviewRevert);
	review_revert->set_text(TTR("Revert All"));
	review_revert->set_focus_mode(Control::FOCUS_ALL);
	review_revert->connect("pressed", callable_mp(this, &AgentDock::_revert_changes));
	review_actions->add_child(review_revert);

	review_ui.ask = memnew(Button);
	review_ui.ask->set_name(kReviewAsk);
	review_ui.ask->set_text(TTR("Ask About the Diff"));
	review_ui.ask->set_focus_mode(Control::FOCUS_ALL);
	review_ui.ask->set_disabled(true);
	review_ui.ask->connect("pressed", callable_mp(this, &AgentDock::_ask_about_review_diff));
	review_actions->add_child(review_ui.ask);

	review_ui.keep = memnew(Button);
	review_ui.keep->set_name(kReviewKeep);
	review_ui.keep->set_text(TTR("Apply 0 files"));
	review_ui.keep->set_focus_mode(Control::FOCUS_ALL);
	review_ui.keep->set_disabled(true);
	review_ui.keep->connect("pressed", callable_mp(this, &AgentDock::_apply_review_changes));
	review_actions->add_child(review_ui.keep);

	_set_diff_buttons_enabled(false);

	// G208: full-height workbench surface. The eight TabContainer pages remain
	// the stable contract, but the user-facing workbench is one vertical work
	// line: task → team → queue → activity, with a single back-to-chat action.
	workbench_ui.surface = memnew(VBoxContainer);
	workbench_ui.surface->set_name(kWorkbenchSurface);
	workbench_ui.surface->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_ui.surface->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_ui.surface->add_theme_constant_override("separation", 0);
	workbench_ui.surface->set_visible(false);
	ctx.box->add_child(workbench_ui.surface);

	ctx.workbench_head = memnew(PanelContainer);
	ctx.workbench_head->set_name(kWorkbenchHead);
}

} // namespace agent

#endif // TOOLS_ENABLED
