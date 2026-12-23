/**************************************************************************/
/*  agent_dock_state.h                                                    */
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

#include "core/object/object_id.h"
#include "core/string/ustring.h"
#include "core/templates/hash_map.h"
#include "core/templates/vector.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"

class AcceptDialog;
class Button;
class CanvasLayer;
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
class ItemList;
class Label;
class LineEdit;
class MenuButton;
class MarginContainer;
class MenuButton;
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

class AgentAtmosphere;

struct DockChatUiState {
	Button *team_badge = nullptr;
	RichTextLabel *view = nullptr;
	ScrollContainer *body_scroll = nullptr;
	VBoxContainer *turn_rail = nullptr;
	String turn_rail_signature;
	HBoxContainer *jump_row = nullptr;
	Button *jump_latest = nullptr;
	VSplitContainer *split = nullptr;
	VBoxContainer *cards = nullptr;
	MarginContainer *cards_margin = nullptr;
	VBoxContainer *empty = nullptr;
	bool follow_bottom = true;
	bool scroll_guard = false;
	int scroll_last_max = -1;
	int scroll_last_page = -1;
	PanelContainer *sidebar_panel = nullptr;
	PanelContainer *composer = nullptr;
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
	Label *phase = nullptr;
	PanelContainer *team_strip = nullptr;
	Label *team_strip_label = nullptr;
	Button *raw_toggle = nullptr;
	TextEdit *input = nullptr;
	VBoxContainer *composer_attachments = nullptr;
	Array composer_attachment_data;
	TextEdit *edit_message_input = nullptr;
	int edit_message_index = -1;
	String edit_message_draft;
	Button *model_button = nullptr;
	Label *model_chip_name = nullptr;
	Label *model_chip_effort = nullptr;
	PanelContainer *model_popup = nullptr;
	LineEdit *model_search = nullptr;
	ItemList *model_list = nullptr;
	Label *model_status = nullptr;
	Control *model_menu_root = nullptr;
	Control *model_menu_models = nullptr;
	Control *model_menu_efforts = nullptr;
	Control *model_menu_effort_row = nullptr;
	PanelContainer *command_popup = nullptr;
	VBoxContainer *command_rows = nullptr;
	Label *command_hint = nullptr;
	Array command_catalog;
	Array command_filtered;
	int command_selected = 0;
	String command_query;
	PanelContainer *reference_popup = nullptr;
	VBoxContainer *reference_rows = nullptr;
	Array reference_catalog;
	Array reference_filtered;
	int reference_selected = 0;
	String reference_query;
	int reference_anchor = -1;
	VBoxContainer *model_group_list = nullptr;
	VBoxContainer *model_effort_list = nullptr;
	Label *model_menu_model_value = nullptr;
	Label *model_menu_effort_value = nullptr;
	OptionButton *reasoning_select = nullptr;
	Label *reasoning_hint = nullptr;
	String reasoning_signature;
	Button *manage_models = nullptr;
	Button *jobs_button = nullptr;
	PanelContainer *jobs_popup = nullptr;
	VBoxContainer *jobs_rows = nullptr;
	Array jobs_items;
	Button *plan_chip = nullptr;
	Button *view_button = nullptr;
	Button *send = nullptr;
	Button *cancel = nullptr;
	Button *reset = nullptr;
	Button *settings = nullptr;
	OptionButton *select = nullptr;
	OptionButton *role_select = nullptr;
	MenuButton *roles_menu = nullptr;
	Label *role_status = nullptr;
	LineEdit *search = nullptr;
	Button *rename = nullptr;
	Button *delete_btn = nullptr;
	Label *status = nullptr;
	Label *status_meta = nullptr;
	AcceptDialog *rename_dialog = nullptr;
	LineEdit *rename_edit = nullptr;
	String rename_chat_id;
	ConfirmationDialog *delete_dialog = nullptr;
	String delete_chat_id;
	ConfirmationDialog *clear_finished_dialog = nullptr;
	String pending_patch;
	bool has_pending_diff = false;
	bool raw_visible = false;
	String view_mode = "standard";
	Array queue;
	Array steer_queue;
	bool queue_flush_pending = false;
	uint64_t run_started_ms = 0;
	String status_base;
	bool status_live = false;
	uint64_t status_tick_ms = 0;
	Dictionary expanded_cards;
	Vector<String> mention_targets;
	int count = 0;
};

