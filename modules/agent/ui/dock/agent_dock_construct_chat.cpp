/**************************************************************************/
/*  agent_dock_construct_chat.cpp                                         */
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

void AgentDock::_build_chat_sidebar(DockBuildCtx &ctx) {
	chrome_ui.dock_page_column->add_child(ctx.chat_tab);

	ctx.chat_shell = memnew(VBoxContainer);
	ctx.chat_shell->set_name(kChatShell);
	ctx.chat_shell->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	ctx.chat_shell->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	ctx.chat_shell->set_theme_type_variation(ui_theme_variants::gap_variation(0));
	ctx.chat_tab->add_child(ctx.chat_shell);

	// The session strip lives above the conversation instead of taking a fixed
	// 150px column. The dock is usually narrow; the thread deserves the width.
	chat_ui.sidebar_panel = memnew(PanelContainer);
	chat_ui.sidebar_panel->set_name(kChatSidebar);
	chat_ui.sidebar_panel->set_custom_minimum_size(Size2(0, 0));
	Ref<StyleBoxFlat> sidebar_style = _agent_stylebox_unique(kAgentPanel, kAgentBorder, 0, 6, 0);
	sidebar_style->set_border_width(SIDE_BOTTOM, 1);
	sidebar_style->set_border_color(kAgentBorder);
	chat_ui.sidebar_panel->add_theme_style_override("panel", sidebar_style);
	ctx.chat_shell->add_child(chat_ui.sidebar_panel);
	// G199: history is a drawer, not a permanent strip. Keep the node contract
	// and all session controls; the ☰ button reveals it on demand.
	chat_ui.sidebar_panel->set_visible(false);

	VBoxContainer *chat_sidebar = memnew(VBoxContainer);
	chat_sidebar->set_name(kChatSidebarBox);
	chat_sidebar->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	chat_ui.sidebar_panel->add_child(chat_sidebar);

	HBoxContainer *chat_session_row = memnew(HBoxContainer);
	chat_session_row->set_name(kChatSessionTools);
	chat_session_row->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	chat_sidebar->add_child(chat_session_row);

	Label *sidebar_title = memnew(Label);
	sidebar_title->set_name(kChatSessionStripTitle);
	sidebar_title->set_text(TTR("Session History"));
	sidebar_title->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	sidebar_title->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 14));
	chat_session_row->add_child(sidebar_title);

	Button *history_new = memnew(Button);
	history_new->set_name(kChatHistoryNew);
	history_new->set_text(String::utf8("＋"));
	history_new->set_flat(true);
	history_new->set_focus_mode(Control::FOCUS_ALL);
	history_new->set_tooltip_text(TTR("New Chat"));
	history_new->set_theme_type_variation(ui_theme_variants::font_size_variation(15));
	history_new->connect("pressed", callable_mp(this, &AgentDock::_reset_chat));
	chat_session_row->add_child(history_new);

	chat_ui.select = memnew(OptionButton);
	chat_ui.select->set_name(kChatSelect);
	chat_ui.select->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_ui.select->set_fit_to_longest_item(false);
	chat_ui.select->set_clip_text(true);
	chat_ui.select->set_tooltip_text(TTR("Switch chats; other chats keep running in the background, and you can switch even while this chat is busy"));
	chat_ui.select->add_item(TTR("New Chat"));
	chat_ui.select->connect("item_selected", callable_mp(this, &AgentDock::_select_chat));
	chat_session_row->add_child(chat_ui.select);
	// The dropdown remains the data + signal bridge for existing flows, but the
	// drawer shows a real vertical list of conversations.
	chat_ui.select->set_visible(false);

	chat_ui.search = memnew(LineEdit);
	chat_ui.search->set_name(kChatSearch);
	chat_ui.search->set_placeholder(TTR("Search..."));
	chat_ui.search->set_custom_minimum_size(Size2(92, 0));
	chat_ui.search->set_tooltip_text(TTR("Filter sessions by title; the current session is always kept"));
	chat_ui.search->connect("text_changed", callable_mp(this, &AgentDock::_on_chat_search_changed));
	chat_session_row->add_child(chat_ui.search);

	chat_ui.rename = memnew(Button);
	chat_ui.rename->set_name(kChatRename);
	chat_ui.rename->set_text(TTR("Rename"));
	chat_ui.rename->set_focus_mode(Control::FOCUS_ALL);
	chat_ui.rename->set_tooltip_text(TTR("Rename the current session"));
	chat_ui.rename->connect("pressed", callable_mp(this, &AgentDock::_open_rename_chat));
	chat_session_row->add_child(chat_ui.rename);

	chat_ui.delete_btn = memnew(Button);
	chat_ui.delete_btn->set_name(kChatDelete);
	chat_ui.delete_btn->set_text(TTR("Delete"));
	chat_ui.delete_btn->set_focus_mode(Control::FOCUS_ALL);
	chat_ui.delete_btn->set_tooltip_text(TTR("Delete the current session; at least one session must remain"));
	chat_ui.delete_btn->connect("pressed", callable_mp(this, &AgentDock::_open_delete_chat));
	chat_session_row->add_child(chat_ui.delete_btn);

	Button *history_close = memnew(Button);
	history_close->set_name(kChatHistoryClose);
	history_close->set_text(String::utf8("×"));
	history_close->set_flat(true);
	history_close->set_focus_mode(Control::FOCUS_ALL);
	history_close->set_tooltip_text(TTR("Close Chat History"));
	history_close->set_theme_type_variation(ui_theme_variants::font_size_variation(15));
	history_close->connect("pressed", callable_mp(this, &AgentDock::_close_chat_history));
	chat_session_row->add_child(history_close);

	HBoxContainer *history_actions_row = memnew(HBoxContainer);
	history_actions_row->set_name(kChatHistoryActions);
	history_actions_row->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	chat_sidebar->add_child(history_actions_row);
	chat_ui.search->reparent(history_actions_row);
	chat_ui.search->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_ui.search->set_custom_minimum_size(Size2(0, 0));
	chat_ui.rename->reparent(history_actions_row);
	chat_ui.delete_btn->reparent(history_actions_row);
	_agent_apply_ghost_button_styles(history_new);
	_agent_apply_ghost_button_styles(history_close);
	_agent_apply_ghost_button_styles(chat_ui.rename);
	_agent_apply_ghost_button_styles(chat_ui.delete_btn);

	HBoxContainer *role_row = memnew(HBoxContainer);
	role_row->set_name(kChatRoleRow);
	role_row->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	chat_sidebar->add_child(role_row);

	Label *role_label = memnew(Label);
	role_label->set_text(TTR("Role"));
	role_label->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
	role_row->add_child(role_label);

	chat_ui.role_select = memnew(OptionButton);
	chat_ui.role_select->set_name(kChatRoleSelect);
	chat_ui.role_select->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_ui.role_select->set_fit_to_longest_item(false);
	chat_ui.role_select->set_clip_text(true);
	chat_ui.role_select->set_tooltip_text(TTR("Role assigned to this chat by the project team policy; affects tool visibility and execution permission only"));
	chat_ui.role_select->connect("item_selected", callable_mp(this, &AgentDock::_select_role));
	role_row->add_child(chat_ui.role_select);

	chat_ui.roles_menu = memnew(MenuButton);
	chat_ui.roles_menu->set_name(kChatRolesMenu);
	chat_ui.roles_menu->set_text(TTR("Multi-role"));
	chat_ui.roles_menu->set_tooltip_text(TTR("Select multiple project roles for this chat; tool permissions are combined, and any role can deny"));
	chat_ui.roles_menu->get_popup()->set_hide_on_checkable_item_selection(false);
	chat_ui.roles_menu->get_popup()->connect("index_pressed", callable_mp(this, &AgentDock::_toggle_role));
	role_row->add_child(chat_ui.roles_menu);

	chat_ui.role_status = memnew(Label);
	chat_ui.role_status->set_name(kChatRoleStatus);
	chat_ui.role_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	chat_ui.role_status->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	// The dropdown already names the active role; keep the node for probes and
	// tooltips but do not spend a whole line of the narrow dock on it.
	chat_ui.role_status->set_visible(false);
	chat_sidebar->add_child(chat_ui.role_status);

	history_ui.scroll = memnew(ScrollContainer);
	history_ui.scroll->set_name(kChatHistoryScroll);
	history_ui.scroll->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	history_ui.scroll->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chat_sidebar->add_child(history_ui.scroll);

	history_ui.list = memnew(VBoxContainer);
	history_ui.list->set_name(kChatHistoryList);
	history_ui.list->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	history_ui.list->add_theme_constant_override("separation", 2);
	history_ui.scroll->add_child(history_ui.list);
	// Title, then search/actions, then the scrolling list; role picker at bottom.
	chat_sidebar->move_child(history_actions_row, 1);
	chat_sidebar->move_child(role_row, chat_sidebar->get_child_count() - 1);

	HBoxContainer *history_footer = memnew(HBoxContainer);
	history_footer->set_name(kChatHistoryFooter);
	history_footer->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	chat_sidebar->add_child(history_footer);

	history_ui.clear_done = memnew(Button);
	history_ui.clear_done->set_name(kChatHistoryClearDone);
	history_ui.clear_done->set_text(TTR("Clear Finished"));
	history_ui.clear_done->set_flat(true);
	history_ui.clear_done->set_focus_mode(Control::FOCUS_ALL);
	history_ui.clear_done->set_tooltip_text(TTR("Delete all chats that are not running or current; confirmation required"));
	history_ui.clear_done->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	history_ui.clear_done->connect("pressed", callable_mp(this, &AgentDock::_open_clear_finished_chats));
	_agent_apply_ghost_button_styles(history_ui.clear_done);
	history_footer->add_child(history_ui.clear_done);
	chat_sidebar->move_child(history_footer, chat_sidebar->get_child_count() - 1);

	ctx.chat_main = memnew(VBoxContainer);
	ctx.chat_main->set_name(kChatMain);
	ctx.chat_main->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	ctx.chat_main->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	ctx.chat_main->set_theme_type_variation(ui_theme_variants::gap_variation(6));
}

