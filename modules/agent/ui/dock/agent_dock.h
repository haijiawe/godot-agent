#pragma once

#ifdef TOOLS_ENABLED

#include "editor/docks/editor_dock.h"

#include "core/variant/array.h"
#include "core/variant/dictionary.h"
#include "core/templates/hash_map.h"
#include "core/templates/vector.h"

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

	Label *status_label = nullptr;
	Label *tools_label = nullptr;

	// The right dock exposes one conversation surface. Secondary Agent surfaces
	// (team, activity, problems, resources, approvals, review) open as drawers
	// over the conversation.
	HBoxContainer *dock_body = nullptr;
	VBoxContainer *dock_page_column = nullptr;
	Button *chat_team_badge = nullptr;
	PanelContainer *workbench_context_bar = nullptr;
	Label *workbench_context_text = nullptr;

	// G208: the workbench is a full-height context view, not a ninth tab. The
	// eight legacy TabContainer pages stay in place as the data/node contract.
	VBoxContainer *workbench_surface = nullptr;
	Label *workbench_subtitle = nullptr;
	Label *workbench_footer_hint = nullptr;
	CheckButton *workbench_auto_resume = nullptr;
	MenuButton *workbench_more = nullptr;
	Label *workbench_scope_hint = nullptr;
	Label *workbench_task_status = nullptr;
	RichTextLabel *workbench_task_log = nullptr;
	ProgressBar *workbench_task_progress = nullptr;
	Button *workbench_task_steps = nullptr;
	Label *workbench_team_status = nullptr;
	RichTextLabel *workbench_team_log = nullptr;
	VBoxContainer *workbench_team_rows = nullptr;
	Label *workbench_queue_status = nullptr;
	RichTextLabel *workbench_queue_log = nullptr;
	VBoxContainer *workbench_queue_rows = nullptr;
	Button *workbench_queue_all = nullptr;
	Label *workbench_activity_status = nullptr;
	RichTextLabel *workbench_activity_log = nullptr;
	VBoxContainer *workbench_activity_rows = nullptr;
	Button *workbench_activity_all = nullptr;
	AcceptDialog *workbench_row_details = nullptr;
	RichTextLabel *workbench_row_details_text = nullptr;
	PopupMenu *workbench_queue_menu = nullptr;
	String workbench_queue_menu_task_id;
	String workbench_queue_menu_payload;
	RichTextLabel *workbench_next_log = nullptr;
	Button *workbench_next_action = nullptr;
	String workbench_next_suggestion;
	bool workbench_queue_expanded = false;
	bool workbench_activity_expanded = false;
	bool workbench_task_steps_expanded = false;
	uint64_t workbench_time_refresh_ms = 0;
	int workbench_active_page = 0;
	Label *workbench_hub_summary = nullptr;
	Label *workbench_hub_tasks_meta = nullptr;
	Label *workbench_hub_team_meta = nullptr;
	Label *workbench_hub_activity_meta = nullptr;
	Label *workbench_hub_problems_meta = nullptr;
	Label *workbench_hub_resources_meta = nullptr;
	Label *workbench_hub_approvals_meta = nullptr;
	Label *workbench_hub_review_meta = nullptr;
	String workbench_problems_summary;

	void _notification(int p_what);

	Label *session_title_label = nullptr;
	Button *history_button = nullptr;
	Button *new_chat_button = nullptr;
	Button *header_settings = nullptr;
	MenuButton *header_more = nullptr;
	PanelContainer *header_panel = nullptr;
	AgentAtmosphere *atmosphere = nullptr;
	int ui_theme_id = 0;

	RichTextLabel *chat_view = nullptr;
	ScrollContainer *chat_body_scroll = nullptr;
	VBoxContainer *chat_turn_rail = nullptr;
	// The rail is rebuilt only when the turn list changes; streaming otherwise
	// recreates its ticks every frame and steals their hover state.
	String chat_turn_rail_signature;
	// Shown only while the reader has scrolled away from the newest message.
	HBoxContainer *chat_jump_row = nullptr;
	Button *chat_jump_latest = nullptr;
	VSplitContainer *chat_split = nullptr;
	VBoxContainer *chat_cards = nullptr;
	MarginContainer *chat_cards_margin = nullptr;
	VBoxContainer *chat_empty = nullptr;
	PanelContainer *artifact_preview = nullptr;
	PanelContainer *artifact_preview_kind = nullptr;
	Label *artifact_preview_title = nullptr;
	Label *artifact_preview_meta = nullptr;
	Label *artifact_preview_path = nullptr;
	TextureRect *artifact_preview_image = nullptr;
	Button *artifact_preview_reveal = nullptr;
	Button *artifact_preview_expand = nullptr;
	Control *artifact_receipt_card = nullptr;
	String artifact_preview_current_path;
	bool artifact_preview_expanded = false;
	bool chat_follow_bottom = true;
	bool chat_scroll_guard = false;
	int chat_scroll_last_max = -1;
	int chat_scroll_last_page = -1;
	Dictionary run_resource_baseline;
	String last_render_phase;
	PanelContainer *model_setup_banner = nullptr;
	Label *model_setup_detail = nullptr;
	Button *model_setup_action = nullptr;
	PanelContainer *flow_approval_card = nullptr;
	Label *flow_approval_title = nullptr;
	Label *flow_approval_meta = nullptr;
	Label *flow_approval_detail = nullptr;
	Button *flow_approval_allow = nullptr;
	Button *flow_approval_allow_always = nullptr;
	Button *flow_approval_reject = nullptr;
	PanelContainer *chat_sidebar_panel = nullptr;
	Control *history_overlay = nullptr;
	ColorRect *history_scrim = nullptr;
	PanelContainer *history_drawer = nullptr;
	Control *team_overlay = nullptr;
	ColorRect *team_scrim = nullptr;
	PanelContainer *team_drawer = nullptr;
	// Right-dock width handle (360-520px, double-click resets) and the optional
	// editor-region labels layer that explains which side owns what.
	Control *dock_resize_handle = nullptr;
	bool dock_resize_dragging = false;
	float dock_resize_start_x = 0.0f;
	float dock_resize_start_width = 0.0f;
	Control *region_labels_overlay = nullptr;
	Vector<Control *> region_label_panels;
	Vector<Label *> region_label_badges;
	Vector<Control *> region_label_badge_bgs;
	Button *region_labels_toggle = nullptr;
	bool region_labels_visible = false;
	uint64_t region_labels_refresh_ms = 0;
	VBoxContainer *history_list = nullptr;
	ScrollContainer *history_scroll = nullptr;
	Button *history_clear_done = nullptr;
	PanelContainer *game_context_bar = nullptr;
	PanelContainer *game_context_scene_chip = nullptr;
	PanelContainer *game_context_selection_chip = nullptr;
	PanelContainer *game_context_script_chip = nullptr;
	MenuButton *game_context_add = nullptr;
	Label *game_context_scene = nullptr;
	Label *game_context_selection = nullptr;
	Label *game_context_script = nullptr;
	Label *game_context_detail = nullptr;
	Button *game_context_refresh = nullptr;
	Button *game_context_attach = nullptr;
	bool game_context_show_scene = true;
	bool game_context_show_selection = true;
	bool game_context_show_script = true;
	PanelContainer *chat_composer = nullptr;
	PanelContainer *pending_bar = nullptr;
	Label *pending_label = nullptr;
	Button *pending_keep = nullptr;
	Button *pending_revert = nullptr;
	PanelContainer *changes_bar = nullptr;
	Label *changes_label = nullptr;
	Label *changes_detail = nullptr;
	Button *changes_review = nullptr;
	Button *changes_revert = nullptr;
	Button *changes_keep = nullptr;
	String changes_ack_signature;
	bool changes_acknowledged = false;
	Control *artifact_drop_overlay = nullptr;
	PanelContainer *artifact_drop_panel = nullptr;
	Label *artifact_drop_icon = nullptr;
	Label *artifact_drop_title = nullptr;
	Label *artifact_drop_detail = nullptr;
	Label *artifact_drop_preview = nullptr;
	Label *chat_phase = nullptr;
	Label *work_mode_badge = nullptr;
	Label *session_meta_label = nullptr;
	PanelContainer *chat_team_strip = nullptr;
	Label *chat_team_strip_label = nullptr;
	MenuButton *tier_button = nullptr;
	Button *chat_raw_toggle = nullptr;
	TextEdit *chat_input = nullptr;
	VBoxContainer *composer_attachments = nullptr;
	Array composer_attachment_data;
	TextEdit *edit_message_input = nullptr;
	int edit_message_index = -1;
	String edit_message_draft;
	Button *chat_model_button = nullptr;
	Label *chat_model_chip_name = nullptr;
	Label *chat_model_chip_effort = nullptr;
	PanelContainer *chat_model_popup = nullptr;
	LineEdit *chat_model_search = nullptr;
	ItemList *chat_model_list = nullptr;
	Label *chat_model_status = nullptr;
	Control *chat_model_menu_root = nullptr;
	Control *chat_model_menu_models = nullptr;
	Control *chat_model_menu_efforts = nullptr;
	Control *chat_model_menu_effort_row = nullptr;
	// DSH ui-commands keeps one slash catalogue and one popupSelect shell per
	// session; every '/name' resolves through it instead of a send-path branch.
	PanelContainer *chat_command_popup = nullptr;
	VBoxContainer *chat_command_rows = nullptr;
	Label *chat_command_hint = nullptr;
	Array chat_command_catalog;
	Array chat_command_filtered;
	int chat_command_selected = 0;
	String chat_command_query;
	// DSH ui-reference: one '@' source over workspace files and sessions.
	PanelContainer *chat_reference_popup = nullptr;
	VBoxContainer *chat_reference_rows = nullptr;
	Array chat_reference_catalog;
	Array chat_reference_filtered;
	int chat_reference_selected = 0;
	String chat_reference_query;
	int chat_reference_anchor = -1;
	VBoxContainer *chat_model_group_list = nullptr;
	VBoxContainer *chat_model_effort_list = nullptr;
	Label *chat_model_menu_model_value = nullptr;
	Label *chat_model_menu_effort_value = nullptr;
	OptionButton *chat_reasoning_select = nullptr;
	Label *chat_reasoning_hint = nullptr;
	Dictionary model_reasoning_catalog;
	bool model_reasoning_catalog_loaded = false;
	String chat_reasoning_signature;
	Button *chat_manage_models = nullptr;
	// DSH ui-jobs: a header row that mirrors live background work and hides
	// itself when nothing is running.
	Button *chat_jobs_button = nullptr;
	PanelContainer *chat_jobs_popup = nullptr;
	VBoxContainer *chat_jobs_rows = nullptr;
	Array chat_jobs_items;
	void _refresh_chat_jobs(AgentHost *p_host);
	void _toggle_chat_jobs_popup();
	void _rebuild_chat_jobs_rows();
	void _place_chat_jobs_popup();
	// DSH ui-plan seat: visible only while the chat is in plan mode.
	Button *chat_plan_chip = nullptr;
	Button *chat_view_button = nullptr;
	void _refresh_chat_plan_chip();
	void _on_chat_plan_chip_pressed();
	Button *chat_send = nullptr;
	Button *chat_cancel = nullptr;
	Button *chat_reset = nullptr;
	Button *chat_settings = nullptr;
	OptionButton *chat_select = nullptr;
	OptionButton *role_select = nullptr;
	MenuButton *roles_menu = nullptr;
	Label *role_status = nullptr;
	LineEdit *chat_search = nullptr;
	Button *chat_rename = nullptr;
	Button *chat_delete = nullptr;
	Label *chat_status = nullptr;
	Label *chat_status_meta = nullptr;
	Label *workbench_head_badge = nullptr;
	Label *workbench_task_title = nullptr;
	Button *context_toggle = nullptr;
	VBoxContainer *context_panel = nullptr;
	Label *context_status = nullptr;
	RichTextLabel *context_view = nullptr;
	PopupPanel *preference_popup = nullptr;

	// SHIFT ("值班台") front-end. These widgets render the live AgentHost state
	// in the approved layout. The legacy chat widgets stay in the tree (hidden)
	// so existing automation contracts keep resolving while SHIFT owns the
	// visible surface.
	PanelContainer *shift_header_avatar = nullptr;
	PanelContainer *shift_header_status_pill = nullptr;
	Label *shift_header_status_label = nullptr;
	PanelContainer *shift_header_tab = nullptr;
	Button *shift_subagents_button = nullptr;
	Label *shift_subagents_count_label = nullptr;
	PanelContainer *shift_thread_bar = nullptr;
	Button *shift_back_button = nullptr;
	PanelContainer *shift_thread_avatar = nullptr;
	Label *shift_thread_avatar_label = nullptr;
	Label *shift_thread_title = nullptr;
	Label *shift_thread_subtitle = nullptr;
	PanelContainer *shift_thread_status_pill = nullptr;
	Label *shift_thread_status_label = nullptr;
	ScrollContainer *shift_feed_scroll = nullptr;
	VBoxContainer *shift_feed = nullptr;
	Control *shift_sub_popup = nullptr;
	ColorRect *shift_sub_scrim = nullptr;
	PanelContainer *shift_sub_panel = nullptr;
	Label *shift_sub_count_label = nullptr;
	Label *shift_sub_summary_label = nullptr;
	VBoxContainer *shift_sub_rows = nullptr;
	PanelContainer *shift_task_panel = nullptr;
	Button *shift_task_toggle = nullptr;
	Label *shift_task_title = nullptr;
	Label *shift_task_summary = nullptr;
	Label *shift_task_current = nullptr;
	Label *shift_task_toggle_label = nullptr;
	ScrollContainer *shift_task_scroll = nullptr;
	VBoxContainer *shift_task_rows = nullptr;
	Label *shift_approval_tag = nullptr;
	Label *shift_approval_meta = nullptr;
	Label *shift_approval_countdown = nullptr;
	String shift_view_key;
	bool shift_tasks_open = true;
	bool shift_sub_popup_open = false;
	String shift_last_signature;
	double shift_approval_deadline = 0.0;
	String shift_approval_signature;
	String shift_recent_error;
	Button *shift_at_chip = nullptr;
	Button *shift_auto_chip = nullptr;
	Button *shift_readonly_chip = nullptr;
	Button *shift_perm_chip = nullptr;
	PanelContainer *shift_perm_panel = nullptr;
	ColorRect *shift_perm_scrim = nullptr;
	CanvasLayer *shift_perm_layer = nullptr;
	Vector<Button *> shift_perm_rows;
	bool shift_perm_open = false;
	String shift_tier_cache;
	String shift_tier_before_readonly;
	String shift_permission_error;
	Dictionary shift_expanded_tools;
	double shift_feed_pending_scroll = -2.0;
	int shift_feed_scroll_frames = 0;
	int shift_tasks_auto_mode = -1;
	Button *shift_approval_toggle = nullptr;
	ScrollContainer *shift_approval_detail_scroll = nullptr;
	RichTextLabel *shift_approval_detail = nullptr;
	bool shift_approval_expanded = false;
	String shift_approval_detail_sig;
	String shift_rendered_view_key;
	Array shift_entries_cache;
	Array shift_cards_cache;
	Dictionary shift_state_cache;

	Label *approval_label = nullptr;
	Button *approval_approve = nullptr;
	Button *approval_reject = nullptr;
	Button *approval_allow_always = nullptr;
	Button *approval_reject_always = nullptr;
	Label *approval_preferences = nullptr;
	Control *approval_card = nullptr;
	Control *approval_row = nullptr;
	Control *approval_batch_row = nullptr;
	Label *approval_batch_label = nullptr;
	Button *approval_allow_all = nullptr;
	Button *approval_reject_all = nullptr;
	VBoxContainer *preference_panel = nullptr;
	ItemList *preference_list = nullptr;
	Button *preference_remove = nullptr;
	Button *preference_clear = nullptr;

	Label *approval_tray_status = nullptr;
	ItemList *approval_tray_list = nullptr;
	Button *approval_tray_allow = nullptr;
	Button *approval_tray_reject = nullptr;
	Button *approval_tray_open = nullptr;

	Label *resources_status = nullptr;
	ItemList *resources_list = nullptr;
	ItemList *review_files = nullptr;
	HBoxContainer *review_file_bar = nullptr;
	PanelContainer *review_banner = nullptr;
	Label *review_banner_title = nullptr;
	Label *review_meta = nullptr;
	Button *review_keep = nullptr;
	Button *review_ask = nullptr;
	VBoxContainer *review_manual_patch = nullptr;
	Button *review_manual_toggle = nullptr;
	Label *review_status = nullptr;
	Label *review_selected = nullptr;
	Array resource_items;
	String last_resources_signature;

	RichTextLabel *activity_view = nullptr;

	Label *agents_status = nullptr;
	Label *agents_roster = nullptr;
	VBoxContainer *agents_active = nullptr;
	Button *agents_roster_toggle = nullptr;
	GridContainer *agents_roster_cards = nullptr;
	String last_roster_signature;
	bool agents_roster_expanded = false;
	ItemList *agents_list = nullptr;
	VBoxContainer *agents_log_section = nullptr;
	RichTextLabel *agents_view = nullptr;
	Button *agents_log_toggle = nullptr;
	bool agents_log_expanded = false;
	Button *agents_report = nullptr;
	Button *agents_cancel = nullptr;
	CheckBox *agents_auto_resume = nullptr;
	VBoxContainer *team_approval_bar = nullptr;
	Label *team_approval_status = nullptr;
	Button *team_approval_allow = nullptr;
	Button *team_approval_deny = nullptr;
	Array subagent_items;
	String last_subagents_signature;
	String selected_subagent_id;
	bool agents_report_pinned = false;

	
	RichTextLabel *problems_view = nullptr;
	Button *problems_scan = nullptr;
	Label *problems_status = nullptr;

	TextEdit *diff_input = nullptr;
	RichTextLabel *diff_view = nullptr;
	Button *diff_preview = nullptr;
	Button *diff_accept = nullptr;
	Button *diff_reject = nullptr;
	Label *diff_status = nullptr;

	AcceptDialog *settings_dialog = nullptr;
	AcceptDialog *models_dialog = nullptr;
	TabContainer *settings_tabs = nullptr;
	Label *mcp_status_label = nullptr;
	Label *mcp_config_path_label = nullptr;
	VBoxContainer *mcp_server_list = nullptr;
	AcceptDialog *mcp_config_dialog = nullptr;
	TextEdit *mcp_config_edit = nullptr;
	Label *mcp_config_error = nullptr;
	Label *mcp_config_dialog_path = nullptr;
	void _refresh_mcp_page();
	void _on_mcp_reload();
	void _on_mcp_config_open();
	void _on_mcp_config_save();
	OptionButton *ui_theme_select = nullptr;
	PanelContainer *theme_preview_panel = nullptr;
	AgentAtmosphere *theme_preview_atmosphere = nullptr;
	Label *theme_preview_title = nullptr;
	Label *theme_preview_desc = nullptr;
	OptionButton *provider_select = nullptr;
	OptionButton *provider_api_style_select = nullptr;
	LineEdit *provider_key_edit = nullptr;
	Label *provider_key_status = nullptr;
	CheckButton *provider_key_required_check = nullptr;
	CheckButton *provider_advanced_toggle = nullptr;
	VBoxContainer *provider_advanced_box = nullptr;
	LineEdit *provider_endpoint_edit = nullptr;
	Label *provider_endpoint_hint = nullptr;
	Label *provider_env_hint = nullptr;
	OptionButton *retry_policy_select = nullptr;
	ItemList *provider_model_list = nullptr;
	// G-DSH2: dsh's CustomProviderCard. Saved routes are listed above the form;
	// the form edits one route and writes it through llm_upsert_provider.
	VBoxContainer *profiles_rows_box = nullptr;
	VBoxContainer *profile_form = nullptr;
	LineEdit *profile_route_edit = nullptr;
	LineEdit *profile_name_edit = nullptr;
	LineEdit *profile_endpoint_edit = nullptr;
	OptionButton *profile_style_select = nullptr;
	LineEdit *profile_key_edit = nullptr;
	LineEdit *profile_model_edit = nullptr;
	Button *profile_save_button = nullptr;
	Button *profile_delete_button = nullptr;
	Label *profile_status_label = nullptr;
	String profile_editing_route;
	// DSH renders the catalog as borderless 38px rows, not a sunken ItemList.
	// The ItemList stays in the tree (hidden) because the probes and the
	// add-model path still drive it by item index.
	ScrollContainer *provider_model_rows = nullptr;
	VBoxContainer *provider_model_rows_box = nullptr;
	LineEdit *provider_model_search = nullptr;
	String provider_model_filter;
	Label *provider_model_status = nullptr;
	Label *default_model_label = nullptr;
	Button *manage_models_button = nullptr;
	Button *provider_fetch_models = nullptr;
	Button *provider_test_chat = nullptr;
	HTTPRequest *provider_model_request = nullptr;
	HTTPRequest *provider_chat_request = nullptr;
	LineEdit *provider_new_model_edit = nullptr;
	Button *provider_add_model_confirm = nullptr;
	Dictionary provider_model_lists;
	Dictionary provider_fetched_models;
	bool provider_model_request_busy = false;
	bool provider_chat_request_busy = false;
	bool syncing_provider_ui = false;
	String saved_provider_id;
	bool saved_key_set = false;
	LineEdit *fallback_edit = nullptr;
	SpinBox *steps_spin = nullptr;
	SpinBox *context_spin = nullptr;
	SpinBox *images_spin = nullptr;
	SpinBox *turn_images_spin = nullptr;
	SpinBox *rate_spin = nullptr;
	SpinBox *session_budget_spin = nullptr;
	CheckBox *cache_check = nullptr;
	SpinBox *cache_ttl_spin = nullptr;
	SpinBox *cache_entries_spin = nullptr;
	Label *cache_status = nullptr;
	OptionButton *vision_select = nullptr;
	Label *capability_status = nullptr;
	OptionButton *tier_select = nullptr;
	OptionButton *work_mode_select = nullptr;
	Button *team_policy_reload = nullptr;

	AcceptDialog *rename_dialog = nullptr;
	LineEdit *rename_edit = nullptr;
	String rename_chat_id;
	ConfirmationDialog *delete_dialog = nullptr;
	String delete_chat_id;
	ConfirmationDialog *clear_finished_dialog = nullptr;
	ConfirmationDialog *full_tier_dialog = nullptr;
	PanelContainer *card_dialog = nullptr;
	Label *card_detail_title = nullptr;
	RichTextLabel *card_detail = nullptr;
	Button *card_retry_edit = nullptr;
	Dictionary card_retry_payload;
	AcceptDialog *retry_dialog = nullptr;
	TextEdit *retry_args_edit = nullptr;
	Label *retry_status = nullptr;
	String retry_call_id;

	String pending_patch;
	bool has_pending_diff = false;
	bool chat_raw_visible = false;
	String last_cards_signature;
	uint64_t last_cards_prefix_hash = 0;
	uint64_t last_cards_suffix_hash = 0;
	int last_cards_count = 0;
	// dsh work-details mode: compact | standard | detailed | verbose. Folded
	// settled turns, grouped steps and reasoning previews follow from it.
	String chat_view_mode = "standard";
	// Command feedback (e.g. /view counting through the modes) must survive the
	// status line the poll timer rewrites every frame.
	uint64_t status_hold_ms = 0;
	// dsh holds a message typed while a turn is running: it keeps the ask visible
	// as a queued row and starts it when the current turn settles.
	Array chat_queue;
	Array chat_steer_queue;
	bool chat_queue_flush_pending = false;

	// dsh shows the running turn's elapsed time next to the running indicator.
	// The dock stores the base status line and repaints the elapsed part once a
	// second instead of rebuilding the transcript.
	uint64_t chat_run_started_ms = 0;
	String chat_status_base;
	bool chat_status_live = false;
	uint64_t chat_status_tick_ms = 0;
	Dictionary expanded_cards;
	// dsh chatFileMentions: an inline-code token in the closing answer opens the
	// produced file it names. The bbcode carries an index instead of the path so
	// no path character can break the markup; this is the index table for the
	// current render pass.
	Vector<String> chat_mention_targets;
	String last_chat_list_signature;
	String last_role_signature;
	String last_preferences_signature;
	String last_approvals_signature;
	int chat_count = 0;
	uint64_t shown_ui_revision = 0;
	bool has_snapshot = false;
	HashMap<String, int> activity_lines;
		HashMap<String, Ref<Texture2D>> preview_cache;
	uint64_t preview_cache_hits = 0;
	uint64_t preview_cache_misses = 0;
	uint64_t preview_cache_evictions = 0;
	uint64_t preview_resized = 0;
	uint64_t preview_skipped = 0;
	uint64_t preview_last_width = 0;
	uint64_t preview_last_height = 0;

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
