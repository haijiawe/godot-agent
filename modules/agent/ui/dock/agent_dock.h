/**************************************************************************/
/*  agent_dock.h                                                          */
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

#pragma once

#ifdef TOOLS_ENABLED

#include "ui/dock/agent_dock_state.h"

#include "core/templates/hash_map.h"
#include "core/templates/vector.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"
#include "editor/docks/editor_dock.h"

class AcceptDialog;
class Button;
class CheckBox;
class CheckButton;
class ColorRect;
class ConfirmationDialog;
class Control;
class GridContainer;
class HBoxContainer;
class HTTPRequest;
class Image;
class ImageTexture;
class InputEvent;
class ItemList;
class Label;
class LineEdit;
class MenuButton;
class MarginContainer;
class Node;
class OptionButton;
class PanelContainer;
class PopupPanel;
class PopupMenu;
class ProgressBar;
class RichTextLabel;
class ScrollContainer;
class SpinBox;
class TabContainer;
class TextEdit;
class Texture2D;
class TextureButton;
class TextureRect;
class VBoxContainer;
class VSplitContainer;
class Window;

namespace agent {

class AgentHost;
class AgentAtmosphere;
struct LlmProviderInfo;

// The Workbench is intentionally a thin view: it owns no tool registry, no HTTP
// client and no runtime process. Chat starts AgentHost's LLM loop and renders
// its polled state; Diff runs workspace.apply_patch through the same dispatcher
// (dry_run first, then confirmed apply); Problems reuses workspace.diagnostics.
class AgentDock : public EditorDock {
	GDCLASS(AgentDock, EditorDock);

	// Grouped per-surface UI state (defined in ui/dock/agent_dock_state.h).
	DockChatUiState chat_ui;
	DockShiftUiState shift_ui;
	DockWorkbenchUiState workbench_ui;
	DockProviderUiState provider_ui;
	DockArtifactUiState artifact_ui;
	DockApprovalUiState approval_ui;
	DockAgentsUiState agents_ui;
	DockGameUiState game_ui;
	DockReviewUiState review_ui;
	DockProfileUiState profile_ui;
	DockTeamUiState team_ui;
	DockHistoryUiState history_ui;
	DockFlowUiState flow_ui;
	DockRegionUiState region_ui;
	DockMcpUiState mcp_ui;
	DockPreviewUiState preview_ui;
	DockRenderCacheState render_ui;
	DockChromeUiState chrome_ui;

	// The right dock exposes one conversation surface. Secondary Agent surfaces
	// (team, activity, problems, resources, approvals, review) open as drawers
	// over the conversation.

	// G208: the workbench is a full-height context view, not a ninth tab. The
	// eight legacy TabContainer pages stay in place as the data/node contract.

	void _notification(int p_what);

	// The rail is rebuilt only when the turn list changes; streaming otherwise
	// recreates its ticks every frame and steals their hover state.
	// Shown only while the reader has scrolled away from the newest message.
	// Right-dock width handle (360-520px, double-click resets) and the optional
	// editor-region labels layer that explains which side owns what.
	// F5: permanent hint shown while the external bridge is listening without a
	// token. Hidden otherwise, so its presence always means "local, no auth".
	// DSH ui-commands keeps one slash catalog and one popupSelect shell per
	// session; every '/name' resolves through it instead of a send-path branch.
	// DSH ui-reference: one '@' source over workspace files and sessions.
	// DSH ui-jobs: a header row that mirrors live background work and hides
	// itself when nothing is running.
	void _refresh_chat_jobs(AgentHost *p_host);
	void _toggle_chat_jobs_popup();
	void _rebuild_chat_jobs_rows();
	void _place_chat_jobs_popup();
	// DSH ui-plan seat: visible only while the chat is in plan mode.
	void _refresh_chat_plan_chip();
	void _on_chat_plan_chip_pressed();

	// SHIFT ("值班台") front-end. These widgets render the live AgentHost state
	// in the approved layout. The legacy chat widgets stay in the tree (hidden)
	// so existing automation contracts keep resolving while SHIFT owns the
	// visible surface.
	// S3-A3 streaming fast path: ObjectID of the body label of the assistant
	// bubble marked "streaming" in the last full SHIFT render. While the feed's
	// structural signature is unchanged only this label is re-rendered, so a
	// streaming frame allocates zero new nodes instead of rebuilding the feed.