void AgentDock::_build_chat_header(DockBuildCtx &ctx) {
	ctx.chat_shell->add_child(ctx.chat_main);

	HBoxContainer *chat_header = memnew(HBoxContainer);
	chat_header->set_name(kChatHeader);
	chat_header->set_theme_type_variation(ui_theme_variants::gap_variation(5));
	ctx.chat_main->add_child(chat_header);

	PanelContainer *phase_panel = memnew(PanelContainer);
	phase_panel->set_name(kChatPhaseBadge);
	Ref<StyleBoxFlat> phase_style = _agent_stylebox(Color(0.10f, 0.16f, 0.24f), Color(0.24f, 0.40f, 0.62f), 4, 4, 1);
	phase_panel->add_theme_style_override("panel", phase_style);
	chat_header->add_child(phase_panel);

	chat_ui.phase = memnew(Label);
	chat_ui.phase->set_name(kChatPhase);
	chat_ui.phase->set_text(TTR("Idle"));
	chat_ui.phase->set_theme_type_variation(ui_theme_variants::font_size_variation(13));
	chat_ui.phase->add_theme_color_override("font_color", kAgentAccent);
	phase_panel->add_child(chat_ui.phase);

	chrome_ui.work_mode_badge = memnew(Label);
	chrome_ui.work_mode_badge->set_name(kWorkModeBadge);
	chrome_ui.work_mode_badge->set_text(TTR("Project Policy"));
	chrome_ui.work_mode_badge->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	chrome_ui.work_mode_badge->set_tooltip_text(TTR("Current work mode: sets team roles, duties, and work hints; the permission tier controls tool scope separately"));
	chat_header->add_child(chrome_ui.work_mode_badge);

	// F5: only visible when the external bridge is listening without a token.
	// While it is on screen any local process can call tools; there is no token
	// to opt out of, so the badge stays until the bridge is restarted with one.
	chrome_ui.external_auth_badge = memnew(Label);
	chrome_ui.external_auth_badge->set_name("ExternalAuthBadge");
	chrome_ui.external_auth_badge->set_text(TTR("Local bridge: no auth"));
	chrome_ui.external_auth_badge->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	chrome_ui.external_auth_badge->add_theme_color_override("font_color", kAgentAmber);
	chrome_ui.external_auth_badge->set_tooltip_text(TTR("The external bridge is listening on localhost without a token: any local process can call agent tools. Restart with --agent-external-token= or --agent-external-clients-file= to require auth."));
	chrome_ui.external_auth_badge->set_visible(false);
	chat_header->add_child(chrome_ui.external_auth_badge);

	Control *header_spacer = memnew(Control);
	header_spacer->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_header->add_child(header_spacer);

	game_ui.context_toggle = memnew(Button);
	game_ui.context_toggle->set_name(kContextToggle);
	game_ui.context_toggle->set_text(TTR("Context"));
	game_ui.context_toggle->set_focus_mode(Control::FOCUS_ALL);
	game_ui.context_toggle->set_tooltip_text(TTR("View token budget, truncation, and project snapshot for this request"));
	game_ui.context_toggle->connect("pressed", callable_mp(this, &AgentDock::_toggle_context));
	chat_header->add_child(game_ui.context_toggle);

	chat_ui.raw_toggle = memnew(Button);
	chat_ui.raw_toggle->set_name(kChatRawToggle);
	chat_ui.raw_toggle->set_text(TTR("Raw"));
	chat_ui.raw_toggle->set_focus_mode(Control::FOCUS_ALL);
	chat_ui.raw_toggle->set_tooltip_text(TTR("Switch between card view and the raw transcript"));
	chat_ui.raw_toggle->connect("pressed", callable_mp(this, &AgentDock::_toggle_chat_raw));
	chat_header->add_child(chat_ui.raw_toggle);
	// G199: phase, work mode, context and raw-log toggles are secondary
	// controls. They live in the ⋯ menu; the session header owns the top line.
	chat_header->set_visible(false);

	// Engine context beats prompt presets: show what the editor is actually
	// looking at, and let the developer pull it into the next request in one
	// click. One compact row, not a two-line form: scene, selection and script
	// are the three pieces a gameplay programmer checks before asking.
	game_ui.context_bar = memnew(PanelContainer);
	game_ui.context_bar->set_name(kGameContextBar);
	game_ui.context_bar->set_custom_minimum_size(Size2(0, 36));
	Ref<StyleBoxFlat> game_context_style = _agent_stylebox_unique(kAgentBg, kAgentBorder, 0, 0, 0);
	game_context_style->set_border_width(SIDE_BOTTOM, 1);
	game_context_style->set_content_margin(SIDE_LEFT, 10);
	game_context_style->set_content_margin(SIDE_RIGHT, 10);
	game_context_style->set_content_margin(SIDE_TOP, 4);
	game_context_style->set_content_margin(SIDE_BOTTOM, 4);
	game_ui.context_bar->add_theme_style_override("panel", game_context_style);
	ctx.chat_main->add_child(game_ui.context_bar);

	HFlowContainer *game_context_row = memnew(HFlowContainer);
	game_context_row->set_name(kGameContextRow);
	game_context_row->set_theme_type_variation(ui_theme_variants::gap_variation(6));
	game_context_row->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	game_ui.context_bar->add_child(game_context_row);

	game_ui.context_scene_chip = _make_context_chip(
			"Scene", "GameContextSceneChip", "GameContextScene", game_ui.context_scene,
			"PackedScene", kAgentAccent);
	game_ui.context_scene_chip->set_tooltip_text(TTR("Current edited scene; click to locate in the editor"));
	game_ui.context_scene_chip->set_mouse_filter(Control::MOUSE_FILTER_STOP);
	game_ui.context_scene_chip->connect("gui_input", callable_mp(this, &AgentDock::_on_game_context_chip_input).bind(0));
	game_context_row->add_child(game_ui.context_scene_chip);

	game_ui.context_selection_chip = _make_context_chip(
			TTR("Selection"), "GameContextSelectionChip", "GameContextSelection", game_ui.context_selection,
			"Node3D", kAgentGreen);
	game_ui.context_selection_chip->set_tooltip_text(TTR("Node selected in the scene tree; click to locate in the editor"));
	game_ui.context_selection_chip->set_mouse_filter(Control::MOUSE_FILTER_STOP);
	game_ui.context_selection_chip->connect("gui_input", callable_mp(this, &AgentDock::_on_game_context_chip_input).bind(1));
	game_context_row->add_child(game_ui.context_selection_chip);

	game_ui.context_script_chip = _make_context_chip(
			TTR("Script"), "GameContextScriptChip", "GameContextScript", game_ui.context_script,
			"Script", kAgentPurple);
	game_ui.context_script_chip->set_tooltip_text(TTR("File open in the script editor; click to locate in the editor"));
	game_ui.context_script_chip->set_mouse_filter(Control::MOUSE_FILTER_STOP);
	game_ui.context_script_chip->connect("gui_input", callable_mp(this, &AgentDock::_on_game_context_chip_input).bind(2));
	game_context_row->add_child(game_ui.context_script_chip);

	auto add_context_remove = [this](PanelContainer *p_chip, const String &p_name, int p_kind) {
		HBoxContainer *chip_row = Object::cast_to<HBoxContainer>(p_chip->get_child(0));
		if (chip_row == nullptr) {
			return;
		}
		Button *remove = memnew(Button);
		remove->set_name(p_name);
		remove->set_text(String::utf8("×"));
		remove->set_flat(true);
		remove->set_focus_mode(Control::FOCUS_NONE);
		remove->set_custom_minimum_size(Size2(16, 16));
		remove->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
		remove->set_tooltip_text(TTR("Remove from context"));
		remove->connect("pressed", callable_mp(this, &AgentDock::_set_game_context_visible).bind(p_kind, false));
		chip_row->add_child(remove);
	};
	add_context_remove(game_ui.context_scene_chip, "GameContextSceneRemove", 0);
	add_context_remove(game_ui.context_selection_chip, "GameContextSelectionRemove", 1);
	add_context_remove(game_ui.context_script_chip, "GameContextScriptRemove", 2);

	game_ui.context_add = memnew(MenuButton);
	game_ui.context_add->set_name(kGameContextAdd);
	game_ui.context_add->set_text(String::utf8("+"));
	game_ui.context_add->set_flat(true);
	game_ui.context_add->set_focus_mode(Control::FOCUS_ALL);
	game_ui.context_add->set_custom_minimum_size(Size2(24, 24));
	game_ui.context_add->set_tooltip_text(TTR("Add or remove editor context"));
	PopupMenu *context_add_popup = game_ui.context_add->get_popup();
	context_add_popup->set_name(kGameContextAddPopup);
	context_add_popup->add_check_item(TTR("Scene"), 0);
	context_add_popup->add_check_item(TTR("Selection"), 1);
	context_add_popup->add_check_item(TTR("Script"), 2);
	context_add_popup->set_item_checked(0, true);
	context_add_popup->set_item_checked(1, true);
	context_add_popup->set_item_checked(2, true);
	context_add_popup->set_hide_on_checkable_item_selection(false);
	context_add_popup->connect("id_pressed", callable_mp(this, &AgentDock::_on_game_context_toggle));
	game_context_row->add_child(game_ui.context_add);

	game_ui.context_refresh = memnew(Button);
	game_ui.context_refresh->set_name(kGameContextRefresh);
	game_ui.context_refresh->set_button_icon(_editor_icon("Reload"));
	game_ui.context_refresh->set_flat(true);
	game_ui.context_refresh->set_focus_mode(Control::FOCUS_ALL);
	game_ui.context_refresh->set_custom_minimum_size(Size2(24, 24));
	game_ui.context_refresh->set_tooltip_text(TTR("Refresh the current scene, selected node, and open script"));
	game_ui.context_refresh->connect("pressed", callable_mp(this, &AgentDock::_refresh_game_context));
	game_context_row->add_child(game_ui.context_refresh);

	// Kept as a hidden backing label for the full context block copied into the
	// composer; the chip values above are the only visible part.
	game_ui.context_detail = memnew(Label);
	game_ui.context_detail->set_name(kGameContextDetail);
	game_ui.context_detail->set_text(TTR("Selection - | Script -"));
	game_ui.context_detail->set_visible(false);
	game_ui.context_bar->add_child(game_ui.context_detail);

	game_ui.context_attach = memnew(Button);
	game_ui.context_attach->set_name(kGameContextAttach);
	game_ui.context_attach->set_text(TTR("@ Context"));
	game_ui.context_attach->set_button_icon(_editor_icon("Forward"));
	game_ui.context_attach->set_custom_minimum_size(Size2(54, 0));
	game_ui.context_attach->add_theme_font_size_override("font_size", 12);
	game_ui.context_attach->set_tooltip_text(TTR("Attach the current scene, selected node, and script to the input"));
	game_ui.context_attach->connect("pressed", callable_mp(this, &AgentDock::_attach_game_context));
	ctx.chat_main->add_child(game_ui.context_attach);

	// The execution stage is deliberately outside ChatBodyScroll: it is the
	// "边聊边看" surface, so it must stay visible while the conversation
	// scrolls underneath it. It hides itself when the chat has no activity.

	// The thread and its status strips scroll as one page; the composer stays
	// pinned to the bottom. This keeps the primary input visible at any dock
	// height and avoids a second nested scroll area around the cards.
	chat_ui.split = memnew(VSplitContainer);
	chat_ui.split->set_name(kChatSplit);
	chat_ui.split->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_ui.split->set_v_size_flags(Control::SIZE_EXPAND_FILL);
}

