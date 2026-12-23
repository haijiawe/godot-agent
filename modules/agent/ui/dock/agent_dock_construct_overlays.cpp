/**************************************************************************/
/*  agent_dock_construct_overlays.cpp                                     */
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

void AgentDock::_build_rename_delete_dialogs(DockBuildCtx &ctx) {
	chat_ui.rename_dialog = memnew(AcceptDialog);
	chat_ui.rename_dialog->set_name(kChatRenameDialog);
	chat_ui.rename_dialog->set_title(TTR("Rename Session"));
	chat_ui.rename_dialog->get_ok_button()->set_text(TTR("Save"));
	chat_ui.rename_dialog->connect("confirmed", callable_mp(this, &AgentDock::_apply_rename_chat));
	add_child(chat_ui.rename_dialog);

	VBoxContainer *rename_box = memnew(VBoxContainer);
	rename_box->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	chat_ui.rename_dialog->add_child(rename_box);

	Label *rename_label = memnew(Label);
	rename_label->set_text(TTR("Session Title"));
	rename_box->add_child(rename_label);

	chat_ui.rename_edit = memnew(LineEdit);
	chat_ui.rename_edit->set_name(kChatRenameInput);
	chat_ui.rename_edit->set_placeholder(TTR("Enter a session title"));
	chat_ui.rename_edit->connect("text_submitted", callable_mp(this, &AgentDock::_apply_rename_chat).unbind(1));
	rename_box->add_child(chat_ui.rename_edit);

	chat_ui.delete_dialog = memnew(ConfirmationDialog);
	chat_ui.delete_dialog->set_name(kChatDeleteDialog);
	chat_ui.delete_dialog->set_title(TTR("Delete Session"));
	chat_ui.delete_dialog->get_ok_button()->set_text(TTR("Delete"));
	chat_ui.delete_dialog->connect("confirmed", callable_mp(this, &AgentDock::_apply_delete_chat));
	add_child(chat_ui.delete_dialog);

	chat_ui.clear_finished_dialog = memnew(ConfirmationDialog);
	chat_ui.clear_finished_dialog->set_name(kChatClearFinishedDialog);
	chat_ui.clear_finished_dialog->set_title(TTR("Clear Finished Sessions"));
	chat_ui.clear_finished_dialog->get_ok_button()->set_text(TTR("Clear All"));
	chat_ui.clear_finished_dialog->connect("confirmed", callable_mp(this, &AgentDock::_apply_clear_finished_chats));
	add_child(chat_ui.clear_finished_dialog);

	flow_ui.card_dialog = memnew(PanelContainer);
	flow_ui.card_dialog->set_name(kCardDetailsDialog);
	flow_ui.card_dialog->set_z_index(100);
	flow_ui.card_dialog->set_visible(false);
	flow_ui.card_dialog->set_mouse_filter(Control::MOUSE_FILTER_STOP);
	flow_ui.card_dialog->add_theme_style_override("panel",
			_agent_stylebox(Color(kAgentPanel.r, kAgentPanel.g, kAgentPanel.b, 0.985f),
					Color(kAgentBorder.r, kAgentBorder.g, kAgentBorder.b, 0.95f), 8, 10, 1));
	add_child(flow_ui.card_dialog);
	flow_ui.card_dialog->set_anchors_preset(Control::PRESET_BOTTOM_WIDE);
	flow_ui.card_dialog->set_offset(SIDE_LEFT, 6);
	flow_ui.card_dialog->set_offset(SIDE_RIGHT, -6);
	flow_ui.card_dialog->set_offset(SIDE_TOP, -310);
	flow_ui.card_dialog->set_offset(SIDE_BOTTOM, -6);

	VBoxContainer *card_box = memnew(VBoxContainer);
	card_box->add_theme_constant_override("separation", 6);
	flow_ui.card_dialog->add_child(card_box);

	HBoxContainer *card_head = memnew(HBoxContainer);
	card_head->add_theme_constant_override("separation", 6);
	card_box->add_child(card_head);

	flow_ui.card_detail_title = memnew(Label);
	flow_ui.card_detail_title->set_name(kCardDetailsTitle);
	flow_ui.card_detail_title->set_text(TTR("Card Details"));
	flow_ui.card_detail_title->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	flow_ui.card_detail_title->set_clip_text(true);
	flow_ui.card_detail_title->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	flow_ui.card_detail_title->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 14));
	card_head->add_child(flow_ui.card_detail_title);

	Button *card_close = memnew(Button);
	card_close->set_name(kCardDetailsClose);
	card_close->set_text(TTR("Close"));
	card_close->set_flat(true);
	card_close->set_focus_mode(Control::FOCUS_ALL);
	card_close->connect("pressed", callable_mp(this, &AgentDock::_close_card_details));
	card_head->add_child(card_close);

	flow_ui.card_detail = memnew(RichTextLabel);
	flow_ui.card_detail->set_name(kCardDetailsText);
	flow_ui.card_detail->set_selection_enabled(true);
	flow_ui.card_detail->set_scroll_active(true);
	flow_ui.card_detail->set_custom_minimum_size(Size2(0, 210));
	flow_ui.card_detail->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	card_box->add_child(flow_ui.card_detail);

	flow_ui.card_retry_edit = memnew(Button);
	flow_ui.card_retry_edit->set_name(kCardRetryEdit);
	flow_ui.card_retry_edit->set_text(TTR("Edit Arguments and Retry"));
	flow_ui.card_retry_edit->set_focus_mode(Control::FOCUS_ALL);
	flow_ui.card_retry_edit->set_tooltip_text(TTR("Edit the arguments of this failed call and run it again"));
	flow_ui.card_retry_edit->set_visible(false);
	flow_ui.card_retry_edit->connect("pressed", callable_mp(this, &AgentDock::_open_retry_editor));
	card_box->add_child(flow_ui.card_retry_edit);

	flow_ui.retry_dialog = memnew(AcceptDialog);
	flow_ui.retry_dialog->set_name(kToolRetryDialog);
	flow_ui.retry_dialog->set_title(TTR("Edit Tool Arguments"));
	flow_ui.retry_dialog->get_ok_button()->set_text(TTR("Close"));
	add_child(flow_ui.retry_dialog);
}

