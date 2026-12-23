/**************************************************************************/
/*  agent_dock_construct_chat_bars.cpp                                    */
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

void AgentDock::_build_approval_surfaces(DockBuildCtx &ctx) {
	ctx.chat_body->add_child(chat_ui.view);

	chat_ui.status = memnew(Label);
	chat_ui.status->set_name(kChatStatus);
	chat_ui.status->set_text(TTR("No model configured. Open Settings to set the endpoint, model name, and API key."));
	chat_ui.status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	chat_ui.status->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 14));
	ctx.chat_body->add_child(chat_ui.status);

	PanelContainer *approval_card_panel = memnew(PanelContainer);
	approval_card_panel->set_name(kApprovalCard);
	Ref<StyleBoxFlat> approval_style = _agent_stylebox(
			Color(0.22f, 0.17f, 0.09f), Color(0.58f, 0.42f, 0.18f), 6, 8, 1);
	approval_card_panel->add_theme_style_override("panel", approval_style);
	approval_card_panel->set_visible(false);
	ctx.chat_main->add_child(approval_card_panel);
	approval_ui.card = approval_card_panel;

	HBoxContainer *approval_box = memnew(HBoxContainer);
	approval_box->set_name(kApprovalRow);
	approval_box->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	approval_card_panel->add_child(approval_box);
	approval_ui.row = approval_box;

	approval_ui.label = memnew(Label);
	approval_ui.label->set_name(kApprovalText);
	approval_ui.label->set_text(TTR("Waiting for Approval"));
	approval_ui.label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	approval_ui.label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	approval_ui.label->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	approval_ui.label->set_modulate(kWarnGold);
	approval_ui.row->add_child(approval_ui.label);

	approval_ui.approve = memnew(Button);
	approval_ui.approve->set_name(kApprovalAllow);
	approval_ui.approve->set_text(TTR("Allow"));
	approval_ui.approve->set_focus_mode(Control::FOCUS_ALL);
	approval_ui.approve->connect("pressed", callable_mp(this, &AgentDock::_approve_chat));
	approval_ui.row->add_child(approval_ui.approve);

	approval_ui.reject = memnew(Button);
	approval_ui.reject->set_name(kApprovalReject);
	approval_ui.reject->set_text(TTR("Reject"));
	approval_ui.reject->set_focus_mode(Control::FOCUS_ALL);
	approval_ui.reject->connect("pressed", callable_mp(this, &AgentDock::_reject_chat));
	approval_ui.row->add_child(approval_ui.reject);

	approval_ui.allow_always = memnew(Button);
	approval_ui.allow_always->set_name(kApprovalAllowAlways);
	approval_ui.allow_always->set_text(TTR("Always Allow"));
	approval_ui.allow_always->set_focus_mode(Control::FOCUS_ALL);
	approval_ui.allow_always->set_tooltip_text(TTR("Remember this tool for this chat and skip approval next time"));
	approval_ui.allow_always->connect("pressed", callable_mp(this, &AgentDock::_approve_chat_always));
	approval_ui.row->add_child(approval_ui.allow_always);

	approval_ui.reject_always = memnew(Button);
	approval_ui.reject_always->set_name(kApprovalRejectAlways);
	approval_ui.reject_always->set_text(TTR("Always Reject"));
	approval_ui.reject_always->set_focus_mode(Control::FOCUS_ALL);
	approval_ui.reject_always->set_tooltip_text(TTR("Remember this tool for this chat and reject it automatically next time"));
	approval_ui.reject_always->connect("pressed", callable_mp(this, &AgentDock::_reject_chat_always));
	approval_ui.row->add_child(approval_ui.reject_always);

	approval_ui.preferences = memnew(Label);
	approval_ui.preferences->set_name(kApprovalPreferences);
	approval_ui.preferences->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	approval_ui.preferences->set_theme_type_variation(ui_theme_variants::font_size_variation(13));
	approval_ui.preferences->add_theme_color_override("font_color", Color(0.65f, 0.75f, 0.85f));

	profile_ui.preference_panel = memnew(VBoxContainer);
	profile_ui.preference_panel->set_name(kPreferencePanel);
	profile_ui.preference_panel->add_theme_constant_override("separation", 2);
	profile_ui.preference_panel->set_visible(true);

	profile_ui.preference_list = memnew(ItemList);
	profile_ui.preference_list->set_name(kPreferenceList);
	profile_ui.preference_list->set_custom_minimum_size(Size2(0, 56));
	profile_ui.preference_list->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	profile_ui.preference_panel->add_child(profile_ui.preference_list);

	HBoxContainer *preference_actions = memnew(HBoxContainer);
	preference_actions->set_name(kPreferenceActions);
	preference_actions->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	profile_ui.preference_panel->add_child(preference_actions);

	profile_ui.preference_remove = memnew(Button);
	profile_ui.preference_remove->set_name(kPreferenceRemove);
	profile_ui.preference_remove->set_text(TTR("Remove Selected"));
	profile_ui.preference_remove->set_focus_mode(Control::FOCUS_ALL);
	profile_ui.preference_remove->set_tooltip_text(TTR("Remove this tool's allow or deny preference in this chat"));
	profile_ui.preference_remove->connect("pressed", callable_mp(this, &AgentDock::_remove_preference));
	preference_actions->add_child(profile_ui.preference_remove);

	profile_ui.preference_clear = memnew(Button);
	profile_ui.preference_clear->set_name(kPreferenceClear);
	profile_ui.preference_clear->set_text(TTR("Clear Preferences"));
	profile_ui.preference_clear->set_focus_mode(Control::FOCUS_ALL);
	profile_ui.preference_clear->set_tooltip_text(TTR("Clear all tool preferences in this chat"));
	profile_ui.preference_clear->connect("pressed", callable_mp(this, &AgentDock::_clear_preferences));
	preference_actions->add_child(profile_ui.preference_clear);

	// Approval preferences are a settings surface, not a permanent transcript
	// row. Keep the controls in a popup opened from the header ⋯ menu.
	profile_ui.preference_popup = memnew(PopupPanel);
	profile_ui.preference_popup->set_name(kPreferencePopup);
	// A fixed 400x260 settings popup: without this, the first popup_centered()
	// clamps to the hidden body's full-height cached minimum (820px).
	profile_ui.preference_popup->set_wrap_controls(false);
	ctx.chat_body->add_child(profile_ui.preference_popup);

	VBoxContainer *preference_popup_body = memnew(VBoxContainer);
	preference_popup_body->set_name(kPreferencePopupBody);
	preference_popup_body->set_custom_minimum_size(Size2(360, 40));
	preference_popup_body->set_theme_type_variation(ui_theme_variants::gap_variation(6));
	profile_ui.preference_popup->add_child(preference_popup_body);

	Label *preference_title = memnew(Label);
	preference_title->set_text(TTR("Approval Preferences"));
	preference_title->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 15));
	preference_popup_body->add_child(preference_title);

	Label *preference_hint = memnew(Label);
	preference_hint->set_text(TTR("Tool-level allow or deny preferences for this chat; the permission tier is unchanged."));
	preference_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	preference_hint->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	preference_popup_body->add_child(preference_hint);

	preference_popup_body->add_child(approval_ui.preferences);
	preference_popup_body->add_child(profile_ui.preference_panel);

	approval_ui.batch_row = memnew(HBoxContainer);
	approval_ui.batch_row->set_name(kApprovalBatchRow);
	approval_ui.batch_row->add_theme_constant_override("separation", 4);
	approval_ui.batch_row->set_visible(false);
	ctx.chat_main->add_child(approval_ui.batch_row);

	approval_ui.batch_label = memnew(Label);
	approval_ui.batch_label->set_name(kApprovalBatchText);
	approval_ui.batch_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	approval_ui.batch_label->set_theme_type_variation(ui_theme_variants::font_size_variation(13));
	approval_ui.batch_label->set_modulate(Color(1, 0.75f, 0.35f));
	approval_ui.batch_row->add_child(approval_ui.batch_label);

	approval_ui.allow_all = memnew(Button);
	approval_ui.allow_all->set_name(kApprovalAllowAll);
	approval_ui.allow_all->set_text(TTR("Allow All"));
	approval_ui.allow_all->set_focus_mode(Control::FOCUS_ALL);
	approval_ui.allow_all->set_tooltip_text(TTR("Approve all pending tool calls in every chat"));
	approval_ui.allow_all->connect("pressed", callable_mp(this, &AgentDock::_approve_all_chats));
	approval_ui.batch_row->add_child(approval_ui.allow_all);

	approval_ui.reject_all = memnew(Button);
	approval_ui.reject_all->set_name(kApprovalRejectAll);
	approval_ui.reject_all->set_text(TTR("Reject All"));
	approval_ui.reject_all->set_focus_mode(Control::FOCUS_ALL);
	approval_ui.reject_all->set_tooltip_text(TTR("Reject all pending tool calls in every chat"));
	approval_ui.reject_all->connect("pressed", callable_mp(this, &AgentDock::_reject_all_chats));
	approval_ui.batch_row->add_child(approval_ui.reject_all);

	approval_ui.row->set_visible(false);
}