void AgentDock::_build_chat_scroll_body(DockBuildCtx &ctx) {
	ctx.chat_main->add_child(chat_ui.split);

	HBoxContainer *chat_scroll_row = memnew(HBoxContainer);
	chat_scroll_row->set_name(kChatScrollRow);
	chat_scroll_row->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_scroll_row->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chat_scroll_row->set_theme_type_variation(ui_theme_variants::gap_variation(0));
	chat_ui.split->add_child(chat_scroll_row);

	chat_ui.body_scroll = memnew(ScrollContainer);
	chat_ui.body_scroll->set_name(kChatBodyScroll);
	chat_ui.body_scroll->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_ui.body_scroll->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chat_ui.body_scroll->set_custom_minimum_size(Size2(0, 120));
	chat_ui.body_scroll->set_horizontal_scroll_mode(ScrollContainer::SCROLL_MODE_DISABLED);
	chat_scroll_row->add_child(chat_ui.body_scroll);

	// dsh TurnNavigator: a rail of ticks beside the transcript, one per turn,
	// that jumps back without scrolling through the whole run. It stays hidden
	// until a thread has more than one turn to navigate.
	chat_ui.turn_rail = memnew(VBoxContainer);
	chat_ui.turn_rail->set_name(kChatTurnRail);
	chat_ui.turn_rail->set_h_size_flags(Control::SIZE_SHRINK_END);
	chat_ui.turn_rail->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chat_ui.turn_rail->set_custom_minimum_size(Size2(12, 0));
	chat_ui.turn_rail->add_theme_constant_override("separation", 2);
	chat_ui.turn_rail->set_mouse_filter(Control::MOUSE_FILTER_PASS);
	chat_ui.turn_rail->set_clip_contents(true);
	chat_ui.turn_rail->set_visible(false);
	chat_scroll_row->add_child(chat_ui.turn_rail);

	if (chat_ui.body_scroll->get_v_scroll_bar() != nullptr) {
		chat_ui.body_scroll->get_v_scroll_bar()->connect("changed", callable_mp(this, &AgentDock::_on_chat_scroll_changed));
		chat_ui.body_scroll->get_v_scroll_bar()->connect("value_changed", callable_mp(this, &AgentDock::_on_chat_scroll_value_changed));
	}

	ctx.chat_body = memnew(VBoxContainer);
	ctx.chat_body->set_name(kChatBody);
	ctx.chat_body->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	ctx.chat_body->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	ctx.chat_body->set_theme_type_variation(ui_theme_variants::gap_variation(6));
	chat_ui.body_scroll->add_child(ctx.chat_body);

	game_ui.context_panel = memnew(VBoxContainer);
	game_ui.context_panel->set_name(kContextPanel);
	game_ui.context_panel->add_theme_constant_override("separation", 2);
	game_ui.context_panel->set_visible(false);
	ctx.chat_body->add_child(game_ui.context_panel);

	game_ui.context_status = memnew(Label);
	game_ui.context_status->set_name(kContextStatus);
	game_ui.context_status->set_text(TTR("Context has not been built yet."));
	game_ui.context_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	game_ui.context_status->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	game_ui.context_status->add_theme_color_override("font_color", kInfoBluePale);
	game_ui.context_panel->add_child(game_ui.context_status);

	game_ui.context_view = memnew(RichTextLabel);
	game_ui.context_view->set_name(kContextLog);
	game_ui.context_view->set_custom_minimum_size(Size2(0, 120));
	game_ui.context_view->set_selection_enabled(true);
	game_ui.context_view->set_fit_content(true);
	game_ui.context_view->set_scroll_active(false);
	game_ui.context_view->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	game_ui.context_panel->add_child(game_ui.context_view);

	// First-run readiness is a task-level state, not a status-bar footnote.
	// Keep one clear action here; the full provider form stays in Settings.
	provider_ui.model_setup_banner = memnew(PanelContainer);
	provider_ui.model_setup_banner->set_name(kModelSetupBanner);
	provider_ui.model_setup_banner->set_visible(false);
	Ref<StyleBoxFlat> model_setup_style = _agent_stylebox_unique(
			_agent_tinted_surface(Color(0.85f, 0.65f, 0.32f), 0.05f),
			Color(0.85f, 0.65f, 0.32f, 0.34f), 6, 9, 1);
	model_setup_style->set_border_width(SIDE_LEFT, 3);
	provider_ui.model_setup_banner->add_theme_style_override("panel", model_setup_style);
}