	void _refresh_mcp_page();
	void _on_mcp_reload();
	void _on_mcp_config_open();
	void _on_mcp_config_save();
	// G-DSH2: dsh's CustomProviderCard. Saved routes are listed above the form;
	// the form edits one route and writes it through llm_upsert_provider.
	// DSH renders the catalog as borderless 38px rows, not a sunken ItemList.
	// The ItemList stays in the tree (hidden) because the probes and the
	// add-model path still drive it by item index.
	// F5: explicit settings-page switch for the same state as --agent-full.

	// dsh work-details mode: compact | standard | detailed | verbose. Folded
	// settled turns, grouped steps and reasoning previews follow from it.
	// Command feedback (e.g. /view counting through the modes) must survive the
	// status line the poll timer rewrites every frame.
	// dsh holds a message typed while a turn is running: it keeps the ask visible
	// as a queued row and starts it when the current turn settles.

	// dsh shows the running turn's elapsed time next to the running indicator.
	// The dock stores the base status line and repaints the elapsed part once a
	// second instead of rebuilding the transcript.
	// dsh chatFileMentions: an inline-code token in the closing answer opens the
	// produced file it names. The bbcode carries an index instead of the path so
	// no path character can break the markup; this is the index table for the
	// current render pass.
	HashMap<String, Ref<Texture2D>> preview_cache;

	Ref<Texture2D> _load_preview_texture_cached(const String &p_path);

public:
	Dictionary preview_cache_stats() const;
	bool can_accept_os_files(const Vector<String> &p_files) override;
	void accept_os_files(const Vector<String> &p_files) override;

private:
	static String _role_label(const String &p_role);
	static String _status_label(const String &p_status);
	String _subagent_roles_text(const Array &p_roles) const;
	void _render_agents_roster(AgentHost *p_host);
	void _toggle_agents_roster(bool p_expanded);
	void _set_agents_log_expanded(bool p_expanded);
	void _toggle_agents_log();
	void _render_team_report(AgentHost *p_host);
	void _show_team_report();
	void _decide_team_write(bool p_approve);
	void _set_team_auto_resume(bool p_enabled);
	void _toggle_chat_history();
	void _close_chat_history();
	void _on_history_scrim_input(const Ref<InputEvent> &p_event);
	void _on_team_scrim_input(const Ref<InputEvent> &p_event);
	void _on_dock_resize_handle_input(const Ref<InputEvent> &p_event);
	void _update_dock_resize_handle_rect();
	int _preferred_dock_width() const;
	void _apply_dock_width(float p_width, bool p_persist = true);
	void _restore_dock_width();
	void _ensure_region_labels_overlay();
	void _set_region_labels_visible(bool p_visible);
	void _toggle_region_labels();
	void _update_region_labels();
	void unhandled_key_input(const Ref<InputEvent> &p_event) override;
	void _on_header_more_pressed(int p_id);
	void _refresh_game_context();
	void _sync_game_context_chips();
	void _focus_game_context(int p_kind);
	void _set_game_context_visible(int p_kind, bool p_visible);
	void _on_game_context_chip_input(const Ref<InputEvent> &p_event, int p_kind);
	void _on_game_context_toggle(int p_kind);
	void _refresh_session_meta();
	void _relocalize_static_chrome();
	void _refresh_chat_view_button();
	void _refresh_chat_team_strip(AgentHost *p_host);
	String _game_context_block() const;
	String _game_action_prompt(int p_index) const;
	void _on_game_action(int p_index);
	void _on_chat_empty_chip_input(const Ref<InputEvent> &p_event, int p_index);
	void _set_chat_empty_chip_hover(Control *p_chip, bool p_hover, int p_index);
	void _attach_game_context();
	void _insert_composer_text(const String &p_text);
	void _add_composer_attachment(const Variant &p_data, const String &p_context);
	void _rebuild_composer_attachments();
	void _remove_composer_attachment(int p_index);
	void _open_edit_message(int p_index);
	void _confirm_edit_message();
	void _cancel_edit_message();
	void _on_edit_message_text_changed();
	String _composer_attachment_context() const;
	Array _composer_attachment_files() const;
	int _composer_attachment_rejected_count() const;
	bool _can_drop_artifact(const Point2 &p_at_position, const Variant &p_data) const;
	void _drop_artifact(const Point2 &p_at_position, const Variant &p_data);
	void _update_artifact_drop_overlay();
	void _show_artifact_drop_overlay(bool p_show, const Variant &p_data = Variant());
	String _artifact_context_text(const Variant &p_data) const;
	Dictionary _artifact_attachment_info(const Variant &p_data) const;
	String _artifact_node_text(Node *p_node, Node *p_scene_root) const;
	String _artifact_object_reference(Object *p_object) const;
	String _artifact_resource_text(const Dictionary &p_payload) const;
	String _artifact_value_text(const Variant &p_value) const;
	String _artifact_tree_item_text(const Variant &p_source) const;
	String _artifact_script_text(Object *p_object) const;
	String _artifact_audio_bus_text(int p_bus) const;
	String _artifact_audio_effect_text(int p_bus, int p_effect) const;
	String _artifact_animation_track_type(int p_type) const;
	String _stage_os_drop_path(const String &p_source);
	String _artifact_action_text(const Dictionary &p_payload) const;
	String _recent_chat_summary(AgentHost *p_host) const;
	void _render_workbench_context(AgentHost *p_host);
	void _open_workbench();
	void _close_workbench();
	void _on_workbench_auto_resume_toggled(bool p_enabled);
	void _toggle_workbench_queue();
	void _toggle_workbench_activity();
	void _toggle_workbench_task_steps();
	void _on_workbench_more(int p_id);
	void _show_workbench_row_details(const String &p_title, const String &p_body);
	void _stop_workbench_member(const String &p_child_id);
	void _pause_workbench_member(const String &p_child_id);
	void _resume_workbench_member(const String &p_child_id);
	void _open_workbench_queue_menu(const Dictionary &p_item, Control *p_anchor);
	void _on_workbench_queue_row_input(const Ref<InputEvent> &p_event, const Dictionary &p_item, Control *p_anchor);
	void _on_workbench_queue_menu(int p_id);
	void _refresh_workbench_relative_times();
	void _use_workbench_next_step();
	void _show_workbench_page(int p_page);
	void _update_workbench_surface(AgentHost *p_host, const Dictionary &p_snapshot, const Variant &p_task);
	void _update_team_columns();