struct DockShiftUiState {
	PanelContainer *header_avatar = nullptr;
	PanelContainer *header_status_pill = nullptr;
	Label *header_status_label = nullptr;
	PanelContainer *header_tab = nullptr;
	Button *subagents_button = nullptr;
	Label *subagents_count_label = nullptr;
	PanelContainer *thread_bar = nullptr;
	Button *back_button = nullptr;
	PanelContainer *thread_avatar = nullptr;
	Label *thread_avatar_label = nullptr;
	Label *thread_title = nullptr;
	Label *thread_subtitle = nullptr;
	PanelContainer *thread_status_pill = nullptr;
	Label *thread_status_label = nullptr;
	ScrollContainer *feed_scroll = nullptr;
	VBoxContainer *feed = nullptr;
	Control *sub_popup = nullptr;
	ColorRect *sub_scrim = nullptr;
	PanelContainer *sub_panel = nullptr;
	Label *sub_count_label = nullptr;
	Label *sub_summary_label = nullptr;
	VBoxContainer *sub_rows = nullptr;
	PanelContainer *task_panel = nullptr;
	Button *task_toggle = nullptr;
	Label *task_title = nullptr;
	Label *task_summary = nullptr;
	Label *task_current = nullptr;
	Label *task_toggle_label = nullptr;
	ScrollContainer *task_scroll = nullptr;
	VBoxContainer *task_rows = nullptr;
	Label *approval_tag = nullptr;
	Label *approval_meta = nullptr;
	Label *approval_countdown = nullptr;
	String view_key;
	bool tasks_open = true;
	bool sub_popup_open = false;
	String last_signature;
	ObjectID stream_body_id;
	String stream_text_last;
	double approval_deadline = 0.0;
	String approval_signature;
	Button *at_chip = nullptr;
	Button *perm_chip = nullptr;
	PanelContainer *perm_panel = nullptr;
	ColorRect *perm_scrim = nullptr;
	CanvasLayer *perm_layer = nullptr;
	Vector<Button *> perm_rows;
	bool perm_open = false;
	String tier_cache;
	String tier_before_readonly;
	String permission_error;
	Dictionary expanded_tools;
	double feed_pending_scroll = -2.0;
	int feed_scroll_frames = 0;
	int tasks_auto_mode = -1;
	Button *approval_toggle = nullptr;
	ScrollContainer *approval_detail_scroll = nullptr;
	RichTextLabel *approval_detail = nullptr;
	bool approval_expanded = false;
	String approval_detail_sig;
	String rendered_view_key;
	Array entries_cache;
	Array cards_cache;
	Dictionary state_cache;
};

struct DockWorkbenchUiState {
	PanelContainer *context_bar = nullptr;
	Label *context_text = nullptr;
	VBoxContainer *surface = nullptr;
	Label *subtitle = nullptr;
	Label *footer_hint = nullptr;
	CheckButton *auto_resume = nullptr;
	MenuButton *more = nullptr;
	Label *scope_hint = nullptr;
	Label *task_status = nullptr;
	RichTextLabel *task_log = nullptr;
	ProgressBar *task_progress = nullptr;
	Button *task_steps = nullptr;
	Label *team_status = nullptr;
	RichTextLabel *team_log = nullptr;
	VBoxContainer *team_rows = nullptr;
	Label *queue_status = nullptr;
	RichTextLabel *queue_log = nullptr;
	VBoxContainer *queue_rows = nullptr;
	Button *queue_all = nullptr;
	Label *activity_status = nullptr;
	RichTextLabel *activity_log = nullptr;
	VBoxContainer *activity_rows = nullptr;
	Button *activity_all = nullptr;
	AcceptDialog *row_details = nullptr;
	RichTextLabel *row_details_text = nullptr;
	PopupMenu *queue_menu = nullptr;
	String queue_menu_task_id;
	String queue_menu_payload;
	RichTextLabel *next_log = nullptr;
	Button *next_action = nullptr;
	String next_suggestion;
	bool queue_expanded = false;
	bool activity_expanded = false;
	bool task_steps_expanded = false;
	uint64_t time_refresh_ms = 0;
	int active_page = 0;
	Label *hub_summary = nullptr;
	Label *hub_tasks_meta = nullptr;
	Label *hub_team_meta = nullptr;
	Label *hub_activity_meta = nullptr;
	Label *hub_problems_meta = nullptr;
	Label *hub_resources_meta = nullptr;
	Label *hub_approvals_meta = nullptr;
	Label *hub_review_meta = nullptr;
	String problems_summary;
	Label *head_badge = nullptr;
	Label *task_title = nullptr;
};