void AgentDock::_build_chat_empty_state(DockBuildCtx &ctx) {
	ctx.chat_body->add_child(provider_ui.model_setup_banner);

	HBoxContainer *model_setup_row = memnew(HBoxContainer);
	model_setup_row->set_theme_type_variation(ui_theme_variants::gap_variation(10));
	provider_ui.model_setup_banner->add_child(model_setup_row);

	VBoxContainer *model_setup_copy = memnew(VBoxContainer);
	model_setup_copy->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	model_setup_copy->set_theme_type_variation(ui_theme_variants::gap_variation(1));
	model_setup_row->add_child(model_setup_copy);

	Label *model_setup_title = memnew(Label);
	model_setup_title->set_text(TTR("Connect a model to start"));
	model_setup_title->set_theme_type_variation(ui_theme_variants::font_size_variation(15));
	model_setup_title->add_theme_color_override("font_color", Color(0.96f, 0.86f, 0.66f));
	model_setup_copy->add_child(model_setup_title);

	provider_ui.model_setup_detail = memnew(Label);
	provider_ui.model_setup_detail->set_text(TTR("No API key is configured yet. Add an endpoint, model, and key once; the Agent will remember them for this editor."));
	provider_ui.model_setup_detail->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	provider_ui.model_setup_detail->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 14));
	model_setup_copy->add_child(provider_ui.model_setup_detail);

	provider_ui.model_setup_action = memnew(Button);
	provider_ui.model_setup_action->set_name(kModelSetupAction);
	provider_ui.model_setup_action->set_text(TTR("Configure Model"));
	provider_ui.model_setup_action->set_focus_mode(Control::FOCUS_ALL);
	provider_ui.model_setup_action->set_tooltip_text(TTR("Open provider settings; endpoint, model, and API key are required"));
	provider_ui.model_setup_action->connect("pressed", callable_mp(this, &AgentDock::_open_settings));
	model_setup_row->add_child(provider_ui.model_setup_action);

	chat_ui.empty = memnew(VBoxContainer);
	chat_ui.empty->set_name(kChatEmpty);
	chat_ui.empty->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_ui.empty->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chat_ui.empty->set_alignment(BoxContainer::ALIGNMENT_CENTER);
	chat_ui.empty->add_theme_constant_override("separation", 4);
	ctx.chat_body->add_child(chat_ui.empty);

	// The mockup gives the first screen a focal point instead of another gray
	// paragraph. A rounded badge carries the product color; the four prompt
	// cards below each get their own semantic accent so the panel reads as a
	// cockpit rather than a settings list.
	PanelContainer *empty_badge = memnew(PanelContainer);
	empty_badge->set_name(kChatEmptyBadge);
	empty_badge->set_custom_minimum_size(Size2(56, 56));
	empty_badge->set_h_size_flags(Control::SIZE_SHRINK_CENTER);
	Ref<StyleBoxFlat> empty_badge_style = _agent_stylebox(
			Color(0.13f, 0.19f, 0.28f), Color(0.32f, 0.52f, 0.80f), 28, 0, 1);
	empty_badge->add_theme_style_override("panel", empty_badge_style);
	chat_ui.empty->add_child(empty_badge);

	Label *empty_badge_text = memnew(Label);
	empty_badge_text->set_text("AI");
	empty_badge_text->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	empty_badge_text->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
	empty_badge_text->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	empty_badge_text->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	empty_badge_text->set_theme_type_variation(ui_theme_variants::font_size_variation(18));
	empty_badge_text->add_theme_color_override("font_color", kInfoBlueLight);
	empty_badge->add_child(empty_badge_text);

	Label *empty_title = memnew(Label);
	empty_title->set_text(TTR("Start with the Current Project"));
	empty_title->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	empty_title->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 22));
	chat_ui.empty->add_child(empty_title);

	Label *empty_hint = memnew(Label);
	empty_hint->set_text(TTR("I can read scenes, edit scripts, run the game, and leave changes and verification as cards."));
	empty_hint->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	empty_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	empty_hint->set_custom_minimum_size(Size2(0, 0));
	empty_hint->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	empty_hint->add_theme_color_override("font_color", Color(0.70f, 0.74f, 0.80f));
	chat_ui.empty->add_child(empty_hint);

	Label *empty_examples = memnew(Label);
	empty_examples->set_text(TTR("Ready | Pick an action or describe the gameplay you want."));
	empty_examples->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	empty_examples->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	empty_examples->set_custom_minimum_size(Size2(0, 0));
	empty_examples->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	empty_examples->add_theme_color_override("font_color", Color(0.48f, 0.78f, 0.56f));
	chat_ui.empty->add_child(empty_examples);

	GridContainer *empty_grid = memnew(GridContainer);
	empty_grid->set_name(kChatEmptyGrid);
	empty_grid->set_columns(2);
	empty_grid->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	empty_grid->set_custom_minimum_size(Size2(0, 0));
	empty_grid->add_theme_constant_override("h_separation", 10);
	empty_grid->add_theme_constant_override("v_separation", 10);
	chat_ui.empty->add_child(empty_grid);

	const String chip_titles[] = { TTR("What Is Wrong with the Scene"), TTR("Script Error"), TTR("Add Gameplay"), TTR("Run and See") };
	const String chip_hints[] = { TTR("Nodes / Signals / References"), TTR("Reproduce / Locate / Fix"), TTR("Player / Goal / Win Condition"), TTR("Logs / FPS / Screenshots") };
	const char *chip_icons[] = { "Node3D", "Script", "Play", "Camera3D" };
	const bool custom_atmosphere = EditorAtmosphere::current_style() != "graphite";
	const float chip_tint = custom_atmosphere ? 0.03f : 0.05f;
	const float chip_border = custom_atmosphere ? 0.16f : 0.16f;
	for (int i = 0; i < 4; i++) {
		const Color accent = _agent_chip_accent(i);
		PanelContainer *chip = memnew(PanelContainer);
		chip->set_name("ChatEmptyChip" + itos(i));
		chip->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		chip->set_custom_minimum_size(Size2(0, 64));
		chip->add_theme_style_override("panel",
				_agent_stylebox(_agent_tinted_surface(accent, chip_tint),
						_agent_tinted_border(accent, chip_border), 0, 10, 1));
		chip->set_mouse_filter(Control::MOUSE_FILTER_STOP);
		chip->set_focus_mode(Control::FOCUS_ALL);
		chip->set_tooltip_text(TTR("Fill in a request with the current project context"));
		chip->connect("gui_input", callable_mp(this, &AgentDock::_on_chat_empty_chip_input).bind(i));
		chip->connect("mouse_entered", callable_mp(this, &AgentDock::_set_chat_empty_chip_hover).bind(chip, true, i));
		chip->connect("mouse_exited", callable_mp(this, &AgentDock::_set_chat_empty_chip_hover).bind(chip, false, i));
		empty_grid->add_child(chip);

		HBoxContainer *chip_row = memnew(HBoxContainer);
		chip_row->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		chip_row->set_theme_type_variation(ui_theme_variants::gap_variation(8));
		chip_row->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		chip->add_child(chip_row);

		ColorRect *stripe = memnew(ColorRect);
		stripe->set_custom_minimum_size(Size2(3, 0));
		stripe->set_color(accent);
		stripe->set_v_size_flags(Control::SIZE_EXPAND_FILL);
		stripe->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		chip_row->add_child(stripe);

		Ref<Texture2D> chip_icon = _editor_icon(String::utf8(chip_icons[i]));
		if (chip_icon.is_valid()) {
			TextureRect *icon_rect = memnew(TextureRect);
			icon_rect->set_texture(chip_icon);
			icon_rect->set_custom_minimum_size(Size2(18, 18));
			icon_rect->set_stretch_mode(TextureRect::STRETCH_KEEP_ASPECT_CENTERED);
			icon_rect->set_modulate(accent);
			icon_rect->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
			icon_rect->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
			chip_row->add_child(icon_rect);
		}

		VBoxContainer *chip_box = memnew(VBoxContainer);
		chip_box->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		chip_box->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
		chip_box->set_theme_type_variation(ui_theme_variants::gap_variation(1));
		chip_box->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		chip_row->add_child(chip_box);

		Label *chip_title = memnew(Label);
		chip_title->set_text(chip_titles[i]);
		chip_title->set_clip_text(true);
		chip_title->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		chip_title->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 15));
		chip_title->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		chip_box->add_child(chip_title);

		Label *chip_hint = memnew(Label);
		chip_hint->set_text(chip_hints[i]);
		chip_hint->set_clip_text(true);
		chip_hint->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		chip_hint->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
		chip_hint->add_theme_color_override("font_color", Color(0.64f, 0.68f, 0.75f));
		chip_hint->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		chip_box->add_child(chip_hint);
	}

	chat_ui.cards_margin = memnew(MarginContainer);
	chat_ui.cards_margin->set_name(kChatCardsMargin);
	chat_ui.cards_margin->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_ui.cards_margin->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chat_ui.cards_margin->add_theme_constant_override("margin_left", 14);
	chat_ui.cards_margin->add_theme_constant_override("margin_right", 14);
	chat_ui.cards_margin->add_theme_constant_override("margin_top", 14);
	chat_ui.cards_margin->add_theme_constant_override("margin_bottom", 0);
	chat_ui.cards_margin->set_visible(false);
	ctx.chat_body->add_child(chat_ui.cards_margin);

	// The preview is a compact inspector below the transcript: type badge,
	// one metadata line, then a framed image stage. It never replaces the
	// conversation, and the splitter above it can be dragged for a larger view.
	artifact_ui.preview = memnew(PanelContainer);
	artifact_ui.preview->set_name(kArtifactPreviewPanel);
	artifact_ui.preview->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	artifact_ui.preview->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	artifact_ui.preview->set_visible(false);
	Ref<StyleBoxFlat> artifact_preview_style = _agent_stylebox_unique(
			Color(0.055f, 0.075f, 0.112f), Color(0.28f, 0.52f, 0.82f, 0.48f), 8, 9, 1);
	artifact_preview_style->set_border_width(SIDE_LEFT, 3);
	artifact_ui.preview->add_theme_style_override("panel", artifact_preview_style);
}