	void _send_chat();
	bool _start_chat_request(const String &p_prompt, const Array &p_attachments, const String &p_title_seed, int p_rejected);
	void _flush_chat_queue();
	void _sync_steer_queue(AgentHost *p_host, const Dictionary *p_state = nullptr);
	void _cancel_queued(int p_index);
	void _edit_queued(int p_index);
	void _retry_chat();
	void _retry_failed_steps();
	void _retry_tool(const String &p_call_id);
	void _open_retry_editor();
	void _submit_retry_args();
	void _cancel_chat();
	void _reset_chat();
	void _select_chat(int p_index);
	void _select_chat_by_id(const String &p_chat_id);
	void _on_chat_search_changed(const String &p_text);
	void _open_rename_chat();
	void _apply_rename_chat();
	void _open_delete_chat();
	void _apply_delete_chat();
	void _open_clear_finished_chats();
	void _apply_clear_finished_chats();
	void _approve_chat();
	void _reject_chat();
	void _approve_chat_always();
	void _reject_chat_always();
	void _approve_all_chats();
	void _reject_all_chats();
	void _remove_preference();
	void _clear_preferences();
	void _render_preferences(const Dictionary &p_preferences);
	void _open_preference_popup();
	void _render_approvals(AgentHost *p_host);
	void _render_resources(AgentHost *p_host);
	void _update_review_file_bar();
	void _toggle_review_manual_patch();
	String _approval_summary(const Dictionary &p_approval) const;
	void _open_resource(int p_index);
	Dictionary _artifact_receipt(const Dictionary &p_state, const Array &p_cards) const;
	void _open_artifact(const String &p_path);
	void _reveal_artifact(const String &p_path);
	void _open_review_file(int p_index);
	void _review_changes_in_editor();
	void _view_artifact_in_editor(const String &p_path);
	void _open_editor_bottom_panel(const String &p_name);
	void _view_output();
	void _select_review_file(int p_index);
	void _render_review_diff(const Dictionary &p_meta);
	void _render_subagents(AgentHost *p_host);
	void _on_subagent_selected(int p_index);
	void _cancel_selected_subagent();
	void _on_approval_selected(int p_index);
	void _approve_selected_approval();
	void _reject_selected_approval();
	void _open_selected_approval();
	String _selected_approval_chat() const;
	void _set_approval_tray_buttons_enabled(bool p_enabled);
	void _toggle_context();
	void _render_context(AgentHost *p_host);
	void _open_settings();
	void _sync_theme_from_settings();
	void _apply_ui_theme(int p_theme, bool p_persist);
	void _on_ui_theme_selected(int p_index);
	void _open_models_dialog();
	void _on_chat_input_changed();
	bool _handle_chat_command_key(const Ref<InputEvent> &p_event);
	void _open_chat_command_popup(const String &p_query);
	void _close_chat_command_popup();
	void _place_chat_command_popup();
	void _filter_chat_commands(const String &p_query);
	void _move_chat_command(int p_step);
	void _run_chat_command(int p_index);
	void _cycle_chat_view_mode();
	void _apply_chat_command_selection();
	void _on_chat_command_row_input(const Ref<InputEvent> &p_event, int p_index);
	void _hover_chat_command(int p_index);
	bool _handle_composer_popup_key(const Ref<InputEvent> &p_event);
	void _on_chat_reference_trigger();
	void _open_chat_reference_popup(const String &p_query, int p_anchor);
	void _close_chat_reference_popup();
	void _place_chat_reference_popup();
	void _filter_chat_references(const String &p_query);
	void _move_chat_reference(int p_step);
	void _apply_chat_reference_selection();
	void _on_chat_reference_row_input(const Ref<InputEvent> &p_event, int p_index);
	void _hover_chat_reference(int p_index);
	void _run_chat_reference(int p_index);
	Array _chat_reference_candidates();
	String _chat_reference_mention(const String &p_path, bool p_directory) const;
	void _open_chat_model_popup();
	void _close_chat_model_popup();
	void _place_chat_model_popup();
	void _set_chat_model_menu_pane(int p_pane);
	void _rebuild_chat_model_menu();
	void _rebuild_chat_model_effort_menu();
	void _populate_chat_model_list(const String &p_filter);
	Array _chat_model_catalog(const Dictionary &p_described) const;
	void _on_chat_model_selected(int p_index);
	void _on_chat_model_search_changed(const String &p_text);
	void _on_chat_model_search_gui_input(const Ref<InputEvent> &p_event);
	void _on_chat_reasoning_selected(int p_index);
	void _load_model_reasoning_metadata();
	Dictionary _reasoning_metadata_for_model(const String &p_model, const String &p_provider = String()) const;
	void _sync_chat_reasoning_for_model(const String &p_model, const String &p_effort = String(), const String &p_provider = String());
	void _open_models_from_chat();
	void _render_chat_model(AgentHost *p_host);
	void _save_settings();
	void _select_tier(int p_id);
	void _apply_tier(int p_id);
	void _confirm_full_tier();
	void _refresh_tier_button(const String &p_tier);
	// F5: settings-page switch mirroring --agent-full, and the header badge for
	// an unauthenticated local bridge.
	void _on_full_access_toggled(bool p_pressed);
	void _refresh_external_badge();
	String _selected_provider_id() const;
	String _selected_provider_style() const;
	String _provider_base_url() const;
	void _on_provider_changed(int p_index);
	void _on_provider_key_changed(const String &p_text);
	void _on_provider_key_required_toggled(bool p_pressed);
	void _on_provider_endpoint_changed(const String &p_text);
	void _on_provider_style_changed(int p_index);
	void _on_provider_model_selected(int p_index);
	void _sync_provider_ui(const Dictionary &p_described);
	void _update_provider_endpoint_hint();
	void _update_provider_request_buttons();
	void _load_provider_models(const String &p_provider_id, const String &p_selected_model);
	void _update_provider_key_status();
	void _toggle_provider_advanced(bool p_enabled);
	void _fetch_provider_models();
	void _on_provider_models_fetched(int p_result, int p_code, const PackedStringArray &p_headers, const PackedByteArray &p_body);
	String _provider_request_key(const LlmProviderInfo *p_provider) const;
	void _show_add_model_row();
	void _add_provider_model();
	void _test_provider_chat();
	void _on_provider_chat_tested(int p_result, int p_code, const PackedStringArray &p_headers, const PackedByteArray &p_body);
	void _save_provider_model_lists();
	Dictionary _load_provider_model_lists() const;
	void _rebuild_provider_model_rows(const String &p_selected);
	void _on_provider_model_filter_changed(const String &p_text);
	void _rebuild_profile_rows();
	void _on_profile_row_pressed(const String &p_route);
	void _on_profile_new_pressed();
	void _on_profile_save_pressed();
	void _on_profile_delete_pressed();
	void _fill_profile_form(const String &p_route);
	void _clear_llm_cache();
	void _reload_team_policy();
	void _scan_problems();
	void _on_problem_clicked(const Variant &p_meta);
	void _preview_diff();
	void _accept_diff();
	void _reject_diff();
	void _acknowledge_changes();
	void _apply_review_changes();
	void _ask_about_review_diff();
	void _revert_changes();
	void _render_chat(AgentHost *p_host, const Dictionary *p_state = nullptr, const Array *p_cards = nullptr);
	void _refresh_cards_after_theme();
	void _on_team_activity_input(const Ref<InputEvent> &p_event, const String &p_key);
	void _render_chat_list(AgentHost *p_host);
	void _render_roles(AgentHost *p_host);
	void _select_role(int p_index);
	void _toggle_role(int p_index);
	void _render_cards(const Array &p_cards);
	bool _try_incremental_stream_update(const Array &p_cards);
	void _render_turn_rail(const Array &p_cards);
	void _add_turn_anchor(int p_turn);
	void _scroll_to_turn(int p_turn);
	void _render_tool_group(const Array &p_cards, int p_start, int p_count, int p_ui_index);
	void _render_turn_row(int p_turn_id, const Dictionary &p_stats, bool p_open, int p_index);
	float _tool_group_max_height() const;
	void _fit_tool_group(ObjectID p_viewport, ObjectID p_rows, ObjectID p_fade_top, ObjectID p_fade_bottom, bool p_force_max);
	Array _markdown_blocks(const String &p_text, const Array &p_mentions);
	void _render_markdown(RichTextLabel *p_label, const String &p_text, const Array &p_mentions);
	String _markdown_inline_to_bbcode(const String &p_line, const Array &p_mentions, bool p_bold_all = false);
	int _mention_target(const String &p_token, const Array &p_paths) const;
	void _on_chat_mention_clicked(const Variant &p_meta);
	String _first_content_line(const String &p_text) const;
	void _on_tool_row_pressed(const String &p_key, const Dictionary &p_card);
	void _toggle_card_expanded(const String &p_key);
	// Think rows flip their own labels instead of rebuilding the transcript: a
	// rebuild mid-read would jump the scroll and drop focus from the composer.
	void _toggle_think_row(const String &p_key, Label *p_body, Label *p_preview, Button *p_toggle);
	void _scroll_chat_to_bottom(bool p_force = false);
	void _snap_chat_to_bottom();
	void _on_chat_scroll_changed();
	void _on_chat_scroll_value_changed(double p_value);
	void _capture_run_resource_baseline(const Dictionary &p_state);
	void _open_card_details(Dictionary p_card);
	void _show_artifact_preview(const String &p_path);
	void _hide_artifact_preview();
	void _reveal_current_artifact();
	void _toggle_artifact_expanded();
	void _close_card_details();
	void _copy_card_message(Button *p_button, const String &p_content);
	void _retry_last_turn();
	void _jump_to_latest();
	void _locate_card(const String &p_kind, const String &p_call_id);
	void _apply_scroll(RichTextLabel *p_view, int p_line, const String &p_meta_key, const String &p_meta_value);
	void _toggle_chat_raw();
	void _render_diff(const Dictionary &p_data, const String &p_message, bool p_ok);
	void _set_diff_buttons_enabled(bool p_pending);