void AgentDock::_build_chat_model_bar(DockBuildCtx &ctx) {
	HBoxContainer *chat_model_bar = memnew(HBoxContainer);
	chat_model_bar->set_name(kChatModelBar);
	chat_model_bar->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	ctx.chat_main->add_child(chat_model_bar);

	Label *chat_model_caption = memnew(Label);
	chat_model_caption->set_text(TTR("Model"));
	chat_model_caption->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
	chat_model_bar->add_child(chat_model_caption);

	chat_ui.model_button = memnew(Button);
	chat_ui.model_button->set_name(kChatModelButton);
	chat_ui.model_button->set_text(TTR("Model: Not Configured"));
	chat_ui.model_button->set_flat(true);
	chat_ui.model_button->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	chat_ui.model_button->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_ui.model_button->set_tooltip_text(TTR("Switch the model for this chat; new chats reuse the last choice"));
	chat_ui.model_button->connect("pressed", callable_mp(this, &AgentDock::_open_chat_model_popup));
	chat_model_bar->add_child(chat_ui.model_button);
	// G199: the model picker belongs in the composer toolbar, not on its own
	// row above the input. The row stays as a stable parent until the composer
	// exists, then the button is reparented and the row hidden.
	chat_model_bar->set_visible(false);

	chat_ui.model_popup = memnew(PanelContainer);
	chat_ui.model_popup->set_name(kChatModelPopup);
	chat_ui.model_popup->set_visible(false);
	chat_ui.model_popup->set_z_index(100);
	chat_ui.model_popup->set_clip_contents(true);
	Ref<StyleBoxFlat> model_popup_style = _agent_stylebox_unique(
			kPanelDeep, kSelectionWash, 12, 4, 1);
	model_popup_style->set_corner_radius_all(12);
	model_popup_style->set_shadow_color(kScrim);
	model_popup_style->set_shadow_size(14);
	chat_ui.model_popup->add_theme_style_override("panel", model_popup_style);
	ctx.model_popup_box = memnew(VBoxContainer);
	ctx.model_popup_box->set_theme_type_variation(ui_theme_variants::gap_variation(2));
	chat_ui.model_popup->add_child(ctx.model_popup_box);

	// DSH ModelSelect root: two drill-in rows (Model / Effort). The model and
	// effort lists are panes in the same card, never separate popups.
	chat_ui.model_menu_root = memnew(VBoxContainer);
	chat_ui.model_menu_root->set_name(kChatModelMenuRoot);
	chat_ui.model_menu_root->add_theme_constant_override("separation", 2);
	ctx.model_popup_box->add_child(chat_ui.model_menu_root);

	Button *chat_model_menu_model = _make_agent_menu_row(TTR("Model"), TTR("Select model"), true, &chat_ui.model_menu_model_value);
	chat_model_menu_model->set_name(kChatModelMenuModel);
	chat_model_menu_model->connect("pressed", callable_mp(this, &AgentDock::_set_chat_model_menu_pane).bind(1));
	chat_ui.model_menu_root->add_child(chat_model_menu_model);

	Button *chat_model_menu_effort = _make_agent_menu_row(TTR("Effort"), TTR("Default"), true, &chat_ui.model_menu_effort_value);
	chat_model_menu_effort->set_name(kChatModelMenuEffort);
	chat_model_menu_effort->connect("pressed", callable_mp(this, &AgentDock::_set_chat_model_menu_pane).bind(2));
	chat_ui.model_menu_root->add_child(chat_model_menu_effort);
	chat_ui.model_menu_effort_row = chat_model_menu_effort;

	HSeparator *model_menu_separator = memnew(HSeparator);
	chat_ui.model_menu_root->add_child(model_menu_separator);

	chat_ui.manage_models = memnew(Button);
	chat_ui.manage_models->set_name(kChatManageModels);
	chat_ui.manage_models->set_text(TTR("Manage Models..."));
	chat_ui.manage_models->set_text_alignment(HORIZONTAL_ALIGNMENT_LEFT);
	chat_ui.manage_models->set_flat(false);
	chat_ui.manage_models->set_focus_mode(Control::FOCUS_ALL);
	chat_ui.manage_models->set_custom_minimum_size(Size2(0, 34));
	chat_ui.manage_models->add_theme_style_override("normal", _agent_menu_row_style(kTransparent));
	chat_ui.manage_models->add_theme_style_override("hover", _agent_menu_row_style(kWashA055));
	chat_ui.manage_models->add_theme_style_override("pressed", _agent_menu_row_style(kWashA09));
	chat_ui.manage_models->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 14));
	chat_ui.manage_models->set_tooltip_text(TTR("Open provider settings to fetch the model catalog or add a model id manually"));
	chat_ui.manage_models->connect("pressed", callable_mp(this, &AgentDock::_open_models_from_chat));
	chat_ui.model_menu_root->add_child(chat_ui.manage_models);

	// Model pane: a back row, a compact search, then provider-grouped models.
	chat_ui.model_menu_models = memnew(VBoxContainer);
	chat_ui.model_menu_models->set_name(kChatModelMenuModels);
	chat_ui.model_menu_models->set_visible(false);
	chat_ui.model_menu_models->add_theme_constant_override("separation", 4);
	ctx.model_popup_box->add_child(chat_ui.model_menu_models);

	HBoxContainer *model_pane_head = memnew(HBoxContainer);
	model_pane_head->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	chat_ui.model_menu_models->add_child(model_pane_head);

	Button *model_pane_back = memnew(Button);
	model_pane_back->set_name(kChatModelMenuBack);
	model_pane_back->set_text(String::utf8("‹"));
	model_pane_back->set_flat(true);
	model_pane_back->set_focus_mode(Control::FOCUS_ALL);
	model_pane_back->set_custom_minimum_size(Size2(kControlMd, kControlMd));
	model_pane_back->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 19));
	model_pane_back->set_tooltip_text(TTR("Back"));
	model_pane_back->connect("pressed", callable_mp(this, &AgentDock::_set_chat_model_menu_pane).bind(0));
	model_pane_head->add_child(model_pane_back);

	Label *model_pane_title = memnew(Label);
	model_pane_title->set_text(TTR("Models"));
	model_pane_title->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	model_pane_title->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 15));
	model_pane_head->add_child(model_pane_title);
}