struct DockProviderUiState {
	PanelContainer *model_setup_banner = nullptr;
	Label *model_setup_detail = nullptr;
	Button *model_setup_action = nullptr;
	Dictionary model_reasoning_catalog;
	bool model_reasoning_catalog_loaded = false;
	AcceptDialog *models_dialog = nullptr;
	OptionButton *select = nullptr;
	OptionButton *api_style_select = nullptr;
	LineEdit *key_edit = nullptr;
	Label *key_status = nullptr;
	CheckButton *key_required_check = nullptr;
	CheckButton *advanced_toggle = nullptr;
	VBoxContainer *advanced_box = nullptr;
	LineEdit *endpoint_edit = nullptr;
	Label *endpoint_hint = nullptr;
	Label *env_hint = nullptr;
	ItemList *model_list = nullptr;
	VBoxContainer *profiles_rows_box = nullptr;
	ScrollContainer *model_rows = nullptr;
	VBoxContainer *model_rows_box = nullptr;
	LineEdit *model_search = nullptr;
	String model_filter;
	Label *model_status = nullptr;
	Label *default_model_label = nullptr;
	Button *manage_models_button = nullptr;
	Button *fetch_models = nullptr;
	Button *test_chat = nullptr;
	HTTPRequest *model_request = nullptr;
	HTTPRequest *chat_request = nullptr;
	LineEdit *new_model_edit = nullptr;
	Button *add_model_confirm = nullptr;
	Dictionary model_lists;
	Dictionary fetched_models;
	bool model_request_busy = false;
	bool chat_request_busy = false;
	bool syncing_provider_ui = false;
	String saved_provider_id;
	bool saved_key_set = false;
	LineEdit *fallback_edit = nullptr;
	SpinBox *steps_spin = nullptr;
	SpinBox *images_spin = nullptr;
	SpinBox *turn_images_spin = nullptr;
	SpinBox *rate_spin = nullptr;
	OptionButton *vision_select = nullptr;
	Label *capability_status = nullptr;
};

struct DockArtifactUiState {
	PanelContainer *preview = nullptr;
	PanelContainer *preview_kind = nullptr;
	Label *preview_title = nullptr;
	Label *preview_meta = nullptr;
	Label *preview_path = nullptr;
	TextureRect *preview_image = nullptr;
	Button *preview_reveal = nullptr;
	Button *preview_expand = nullptr;
	Control *receipt_card = nullptr;
	String preview_current_path;
	bool preview_expanded = false;
	Control *drop_overlay = nullptr;
	PanelContainer *drop_panel = nullptr;
	Label *drop_icon = nullptr;
	Label *drop_title = nullptr;
	Label *drop_detail = nullptr;
	Label *drop_preview = nullptr;
};

struct DockApprovalUiState {
	Label *label = nullptr;
	Button *approve = nullptr;
	Button *reject = nullptr;
	Button *allow_always = nullptr;
	Button *reject_always = nullptr;
	Label *preferences = nullptr;
	Control *card = nullptr;
	Control *row = nullptr;
	Control *batch_row = nullptr;
	Label *batch_label = nullptr;
	Button *allow_all = nullptr;
	Button *reject_all = nullptr;
	Label *tray_status = nullptr;
	ItemList *tray_list = nullptr;
	Button *tray_allow = nullptr;
	Button *tray_reject = nullptr;
	Button *tray_open = nullptr;
};