void AgentDock::_build_dialogs_and_overlays(DockBuildCtx &ctx) {
	VBoxContainer *retry_box = memnew(VBoxContainer);
	retry_box->set_theme_type_variation(ui_theme_variants::gap_variation(6));
	flow_ui.retry_dialog->add_child(retry_box);

	Label *retry_hint = memnew(Label);
	retry_hint->set_text(TTR("Arguments must be an object. Only edit the arguments, not the tool name or call ID."));
	retry_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	retry_box->add_child(retry_hint);

	flow_ui.retry_args_edit = memnew(TextEdit);
	flow_ui.retry_args_edit->set_name(kToolRetryArgs);
	flow_ui.retry_args_edit->set_custom_minimum_size(Size2(540, 220));
	flow_ui.retry_args_edit->set_line_wrapping_mode(TextEdit::LINE_WRAPPING_BOUNDARY);
	retry_box->add_child(flow_ui.retry_args_edit);

	flow_ui.retry_status = memnew(Label);
	flow_ui.retry_status->set_name(kToolRetryStatus);
	flow_ui.retry_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	flow_ui.retry_status->set_modulate(Color(0.95f, 0.55f, 0.45f));
	retry_box->add_child(flow_ui.retry_status);

	Button *retry_submit = memnew(Button);
	retry_submit->set_name(kToolRetrySubmit);
	retry_submit->set_text(TTR("Retry"));
	retry_submit->set_focus_mode(Control::FOCUS_ALL);
	retry_submit->connect("pressed", callable_mp(this, &AgentDock::_submit_retry_args));
	retry_box->add_child(retry_submit);

	// Artifact drop target is a full-dock, drag-only layer. It is invisible
	// until a node/file/property/resource drag enters the editor, so it never
	// blocks normal clicks or text drops; when it is visible, the whole dock is
	// one large "drop to attach" surface.
	artifact_ui.drop_overlay = memnew(Control);
	artifact_ui.drop_overlay->set_name(kArtifactDropOverlay);
	artifact_ui.drop_overlay->set_as_top_level(true);
	artifact_ui.drop_overlay->set_mouse_filter(Control::MOUSE_FILTER_STOP);
	artifact_ui.drop_overlay->set_drag_forwarding(Callable(),
			callable_mp(this, &AgentDock::_can_drop_artifact),
			callable_mp(this, &AgentDock::_drop_artifact));
	artifact_ui.drop_overlay->set_visible(false);
	add_child(artifact_ui.drop_overlay);

	artifact_ui.drop_panel = memnew(PanelContainer);
	artifact_ui.drop_panel->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	artifact_ui.drop_overlay->add_child(artifact_ui.drop_panel);
	artifact_ui.drop_panel->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	Ref<StyleBoxFlat> drop_style = _agent_stylebox(
			Color(kAgentPanel2.r, kAgentPanel2.g, kAgentPanel2.b, 0.985f),
			kAgentAccent, 8, 18, 2);
	artifact_ui.drop_panel->add_theme_style_override("panel", drop_style);

	CenterContainer *drop_center = memnew(CenterContainer);
	drop_center->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	artifact_ui.drop_panel->add_child(drop_center);

	VBoxContainer *drop_box = memnew(VBoxContainer);
	drop_box->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	drop_box->set_theme_type_variation(ui_theme_variants::gap_variation(5));
	drop_center->add_child(drop_box);

	artifact_ui.drop_icon = memnew(Label);
	artifact_ui.drop_icon->set_text(String::utf8("↓"));
	artifact_ui.drop_icon->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	artifact_ui.drop_icon->set_theme_type_variation(ui_theme_variants::font_size_variation(29));
	artifact_ui.drop_icon->add_theme_color_override("font_color", kAgentAccent);
	drop_box->add_child(artifact_ui.drop_icon);

	artifact_ui.drop_title = memnew(Label);
	artifact_ui.drop_title->set_text(TTR("Hand Nodes / Files / Resources / Parameters to the Agent"));
	artifact_ui.drop_title->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	artifact_ui.drop_title->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 17));
	drop_box->add_child(artifact_ui.drop_title);

	artifact_ui.drop_detail = memnew(Label);
	artifact_ui.drop_detail->set_text(TTR("Drop to insert into the input; it will not send automatically"));
	artifact_ui.drop_detail->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	artifact_ui.drop_detail->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 14));
	drop_box->add_child(artifact_ui.drop_detail);

	artifact_ui.drop_preview = memnew(Label);
	artifact_ui.drop_preview->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	artifact_ui.drop_preview->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	artifact_ui.drop_preview->set_custom_minimum_size(Size2(380, 0));
	artifact_ui.drop_preview->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	artifact_ui.drop_preview->add_theme_color_override("font_color",
			Color(kAgentText.r, kAgentText.g, kAgentText.b, 0.78f));
	artifact_ui.drop_preview->hide();
	drop_box->add_child(artifact_ui.drop_preview);

	// Atmosphere sits behind the page stack but inside the content root. Keeping
	// it behind the pages lets the translucent dock surfaces act as glass over
	// the moving scene instead of painting particles across labels and cards.
	chrome_ui.atmosphere = memnew(AgentAtmosphere);
	ctx.content_root->add_child(chrome_ui.atmosphere);
	ctx.content_root->move_child(chrome_ui.atmosphere, 0);
	_sync_theme_from_settings();

	// G199 history drawer: a real left overlay instead of a strip that pushes
	// the conversation down. The scrim closes on click; the drawer keeps the
	// existing session controls, which continue to be the single source of
	// truth for switching, renaming and deleting chats.
	history_ui.overlay = memnew(Control);
	history_ui.overlay->set_name(kChatHistoryOverlay);
	history_ui.overlay->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	history_ui.overlay->set_visible(false);
	add_child(history_ui.overlay);

	history_ui.scrim = memnew(ColorRect);
	history_ui.scrim->set_name(kChatHistoryScrim);
	history_ui.scrim->set_color(kScrim);
	history_ui.scrim->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	history_ui.scrim->set_mouse_filter(Control::MOUSE_FILTER_STOP);
	history_ui.scrim->connect("gui_input", callable_mp(this, &AgentDock::_on_history_scrim_input));
	history_ui.overlay->add_child(history_ui.scrim);

	history_ui.drawer = memnew(PanelContainer);
	history_ui.drawer->set_name(kChatHistoryDrawer);
	Ref<StyleBoxFlat> drawer_style = _agent_stylebox_unique(kAgentOverlay, kAgentBorder, 0, 10, 0);
	drawer_style->set_border_width(SIDE_RIGHT, 1);
	drawer_style->set_shadow_color(kScrimSoft);
	drawer_style->set_shadow_size(8);
	drawer_style->set_shadow_offset(Vector2(2, 0));
	history_ui.drawer->add_theme_style_override("panel", drawer_style);
	history_ui.drawer->set_anchors_preset(Control::PRESET_LEFT_WIDE);
	history_ui.drawer->set_offset(SIDE_LEFT, 0);
	history_ui.drawer->set_offset(SIDE_TOP, 0);
	history_ui.drawer->set_offset(SIDE_BOTTOM, 0);
	history_ui.drawer->set_offset(SIDE_RIGHT, 460);
	history_ui.drawer->set_custom_minimum_size(Size2(400, 420));
	history_ui.overlay->add_child(history_ui.drawer);

	chat_ui.sidebar_panel->reparent(history_ui.drawer);
	chat_ui.sidebar_panel->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	chat_ui.sidebar_panel->set_visible(false);

	// G232 team drawer: team/task/queue detail overlays the right dock instead
	// of replacing the conversation or taking a permanent page tab. Scripts,
	// scenes, diffs, and run logs stay in the editor's own panels.
	team_ui.overlay = memnew(Control);
	team_ui.overlay->set_name(kTeamOverlay);
	team_ui.overlay->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	team_ui.overlay->set_visible(false);
	add_child(team_ui.overlay);

	team_ui.scrim = memnew(ColorRect);
	team_ui.scrim->set_name(kTeamOverlayScrim);
	team_ui.scrim->set_color(kScrim);
	team_ui.scrim->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	team_ui.scrim->set_mouse_filter(Control::MOUSE_FILTER_STOP);
	team_ui.scrim->connect("gui_input", callable_mp(this, &AgentDock::_on_team_scrim_input));
	team_ui.overlay->add_child(team_ui.scrim);

	team_ui.drawer = memnew(PanelContainer);
	team_ui.drawer->set_name(kTeamDrawer);
	Ref<StyleBoxFlat> team_drawer_style = _agent_stylebox_unique(kAgentOverlay, kAgentBorder, 0, 8, 1);
	team_drawer_style->set_corner_radius_all(kRadiusMd);
	team_drawer_style->set_shadow_color(kScrimSoft);
	team_drawer_style->set_shadow_size(10);
	team_drawer_style->set_shadow_offset(Vector2(0, 3));
	team_ui.drawer->add_theme_style_override("panel", team_drawer_style);
	team_ui.drawer->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	team_ui.drawer->set_offset(SIDE_LEFT, 8);
	team_ui.drawer->set_offset(SIDE_TOP, 8);
	team_ui.drawer->set_offset(SIDE_RIGHT, -8);
	team_ui.drawer->set_offset(SIDE_BOTTOM, -8);
	team_ui.drawer->set_custom_minimum_size(Size2(300, 360));
	team_ui.overlay->add_child(team_ui.drawer);

	workbench_ui.surface->reparent(team_ui.drawer);
	workbench_ui.surface->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	workbench_ui.surface->set_visible(false);

	AgentDockResizeHandle *resize_handle = memnew(AgentDockResizeHandle);
	resize_handle->set_name(kAgentDockResizeHandle);
	resize_handle->set_mouse_filter(Control::MOUSE_FILTER_STOP);
	resize_handle->set_default_cursor_shape(Control::CURSOR_HSIZE);
	resize_handle->set_tooltip_text(TTR("Drag to resize the Agent dock. Double-click to reset."));
	add_child(resize_handle);
	resize_handle->set_as_top_level(true);
	resize_handle->connect("gui_input", callable_mp(this, &AgentDock::_on_dock_resize_handle_input));
	chrome_ui.dock_resize_handle = resize_handle;

	EditorNode *editor_node = EditorNode::get_singleton();
	if (editor_node != nullptr) {
		editor_node->connect("scene_changed", callable_mp(this, &AgentDock::_refresh_game_context));
		if (editor_node->get_editor_selection() != nullptr) {
			editor_node->get_editor_selection()->connect("selection_changed", callable_mp(this, &AgentDock::_refresh_game_context));
		}
	}
}

} // namespace agent

#endif // TOOLS_ENABLED