void AgentDock::_build_chat_model_menu_panes(DockBuildCtx &ctx) {
	chat_ui.model_search = memnew(LineEdit);
	chat_ui.model_search->set_name(kChatModelSearch);
	chat_ui.model_search->set_placeholder(TTR("Search models..."));
	chat_ui.model_search->set_clear_button_enabled(true);
	chat_ui.model_search->set_custom_minimum_size(Size2(0, 30));
	chat_ui.model_search->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	chat_ui.model_search->connect("text_changed", callable_mp(this, &AgentDock::_on_chat_model_search_changed));
	chat_ui.model_search->connect("gui_input", callable_mp(this, &AgentDock::_on_chat_model_search_gui_input));
	chat_ui.model_menu_models->add_child(chat_ui.model_search);

	chat_ui.model_status = memnew(Label);
	chat_ui.model_status->set_name(kChatModelStatus);
	chat_ui.model_status->set_text(TTR("Choose from the current provider's catalog."));
	chat_ui.model_status->set_autowrap_mode(TextServer::AUTOWRAP_OFF);
	chat_ui.model_status->set_clip_text(true);
	chat_ui.model_status->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	chat_ui.model_status->set_custom_minimum_size(Size2(240, 0));
	chat_ui.model_status->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	chat_ui.model_menu_models->add_child(chat_ui.model_status);

	ScrollContainer *model_menu_scroll = memnew(ScrollContainer);
	model_menu_scroll->set_name(kChatModelMenuScroll);
	model_menu_scroll->set_custom_minimum_size(Size2(0, 176));
	model_menu_scroll->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	model_menu_scroll->set_horizontal_scroll_mode(ScrollContainer::SCROLL_MODE_DISABLED);
	model_menu_scroll->set_vertical_scroll_mode(ScrollContainer::SCROLL_MODE_AUTO);
	chat_ui.model_menu_models->add_child(model_menu_scroll);

	chat_ui.model_group_list = memnew(VBoxContainer);
	chat_ui.model_group_list->set_name(kChatModelGroupList);
	chat_ui.model_group_list->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_ui.model_group_list->add_theme_constant_override("separation", 1);
	model_menu_scroll->add_child(chat_ui.model_group_list);

	// Compatibility mirror for older probes and for the selection callbacks:
	// it is never shown, but it still owns the filtered catalog indices.
	chat_ui.model_list = memnew(ItemList);
	chat_ui.model_list->set_name(kChatModelList);
	chat_ui.model_list->set_visible(false);
	chat_ui.model_list->set_select_mode(ItemList::SELECT_SINGLE);
	chat_ui.model_list->connect("item_selected", callable_mp(this, &AgentDock::_on_chat_model_selected));
	chat_ui.model_menu_models->add_child(chat_ui.model_list);

	// Effort pane: the same drill-in geometry, with descriptions because
	// "auto / low / medium / high" alone does not tell a user what changes.
	chat_ui.model_menu_efforts = memnew(VBoxContainer);
	chat_ui.model_menu_efforts->set_name(kChatModelMenuEfforts);
	chat_ui.model_menu_efforts->set_visible(false);
	chat_ui.model_menu_efforts->add_theme_constant_override("separation", 2);
	ctx.model_popup_box->add_child(chat_ui.model_menu_efforts);

	HBoxContainer *effort_pane_head = memnew(HBoxContainer);
	effort_pane_head->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	chat_ui.model_menu_efforts->add_child(effort_pane_head);

	Button *effort_pane_back = memnew(Button);
	effort_pane_back->set_name(kChatEffortMenuBack);
	effort_pane_back->set_text(String::utf8("‹"));
	effort_pane_back->set_flat(true);
	effort_pane_back->set_focus_mode(Control::FOCUS_ALL);
	effort_pane_back->set_custom_minimum_size(Size2(kControlMd, kControlMd));
	effort_pane_back->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 19));
	effort_pane_back->set_tooltip_text(TTR("Back"));
	effort_pane_back->connect("pressed", callable_mp(this, &AgentDock::_set_chat_model_menu_pane).bind(0));
	effort_pane_head->add_child(effort_pane_back);

	Label *effort_pane_title = memnew(Label);
	effort_pane_title->set_text(TTR("Effort"));
	effort_pane_title->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	effort_pane_title->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 15));
	effort_pane_head->add_child(effort_pane_title);

	chat_ui.model_effort_list = memnew(VBoxContainer);
	chat_ui.model_effort_list->set_name(kChatModelEffortList);
	chat_ui.model_effort_list->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_ui.model_effort_list->add_theme_constant_override("separation", 1);
	chat_ui.model_menu_efforts->add_child(chat_ui.model_effort_list);

	// Backing controls kept for existing settings/callback code. The visible
	// effort rows forward their index here; programmatic select() emits nothing.
	chat_ui.reasoning_select = memnew(OptionButton);
	chat_ui.reasoning_select->set_name(kChatReasoningSelect);
	chat_ui.reasoning_select->set_visible(false);
	chat_ui.reasoning_select->add_item(TTR("Default"), 0);
	chat_ui.reasoning_select->set_item_metadata(0, "auto");
	chat_ui.reasoning_select->add_item(TTR("Low"), 1);
	chat_ui.reasoning_select->set_item_metadata(1, "low");
	chat_ui.reasoning_select->add_item(TTR("Medium"), 2);
	chat_ui.reasoning_select->set_item_metadata(2, "medium");
	chat_ui.reasoning_select->add_item(TTR("High"), 3);
	chat_ui.reasoning_select->set_item_metadata(3, "high");
	chat_ui.reasoning_select->connect("item_selected", callable_mp(this, &AgentDock::_on_chat_reasoning_selected));
	chat_ui.model_menu_efforts->add_child(chat_ui.reasoning_select);

	// dsh lists effort levels as plain names and leaves the provider default
	// unexplained in the menu; the hint only adds a second line of chrome.
	chat_ui.reasoning_hint = memnew(Label);
	chat_ui.reasoning_hint->set_name(kChatReasoningHint);
	chat_ui.reasoning_hint->set_visible(false);
	chat_ui.reasoning_hint->set_text(String());
	chat_ui.reasoning_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	chat_ui.reasoning_hint->set_custom_minimum_size(Size2(240, 0));
	chat_ui.reasoning_hint->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	chat_ui.model_menu_efforts->add_child(chat_ui.reasoning_hint);

	// A CanvasLayer keeps this overlay out of the dock's MarginContainer
	// layout, so it stays a compact floating card instead of stretching to
	// the full dock height.
}

