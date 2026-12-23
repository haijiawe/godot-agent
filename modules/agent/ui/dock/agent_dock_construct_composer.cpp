/**************************************************************************/
/*  agent_dock_construct_composer.cpp                                     */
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

void AgentDock::_build_composer_box(DockBuildCtx &ctx) {
	ctx.composer_box = memnew(VBoxContainer);
	ctx.composer_box->set_theme_type_variation(ui_theme_variants::gap_variation(6));
	chat_ui.composer->add_child(ctx.composer_box);

	// Vercel's chat UI only follows new tokens while the reader is already at
	// the bottom, and floats a way back when they are not. The button lives
	// just above the composer so it never scrolls out of reach.
	chat_ui.jump_row = memnew(HBoxContainer);
	chat_ui.jump_row->set_name(kChatJumpRow);
	chat_ui.jump_row->set_alignment(BoxContainer::ALIGNMENT_END);
	chat_ui.jump_row->set_visible(false);
	ctx.composer_box->add_child(chat_ui.jump_row);

	chat_ui.jump_latest = memnew(Button);
	chat_ui.jump_latest->set_name(kChatJumpLatest);
	chat_ui.jump_latest->set_text(String::utf8("Jump to latest"));
	chat_ui.jump_latest->set_focus_mode(Control::FOCUS_ALL);
	chat_ui.jump_latest->set_tooltip_text(String::utf8("Scroll the transcript to the newest message"));
	chat_ui.jump_latest->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	chat_ui.jump_latest->add_theme_color_override("font_hover_color", kAgentText);
	_agent_apply_outline_chip_styles(chat_ui.jump_latest, 0, 8);
	chat_ui.jump_latest->connect("pressed", callable_mp(this, &AgentDock::_jump_to_latest));
	chat_ui.jump_row->add_child(chat_ui.jump_latest);

	chat_ui.composer_attachments = memnew(VBoxContainer);
	chat_ui.composer_attachments->set_name(kComposerAttachments);
	chat_ui.composer_attachments->add_theme_constant_override("separation", 4);
	chat_ui.composer_attachments->set_visible(false);
	ctx.composer_box->add_child(chat_ui.composer_attachments);

	AgentComposerInput *composer_input = memnew(AgentComposerInput);
	chat_ui.input = composer_input;
	chat_ui.input->set_name(kChatInput);
	chat_ui.input->set_placeholder(TTR("Describe a gameplay task, / for actions, @ to reference nodes..."));
	chat_ui.input->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_ui.input->set_custom_minimum_size(Size2(0, 52));
	chat_ui.input->set_fit_content_height_enabled(true);
	chat_ui.input->set_line_wrapping_mode(TextEdit::LINE_WRAPPING_BOUNDARY);
	chat_ui.input->set_theme_type_variation(ui_theme_variants::font_size_variation(15));
	Ref<StyleBoxEmpty> composer_input_style;
	composer_input_style.instantiate();
	composer_input_style->set_content_margin(SIDE_LEFT, 6);
	composer_input_style->set_content_margin(SIDE_RIGHT, 6);
	composer_input_style->set_content_margin(SIDE_TOP, 4);
	composer_input_style->set_content_margin(SIDE_BOTTOM, 0);
	chat_ui.input->add_theme_style_override("normal", composer_input_style);
	chat_ui.input->add_theme_style_override("focus", composer_input_style);
	chat_ui.input->add_theme_style_override("read_only", composer_input_style);
	composer_input->set_submit_callable(callable_mp(this, &AgentDock::_send_chat));
	composer_input->set_command_callable(callable_mp(this, &AgentDock::_handle_composer_popup_key));
	chat_ui.input->connect("text_changed", callable_mp(this, &AgentDock::_on_chat_input_changed));
	ctx.composer_box->add_child(chat_ui.input);

	// DSH composer: the textarea is the card; a single bottom row carries the
	// tools on the left and the model / send cluster on the right. Anything
	// that reads like a settings form above the input is deliberately gone.
	ctx.composer_toolbar = memnew(HBoxContainer);
	ctx.composer_toolbar->set_name(kChatComposerToolbar);
	ctx.composer_toolbar->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	ctx.composer_box->add_child(ctx.composer_toolbar);

	// DSH ui-plan seat: a pill that exists only while the conversation plans,
	// and whose click is exactly the '/plan off' command.
	chat_ui.plan_chip = memnew(Button);
	chat_ui.plan_chip->set_name(kChatPlanChip);
	chat_ui.plan_chip->set_visible(false);
	chat_ui.plan_chip->set_text(TTR("Plan"));
	chat_ui.plan_chip->set_tooltip_text(TTR("Plan mode is on - click to turn off (/plan off)"));
	chat_ui.plan_chip->set_focus_mode(Control::FOCUS_ALL);
	chat_ui.plan_chip->set_clip_text(true);
	chat_ui.plan_chip->set_custom_minimum_size(Size2(0, 22));
	chat_ui.plan_chip->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	chat_ui.plan_chip->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	chat_ui.plan_chip->add_theme_color_override("font_color", Color(0.98f, 0.80f, 0.42f));
	chat_ui.plan_chip->add_theme_color_override("font_hover_color", Color(1.0f, 0.90f, 0.64f));
	Ref<StyleBoxFlat> plan_normal = _agent_stylebox_unique(Color(0.36f, 0.26f, 0.09f, 0.55f), Color(0.76f, 0.55f, 0.22f, 0.60f), 999, 8, 1);
	plan_normal->set_corner_radius_all(999);
	chat_ui.plan_chip->add_theme_style_override("normal", plan_normal);
	Ref<StyleBoxFlat> plan_hover = _agent_stylebox_unique(Color(0.46f, 0.33f, 0.11f, 0.70f), Color(0.88f, 0.64f, 0.26f, 0.75f), 999, 8, 1);
	plan_hover->set_corner_radius_all(999);
	chat_ui.plan_chip->add_theme_style_override("hover", plan_hover);
	Ref<StyleBoxFlat> plan_pressed = _agent_stylebox_unique(Color(0.30f, 0.22f, 0.08f, 0.80f), Color(0.76f, 0.55f, 0.22f, 0.85f), 999, 8, 1);
	plan_pressed->set_corner_radius_all(999);
	chat_ui.plan_chip->add_theme_style_override("pressed", plan_pressed);
	chat_ui.plan_chip->connect("pressed", callable_mp(this, &AgentDock::_on_chat_plan_chip_pressed));
	ctx.composer_toolbar->add_child(chat_ui.plan_chip);

	// The transcript has four detail levels; without a visible chip the reader
	// never finds the one that shows thinking and every tool step.
	chat_ui.view_button = memnew(Button);
	chat_ui.view_button->set_name(kChatViewMode);
	chat_ui.view_button->set_text(TTR("Standard"));
	chat_ui.view_button->set_tooltip_text(TTR("Transcript detail. Click to cycle: Compact, Standard, Detailed, Verbose. Verbose shows thinking and every tool step."));
	chat_ui.view_button->set_focus_mode(Control::FOCUS_ALL);
	chat_ui.view_button->set_custom_minimum_size(Size2(58, 26));
	chat_ui.view_button->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	chat_ui.view_button->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	chat_ui.view_button->add_theme_color_override("font_hover_color", kAgentText);
	chat_ui.view_button->add_theme_color_override("font_pressed_color", kAgentText);
	Ref<StyleBoxFlat> view_normal = _agent_stylebox_unique(kTransparent, kAgentBorder, kRadiusPill, 0, 1);
	view_normal->set_corner_radius_all(kRadiusPill);
	view_normal->set_content_margin(SIDE_LEFT, 10);
	view_normal->set_content_margin(SIDE_RIGHT, 10);
	view_normal->set_content_margin(SIDE_TOP, 3);
	view_normal->set_content_margin(SIDE_BOTTOM, 3);
	chat_ui.view_button->add_theme_style_override("normal", view_normal);
	Ref<StyleBoxFlat> view_hover = _agent_stylebox_unique(kWashA06, kAgentAccent, kRadiusPill, 0, 1);
	view_hover->set_corner_radius_all(kRadiusPill);
	view_hover->set_content_margin(SIDE_LEFT, 10);
	view_hover->set_content_margin(SIDE_RIGHT, 10);
	view_hover->set_content_margin(SIDE_TOP, 3);
	view_hover->set_content_margin(SIDE_BOTTOM, 3);
	chat_ui.view_button->add_theme_style_override("hover", view_hover);
	Ref<StyleBoxFlat> view_pressed = _agent_stylebox_unique(kWashA10, kAgentAccent, kRadiusPill, 0, 1);
	view_pressed->set_corner_radius_all(kRadiusPill);
	view_pressed->set_content_margin(SIDE_LEFT, 10);
	view_pressed->set_content_margin(SIDE_RIGHT, 10);
	view_pressed->set_content_margin(SIDE_TOP, 3);
	view_pressed->set_content_margin(SIDE_BOTTOM, 3);
	chat_ui.view_button->add_theme_style_override("pressed", view_pressed);
	Ref<StyleBoxFlat> view_focus = _agent_stylebox_unique(kTransparent, kAgentAccent, kRadiusPill, 0, 1);
	view_focus->set_corner_radius_all(kRadiusPill);
	view_focus->set_content_margin(SIDE_LEFT, 10);
	view_focus->set_content_margin(SIDE_RIGHT, 10);
	view_focus->set_content_margin(SIDE_TOP, 3);
	view_focus->set_content_margin(SIDE_BOTTOM, 3);
	chat_ui.view_button->add_theme_style_override("focus", view_focus);
	chat_ui.view_button->connect("pressed", callable_mp(this, &AgentDock::_cycle_chat_view_mode));
	ctx.composer_toolbar->add_child(chat_ui.view_button);

	// dsh ui-jobs trigger, same tertiary treatment as the plan pill: it only
	// exists while this conversation has running or queued background work.
	chat_ui.jobs_button = memnew(Button);
	chat_ui.jobs_button->set_name(kChatJobsButton);
	chat_ui.jobs_button->set_visible(false);
	chat_ui.jobs_button->set_flat(true);
	chat_ui.jobs_button->set_focus_mode(Control::FOCUS_ALL);
	chat_ui.jobs_button->set_custom_minimum_size(Size2(0, 22));
	chat_ui.jobs_button->set_theme_type_variation(ui_theme_variants::font_size_variation(13));
	chat_ui.jobs_button->add_theme_color_override("font_color", kInfoBluePaleAlt);
	chat_ui.jobs_button->add_theme_color_override("font_hover_color", kInfoBlueLight);
	chat_ui.jobs_button->set_tooltip_text(TTR("Background work in this conversation"));
	chat_ui.jobs_button->connect("pressed", callable_mp(this, &AgentDock::_toggle_chat_jobs_popup));
	ctx.composer_toolbar->add_child(chat_ui.jobs_button);

	game_ui.context_attach->set_text(String::utf8("@"));
	game_ui.context_attach->set_button_icon(Ref<Texture2D>());
	game_ui.context_attach->set_custom_minimum_size(Size2(28, 28));
	game_ui.context_attach->set_flat(true);
	game_ui.context_attach->add_theme_font_size_override("font_size", 16);
	game_ui.context_attach->set_tooltip_text(TTR("Attach the current scene, selected node, and script to the input"));
	game_ui.context_attach->reparent(ctx.composer_toolbar);
	_agent_apply_ghost_button_styles(game_ui.context_attach);

	ctx.action_menu = memnew(MenuButton);
	ctx.action_menu->set_name(kChatActionMenu);
	ctx.action_menu->set_text(String::utf8("+"));
	ctx.action_menu->set_flat(true);
	ctx.action_menu->set_focus_mode(Control::FOCUS_ALL);
	ctx.action_menu->set_tooltip_text(TTR("Insert a common action; you can still edit it before sending"));
	ctx.action_menu->set_custom_minimum_size(Size2(28, 28));
	ctx.action_menu->set_theme_type_variation(ui_theme_variants::font_size_variation(18));
	PopupMenu *action_popup = ctx.action_menu->get_popup();
	const String action_titles[] = { "Scene Diagnosis", "Fix Script", "Generate Gameplay", "Run Playtest", "Asset Check", "Export Build" };
	const String action_tooltips[] = {
		TTR("Inspect the current scene's node tree, script attachments, signals, and resource references"),
		TTR("Reproduce script compile or runtime errors, locate the root cause, and fix it"),
		TTR("Build a minimal playable slice in the current scene"),
		TTR("Run the game and collect logs, warnings, frame times, and screenshots"),
		TTR("Scan for missing references, unused resources, and import settings"),
		TTR("Check export presets and build an executable package"),
	};
	for (int i = 0; i < 6; i++) {
		action_popup->add_item(action_titles[i], i);
		action_popup->set_item_tooltip(action_popup->get_item_index(i), action_tooltips[i]);
	}
	action_popup->connect("id_pressed", callable_mp(this, &AgentDock::_on_game_action));
	_agent_apply_ghost_button_styles(ctx.action_menu);
	ctx.composer_toolbar->add_child(ctx.action_menu);

	chrome_ui.tier_button = memnew(MenuButton);
	chrome_ui.tier_button->set_name(kAgentTierButton);
	chrome_ui.tier_button->set_text(TTR("Ask Every Time"));
	chrome_ui.tier_button->set_flat(true);
	chrome_ui.tier_button->set_focus_mode(Control::FOCUS_ALL);
	chrome_ui.tier_button->set_clip_text(true);
	chrome_ui.tier_button->set_tooltip_text(TTR("Current agent permission; click to switch. Reads run automatically; writes follow the selected policy."));
	chrome_ui.tier_button->set_custom_minimum_size(Size2(0, 28));
	chrome_ui.tier_button->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	chrome_ui.tier_button->set_theme_type_variation(ui_theme_variants::font_size_variation(13));
	chrome_ui.tier_button->add_theme_color_override("font_color", kTextSoft);
	chrome_ui.tier_button->add_theme_color_override("font_hover_color", kAgentText);
	chrome_ui.tier_button->add_theme_color_override("font_pressed_color", kAgentText);
}