void AgentDock::_build_artifact_preview(DockBuildCtx &ctx) {
	chat_ui.split->add_child(artifact_ui.preview);

	VBoxContainer *artifact_preview_box = memnew(VBoxContainer);
	artifact_preview_box->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	artifact_ui.preview->add_child(artifact_preview_box);

	HBoxContainer *artifact_preview_head = memnew(HBoxContainer);
	artifact_preview_head->set_theme_type_variation(ui_theme_variants::gap_variation(7));
	artifact_preview_box->add_child(artifact_preview_head);

	artifact_ui.preview_kind = _make_artifact_badge(String());
	artifact_preview_head->add_child(artifact_ui.preview_kind);

	artifact_ui.preview_title = memnew(Label);
	artifact_ui.preview_title->set_name(kArtifactPreviewTitle);
	artifact_ui.preview_title->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	artifact_ui.preview_title->set_clip_text(true);
	artifact_ui.preview_title->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	artifact_ui.preview_title->set_theme_type_variation(ui_theme_variants::font_size_variation(15));
	artifact_ui.preview_title->add_theme_color_override("font_color", Color(0.82f, 0.92f, 1.0f));
	artifact_preview_head->add_child(artifact_ui.preview_title);

	artifact_ui.preview_reveal = memnew(Button);
	artifact_ui.preview_reveal->set_name(kArtifactPreviewReveal);
	artifact_ui.preview_reveal->set_text(TTR("Reveal"));
	artifact_ui.preview_reveal->set_focus_mode(Control::FOCUS_ALL);
	artifact_ui.preview_reveal->set_flat(true);
	artifact_ui.preview_reveal->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	artifact_ui.preview_reveal->set_tooltip_text(TTR("Reveal this file in the FileSystem panel"));
	artifact_ui.preview_reveal->connect("pressed", callable_mp(this, &AgentDock::_reveal_current_artifact));
	artifact_preview_head->add_child(artifact_ui.preview_reveal);

	artifact_ui.preview_expand = memnew(Button);
	artifact_ui.preview_expand->set_name(kArtifactPreviewExpand);
	artifact_ui.preview_expand->set_text(TTR("Expand"));
	artifact_ui.preview_expand->set_focus_mode(Control::FOCUS_ALL);
	artifact_ui.preview_expand->set_flat(true);
	artifact_ui.preview_expand->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	artifact_ui.preview_expand->set_tooltip_text(TTR("Show the image at full panel height; the conversation returns when you collapse it"));
	artifact_ui.preview_expand->connect("pressed", callable_mp(this, &AgentDock::_toggle_artifact_expanded));
	artifact_preview_head->add_child(artifact_ui.preview_expand);

	Button *artifact_preview_close = memnew(Button);
	artifact_preview_close->set_name(kArtifactPreviewClose);
	artifact_preview_close->set_text(TTR("Close"));
	artifact_preview_close->set_focus_mode(Control::FOCUS_ALL);
	artifact_preview_close->set_flat(true);
	artifact_preview_close->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	artifact_preview_close->connect("pressed", callable_mp(this, &AgentDock::_hide_artifact_preview));
	artifact_preview_head->add_child(artifact_preview_close);

	artifact_ui.preview_meta = memnew(Label);
	artifact_ui.preview_meta->set_name(kArtifactPreviewMeta);
	artifact_ui.preview_meta->set_clip_text(true);
	artifact_ui.preview_meta->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	artifact_ui.preview_meta->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	artifact_preview_box->add_child(artifact_ui.preview_meta);

	artifact_ui.preview_path = memnew(Label);
	artifact_ui.preview_path->set_name(kArtifactPreviewPath);
	artifact_ui.preview_path->set_visible(false);
	artifact_ui.preview_path->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	artifact_ui.preview_path->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	artifact_preview_box->add_child(artifact_ui.preview_path);

	PanelContainer *artifact_preview_stage = memnew(PanelContainer);
	artifact_preview_stage->set_name(kArtifactPreviewStage);
	artifact_preview_stage->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	artifact_preview_stage->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	Ref<StyleBoxFlat> artifact_stage_style = _agent_stylebox(
			Color(0.022f, 0.032f, 0.052f), Color(0.26f, 0.42f, 0.64f, 0.28f), 6, 4, 1);
	artifact_preview_stage->add_theme_style_override("panel", artifact_stage_style);
	artifact_preview_stage->set_custom_minimum_size(Size2(0, 104));
	artifact_preview_box->add_child(artifact_preview_stage);

	Control *artifact_preview_image_frame = memnew(Control);
	artifact_preview_image_frame->set_name(kArtifactPreviewImageFrame);
	artifact_preview_image_frame->set_custom_minimum_size(Size2(0, 144));
	artifact_preview_image_frame->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	artifact_preview_image_frame->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	artifact_preview_image_frame->set_clip_contents(true);
	artifact_preview_image_frame->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	artifact_preview_stage->add_child(artifact_preview_image_frame);

	artifact_ui.preview_image = memnew(TextureRect);
	artifact_ui.preview_image->set_name(kArtifactPreviewImage);
	artifact_ui.preview_image->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	artifact_ui.preview_image->set_expand_mode(TextureRect::EXPAND_IGNORE_SIZE);
	artifact_ui.preview_image->set_stretch_mode(TextureRect::STRETCH_KEEP_ASPECT_CENTERED);
	artifact_ui.preview_image->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	artifact_preview_image_frame->add_child(artifact_ui.preview_image);

	chat_ui.cards = memnew(VBoxContainer);
	chat_ui.cards->set_name(kChatCards);
	chat_ui.cards->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_ui.cards->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chat_ui.cards->add_theme_constant_override("separation", 16);
	chat_ui.cards_margin->add_child(chat_ui.cards);

	// G220: an approval is part of the conversation, not a pinned form below it.
	// Keep the legacy ApprovalCard node for compatibility, but render this card
	// in the transcript flow with outcome language and a human-readable summary.
	flow_ui.approval_card = memnew(PanelContainer);
	flow_ui.approval_card->set_name(kChatApprovalCard);
	Ref<StyleBoxFlat> flow_approval_style = _agent_stylebox_unique(
			Color(0.24f, 0.19f, 0.10f), Color(0.65f, 0.48f, 0.20f), 8, 10, 1);
	flow_approval_style->set_border_width(SIDE_LEFT, 3);
	flow_ui.approval_card->add_theme_style_override("panel", flow_approval_style);
	flow_ui.approval_card->set_v_size_flags(Control::SIZE_SHRINK_BEGIN);
	flow_ui.approval_card->set_visible(false);
	chat_ui.cards_margin->add_child(flow_ui.approval_card);

	VBoxContainer *flow_approval_box = memnew(VBoxContainer);
	flow_approval_box->set_name(kChatApprovalBox);
	flow_approval_box->set_theme_type_variation(ui_theme_variants::gap_variation(5));
	flow_ui.approval_card->add_child(flow_approval_box);

	HBoxContainer *flow_approval_head = memnew(HBoxContainer);
	flow_approval_head->set_theme_type_variation(ui_theme_variants::gap_variation(6));
	flow_approval_box->add_child(flow_approval_head);

	flow_ui.approval_title = memnew(Label);
	flow_ui.approval_title->set_name(kChatApprovalTitle);
	flow_ui.approval_title->set_text(TTR("Waiting for Your Approval"));
	flow_ui.approval_title->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	flow_ui.approval_title->set_theme_type_variation(ui_theme_variants::font_size_variation(15));
	flow_ui.approval_title->add_theme_color_override("font_color", kWarnGoldLight);
	flow_approval_head->add_child(flow_ui.approval_title);

	flow_ui.approval_meta = memnew(Label);
	flow_ui.approval_meta->set_name(kChatApprovalMeta);
	flow_ui.approval_meta->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	flow_ui.approval_meta->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	flow_ui.approval_meta->add_theme_color_override("font_color", Color(0.86f, 0.76f, 0.55f));
	flow_approval_box->add_child(flow_ui.approval_meta);

	Label *flow_detail_label = memnew(Label);
	flow_detail_label->set_name(kChatApprovalDetail);
	flow_detail_label->set_text(TTR("Runs after approval; write tools write directly to project files."));
	flow_detail_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	flow_detail_label->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
	flow_approval_box->add_child(flow_detail_label);
	this->flow_ui.approval_detail = flow_detail_label;

	HBoxContainer *flow_approval_buttons = memnew(HBoxContainer);
	flow_approval_buttons->set_name(kChatApprovalButtons);
	flow_approval_buttons->set_theme_type_variation(ui_theme_variants::gap_variation(5));
	flow_approval_box->add_child(flow_approval_buttons);

	flow_ui.approval_allow = memnew(Button);
	flow_ui.approval_allow->set_name(kChatApprovalAllow);
	flow_ui.approval_allow->set_text(TTR("Allow Once"));
	flow_ui.approval_allow->set_focus_mode(Control::FOCUS_ALL);
	flow_ui.approval_allow->add_theme_color_override("font_color", kAgentGreen);
	flow_ui.approval_allow->add_theme_style_override("normal",
			_agent_stylebox(kOkGreenBg, kOkGreenDeep, 4, 7, 1));
	flow_ui.approval_allow->add_theme_style_override("hover",
			_agent_stylebox(kOkGreenBgAlt, kAgentGreen, 4, 7, 1));
	flow_ui.approval_allow->connect("pressed", callable_mp(this, &AgentDock::_approve_chat));
	flow_approval_buttons->add_child(flow_ui.approval_allow);

	flow_ui.approval_allow_always = memnew(Button);
	flow_ui.approval_allow_always->set_name(kChatApprovalAllowAlways);
	flow_ui.approval_allow_always->set_text(TTR("Always Allow"));
	flow_ui.approval_allow_always->set_focus_mode(Control::FOCUS_ALL);
	flow_ui.approval_allow_always->add_theme_color_override("font_color", kAgentGreen);
	flow_ui.approval_allow_always->add_theme_style_override("normal",
			_agent_stylebox(kOkGreenBg, kOkGreenDeep, 4, 7, 1));
	flow_ui.approval_allow_always->add_theme_style_override("hover",
			_agent_stylebox(kOkGreenBgAlt, kAgentGreen, 4, 7, 1));
	flow_ui.approval_allow_always->set_tooltip_text(TTR("Remember this tool for this chat and skip approval next time"));
	flow_ui.approval_allow_always->connect("pressed", callable_mp(this, &AgentDock::_approve_chat_always));
	flow_approval_buttons->add_child(flow_ui.approval_allow_always);

	flow_ui.approval_reject = memnew(Button);
	flow_ui.approval_reject->set_name(kChatApprovalReject);
	flow_ui.approval_reject->set_text(TTR("Reject"));
	flow_ui.approval_reject->set_focus_mode(Control::FOCUS_ALL);
	flow_ui.approval_reject->add_theme_color_override("font_color", kAgentRed);
	flow_ui.approval_reject->add_theme_style_override("normal",
			_agent_stylebox(Color(0.17f, 0.10f, 0.10f), Color(0.62f, 0.28f, 0.28f), 4, 7, 1));
	flow_ui.approval_reject->add_theme_style_override("hover",
			_agent_stylebox(Color(0.26f, 0.13f, 0.13f), kAgentRed, 4, 7, 1));
	flow_ui.approval_reject->connect("pressed", callable_mp(this, &AgentDock::_reject_chat));
	flow_approval_buttons->add_child(flow_ui.approval_reject);

	chat_ui.view = memnew(RichTextLabel);
	chat_ui.view->set_name(kChatLog);
	chat_ui.view->set_selection_enabled(true);
	chat_ui.view->set_fit_content(true);
	chat_ui.view->set_scroll_active(false);
	chat_ui.view->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	chat_ui.view->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chat_ui.view->set_visible(false);
}

} // namespace agent

#endif // TOOLS_ENABLED