	// Construction is split into ordered builders (agent_dock_construct.cpp). Each
	// builder is self-contained and shares one AgentDock::DockBuildCtx frame.
	struct DockBuildCtx;
	void _build_dock_frame(DockBuildCtx &p_ctx);
	void _build_header_identity(DockBuildCtx &p_ctx);
	void _build_header_tools(DockBuildCtx &p_ctx);
	void _build_page_frame(DockBuildCtx &p_ctx);
	void _build_chat_sidebar(DockBuildCtx &p_ctx);
	void _build_chat_header(DockBuildCtx &p_ctx);
	void _build_chat_scroll_body(DockBuildCtx &p_ctx);
	void _build_chat_empty_state(DockBuildCtx &p_ctx);
	void _build_artifact_preview(DockBuildCtx &p_ctx);
	void _build_approval_surfaces(DockBuildCtx &p_ctx);
	void _build_chat_model_bar(DockBuildCtx &p_ctx);
	void _build_chat_model_menu_panes(DockBuildCtx &p_ctx);
	void _build_chat_popups(DockBuildCtx &p_ctx);
	void _build_chat_status_bars(DockBuildCtx &p_ctx);
	void _build_team_strip(DockBuildCtx &p_ctx);
	void _build_composer_box(DockBuildCtx &p_ctx);
	void _build_composer_tier_button(DockBuildCtx &p_ctx);
	void _build_composer_model_chip(DockBuildCtx &p_ctx);
	void _build_composer_send_controls(DockBuildCtx &p_ctx);
	void _build_team_tab(DockBuildCtx &p_ctx);
	void _build_team_roster_panel(DockBuildCtx &p_ctx);
	void _build_team_cards(DockBuildCtx &p_ctx);
	void _build_review_card(DockBuildCtx &p_ctx);
	void _build_review_diff_pane(DockBuildCtx &p_ctx);
	void _build_workbench_head(DockBuildCtx &p_ctx);
	void _build_workbench_content(DockBuildCtx &p_ctx);
	void _build_workbench_next_card(DockBuildCtx &p_ctx);
	void _build_workbench_pages(DockBuildCtx &p_ctx);
	void _build_workbench_footer(DockBuildCtx &p_ctx);
	void _build_settings_shell(DockBuildCtx &p_ctx);
	void _build_settings_mcp_page(DockBuildCtx &p_ctx);
	void _build_settings_provider_card(DockBuildCtx &p_ctx);
	void _build_settings_provider_options(DockBuildCtx &p_ctx);
	void _build_settings_models_pane(DockBuildCtx &p_ctx);
	void _build_settings_chat_page(DockBuildCtx &p_ctx);
	void _build_settings_cache_page(DockBuildCtx &p_ctx);
	void _build_rename_delete_dialogs(DockBuildCtx &p_ctx);
	void _build_dialogs_and_overlays(DockBuildCtx &p_ctx);