void AgentDock::_build_chat_popups(DockBuildCtx &ctx) {
	CanvasLayer *model_popup_layer = memnew(CanvasLayer);
	model_popup_layer->set_layer(100);
	add_child(model_popup_layer);
	model_popup_layer->add_child(chat_ui.model_popup);

	// DSH ui-commands popupSelect: one card anchored to the composer that lists
	// the '/' catalog, filters it locally (the provider is never re-queried),
	// ranks plain-prefix matches first, and closes on Escape.
	chat_ui.command_popup = memnew(PanelContainer);
	chat_ui.command_popup->set_name(kChatCommandPopup);
	chat_ui.command_popup->set_visible(false);
	chat_ui.command_popup->set_z_index(120);
	chat_ui.command_popup->set_clip_contents(true);
	Ref<StyleBoxFlat> command_style = _agent_stylebox_unique(
			kPanelDeep, kSelectionWash, 12, 6, 1);
	command_style->set_corner_radius_all(12);
	command_style->set_shadow_color(kScrim);
	command_style->set_shadow_size(14);
	chat_ui.command_popup->add_theme_style_override("panel", command_style);
	VBoxContainer *command_box = memnew(VBoxContainer);
	command_box->set_theme_type_variation(ui_theme_variants::gap_variation(3));
	chat_ui.command_popup->add_child(command_box);

	Label *command_title = memnew(Label);
	command_title->set_name(kChatCommandTitle);
	command_title->set_text(TTR("Commands"));
	command_title->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
	command_box->add_child(command_title);

	chat_ui.command_rows = memnew(VBoxContainer);
	chat_ui.command_rows->set_name(kChatCommandRows);
	chat_ui.command_rows->add_theme_constant_override("separation", 1);
	command_box->add_child(chat_ui.command_rows);

	chat_ui.command_hint = memnew(Label);
	chat_ui.command_hint->set_name(kChatCommandHint);
	chat_ui.command_hint->set_text(TTR("Up/Down move, Enter run, Esc close"));
	chat_ui.command_hint->set_clip_text(true);
	chat_ui.command_hint->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	command_box->add_child(chat_ui.command_hint);

	model_popup_layer->add_child(chat_ui.command_popup);

	// DSH ui-reference: one '@' popup with a files section and a sessions
	// section. Picking a file inserts an '@path' mention at the caret; a folder
	// keeps the quote open so completion can descend one level.
	chat_ui.reference_popup = memnew(PanelContainer);
	chat_ui.reference_popup->set_name(kChatReferencePopup);
	chat_ui.reference_popup->set_visible(false);
	chat_ui.reference_popup->set_z_index(120);
	chat_ui.reference_popup->set_clip_contents(true);
	Ref<StyleBoxFlat> reference_style = _agent_stylebox_unique(
			kPanelDeep, kSelectionWash, 12, 6, 1);
	reference_style->set_corner_radius_all(12);
	reference_style->set_shadow_color(kScrim);
	reference_style->set_shadow_size(14);
	chat_ui.reference_popup->add_theme_style_override("panel", reference_style);
	VBoxContainer *reference_box = memnew(VBoxContainer);
	reference_box->set_theme_type_variation(ui_theme_variants::gap_variation(3));
	chat_ui.reference_popup->add_child(reference_box);

	Label *reference_title = memnew(Label);
	reference_title->set_name(kChatReferenceTitle);
	reference_title->set_text(TTR("Reference"));
	reference_title->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
	reference_box->add_child(reference_title);

	chat_ui.reference_rows = memnew(VBoxContainer);
	chat_ui.reference_rows->set_name(kChatReferenceRows);
	chat_ui.reference_rows->add_theme_constant_override("separation", 1);
	reference_box->add_child(chat_ui.reference_rows);

	Label *reference_hint = memnew(Label);
	reference_hint->set_name(kChatReferenceHint);
	reference_hint->set_text(TTR("Up/Down move, Enter insert, Esc close"));
	reference_hint->set_clip_text(true);
	reference_hint->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	reference_box->add_child(reference_hint);

	model_popup_layer->add_child(chat_ui.reference_popup);

	// DSH ui-jobs panel: one row per live job with a status dot, its label, the
	// status word and its progress. Local jobs are subagents, so progress is
	// steps taken rather than wall-clock time.
	chat_ui.jobs_popup = memnew(PanelContainer);
	chat_ui.jobs_popup->set_name(kChatJobsPopup);
	chat_ui.jobs_popup->set_visible(false);
	chat_ui.jobs_popup->set_z_index(120);
	chat_ui.jobs_popup->set_clip_contents(true);
	Ref<StyleBoxFlat> jobs_style = _agent_stylebox_unique(
			kPanelDeep, kSelectionWash, 12, 6, 1);
	jobs_style->set_corner_radius_all(12);
	jobs_style->set_shadow_color(kScrim);
	jobs_style->set_shadow_size(14);
	chat_ui.jobs_popup->add_theme_style_override("panel", jobs_style);
	VBoxContainer *jobs_box = memnew(VBoxContainer);
	jobs_box->set_theme_type_variation(ui_theme_variants::gap_variation(3));
	chat_ui.jobs_popup->add_child(jobs_box);

	Label *jobs_title = memnew(Label);
	jobs_title->set_text(TTR("Background work"));
	jobs_title->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
	jobs_box->add_child(jobs_title);

	chat_ui.jobs_rows = memnew(VBoxContainer);
	chat_ui.jobs_rows->set_name(kChatJobsRows);
	chat_ui.jobs_rows->add_theme_constant_override("separation", 1);
	jobs_box->add_child(chat_ui.jobs_rows);

	model_popup_layer->add_child(chat_ui.jobs_popup);

	// G199 changes summary: files the model has actually written in this chat.
	// It points at the review view; it does not pretend to be a revertable
	// transaction, which is reserved for the explicit patch preview below.
}