struct DockAgentsUiState {
	Label *status = nullptr;
	Label *roster = nullptr;
	VBoxContainer *active = nullptr;
	Button *roster_toggle = nullptr;
	GridContainer *roster_cards = nullptr;
	bool roster_expanded = false;
	ItemList *list = nullptr;
	VBoxContainer *log_section = nullptr;
	RichTextLabel *view = nullptr;
	Button *log_toggle = nullptr;
	bool log_expanded = false;
	Button *report = nullptr;
	Button *cancel = nullptr;
	CheckBox *auto_resume = nullptr;
	Array subagent_items;
	String selected_subagent_id;
	bool report_pinned = false;
};

struct DockGameUiState {
	PanelContainer *context_bar = nullptr;
	PanelContainer *context_scene_chip = nullptr;
	PanelContainer *context_selection_chip = nullptr;
	PanelContainer *context_script_chip = nullptr;
	MenuButton *context_add = nullptr;
	Label *context_scene = nullptr;
	Label *context_selection = nullptr;
	Label *context_script = nullptr;
	Label *context_detail = nullptr;
	Button *context_refresh = nullptr;
	Button *context_attach = nullptr;
	bool context_show_scene = true;
	bool context_show_selection = true;
	bool context_show_script = true;
	Button *context_toggle = nullptr;
	VBoxContainer *context_panel = nullptr;
	Label *context_status = nullptr;
	RichTextLabel *context_view = nullptr;
	SpinBox *context_spin = nullptr;
};

struct DockReviewUiState {
	ItemList *files = nullptr;
	HBoxContainer *file_bar = nullptr;
	PanelContainer *banner = nullptr;
	Label *banner_title = nullptr;
	Label *meta = nullptr;
	Button *keep = nullptr;
	Button *ask = nullptr;
	VBoxContainer *manual_patch = nullptr;
	Button *manual_toggle = nullptr;
	Label *status = nullptr;
	Label *selected = nullptr;
	RichTextLabel *problems_view = nullptr;
	Button *problems_scan = nullptr;
	Label *problems_status = nullptr;
	TextEdit *diff_input = nullptr;
	RichTextLabel *diff_view = nullptr;
	Button *diff_preview = nullptr;
	Button *diff_accept = nullptr;
	Button *diff_reject = nullptr;
	Label *diff_status = nullptr;
};

struct DockProfileUiState {
	PopupPanel *preference_popup = nullptr;
	VBoxContainer *preference_panel = nullptr;
	ItemList *preference_list = nullptr;
	Button *preference_remove = nullptr;
	Button *preference_clear = nullptr;
	VBoxContainer *form = nullptr;
	LineEdit *route_edit = nullptr;
	LineEdit *name_edit = nullptr;
	LineEdit *endpoint_edit = nullptr;
	OptionButton *style_select = nullptr;
	LineEdit *key_edit = nullptr;
	LineEdit *model_edit = nullptr;
	Button *save_button = nullptr;
	Button *delete_button = nullptr;
	Label *status_label = nullptr;
	String editing_route;
};

struct DockTeamUiState {
	Control *overlay = nullptr;
	ColorRect *scrim = nullptr;
	PanelContainer *drawer = nullptr;
	VBoxContainer *approval_bar = nullptr;
	Label *approval_status = nullptr;
	Button *approval_allow = nullptr;
	Button *approval_deny = nullptr;
	Button *policy_reload = nullptr;
};

struct DockHistoryUiState {
	Button *button = nullptr;
	Control *overlay = nullptr;
	ColorRect *scrim = nullptr;
	PanelContainer *drawer = nullptr;
	VBoxContainer *list = nullptr;
	ScrollContainer *scroll = nullptr;
	Button *clear_done = nullptr;
};