	void _build_shift_ui();
	void _render_shift(AgentHost *p_host, const Dictionary &p_state, const Array &p_cards);
	// Skins the dynamically rebuilt model / reasoning rows inside the shared
	// model popup when the SHIFT dock owns the composer.
	void _shift_style_model_popup_rows();
	void _shift_fit_button_overlays();
	void _shift_fit_model_chip();
	void _layout_shift_overlays();
	void _tick_shift_ui(uint64_t p_now_ms);
	void _on_shift_subagents_pressed();
	void _on_shift_sub_scrim_input(const Ref<InputEvent> &p_event);
	void _on_shift_sub_popup_close();
	void _open_shift_thread(const String &p_key);
	void _on_shift_back_pressed();
	void _on_shift_task_toggle();
	void _on_shift_task_row_input(const Ref<InputEvent> &p_event, const String &p_key);
	void _on_shift_thread_input(const Ref<InputEvent> &p_event, const String &p_key);
	void _on_shift_starter_pressed(const String &p_text);
	void _on_shift_at_chip_pressed();
	void _on_shift_auto_chip_pressed();
	void _on_shift_readonly_chip_pressed();
	void _on_shift_permission_chip_pressed();
	void _on_shift_permission_scrim_input(const Ref<InputEvent> &p_event);
	void _on_shift_permission_pick(const String &p_tier);
	void _open_shift_permission_popup();
	void _close_shift_permission_popup();
	void _refresh_shift_permission_popup();
	void _apply_shift_permission_tier(const String &p_tier);
	void _refresh_shift_permission_chips(const String &p_tier);
	void _on_shift_approval_toggle_pressed();
	void _on_shift_tool_toggled(const String &p_key);
	void _on_shift_queued_cancel(int p_index);

protected:
	static void _bind_methods();

public:
	AgentDock();
	void refresh(const Dictionary &p_snapshot);
};

} // namespace agent

#endif // TOOLS_ENABLED