void AgentDock::_build_chat_status_bars(DockBuildCtx &ctx) {
	chat_ui.changes_bar = memnew(PanelContainer);
	chat_ui.changes_bar->set_name(kChatChangesBar);
	Ref<StyleBoxFlat> changes_style = _agent_stylebox_unique(
			Color(0.09f, 0.13f, 0.18f), Color(0.22f, 0.38f, 0.56f), 4, 4, 1);
	changes_style->set_border_width(SIDE_TOP, 2);
	chat_ui.changes_bar->add_theme_style_override("panel", changes_style);
	chat_ui.changes_bar->set_custom_minimum_size(Size2(0, 32));
	chat_ui.changes_bar->set_visible(false);
	ctx.chat_main->add_child(chat_ui.changes_bar);

	HBoxContainer *changes_row = memnew(HBoxContainer);
	changes_row->set_name(kChatChangesRow);
	changes_row->set_theme_type_variation(ui_theme_variants::gap_variation(6));
	chat_ui.changes_bar->add_child(changes_row);

	Label *changes_caption = memnew(Label);
	changes_caption->set_text(TTR("Pending Review"));
	changes_caption->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	changes_caption->add_theme_color_override("font_color", kAgentAccent);
	changes_row->add_child(changes_caption);

	chat_ui.changes_label = memnew(Label);
	chat_ui.changes_label->set_name(kChatChangesLabel);
	chat_ui.changes_label->set_h_size_flags(Control::SIZE_SHRINK_BEGIN);
	chat_ui.changes_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	chat_ui.changes_label->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 12));
	changes_row->add_child(chat_ui.changes_label);

	chat_ui.changes_detail = memnew(Label);
	chat_ui.changes_detail->set_name(kChatChangesDetail);
	chat_ui.changes_detail->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_ui.changes_detail->set_clip_text(true);
	chat_ui.changes_detail->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	chat_ui.changes_detail->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	changes_row->add_child(chat_ui.changes_detail);

	chat_ui.changes_review = memnew(Button);
	chat_ui.changes_review->set_name(kChatChangesReview);
	chat_ui.changes_review->set_text(TTR("View Changes"));
	chat_ui.changes_review->set_flat(true);
	chat_ui.changes_review->set_focus_mode(Control::FOCUS_ALL);
	chat_ui.changes_review->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	chat_ui.changes_review->add_theme_color_override("font_color", kInfoBlueMid);
	chat_ui.changes_review->set_tooltip_text(TTR("Locate the changed files in the editor"));
	chat_ui.changes_review->connect("pressed", callable_mp(this, &AgentDock::_review_changes_in_editor));
	changes_row->add_child(chat_ui.changes_review);

	chat_ui.changes_revert = memnew(Button);
	chat_ui.changes_revert->set_name(kChatChangesRevertAll);
	chat_ui.changes_revert->set_text(TTR("Revert All"));
	chat_ui.changes_revert->set_flat(true);
	chat_ui.changes_revert->set_focus_mode(Control::FOCUS_ALL);
	chat_ui.changes_revert->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	chat_ui.changes_revert->add_theme_color_override("font_color", kAgentRed);
	chat_ui.changes_revert->set_tooltip_text(TTR("Restore files written in this chat to their pre-write state; files changed afterward are skipped"));
	chat_ui.changes_revert->connect("pressed", callable_mp(this, &AgentDock::_revert_changes));
	changes_row->add_child(chat_ui.changes_revert);

	chat_ui.changes_keep = memnew(Button);
	chat_ui.changes_keep->set_name(kChatChangesKeepAll);
	chat_ui.changes_keep->set_text(TTR("Keep All"));
	chat_ui.changes_keep->set_flat(true);
	chat_ui.changes_keep->set_focus_mode(Control::FOCUS_ALL);
	chat_ui.changes_keep->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	chat_ui.changes_keep->add_theme_color_override("font_color", kOkGreenMutedAlt);
	chat_ui.changes_keep->set_tooltip_text(TTR("Confirm this round of changes is kept; you can still review them later"));
	chat_ui.changes_keep->connect("pressed", callable_mp(this, &AgentDock::_acknowledge_changes));
	changes_row->add_child(chat_ui.changes_keep);

	// G199 pending-changes bar. It is shown only when a diff preview is actually
	// waiting for a decision, so it is an action surface rather than decoration.
	chat_ui.pending_bar = memnew(PanelContainer);
	chat_ui.pending_bar->set_name(kPendingChangesBar);
	Ref<StyleBoxFlat> pending_style = _agent_stylebox_unique(
			Color(0.17f, 0.14f, 0.09f), Color(0.55f, 0.42f, 0.16f), 4, 4, 1);
	pending_style->set_border_width(SIDE_TOP, 2);
	chat_ui.pending_bar->add_theme_style_override("panel", pending_style);
	chat_ui.pending_bar->set_custom_minimum_size(Size2(0, 34));
	chat_ui.pending_bar->set_visible(false);
	ctx.chat_main->add_child(chat_ui.pending_bar);

	HBoxContainer *pending_row = memnew(HBoxContainer);
	pending_row->set_name(kPendingChangesRow);
	pending_row->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	chat_ui.pending_bar->add_child(pending_row);

	Label *pending_caption = memnew(Label);
	pending_caption->set_text(TTR("Pending Review"));
	pending_caption->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	pending_caption->add_theme_color_override("font_color", kAgentAmber);
	pending_row->add_child(pending_caption);

	chat_ui.pending_label = memnew(Label);
	chat_ui.pending_label->set_name(kPendingChangesLabel);
	chat_ui.pending_label->set_text(TTR("1 patch pending review"));
	chat_ui.pending_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_ui.pending_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	chat_ui.pending_label->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 12));
	pending_row->add_child(chat_ui.pending_label);

	chat_ui.pending_revert = memnew(Button);
	chat_ui.pending_revert->set_name(kPendingRevertAll);
	chat_ui.pending_revert->set_text(TTR("Revert All"));
	chat_ui.pending_revert->set_flat(true);
	chat_ui.pending_revert->set_focus_mode(Control::FOCUS_ALL);
	chat_ui.pending_revert->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	chat_ui.pending_revert->add_theme_color_override("font_color", kAgentRed);
	chat_ui.pending_revert->set_tooltip_text(TTR("Reject the current patch without writing to disk"));
	chat_ui.pending_revert->connect("pressed", callable_mp(this, &AgentDock::_reject_diff));
	pending_row->add_child(chat_ui.pending_revert);

	chat_ui.pending_keep = memnew(Button);
	chat_ui.pending_keep->set_name(kPendingKeepAll);
	chat_ui.pending_keep->set_text(TTR("Keep All"));
	chat_ui.pending_keep->set_flat(true);
	chat_ui.pending_keep->set_focus_mode(Control::FOCUS_ALL);
	chat_ui.pending_keep->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	chat_ui.pending_keep->add_theme_color_override("font_color", kOkGreenMutedAlt);
	chat_ui.pending_keep->set_tooltip_text(TTR("Accept the current patch and write it to disk"));
	chat_ui.pending_keep->connect("pressed", callable_mp(this, &AgentDock::_accept_diff));
	pending_row->add_child(chat_ui.pending_keep);

	// Team strip: the design's "several roles are working" line. It uses the
	// same roster data as the header badge but gets a full row so the running
	// and queued counts do not compete with the session title.
}