struct DockFlowUiState {
	PanelContainer *approval_card = nullptr;
	Label *approval_title = nullptr;
	Label *approval_meta = nullptr;
	Label *approval_detail = nullptr;
	Button *approval_allow = nullptr;
	Button *approval_allow_always = nullptr;
	Button *approval_reject = nullptr;
	OptionButton *retry_policy_select = nullptr;
	PanelContainer *card_dialog = nullptr;
	Label *card_detail_title = nullptr;
	RichTextLabel *card_detail = nullptr;
	Button *card_retry_edit = nullptr;
	Dictionary card_retry_payload;
	AcceptDialog *retry_dialog = nullptr;
	TextEdit *retry_args_edit = nullptr;
	Label *retry_status = nullptr;
	String retry_call_id;
};

struct DockRegionUiState {
	Control *labels_overlay = nullptr;
	Vector<Control *> label_panels;
	Vector<Label *> label_badges;
	Vector<Control *> label_badge_bgs;
	Button *labels_toggle = nullptr;
	bool labels_visible = false;
	uint64_t labels_refresh_ms = 0;
};

struct DockMcpUiState {
	Label *status_label = nullptr;
	Label *config_path_label = nullptr;
	VBoxContainer *server_list = nullptr;
	AcceptDialog *config_dialog = nullptr;
	TextEdit *config_edit = nullptr;
	Label *config_error = nullptr;
	Label *config_dialog_path = nullptr;
};

struct DockPreviewUiState {
	CheckBox *cache_check = nullptr;
	SpinBox *cache_ttl_spin = nullptr;
	SpinBox *cache_entries_spin = nullptr;
	Label *cache_status = nullptr;
	uint64_t cache_hits = 0;
	uint64_t cache_misses = 0;
	uint64_t cache_evictions = 0;
	uint64_t resized = 0;
	uint64_t skipped = 0;
	uint64_t last_width = 0;
	uint64_t last_height = 0;
};

struct DockRenderCacheState {
	String last_render_phase;
	String last_resources_signature;
	String last_roster_signature;
	String last_subagents_signature;
	String last_cards_signature;
	uint64_t last_cards_prefix_hash = 0;
	uint64_t last_cards_suffix_hash = 0;
	int last_cards_count = 0;
	String last_chat_list_signature;
	String last_role_signature;
	String last_preferences_signature;
	String last_approvals_signature;
};

struct DockChromeUiState {
	Label *status_label = nullptr;
	Label *tools_label = nullptr;
	HBoxContainer *dock_body = nullptr;
	VBoxContainer *dock_page_column = nullptr;
	Label *session_title_label = nullptr;
	Button *new_chat_button = nullptr;
	Button *header_settings = nullptr;
	MenuButton *header_more = nullptr;
	PanelContainer *header_panel = nullptr;
	AgentAtmosphere *atmosphere = nullptr;
	int ui_theme_id = 0;
	Dictionary run_resource_baseline;
	Control *dock_resize_handle = nullptr;
	bool dock_resize_dragging = false;
	float dock_resize_start_x = 0.0f;
	float dock_resize_start_width = 0.0f;
	Label *work_mode_badge = nullptr;
	Label *external_auth_badge = nullptr;
	Label *session_meta_label = nullptr;
	MenuButton *tier_button = nullptr;
	Label *resources_status = nullptr;
	ItemList *resources_list = nullptr;
	Array resource_items;
	RichTextLabel *activity_view = nullptr;
	AcceptDialog *settings_dialog = nullptr;
	TabContainer *settings_tabs = nullptr;
	OptionButton *ui_theme_select = nullptr;
	PanelContainer *theme_preview_panel = nullptr;
	AgentAtmosphere *theme_preview_atmosphere = nullptr;
	Label *theme_preview_title = nullptr;
	Label *theme_preview_desc = nullptr;
	SpinBox *session_budget_spin = nullptr;
	OptionButton *tier_select = nullptr;
	CheckButton *full_access_toggle = nullptr;
	OptionButton *work_mode_select = nullptr;
	ConfirmationDialog *full_tier_dialog = nullptr;
	uint64_t status_hold_ms = 0;
	uint64_t shown_ui_revision = 0;
	bool has_snapshot = false;
	HashMap<String, int> activity_lines;
};

} // namespace agent

#endif // TOOLS_ENABLED