void AgentDock::_build_composer_tier_button(DockBuildCtx &ctx) {
	Ref<StyleBoxFlat> tier_normal = _agent_stylebox_unique(kTransparent, kTransparent, kRadiusPill, 0, 0);
	tier_normal->set_corner_radius_all(kRadiusPill);
	tier_normal->set_content_margin(SIDE_LEFT, 8);
	tier_normal->set_content_margin(SIDE_RIGHT, 4);
	tier_normal->set_content_margin(SIDE_TOP, 3);
	tier_normal->set_content_margin(SIDE_BOTTOM, 3);
	chrome_ui.tier_button->add_theme_style_override("normal", tier_normal);
	Ref<StyleBoxFlat> tier_hover = _agent_stylebox_unique(kWashA06, kTransparent, kRadiusPill, 0, 0);
	tier_hover->set_corner_radius_all(kRadiusPill);
	tier_hover->set_content_margin(SIDE_LEFT, 8);
	tier_hover->set_content_margin(SIDE_RIGHT, 4);
	tier_hover->set_content_margin(SIDE_TOP, 3);
	tier_hover->set_content_margin(SIDE_BOTTOM, 3);
	chrome_ui.tier_button->add_theme_style_override("hover", tier_hover);
	Ref<StyleBoxFlat> tier_pressed = _agent_stylebox_unique(kWashA10, kTransparent, kRadiusPill, 0, 0);
	tier_pressed->set_corner_radius_all(kRadiusPill);
	tier_pressed->set_content_margin(SIDE_LEFT, 8);
	tier_pressed->set_content_margin(SIDE_RIGHT, 4);
	tier_pressed->set_content_margin(SIDE_TOP, 3);
	tier_pressed->set_content_margin(SIDE_BOTTOM, 3);
	chrome_ui.tier_button->add_theme_style_override("pressed", tier_pressed);
	Ref<StyleBoxFlat> tier_focus = _agent_stylebox_unique(kTransparent, kAgentAccent, kRadiusPill, 0, 1);
	tier_focus->set_corner_radius_all(kRadiusPill);
	tier_focus->set_content_margin(SIDE_LEFT, 8);
	tier_focus->set_content_margin(SIDE_RIGHT, 4);
	tier_focus->set_content_margin(SIDE_TOP, 3);
	tier_focus->set_content_margin(SIDE_BOTTOM, 3);
	chrome_ui.tier_button->add_theme_style_override("focus", tier_focus);
	PopupMenu *tier_popup = chrome_ui.tier_button->get_popup();
	tier_popup->set_name(kAgentTierPopup);
	tier_popup->add_item(TTR("Ask Every Time"), 1);
	tier_popup->set_item_tooltip(tier_popup->get_item_index(1), TTR("Ask before changing scenes, writing scripts, or running the game; reads run automatically."));
	tier_popup->add_item(TTR("Auto Approve"), 2);
	tier_popup->set_item_tooltip(tier_popup->get_item_index(2), TTR("Ask only for high-risk operations; routine changes run automatically."));
	tier_popup->add_item(TTR("Allow All"), 3);
	tier_popup->set_item_tooltip(tier_popup->get_item_index(3), TTR("No more confirmations; recommended only for controlled local projects."));
	tier_popup->connect("id_pressed", callable_mp(this, &AgentDock::_select_tier));
	ctx.composer_toolbar->add_child(chrome_ui.tier_button);

	chrome_ui.full_tier_dialog = memnew(ConfirmationDialog);
	chrome_ui.full_tier_dialog->set_name(kFullTierDialog);
	chrome_ui.full_tier_dialog->set_title(TTR("Allow All?"));
	chrome_ui.full_tier_dialog->set_text(TTR("The agent will no longer ask before writing scenes, editing scripts, or running the game.\nUse this only in controlled local projects."));
	chrome_ui.full_tier_dialog->get_ok_button()->set_text(TTR("Allow All"));
	chrome_ui.full_tier_dialog->connect("confirmed", callable_mp(this, &AgentDock::_confirm_full_tier));
	add_child(chrome_ui.full_tier_dialog);

	Control *composer_spacer = memnew(Control);
	composer_spacer->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	ctx.composer_toolbar->add_child(composer_spacer);

	chat_ui.model_button->reparent(ctx.composer_toolbar);
	chat_ui.model_button->set_text(String());
	chat_ui.model_button->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_ui.model_button->set_stretch_ratio(0.5f);
	chat_ui.model_button->set_custom_minimum_size(Size2(kControlMd * 2 + kSpaceSm, kControlMd));
	chat_ui.model_button->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	chat_ui.model_button->set_clip_text(true);
	chat_ui.model_button->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
}