void AgentDock::_build_team_strip(DockBuildCtx &ctx) {
	chat_ui.team_strip = memnew(PanelContainer);
	chat_ui.team_strip->set_name(kChatTeamStrip);
	Ref<StyleBoxFlat> team_strip_style = _agent_stylebox_unique(Color(0.16f, 0.13f, 0.25f), Color(0.42f, 0.34f, 0.62f), 5, 5, 1);
	team_strip_style->set_border_width(SIDE_TOP, 1);
	chat_ui.team_strip->add_theme_style_override("panel", team_strip_style);
	chat_ui.team_strip->set_custom_minimum_size(Size2(0, 32));
	chat_ui.team_strip->set_visible(false);
	ctx.chat_main->add_child(chat_ui.team_strip);

	HBoxContainer *team_strip_row = memnew(HBoxContainer);
	team_strip_row->set_name(kChatTeamStripRow);
	team_strip_row->set_theme_type_variation(ui_theme_variants::gap_variation(6));
	chat_ui.team_strip->add_child(team_strip_row);

	Label *team_strip_dot = memnew(Label);
	team_strip_dot->set_text(String::utf8("◆"));
	team_strip_dot->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	team_strip_dot->add_theme_color_override("font_color", Color(0.68f, 0.62f, 1.0f));
	team_strip_row->add_child(team_strip_dot);

	chat_ui.team_strip_label = memnew(Label);
	chat_ui.team_strip_label->set_name(kChatTeamStripLabel);
	chat_ui.team_strip_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_ui.team_strip_label->set_clip_text(true);
	chat_ui.team_strip_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	chat_ui.team_strip_label->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	chat_ui.team_strip_label->add_theme_color_override("font_color", Color(0.82f, 0.78f, 1.0f));
	team_strip_row->add_child(chat_ui.team_strip_label);

	Button *team_strip_open = memnew(Button);
	team_strip_open->set_name(kChatTeamStripOpen);
	team_strip_open->set_text(TTR("Workbench >"));
	team_strip_open->set_flat(true);
	team_strip_open->set_focus_mode(Control::FOCUS_ALL);
	team_strip_open->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	team_strip_open->add_theme_color_override("font_color", Color(0.72f, 0.66f, 1.0f));
	team_strip_open->connect("pressed", callable_mp(this, &AgentDock::_open_workbench));
	team_strip_row->add_child(team_strip_open);

	chat_ui.composer = memnew(PanelContainer);
	chat_ui.composer->set_name(kChatComposer);
	Ref<StyleBoxFlat> composer_style = _agent_stylebox_unique(kAgentPanel, kAgentBorder, 14, 10, 1);
	// A soft elevated card that belongs to the chat surface. Each world's shape
	// rule still tightens or rounds it through _agent_stylebox().
	composer_style->set_shadow_color(kScrimSoft);
	composer_style->set_shadow_size(3);
	composer_style->set_shadow_offset(Vector2(0, 2));
	chat_ui.composer->add_theme_style_override("panel", composer_style);
	ctx.chat_main->add_child(chat_ui.composer);
}

} // namespace agent

#endif // TOOLS_ENABLED