void AgentDock::_build_composer_model_chip(DockBuildCtx &ctx) {
	Ref<StyleBoxFlat> model_chip_normal = _agent_stylebox_unique(kTransparent, kTransparent, 14, 0, 0);
	model_chip_normal->set_corner_radius_all(14);
	model_chip_normal->set_content_margin(SIDE_LEFT, 8);
	model_chip_normal->set_content_margin(SIDE_RIGHT, 6);
	model_chip_normal->set_content_margin(SIDE_TOP, 3);
	model_chip_normal->set_content_margin(SIDE_BOTTOM, 3);
	Ref<StyleBoxFlat> model_chip_hover = _agent_stylebox_unique(kWashA065, kTransparent, 14, 0, 0);
	model_chip_hover->set_corner_radius_all(14);
	model_chip_hover->set_content_margin(SIDE_LEFT, 8);
	model_chip_hover->set_content_margin(SIDE_RIGHT, 6);
	model_chip_hover->set_content_margin(SIDE_TOP, 3);
	model_chip_hover->set_content_margin(SIDE_BOTTOM, 3);
	chat_ui.model_button->add_theme_style_override("normal", model_chip_normal);
	chat_ui.model_button->add_theme_style_override("hover", model_chip_hover);
	chat_ui.model_button->add_theme_style_override("pressed", model_chip_hover);
	chat_ui.model_button->add_theme_style_override("focus", model_chip_normal);

	// DSH's model seat is one 28px trigger: the model label ellipsizes, the
	// effort sits beside it as a non-shrinking caption, and a chevron closes
	// the line. Stacking the two lines doubled the seat height in a dock.
	MarginContainer *model_chip_pad = memnew(MarginContainer);
	model_chip_pad->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	model_chip_pad->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	model_chip_pad->add_theme_constant_override("margin_left", 4);
	model_chip_pad->add_theme_constant_override("margin_right", 2);
	model_chip_pad->add_theme_constant_override("margin_top", 0);
	model_chip_pad->add_theme_constant_override("margin_bottom", 0);
	chat_ui.model_button->add_child(model_chip_pad);

	HBoxContainer *model_chip_line = memnew(HBoxContainer);
	model_chip_line->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	model_chip_line->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	model_chip_pad->add_child(model_chip_line);

	chat_ui.model_chip_name = memnew(Label);
	chat_ui.model_chip_name->set_name(kChatModelChipName);
	chat_ui.model_chip_name->set_text(TTR("Select model"));
	chat_ui.model_chip_name->set_custom_minimum_size(Size2(0, 0));
	chat_ui.model_chip_name->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_ui.model_chip_name->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	chat_ui.model_chip_name->set_clip_text(true);
	chat_ui.model_chip_name->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	chat_ui.model_chip_name->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	chat_ui.model_chip_name->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
	chat_ui.model_chip_name->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	chat_ui.model_chip_name->add_theme_color_override("font_color", kTextSoft);
	model_chip_line->add_child(chat_ui.model_chip_name);

	chat_ui.model_chip_effort = memnew(Label);
	chat_ui.model_chip_effort->set_name(kChatModelChipEffort);
	chat_ui.model_chip_effort->set_text(TTR("Default"));
	chat_ui.model_chip_effort->set_auto_translate_mode(Node::AUTO_TRANSLATE_MODE_DISABLED);
	chat_ui.model_chip_effort->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	chat_ui.model_chip_effort->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
	chat_ui.model_chip_effort->set_h_size_flags(Control::SIZE_SHRINK_END);
	chat_ui.model_chip_effort->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	chat_ui.model_chip_effort->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	chat_ui.model_chip_effort->add_theme_color_override("font_color", kMutedSoft);
	model_chip_line->add_child(chat_ui.model_chip_effort);

	Label *model_chip_chevron = memnew(Label);
	model_chip_chevron->set_text(String::utf8("⌄"));
	model_chip_chevron->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
	model_chip_chevron->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	model_chip_chevron->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	model_chip_chevron->add_theme_color_override("font_color", kMutedSoft);
	model_chip_line->add_child(model_chip_chevron);

	chat_ui.cancel = memnew(Button);
	chat_ui.cancel->set_name(kChatCancel);
	// Same slot and the same circle as the send button: Stream Chat and Vercel
	// both swap Send for Stop in place, so the eye never has to hunt for a
	// second control while a run is in flight.
	chat_ui.cancel->set_text(String::utf8("■"));
	chat_ui.cancel->set_focus_mode(Control::FOCUS_ALL);
	chat_ui.cancel->set_tooltip_text(TTR("Stop this run"));
	chat_ui.cancel->set_custom_minimum_size(Size2(34, 34));
	chat_ui.cancel->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	chat_ui.cancel->connect("pressed", callable_mp(this, &AgentDock::_cancel_chat));
	chat_ui.cancel->set_visible(false);
	ctx.composer_toolbar->add_child(chat_ui.cancel);

	chat_ui.send = memnew(Button);
	chat_ui.send->set_name(kChatSend);
	chat_ui.send->set_text(String::utf8("↑"));
	chat_ui.send->set_focus_mode(Control::FOCUS_ALL);
	chat_ui.send->set_tooltip_text(TTR("Send message"));
	chat_ui.send->connect("pressed", callable_mp(this, &AgentDock::_send_chat));
	ctx.composer_toolbar->add_child(chat_ui.send);

	// The left tools are quiet glyphs, not a row of colored settings labels.
	game_ui.context_attach->add_theme_color_override("font_color", kTextSoft);
	game_ui.context_attach->add_theme_color_override("font_hover_color", kAgentText);
	ctx.action_menu->add_theme_color_override("font_color", kTextSoft);
	ctx.action_menu->add_theme_color_override("font_hover_color", kAgentText);
	chat_ui.model_button->add_theme_color_override("font_color", kTransparent);
	chat_ui.model_button->add_theme_color_override("font_hover_color", kTransparent);
	chat_ui.cancel->add_theme_color_override("font_color", Color(0.88f, 0.68f, 0.68f));

	// DSH's send control is a 34px circle with a single upward arrow. It stays
	// the only filled control in the composer, so the eye lands there.
}

void AgentDock::_build_composer_send_controls(DockBuildCtx &ctx) {
	Ref<StyleBoxFlat> send_normal = _agent_stylebox_unique(
			kAccentDeep, Color(0.4157f, 0.6000f, 0.9647f, 0.55f), 17, 0, 1);
	Ref<StyleBoxFlat> send_hover = _agent_stylebox_unique(
			kAccentMid, Color(0.5176f, 0.6784f, 1.0f, 0.65f), 17, 0, 0);
	Ref<StyleBoxFlat> send_pressed = _agent_stylebox_unique(
			kAccentDark, Color(0.3529f, 0.5216f, 0.8784f, 0.60f), 17, 0, 0);
	Ref<StyleBoxFlat> send_disabled = _agent_stylebox_unique(
			Color(0.2000f, 0.2196f, 0.2588f), Color(0.2392f, 0.2588f, 0.3098f), 17, 0, 0);
	send_normal->set_corner_radius_all(17);
	send_hover->set_corner_radius_all(17);
	send_pressed->set_corner_radius_all(17);
	send_disabled->set_corner_radius_all(17);
	chat_ui.send->add_theme_style_override("normal", send_normal);
	chat_ui.send->add_theme_style_override("hover", send_hover);
	chat_ui.send->add_theme_style_override("pressed", send_pressed);
	chat_ui.send->add_theme_style_override("disabled", send_disabled);
	chat_ui.send->add_theme_color_override("font_color", Color(0.98f, 0.99f, 1.0f));
	chat_ui.send->add_theme_color_override("font_hover_color", kWhite);
	chat_ui.send->add_theme_color_override("font_pressed_color", kWhite);
	chat_ui.send->add_theme_color_override("font_disabled_color", Color(0.55f, 0.58f, 0.64f));
	chat_ui.send->set_theme_type_variation(ui_theme_variants::font_size_variation(19));
	chat_ui.send->set_custom_minimum_size(Size2(34, 34));

	// The stop disc mirrors the send disc in size and shape; only the hue says
	// "this ends the run instead of starting one".
	Ref<StyleBoxFlat> stop_normal = _agent_stylebox(
			Color(0.5647f, 0.2353f, 0.2549f), Color(0.8902f, 0.4549f, 0.4549f, 0.55f), 17, 0, 1);
	Ref<StyleBoxFlat> stop_hover = _agent_stylebox(
			Color(0.6941f, 0.2941f, 0.3137f), Color(0.9686f, 0.5333f, 0.5333f, 0.65f), 17, 0, 0);
	Ref<StyleBoxFlat> stop_pressed = _agent_stylebox(
			Color(0.4510f, 0.1882f, 0.2039f), Color(0.7608f, 0.3725f, 0.3725f, 0.60f), 17, 0, 0);
	chat_ui.cancel->add_theme_style_override("normal", stop_normal);
	chat_ui.cancel->add_theme_style_override("hover", stop_hover);
	chat_ui.cancel->add_theme_style_override("pressed", stop_pressed);
	chat_ui.cancel->add_theme_color_override("font_color", Color(1, 0.95f, 0.95f));
	chat_ui.cancel->add_theme_color_override("font_hover_color", kWhite);

	HBoxContainer *chat_actions = memnew(HBoxContainer);
	chat_actions->set_name(kChatActions);
	chat_actions->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	ctx.composer_box->add_child(chat_actions);
	chat_actions->set_visible(false);

	chat_ui.reset = memnew(Button);
	chat_ui.reset->set_name(kChatReset);
	chat_ui.reset->set_text(TTR("New Chat"));
	chat_ui.reset->set_focus_mode(Control::FOCUS_ALL);
	chat_ui.reset->connect("pressed", callable_mp(this, &AgentDock::_reset_chat));
	chat_actions->add_child(chat_ui.reset);

	chat_ui.settings = memnew(Button);
	chat_ui.settings->set_name(kChatSettings);
	chat_ui.settings->set_text(TTR("Settings"));
	chat_ui.settings->set_focus_mode(Control::FOCUS_ALL);
	chat_ui.settings->connect("pressed", callable_mp(this, &AgentDock::_open_settings));
	chat_actions->add_child(chat_ui.settings);

	Label *composer_hint = memnew(Label);
	composer_hint->set_name(kComposerHint);
	composer_hint->set_text(TTR("Enter to send | Shift+Enter for a new line"));
	composer_hint->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_RIGHT);
	composer_hint->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	// DSH keeps the composer to one card. The hint remains in the tree for
	// keyboard discoverability and probes, but it does not add a second row.
	composer_hint->set_visible(false);
	ctx.composer_box->add_child(composer_hint);

	// G202: the run state belongs below the composer, like a status bar in a
	// chat client. It used to sit inside the scrolling thread, where it competed
	// with the transcript and disappeared when the user scrolled back.
	PanelContainer *status_bar = memnew(PanelContainer);
	status_bar->set_name(kChatStatusBar);
	Ref<StyleBoxFlat> status_style = _agent_stylebox_unique(kAgentBg, kAgentBorder, 0, 0, 0);
	status_style->set_border_width(SIDE_TOP, 1);
	status_style->set_content_margin(SIDE_LEFT, 10);
	status_style->set_content_margin(SIDE_RIGHT, 10);
	status_style->set_content_margin(SIDE_TOP, 3);
	status_style->set_content_margin(SIDE_BOTTOM, 3);
	status_bar->add_theme_style_override("panel", status_style);
	status_bar->set_custom_minimum_size(Size2(0, 28));
	ctx.chat_main->add_child(status_bar);

	HBoxContainer *status_row = memnew(HBoxContainer);
	status_row->set_name(kChatStatusRow);
	status_row->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	status_row->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	status_bar->add_child(status_row);

	chat_ui.status->reparent(status_row);
	chat_ui.status->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_ui.status->set_autowrap_mode(TextServer::AUTOWRAP_OFF);
	chat_ui.status->set_clip_text(true);
	chat_ui.status->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	chat_ui.status->add_theme_font_size_override("font_size", 12);

	chat_ui.status_meta = memnew(Label);
	chat_ui.status_meta->set_name(kChatStatusMeta);
	chat_ui.status_meta->set_text(TTR("Context 0% | 0 files | No Scene"));
	chat_ui.status_meta->set_h_size_flags(Control::SIZE_SHRINK_END);
	chat_ui.status_meta->set_clip_text(false);
	chat_ui.status_meta->set_text_overrun_behavior(TextServer::OVERRUN_NO_TRIMMING);
	chat_ui.status_meta->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	status_row->add_child(chat_ui.status_meta);

	Button *view_output = memnew(Button);
	view_output->set_name(kChatViewOutput);
	view_output->set_text(TTR("View Output"));
	view_output->set_flat(true);
	view_output->set_focus_mode(Control::FOCUS_ALL);
	view_output->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	view_output->add_theme_color_override("font_hover_color", kAgentText);
	view_output->add_theme_color_override("font_pressed_color", kAgentText);
	view_output->set_tooltip_text(TTR("Open the editor's Output panel"));
	view_output->connect("pressed", callable_mp(this, &AgentDock::_view_output));
	_agent_apply_ghost_button_styles(view_output);
	status_row->add_child(view_output);

	// Agents tab. This is a projection of AgentHost's parent/child registry:
	// children are ephemeral, so the UI must not try to open them as chats.
	// Legacy Team page: migrated into the visible workbench drawer (TeamOverlay);
	// constructed here and attached to workbench_content once that exists below.
}

} // namespace agent

#endif // TOOLS_ENABLED
