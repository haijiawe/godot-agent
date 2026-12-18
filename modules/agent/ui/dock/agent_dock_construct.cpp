#include "ui/dock/agent_dock.h"
#include "ui/widgets/agent_atmosphere_control.h"
#include "ui/widgets/agent_composer_input.h"
#include "ui/widgets/agent_dock_resize_handle.h"
#include "ui/shared/ui_detail.h"
#include "ui/shared/ui_theme_variants.h"
#include "ui/shared/ui_tokens.h"
#include "ui/shared/ui_names.h"

#ifdef TOOLS_ENABLED

#include "ui/widgets/agent_atmosphere_control.h"


#include "agent_host.h"
#include "llm/message_content_util.h"
#include "core/agent_prompt.h"
#include "llm/llm_providers.h"
#include "visual/execution_presentation.h"
#include "visual/preview_service.h"

#include "core/io/json.h"
#include "core/io/http_client.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/image.h"
#include "core/io/resource.h"
#include "core/io/resource_loader.h"
#include "core/input/input_event.h"
#include "core/os/os.h"
#include "core/os/time.h"
#include "core/string/translation_server.h"
#include "core/config/project_settings.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/object/message_queue.h"
#include "core/object/script_language.h"
#include "core/templates/hash_set.h"
#include "editor/docks/filesystem_dock.h"
#include "editor/editor_data.h"
#include "editor/editor_interface.h"
#include "editor/editor_node.h"
#include "editor/export/editor_export.h"
#include "editor/gui/editor_bottom_panel.h"
#include "editor/inspector/editor_inspector.h"
#include "editor/inspector/editor_property_name_processor.h"
#include "editor/inspector/editor_resource_picker.h"
#include "editor/script/script_editor_base.h"
#include "editor/script/script_editor_plugin.h"
#include "editor/settings/editor_settings.h"
#include "editor/themes/editor_atmosphere.h"
#include "scene/gui/box_container.h"
#include "scene/gui/button.h"
#include "scene/gui/center_container.h"
#include "scene/gui/check_box.h"
#include "scene/gui/check_button.h"
#include "scene/gui/color_rect.h"
#include "scene/gui/dialogs.h"
#include "scene/gui/flow_container.h"
#include "scene/gui/grid_container.h"
#include "scene/gui/item_list.h"
#include "scene/gui/label.h"
#include "scene/gui/line_edit.h"
#include "scene/gui/margin_container.h"
#include "scene/gui/menu_button.h"
#include "scene/gui/option_button.h"
#include "scene/gui/panel.h"
#include "scene/gui/panel_container.h"
#include "scene/gui/popup.h"
#include "scene/gui/progress_bar.h"
#include "scene/gui/rich_text_label.h"
#include "scene/gui/scroll_container.h"
#include "scene/gui/separator.h"
#include "scene/gui/spin_box.h"
#include "scene/gui/split_container.h"
#include "scene/gui/tab_container.h"
#include "scene/gui/text_edit.h"
#include "scene/gui/texture_button.h"
#include "scene/gui/texture_rect.h"
#include "scene/resources/image_texture.h"
#include "scene/gui/tree.h"
#include "scene/main/window.h"
#include "scene/main/node.h"
#include "scene/main/scene_tree.h"
#include "scene/main/http_request.h"
#include "scene/main/canvas_layer.h"
#include "scene/resources/animation.h"
#include "scene/resources/gradient.h"
#include "scene/resources/gradient_texture.h"
#include "scene/resources/image_texture.h"
#include "scene/resources/style_box_flat.h"
namespace agent {

using namespace ui_names;
using namespace ui_tokens;
using namespace ui_detail;

AgentDock::AgentDock() {
	set_name(kAgent);
	set_title(TTR("Agent"));
	// The dock follows the editor language. Text is authored as English
	// msgids with TTR(), and Godot re-translates labels when the locale changes.
	set_auto_translate_mode(AUTO_TRANSLATE_MODE_ALWAYS);
	set_icon_name("Node3D");
	// The agent is part of the editor, not a popup tool. Keep it in the
	// right-hand dock stack; no floating window, no auto-promoted sidecar.
	set_default_slot(EditorDock::DOCK_SLOT_RIGHT_UL);
	set_side_locked(true);
	set_closable(false);
	set_available_layouts(EditorDock::DOCK_LAYOUT_VERTICAL | EditorDock::DOCK_LAYOUT_HORIZONTAL);
	set_custom_minimum_size(Size2(kAgentDockWidthMin, 300));
	set_theme(_make_agent_theme());
	set_process_unhandled_key_input(true);
	set_process(true);

	VBoxContainer *box = memnew(VBoxContainer);
	box->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	box->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	box->set_theme_type_variation(ui_theme_variants::gap_variation(0));

	// Keep the page stack and the animated atmosphere in one regular child of
	// the dock. The atmosphere is painted above the box but below the artifact
	// drop and history overlays that are added later, so opening those layers
	// never leaves particles floating on top of their controls.
	MarginContainer *content_root = memnew(MarginContainer);
	content_root->set_name(kAgentContentRoot);
	add_child(content_root);
	content_root->add_child(box);

	header_panel = memnew(PanelContainer);
	header_panel->set_name(kAgentHeader);
	Ref<StyleBoxFlat> header_style = _agent_stylebox(kAgentBg, kAgentBorder, 0, 0, 0);
	header_style->set_border_width(SIDE_BOTTOM, 1);
	header_style->set_border_color(kAgentBorder);
	header_style->set_content_margin(SIDE_LEFT, 10);
	header_style->set_content_margin(SIDE_RIGHT, 8);
	header_style->set_content_margin(SIDE_TOP, 0);
	header_style->set_content_margin(SIDE_BOTTOM, 0);
	header_panel->add_theme_style_override("panel", header_style);
	header_panel->set_custom_minimum_size(Size2(0, 54));
	box->add_child(header_panel);

	HBoxContainer *header_row = memnew(HBoxContainer);
	header_row->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	header_panel->add_child(header_row);

	history_button = memnew(Button);
	history_button->set_name(kChatHistoryButton);
	history_button->set_text(String::utf8("☰"));
	history_button->set_flat(true);
	history_button->set_focus_mode(Control::FOCUS_ALL);
	history_button->set_tooltip_text(TTR("Chat History"));
	history_button->set_custom_minimum_size(Size2(kControlMd, kControlMd));
	history_button->set_theme_type_variation(ui_theme_variants::font_size_variation(16));
	history_button->connect("pressed", callable_mp(this, &AgentDock::_toggle_chat_history));
	_agent_apply_ghost_button_styles(history_button);
	header_row->add_child(history_button);

	new_chat_button = memnew(Button);
	new_chat_button->set_name(kChatNewButton);
	new_chat_button->set_text(String::utf8("＋"));
	new_chat_button->set_flat(true);
	new_chat_button->set_focus_mode(Control::FOCUS_ALL);
	new_chat_button->set_tooltip_text(TTR("New Chat"));
	new_chat_button->set_custom_minimum_size(Size2(kControlMd, kControlMd));
	new_chat_button->set_theme_type_variation(ui_theme_variants::font_size_variation(17));
	new_chat_button->connect("pressed", callable_mp(this, &AgentDock::_reset_chat));
	_agent_apply_ghost_button_styles(new_chat_button);
	header_row->add_child(new_chat_button);

	VBoxContainer *title_box = memnew(VBoxContainer);
	title_box->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	title_box->add_theme_constant_override("separation", -9);
	header_row->add_child(title_box);

	HBoxContainer *title_line = memnew(HBoxContainer);
	title_line->set_theme_type_variation(ui_theme_variants::gap_variation(6));
	title_box->add_child(title_line);

	session_title_label = memnew(Label);
	session_title_label->set_name(kChatSessionTitle);
	session_title_label->set_text(TTR("New Chat"));
	// A shrunken Label reports almost no minimum width once ellipsis is enabled,
	// so the title was allocated 21 px and the overrun trimmer erased the text.
	// Reserve a real column and clip at the end instead.
	session_title_label->set_custom_minimum_size(Size2(130, 0));
	session_title_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	session_title_label->set_clip_text(true);
	session_title_label->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
	session_title_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	session_title_label->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 14));
	title_line->add_child(session_title_label);

	// A one-glance team status. It stays hidden until a team is active and
	// intentionally sits on the session title line instead of consuming a row.
	chat_team_badge = memnew(Button);
	chat_team_badge->set_name(kChatTeamBadge);
	chat_team_badge->set_text(TTR("Team -"));
	chat_team_badge->set_flat(true);
	chat_team_badge->set_focus_mode(Control::FOCUS_NONE);
	chat_team_badge->set_tooltip_text(TTR("Team running and queue status; click to open the workbench"));
	chat_team_badge->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	chat_team_badge->add_theme_color_override("font_color", kInfoBlueSoft);
	chat_team_badge->set_custom_minimum_size(Size2(64, 20));
	// The badge sits on the same line as the title and the header meta group, so
	// it keeps a fixed column and clips instead of claiming its full text width
	// and pushing the jobs chip off the dock's right edge.
	chat_team_badge->set_clip_text(true);
	chat_team_badge->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	chat_team_badge->set_visible(false);
	chat_team_badge->connect("pressed", callable_mp(this, &AgentDock::_open_workbench));
	title_line->add_child(chat_team_badge);

	status_label = memnew(Label);
	status_label->set_name(kAgentStatus);
	status_label->set_text(TTR("Agent host initializing..."));
	status_label->set_autowrap_mode(TextServer::AUTOWRAP_OFF);
	status_label->set_text_overrun_behavior(TextServer::OVERRUN_NO_TRIMMING);
	// A clipped Label reports almost no minimum width, so the header meta group
	// (labels, settings, more) keeps its own column instead of being pushed past
	// the dock's right edge when the title and team badge are wide.
	status_label->set_clip_text(true);
	status_label->set_h_size_flags(Control::SIZE_SHRINK_END);
	status_label->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	status_label->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
	status_label->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 11));
	status_label->set_tooltip_text(TTR("Agent host status"));
	// Status reads as a quiet live pill on the meta line instead of competing
	// with the session title for the same baseline.
	PanelContainer *status_pill = memnew(PanelContainer);
	status_pill->set_name("AgentStatusPill");
	status_pill->set_h_size_flags(Control::SIZE_SHRINK_END);
	status_pill->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	Ref<StyleBoxFlat> status_pill_style = _agent_stylebox(kAgentPanel2, kAgentBorder, kRadiusPill, 0, 1);
	status_pill_style->set_corner_radius_all(kRadiusPill);
	status_pill_style->set_content_margin(SIDE_LEFT, 7);
	status_pill_style->set_content_margin(SIDE_RIGHT, 7);
	status_pill_style->set_content_margin(SIDE_TOP, 1);
	status_pill_style->set_content_margin(SIDE_BOTTOM, 1);
	status_pill->add_theme_style_override("panel", status_pill_style);
	status_pill->set_mouse_filter(Control::MOUSE_FILTER_PASS);
	status_pill->add_child(status_label);

	// The second line is the design's "where am I" line: current scene plus the
	// number of files this conversation has touched. It is deliberately quiet;
	// the title and the running state stay the primary scan targets.
	session_meta_label = memnew(Label);
	session_meta_label->set_name(kChatSessionMeta);
	session_meta_label->set_text(TTR("No scene open | No changes"));
	session_meta_label->set_clip_text(true);
	session_meta_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	session_meta_label->add_theme_constant_override("line_spacing", -4);
	session_meta_label->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
	session_meta_label->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	// The second line owns the whole width, so the background-work chip lives
	// here instead of competing with the title line for the header's right edge.
	HBoxContainer *meta_line = memnew(HBoxContainer);
	meta_line->set_theme_type_variation(ui_theme_variants::gap_variation(6));
	session_meta_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	meta_line->add_child(session_meta_label);
	meta_line->add_child(status_pill);
	title_box->add_child(meta_line);

	// Keep the old brand/tool labels for compatibility with layout probes and
	// existing status refreshes, but do not spend header space on them.
	Label *brand = memnew(Label);
	brand->set_name(kAgentBrand);
	brand->set_text(TTR("Agent"));
	brand->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 16));
	brand->set_visible(false);
	header_row->add_child(brand);

	Label *brand_kicker = memnew(Label);
	brand_kicker->set_name(kAgentKicker);
	brand_kicker->set_text(TTR("Game Development"));
	brand_kicker->set_visible(false);
	header_row->add_child(brand_kicker);

	tools_label = memnew(Label);
	tools_label->set_name(kAgentTools);
	tools_label->set_text(String::utf8("—"));
	tools_label->set_visible(false);
	header_row->add_child(tools_label);

	HBoxContainer *header_meta = memnew(HBoxContainer);
	header_meta->set_alignment(BoxContainer::ALIGNMENT_CENTER);
	header_meta->set_h_size_flags(Control::SIZE_SHRINK_END);
	header_meta->set_theme_type_variation(ui_theme_variants::gap_variation(2));
	header_row->add_child(header_meta);

	// DSH ui-jobs trigger. dsh puts it on the session header; the local header is
	// already at its minimum width, so the chip lives in the composer toolbar
	// where the running count stays visible instead of being clipped.
	chat_jobs_button = nullptr;

	region_labels_toggle = memnew(Button);
	region_labels_toggle->set_name(kRegionLabelsToggle);
	region_labels_toggle->set_text(TTR("Labels"));
	region_labels_toggle->set_flat(true);
	region_labels_toggle->set_toggle_mode(true);
	region_labels_toggle->set_focus_mode(Control::FOCUS_ALL);
	region_labels_toggle->set_tooltip_text(TTR("Show region labels"));
	region_labels_toggle->set_custom_minimum_size(Size2(36, kControlMd));
	region_labels_toggle->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	region_labels_toggle->add_theme_color_override("font_hover_color", kAgentText);
	region_labels_toggle->add_theme_color_override("font_pressed_color", kAgentText);
	region_labels_toggle->connect("pressed", callable_mp(this, &AgentDock::_toggle_region_labels));
	_agent_apply_ghost_button_styles(region_labels_toggle);
	header_meta->add_child(region_labels_toggle);

	header_settings = memnew(Button);
	header_settings->set_name(kAgentHeaderSettings);
	header_settings->set_text(String::utf8("⚙"));
	header_settings->set_flat(true);
	header_settings->set_focus_mode(Control::FOCUS_ALL);
	header_settings->set_tooltip_text(TTR("Settings"));
	header_settings->set_custom_minimum_size(Size2(kControlMd, kControlMd));
	header_settings->set_theme_type_variation(ui_theme_variants::font_size_variation(15));
	header_settings->connect("pressed", callable_mp(this, &AgentDock::_open_settings));
	_agent_apply_ghost_button_styles(header_settings);
	header_meta->add_child(header_settings);

	header_more = memnew(MenuButton);
	header_more->set_name(kAgentHeaderMore);
	header_more->set_text(String::utf8("⋯"));
	header_more->set_flat(true);
	header_more->set_focus_mode(Control::FOCUS_ALL);
	header_more->set_tooltip_text(TTR("More"));
	header_more->set_custom_minimum_size(Size2(kControlMd, kControlMd));
	header_more->set_theme_type_variation(ui_theme_variants::font_size_variation(15));
	_agent_apply_ghost_button_styles(header_more);
	PopupMenu *header_popup = header_more->get_popup();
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
	header_meta->add_child(header_more);

	// Single right-dock scheme: no workspace tab strip, no movable rail. The
	// hidden WorkbenchNav below remains only for legacy deep links and probes.
	dock_body = memnew(HBoxContainer);
	dock_body->set_name(kAgentDockBody);
	dock_body->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	dock_body->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	dock_body->add_theme_constant_override("separation", 0);
	box->add_child(dock_body);

	dock_page_column = memnew(VBoxContainer);
	dock_page_column->set_name(kAgentDockPageColumn);
	dock_page_column->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	dock_page_column->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	dock_page_column->add_theme_constant_override("separation", 0);
	dock_body->add_child(dock_page_column);


	// Non-chat pages get a one-line conversation ticker. The team page used to
	// replace the entire conversation with roster cards; this keeps the last
	// exchange visible without stealing the page from the team.
	workbench_context_bar = memnew(PanelContainer);
	workbench_context_bar->set_name(kWorkbenchContextBar);
	Ref<StyleBoxFlat> context_style = _agent_stylebox(kAgentPanel2, kAgentBorder, 0, 4, 0);
	context_style->set_border_width(SIDE_BOTTOM, 1);
	workbench_context_bar->add_theme_style_override("panel", context_style);
	workbench_context_bar->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_context_bar->set_visible(false);
	dock_page_column->add_child(workbench_context_bar);
	dock_page_column->move_child(workbench_context_bar, 0);

	HBoxContainer *context_row = memnew(HBoxContainer);
	context_row->set_name(kWorkbenchContextRow);
	context_row->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	context_row->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	workbench_context_bar->add_child(context_row);

	workbench_context_text = memnew(Label);
	workbench_context_text->set_name(kWorkbenchContextText);
	workbench_context_text->set_text(TTR("Recent chat: no messages in this session yet."));
	workbench_context_text->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_context_text->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	workbench_context_text->set_max_lines_visible(2);
	workbench_context_text->set_clip_text(true);
	workbench_context_text->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	workbench_context_text->set_custom_minimum_size(Size2(0, 26));
	workbench_context_text->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	context_row->add_child(workbench_context_text);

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
	VBoxContainer *chat_tab = memnew(VBoxContainer);
	chat_tab->set_name(kChat);
	chat_tab->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_tab->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chat_tab->set_theme_type_variation(ui_theme_variants::gap_variation(0));
	dock_page_column->add_child(chat_tab);

	VBoxContainer *chat_shell = memnew(VBoxContainer);
	chat_shell->set_name(kChatShell);
	chat_shell->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_shell->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chat_shell->set_theme_type_variation(ui_theme_variants::gap_variation(0));
	chat_tab->add_child(chat_shell);

	// The session strip lives above the conversation instead of taking a fixed
	// 150px column. The dock is usually narrow; the thread deserves the width.
	chat_sidebar_panel = memnew(PanelContainer);
	chat_sidebar_panel->set_name(kChatSidebar);
	chat_sidebar_panel->set_custom_minimum_size(Size2(0, 0));
	Ref<StyleBoxFlat> sidebar_style = _agent_stylebox(kAgentPanel, kAgentBorder, 0, 6, 0);
	sidebar_style->set_border_width(SIDE_BOTTOM, 1);
	sidebar_style->set_border_color(kAgentBorder);
	chat_sidebar_panel->add_theme_style_override("panel", sidebar_style);
	chat_shell->add_child(chat_sidebar_panel);
	// G199: history is a drawer, not a permanent strip. Keep the node contract
	// and all session controls; the ☰ button reveals it on demand.
	chat_sidebar_panel->set_visible(false);

	VBoxContainer *chat_sidebar = memnew(VBoxContainer);
	chat_sidebar->set_name(kChatSidebarBox);
	chat_sidebar->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	chat_sidebar_panel->add_child(chat_sidebar);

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

	chat_select = memnew(OptionButton);
	chat_select->set_name(kChatSelect);
	chat_select->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_select->set_fit_to_longest_item(false);
	chat_select->set_clip_text(true);
	chat_select->set_tooltip_text(TTR("Switch chats; other chats keep running in the background, and you can switch even while this chat is busy"));
	chat_select->add_item(TTR("New Chat"));
	chat_select->connect("item_selected", callable_mp(this, &AgentDock::_select_chat));
	chat_session_row->add_child(chat_select);
	// The dropdown remains the data + signal bridge for existing flows, but the
	// drawer shows a real vertical list of conversations.
	chat_select->set_visible(false);

	chat_search = memnew(LineEdit);
	chat_search->set_name(kChatSearch);
	chat_search->set_placeholder(TTR("Search..."));
	chat_search->set_custom_minimum_size(Size2(92, 0));
	chat_search->set_tooltip_text(TTR("Filter sessions by title; the current session is always kept"));
	chat_search->connect("text_changed", callable_mp(this, &AgentDock::_on_chat_search_changed));
	chat_session_row->add_child(chat_search);

	chat_rename = memnew(Button);
	chat_rename->set_name(kChatRename);
	chat_rename->set_text(TTR("Rename"));
	chat_rename->set_focus_mode(Control::FOCUS_ALL);
	chat_rename->set_tooltip_text(TTR("Rename the current session"));
	chat_rename->connect("pressed", callable_mp(this, &AgentDock::_open_rename_chat));
	chat_session_row->add_child(chat_rename);

	chat_delete = memnew(Button);
	chat_delete->set_name(kChatDelete);
	chat_delete->set_text(TTR("Delete"));
	chat_delete->set_focus_mode(Control::FOCUS_ALL);
	chat_delete->set_tooltip_text(TTR("Delete the current session; at least one session must remain"));
	chat_delete->connect("pressed", callable_mp(this, &AgentDock::_open_delete_chat));
	chat_session_row->add_child(chat_delete);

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
	chat_search->reparent(history_actions_row);
	chat_search->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_search->set_custom_minimum_size(Size2(0, 0));
	chat_rename->reparent(history_actions_row);
	chat_delete->reparent(history_actions_row);
	_agent_apply_ghost_button_styles(history_new);
	_agent_apply_ghost_button_styles(history_close);
	_agent_apply_ghost_button_styles(chat_rename);
	_agent_apply_ghost_button_styles(chat_delete);

	HBoxContainer *role_row = memnew(HBoxContainer);
	role_row->set_name(kChatRoleRow);
	role_row->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	chat_sidebar->add_child(role_row);

	Label *role_label = memnew(Label);
	role_label->set_text(TTR("Role"));
	role_label->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
	role_row->add_child(role_label);

	role_select = memnew(OptionButton);
	role_select->set_name(kChatRoleSelect);
	role_select->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	role_select->set_fit_to_longest_item(false);
	role_select->set_clip_text(true);
	role_select->set_tooltip_text(TTR("Role assigned to this chat by the project team policy; affects tool visibility and execution permission only"));
	role_select->connect("item_selected", callable_mp(this, &AgentDock::_select_role));
	role_row->add_child(role_select);

	roles_menu = memnew(MenuButton);
	roles_menu->set_name(kChatRolesMenu);
	roles_menu->set_text(TTR("Multi-role"));
	roles_menu->set_tooltip_text(TTR("Select multiple project roles for this chat; tool permissions are combined, and any role can deny"));
	roles_menu->get_popup()->set_hide_on_checkable_item_selection(false);
	roles_menu->get_popup()->connect("index_pressed", callable_mp(this, &AgentDock::_toggle_role));
	role_row->add_child(roles_menu);

	role_status = memnew(Label);
	role_status->set_name(kChatRoleStatus);
	role_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	role_status->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	// The dropdown already names the active role; keep the node for probes and
	// tooltips but do not spend a whole line of the narrow dock on it.
	role_status->set_visible(false);
	chat_sidebar->add_child(role_status);

	history_scroll = memnew(ScrollContainer);
	history_scroll->set_name(kChatHistoryScroll);
	history_scroll->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	history_scroll->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chat_sidebar->add_child(history_scroll);

	history_list = memnew(VBoxContainer);
	history_list->set_name(kChatHistoryList);
	history_list->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	history_list->add_theme_constant_override("separation", 2);
	history_scroll->add_child(history_list);
	// Title, then search/actions, then the scrolling list; role picker at bottom.
	chat_sidebar->move_child(history_actions_row, 1);
	chat_sidebar->move_child(role_row, chat_sidebar->get_child_count() - 1);

	HBoxContainer *history_footer = memnew(HBoxContainer);
	history_footer->set_name(kChatHistoryFooter);
	history_footer->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	chat_sidebar->add_child(history_footer);

	history_clear_done = memnew(Button);
	history_clear_done->set_name(kChatHistoryClearDone);
	history_clear_done->set_text(TTR("Clear Finished"));
	history_clear_done->set_flat(true);
	history_clear_done->set_focus_mode(Control::FOCUS_ALL);
	history_clear_done->set_tooltip_text(TTR("Delete all chats that are not running or current; confirmation required"));
	history_clear_done->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	history_clear_done->connect("pressed", callable_mp(this, &AgentDock::_open_clear_finished_chats));
	_agent_apply_ghost_button_styles(history_clear_done);
	history_footer->add_child(history_clear_done);
	chat_sidebar->move_child(history_footer, chat_sidebar->get_child_count() - 1);

	VBoxContainer *chat_main = memnew(VBoxContainer);
	chat_main->set_name(kChatMain);
	chat_main->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_main->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chat_main->set_theme_type_variation(ui_theme_variants::gap_variation(6));
	chat_shell->add_child(chat_main);

	HBoxContainer *chat_header = memnew(HBoxContainer);
	chat_header->set_name(kChatHeader);
	chat_header->set_theme_type_variation(ui_theme_variants::gap_variation(5));
	chat_main->add_child(chat_header);

	PanelContainer *phase_panel = memnew(PanelContainer);
	phase_panel->set_name(kChatPhaseBadge);
	Ref<StyleBoxFlat> phase_style = _agent_stylebox(Color(0.10f, 0.16f, 0.24f), Color(0.24f, 0.40f, 0.62f), 4, 4, 1);
	phase_panel->add_theme_style_override("panel", phase_style);
	chat_header->add_child(phase_panel);

	chat_phase = memnew(Label);
	chat_phase->set_name(kChatPhase);
	chat_phase->set_text(TTR("Idle"));
	chat_phase->set_theme_type_variation(ui_theme_variants::font_size_variation(13));
	chat_phase->add_theme_color_override("font_color", kAgentAccent);
	phase_panel->add_child(chat_phase);

	work_mode_badge = memnew(Label);
	work_mode_badge->set_name(kWorkModeBadge);
	work_mode_badge->set_text(TTR("Project Policy"));
	work_mode_badge->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	work_mode_badge->set_tooltip_text(TTR("Current work mode: sets team roles, duties, and work hints; the permission tier controls tool scope separately"));
	chat_header->add_child(work_mode_badge);

	Control *header_spacer = memnew(Control);
	header_spacer->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_header->add_child(header_spacer);

	context_toggle = memnew(Button);
	context_toggle->set_name(kContextToggle);
	context_toggle->set_text(TTR("Context"));
	context_toggle->set_focus_mode(Control::FOCUS_ALL);
	context_toggle->set_tooltip_text(TTR("View token budget, truncation, and project snapshot for this request"));
	context_toggle->connect("pressed", callable_mp(this, &AgentDock::_toggle_context));
	chat_header->add_child(context_toggle);

	chat_raw_toggle = memnew(Button);
	chat_raw_toggle->set_name(kChatRawToggle);
	chat_raw_toggle->set_text(TTR("Raw"));
	chat_raw_toggle->set_focus_mode(Control::FOCUS_ALL);
	chat_raw_toggle->set_tooltip_text(TTR("Switch between card view and the raw transcript"));
	chat_raw_toggle->connect("pressed", callable_mp(this, &AgentDock::_toggle_chat_raw));
	chat_header->add_child(chat_raw_toggle);
	// G199: phase, work mode, context and raw-log toggles are secondary
	// controls. They live in the ⋯ menu; the session header owns the top line.
	chat_header->set_visible(false);

	// Engine context beats prompt presets: show what the editor is actually
	// looking at, and let the developer pull it into the next request in one
	// click. One compact row, not a two-line form: scene, selection and script
	// are the three pieces a gameplay programmer checks before asking.
	game_context_bar = memnew(PanelContainer);
	game_context_bar->set_name(kGameContextBar);
	game_context_bar->set_custom_minimum_size(Size2(0, 36));
	Ref<StyleBoxFlat> game_context_style = _agent_stylebox(kAgentBg, kAgentBorder, 0, 0, 0);
	game_context_style->set_border_width(SIDE_BOTTOM, 1);
	game_context_style->set_content_margin(SIDE_LEFT, 10);
	game_context_style->set_content_margin(SIDE_RIGHT, 10);
	game_context_style->set_content_margin(SIDE_TOP, 4);
	game_context_style->set_content_margin(SIDE_BOTTOM, 4);
	game_context_bar->add_theme_style_override("panel", game_context_style);
	chat_main->add_child(game_context_bar);

	HFlowContainer *game_context_row = memnew(HFlowContainer);
	game_context_row->set_name(kGameContextRow);
	game_context_row->set_theme_type_variation(ui_theme_variants::gap_variation(6));
	game_context_row->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	game_context_bar->add_child(game_context_row);

	game_context_scene_chip = _make_context_chip(
			"Scene", "GameContextSceneChip", "GameContextScene", game_context_scene,
			"PackedScene", kAgentAccent);
	game_context_scene_chip->set_tooltip_text(TTR("Current edited scene; click to locate in the editor"));
	game_context_scene_chip->set_mouse_filter(Control::MOUSE_FILTER_STOP);
	game_context_scene_chip->connect("gui_input", callable_mp(this, &AgentDock::_on_game_context_chip_input).bind(0));
	game_context_row->add_child(game_context_scene_chip);

	game_context_selection_chip = _make_context_chip(
			TTR("Selection"), "GameContextSelectionChip", "GameContextSelection", game_context_selection,
			"Node3D", kAgentGreen);
	game_context_selection_chip->set_tooltip_text(TTR("Node selected in the scene tree; click to locate in the editor"));
	game_context_selection_chip->set_mouse_filter(Control::MOUSE_FILTER_STOP);
	game_context_selection_chip->connect("gui_input", callable_mp(this, &AgentDock::_on_game_context_chip_input).bind(1));
	game_context_row->add_child(game_context_selection_chip);

	game_context_script_chip = _make_context_chip(
			TTR("Script"), "GameContextScriptChip", "GameContextScript", game_context_script,
			"Script", kAgentPurple);
	game_context_script_chip->set_tooltip_text(TTR("File open in the script editor; click to locate in the editor"));
	game_context_script_chip->set_mouse_filter(Control::MOUSE_FILTER_STOP);
	game_context_script_chip->connect("gui_input", callable_mp(this, &AgentDock::_on_game_context_chip_input).bind(2));
	game_context_row->add_child(game_context_script_chip);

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
	add_context_remove(game_context_scene_chip, "GameContextSceneRemove", 0);
	add_context_remove(game_context_selection_chip, "GameContextSelectionRemove", 1);
	add_context_remove(game_context_script_chip, "GameContextScriptRemove", 2);

	game_context_add = memnew(MenuButton);
	game_context_add->set_name(kGameContextAdd);
	game_context_add->set_text(String::utf8("+"));
	game_context_add->set_flat(true);
	game_context_add->set_focus_mode(Control::FOCUS_ALL);
	game_context_add->set_custom_minimum_size(Size2(24, 24));
	game_context_add->set_tooltip_text(TTR("Add or remove editor context"));
	PopupMenu *context_add_popup = game_context_add->get_popup();
	context_add_popup->set_name(kGameContextAddPopup);
	context_add_popup->add_check_item(TTR("Scene"), 0);
	context_add_popup->add_check_item(TTR("Selection"), 1);
	context_add_popup->add_check_item(TTR("Script"), 2);
	context_add_popup->set_item_checked(0, true);
	context_add_popup->set_item_checked(1, true);
	context_add_popup->set_item_checked(2, true);
	context_add_popup->set_hide_on_checkable_item_selection(false);
	context_add_popup->connect("id_pressed", callable_mp(this, &AgentDock::_on_game_context_toggle));
	game_context_row->add_child(game_context_add);

	game_context_refresh = memnew(Button);
	game_context_refresh->set_name(kGameContextRefresh);
	game_context_refresh->set_button_icon(_editor_icon("Reload"));
	game_context_refresh->set_flat(true);
	game_context_refresh->set_focus_mode(Control::FOCUS_ALL);
	game_context_refresh->set_custom_minimum_size(Size2(24, 24));
	game_context_refresh->set_tooltip_text(TTR("Refresh the current scene, selected node, and open script"));
	game_context_refresh->connect("pressed", callable_mp(this, &AgentDock::_refresh_game_context));
	game_context_row->add_child(game_context_refresh);

	// Kept as a hidden backing label for the full context block copied into the
	// composer; the chip values above are the only visible part.
	game_context_detail = memnew(Label);
	game_context_detail->set_name(kGameContextDetail);
	game_context_detail->set_text(TTR("Selection - | Script -"));
	game_context_detail->set_visible(false);
	game_context_bar->add_child(game_context_detail);

	game_context_attach = memnew(Button);
	game_context_attach->set_name(kGameContextAttach);
	game_context_attach->set_text(TTR("@ Context"));
	game_context_attach->set_button_icon(_editor_icon("Forward"));
	game_context_attach->set_custom_minimum_size(Size2(54, 0));
	game_context_attach->add_theme_font_size_override("font_size", 12);
	game_context_attach->set_tooltip_text(TTR("Attach the current scene, selected node, and script to the input"));
	game_context_attach->connect("pressed", callable_mp(this, &AgentDock::_attach_game_context));
	chat_main->add_child(game_context_attach);

	// The execution stage is deliberately outside ChatBodyScroll: it is the
	// "边聊边看" surface, so it must stay visible while the conversation
	// scrolls underneath it. It hides itself when the chat has no activity.

	// The thread and its status strips scroll as one page; the composer stays
	// pinned to the bottom. This keeps the primary input visible at any dock
	// height and avoids a second nested scroll area around the cards.
	chat_split = memnew(VSplitContainer);
	chat_split->set_name(kChatSplit);
	chat_split->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_split->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chat_main->add_child(chat_split);

	HBoxContainer *chat_scroll_row = memnew(HBoxContainer);
	chat_scroll_row->set_name(kChatScrollRow);
	chat_scroll_row->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_scroll_row->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chat_scroll_row->set_theme_type_variation(ui_theme_variants::gap_variation(0));
	chat_split->add_child(chat_scroll_row);

	chat_body_scroll = memnew(ScrollContainer);
	chat_body_scroll->set_name(kChatBodyScroll);
	chat_body_scroll->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_body_scroll->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chat_body_scroll->set_custom_minimum_size(Size2(0, 120));
	chat_body_scroll->set_horizontal_scroll_mode(ScrollContainer::SCROLL_MODE_DISABLED);
	chat_scroll_row->add_child(chat_body_scroll);

	// dsh TurnNavigator: a rail of ticks beside the transcript, one per turn,
	// that jumps back without scrolling through the whole run. It stays hidden
	// until a thread has more than one turn to navigate.
	chat_turn_rail = memnew(VBoxContainer);
	chat_turn_rail->set_name(kChatTurnRail);
	chat_turn_rail->set_h_size_flags(Control::SIZE_SHRINK_END);
	chat_turn_rail->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chat_turn_rail->set_custom_minimum_size(Size2(12, 0));
	chat_turn_rail->add_theme_constant_override("separation", 2);
	chat_turn_rail->set_mouse_filter(Control::MOUSE_FILTER_PASS);
	chat_turn_rail->set_clip_contents(true);
	chat_turn_rail->set_visible(false);
	chat_scroll_row->add_child(chat_turn_rail);

	if (chat_body_scroll->get_v_scroll_bar() != nullptr) {
		chat_body_scroll->get_v_scroll_bar()->connect("changed", callable_mp(this, &AgentDock::_on_chat_scroll_changed));
		chat_body_scroll->get_v_scroll_bar()->connect("value_changed", callable_mp(this, &AgentDock::_on_chat_scroll_value_changed));
	}

	VBoxContainer *chat_body = memnew(VBoxContainer);
	chat_body->set_name(kChatBody);
	chat_body->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_body->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chat_body->set_theme_type_variation(ui_theme_variants::gap_variation(6));
	chat_body_scroll->add_child(chat_body);

	context_panel = memnew(VBoxContainer);
	context_panel->set_name(kContextPanel);
	context_panel->add_theme_constant_override("separation", 2);
	context_panel->set_visible(false);
	chat_body->add_child(context_panel);

	context_status = memnew(Label);
	context_status->set_name(kContextStatus);
	context_status->set_text(TTR("Context has not been built yet."));
	context_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	context_status->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	context_status->add_theme_color_override("font_color", kInfoBluePale);
	context_panel->add_child(context_status);

	context_view = memnew(RichTextLabel);
	context_view->set_name(kContextLog);
	context_view->set_custom_minimum_size(Size2(0, 120));
	context_view->set_selection_enabled(true);
	context_view->set_fit_content(true);
	context_view->set_scroll_active(false);
	context_view->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	context_panel->add_child(context_view);

	// First-run readiness is a task-level state, not a status-bar footnote.
	// Keep one clear action here; the full provider form stays in Settings.
	model_setup_banner = memnew(PanelContainer);
	model_setup_banner->set_name(kModelSetupBanner);
	model_setup_banner->set_visible(false);
	Ref<StyleBoxFlat> model_setup_style = _agent_stylebox(
			_agent_tinted_surface(Color(0.85f, 0.65f, 0.32f), 0.05f),
			Color(0.85f, 0.65f, 0.32f, 0.34f), 6, 9, 1);
	model_setup_style->set_border_width(SIDE_LEFT, 3);
	model_setup_banner->add_theme_style_override("panel", model_setup_style);
	chat_body->add_child(model_setup_banner);

	HBoxContainer *model_setup_row = memnew(HBoxContainer);
	model_setup_row->set_theme_type_variation(ui_theme_variants::gap_variation(10));
	model_setup_banner->add_child(model_setup_row);

	VBoxContainer *model_setup_copy = memnew(VBoxContainer);
	model_setup_copy->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	model_setup_copy->set_theme_type_variation(ui_theme_variants::gap_variation(1));
	model_setup_row->add_child(model_setup_copy);

	Label *model_setup_title = memnew(Label);
	model_setup_title->set_text(TTR("Connect a model to start"));
	model_setup_title->set_theme_type_variation(ui_theme_variants::font_size_variation(15));
	model_setup_title->add_theme_color_override("font_color", Color(0.96f, 0.86f, 0.66f));
	model_setup_copy->add_child(model_setup_title);

	model_setup_detail = memnew(Label);
	model_setup_detail->set_text(TTR("No API key is configured yet. Add an endpoint, model, and key once; the Agent will remember them for this editor."));
	model_setup_detail->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	model_setup_detail->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 14));
	model_setup_copy->add_child(model_setup_detail);

	model_setup_action = memnew(Button);
	model_setup_action->set_name(kModelSetupAction);
	model_setup_action->set_text(TTR("Configure Model"));
	model_setup_action->set_focus_mode(Control::FOCUS_ALL);
	model_setup_action->set_tooltip_text(TTR("Open provider settings; endpoint, model, and API key are required"));
	model_setup_action->connect("pressed", callable_mp(this, &AgentDock::_open_settings));
	model_setup_row->add_child(model_setup_action);

	chat_empty = memnew(VBoxContainer);
	chat_empty->set_name(kChatEmpty);
	chat_empty->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_empty->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chat_empty->set_alignment(BoxContainer::ALIGNMENT_CENTER);
	chat_empty->add_theme_constant_override("separation", 4);
	chat_body->add_child(chat_empty);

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
	chat_empty->add_child(empty_badge);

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
	chat_empty->add_child(empty_title);

	Label *empty_hint = memnew(Label);
	empty_hint->set_text(TTR("I can read scenes, edit scripts, run the game, and leave changes and verification as cards."));
	empty_hint->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	empty_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	empty_hint->set_custom_minimum_size(Size2(0, 0));
	empty_hint->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	empty_hint->add_theme_color_override("font_color", Color(0.70f, 0.74f, 0.80f));
	chat_empty->add_child(empty_hint);

	Label *empty_examples = memnew(Label);
	empty_examples->set_text(TTR("Ready | Pick an action or describe the gameplay you want."));
	empty_examples->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	empty_examples->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	empty_examples->set_custom_minimum_size(Size2(0, 0));
	empty_examples->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	empty_examples->add_theme_color_override("font_color", Color(0.48f, 0.78f, 0.56f));
	chat_empty->add_child(empty_examples);

	GridContainer *empty_grid = memnew(GridContainer);
	empty_grid->set_name(kChatEmptyGrid);
	empty_grid->set_columns(2);
	empty_grid->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	empty_grid->set_custom_minimum_size(Size2(0, 0));
	empty_grid->add_theme_constant_override("h_separation", 10);
	empty_grid->add_theme_constant_override("v_separation", 10);
	chat_empty->add_child(empty_grid);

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

	chat_cards_margin = memnew(MarginContainer);
	chat_cards_margin->set_name(kChatCardsMargin);
	chat_cards_margin->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_cards_margin->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chat_cards_margin->add_theme_constant_override("margin_left", 14);
	chat_cards_margin->add_theme_constant_override("margin_right", 14);
	chat_cards_margin->add_theme_constant_override("margin_top", 14);
	chat_cards_margin->add_theme_constant_override("margin_bottom", 0);
	chat_cards_margin->set_visible(false);
	chat_body->add_child(chat_cards_margin);

	// The preview is a compact inspector below the transcript: type badge,
	// one metadata line, then a framed image stage. It never replaces the
	// conversation, and the splitter above it can be dragged for a larger view.
	artifact_preview = memnew(PanelContainer);
	artifact_preview->set_name(kArtifactPreviewPanel);
	artifact_preview->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	artifact_preview->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	artifact_preview->set_visible(false);
	Ref<StyleBoxFlat> artifact_preview_style = _agent_stylebox(
			Color(0.055f, 0.075f, 0.112f), Color(0.28f, 0.52f, 0.82f, 0.48f), 8, 9, 1);
	artifact_preview_style->set_border_width(SIDE_LEFT, 3);
	artifact_preview->add_theme_style_override("panel", artifact_preview_style);
	chat_split->add_child(artifact_preview);

	VBoxContainer *artifact_preview_box = memnew(VBoxContainer);
	artifact_preview_box->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	artifact_preview->add_child(artifact_preview_box);

	HBoxContainer *artifact_preview_head = memnew(HBoxContainer);
	artifact_preview_head->set_theme_type_variation(ui_theme_variants::gap_variation(7));
	artifact_preview_box->add_child(artifact_preview_head);

	artifact_preview_kind = _make_artifact_badge(String());
	artifact_preview_head->add_child(artifact_preview_kind);

	artifact_preview_title = memnew(Label);
	artifact_preview_title->set_name(kArtifactPreviewTitle);
	artifact_preview_title->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	artifact_preview_title->set_clip_text(true);
	artifact_preview_title->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	artifact_preview_title->set_theme_type_variation(ui_theme_variants::font_size_variation(15));
	artifact_preview_title->add_theme_color_override("font_color", Color(0.82f, 0.92f, 1.0f));
	artifact_preview_head->add_child(artifact_preview_title);

	artifact_preview_reveal = memnew(Button);
	artifact_preview_reveal->set_name(kArtifactPreviewReveal);
	artifact_preview_reveal->set_text(TTR("Reveal"));
	artifact_preview_reveal->set_focus_mode(Control::FOCUS_ALL);
	artifact_preview_reveal->set_flat(true);
	artifact_preview_reveal->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	artifact_preview_reveal->set_tooltip_text(TTR("Reveal this file in the FileSystem panel"));
	artifact_preview_reveal->connect("pressed", callable_mp(this, &AgentDock::_reveal_current_artifact));
	artifact_preview_head->add_child(artifact_preview_reveal);

	artifact_preview_expand = memnew(Button);
	artifact_preview_expand->set_name(kArtifactPreviewExpand);
	artifact_preview_expand->set_text(TTR("Expand"));
	artifact_preview_expand->set_focus_mode(Control::FOCUS_ALL);
	artifact_preview_expand->set_flat(true);
	artifact_preview_expand->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	artifact_preview_expand->set_tooltip_text(TTR("Show the image at full panel height; the conversation returns when you collapse it"));
	artifact_preview_expand->connect("pressed", callable_mp(this, &AgentDock::_toggle_artifact_expanded));
	artifact_preview_head->add_child(artifact_preview_expand);

	Button *artifact_preview_close = memnew(Button);
	artifact_preview_close->set_name(kArtifactPreviewClose);
	artifact_preview_close->set_text(TTR("Close"));
	artifact_preview_close->set_focus_mode(Control::FOCUS_ALL);
	artifact_preview_close->set_flat(true);
	artifact_preview_close->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	artifact_preview_close->connect("pressed", callable_mp(this, &AgentDock::_hide_artifact_preview));
	artifact_preview_head->add_child(artifact_preview_close);

	artifact_preview_meta = memnew(Label);
	artifact_preview_meta->set_name(kArtifactPreviewMeta);
	artifact_preview_meta->set_clip_text(true);
	artifact_preview_meta->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	artifact_preview_meta->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	artifact_preview_box->add_child(artifact_preview_meta);

	artifact_preview_path = memnew(Label);
	artifact_preview_path->set_name(kArtifactPreviewPath);
	artifact_preview_path->set_visible(false);
	artifact_preview_path->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	artifact_preview_path->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	artifact_preview_box->add_child(artifact_preview_path);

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

	artifact_preview_image = memnew(TextureRect);
	artifact_preview_image->set_name(kArtifactPreviewImage);
	artifact_preview_image->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	artifact_preview_image->set_expand_mode(TextureRect::EXPAND_IGNORE_SIZE);
	artifact_preview_image->set_stretch_mode(TextureRect::STRETCH_KEEP_ASPECT_CENTERED);
	artifact_preview_image->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	artifact_preview_image_frame->add_child(artifact_preview_image);

	chat_cards = memnew(VBoxContainer);
	chat_cards->set_name(kChatCards);
	chat_cards->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_cards->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chat_cards->add_theme_constant_override("separation", 16);
	chat_cards_margin->add_child(chat_cards);

	// G220: an approval is part of the conversation, not a pinned form below it.
	// Keep the legacy ApprovalCard node for compatibility, but render this card
	// in the transcript flow with outcome language and a human-readable summary.
	flow_approval_card = memnew(PanelContainer);
	flow_approval_card->set_name(kChatApprovalCard);
	Ref<StyleBoxFlat> flow_approval_style = _agent_stylebox(
			Color(0.24f, 0.19f, 0.10f), Color(0.65f, 0.48f, 0.20f), 8, 10, 1);
	flow_approval_style->set_border_width(SIDE_LEFT, 3);
	flow_approval_card->add_theme_style_override("panel", flow_approval_style);
	flow_approval_card->set_v_size_flags(Control::SIZE_SHRINK_BEGIN);
	flow_approval_card->set_visible(false);
	chat_cards_margin->add_child(flow_approval_card);

	VBoxContainer *flow_approval_box = memnew(VBoxContainer);
	flow_approval_box->set_name(kChatApprovalBox);
	flow_approval_box->set_theme_type_variation(ui_theme_variants::gap_variation(5));
	flow_approval_card->add_child(flow_approval_box);

	HBoxContainer *flow_approval_head = memnew(HBoxContainer);
	flow_approval_head->set_theme_type_variation(ui_theme_variants::gap_variation(6));
	flow_approval_box->add_child(flow_approval_head);

	flow_approval_title = memnew(Label);
	flow_approval_title->set_name(kChatApprovalTitle);
	flow_approval_title->set_text(TTR("Waiting for Your Approval"));
	flow_approval_title->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	flow_approval_title->set_theme_type_variation(ui_theme_variants::font_size_variation(15));
	flow_approval_title->add_theme_color_override("font_color", kWarnGoldLight);
	flow_approval_head->add_child(flow_approval_title);

	flow_approval_meta = memnew(Label);
	flow_approval_meta->set_name(kChatApprovalMeta);
	flow_approval_meta->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	flow_approval_meta->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	flow_approval_meta->add_theme_color_override("font_color", Color(0.86f, 0.76f, 0.55f));
	flow_approval_box->add_child(flow_approval_meta);

	Label *flow_detail_label = memnew(Label);
	flow_detail_label->set_name(kChatApprovalDetail);
	flow_detail_label->set_text(TTR("Runs after approval; write tools write directly to project files."));
	flow_detail_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	flow_detail_label->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
	flow_approval_box->add_child(flow_detail_label);
	this->flow_approval_detail = flow_detail_label;

	HBoxContainer *flow_approval_buttons = memnew(HBoxContainer);
	flow_approval_buttons->set_name(kChatApprovalButtons);
	flow_approval_buttons->set_theme_type_variation(ui_theme_variants::gap_variation(5));
	flow_approval_box->add_child(flow_approval_buttons);

	flow_approval_allow = memnew(Button);
	flow_approval_allow->set_name(kChatApprovalAllow);
	flow_approval_allow->set_text(TTR("Allow Once"));
	flow_approval_allow->set_focus_mode(Control::FOCUS_ALL);
	flow_approval_allow->add_theme_color_override("font_color", kAgentGreen);
	flow_approval_allow->add_theme_style_override("normal",
			_agent_stylebox(kOkGreenBg, kOkGreenDeep, 4, 7, 1));
	flow_approval_allow->add_theme_style_override("hover",
			_agent_stylebox(kOkGreenBgAlt, kAgentGreen, 4, 7, 1));
	flow_approval_allow->connect("pressed", callable_mp(this, &AgentDock::_approve_chat));
	flow_approval_buttons->add_child(flow_approval_allow);

	flow_approval_allow_always = memnew(Button);
	flow_approval_allow_always->set_name(kChatApprovalAllowAlways);
	flow_approval_allow_always->set_text(TTR("Always Allow"));
	flow_approval_allow_always->set_focus_mode(Control::FOCUS_ALL);
	flow_approval_allow_always->add_theme_color_override("font_color", kAgentGreen);
	flow_approval_allow_always->add_theme_style_override("normal",
			_agent_stylebox(kOkGreenBg, kOkGreenDeep, 4, 7, 1));
	flow_approval_allow_always->add_theme_style_override("hover",
			_agent_stylebox(kOkGreenBgAlt, kAgentGreen, 4, 7, 1));
	flow_approval_allow_always->set_tooltip_text(TTR("Remember this tool for this chat and skip approval next time"));
	flow_approval_allow_always->connect("pressed", callable_mp(this, &AgentDock::_approve_chat_always));
	flow_approval_buttons->add_child(flow_approval_allow_always);

	flow_approval_reject = memnew(Button);
	flow_approval_reject->set_name(kChatApprovalReject);
	flow_approval_reject->set_text(TTR("Reject"));
	flow_approval_reject->set_focus_mode(Control::FOCUS_ALL);
	flow_approval_reject->add_theme_color_override("font_color", kAgentRed);
	flow_approval_reject->add_theme_style_override("normal",
			_agent_stylebox(Color(0.17f, 0.10f, 0.10f), Color(0.62f, 0.28f, 0.28f), 4, 7, 1));
	flow_approval_reject->add_theme_style_override("hover",
			_agent_stylebox(Color(0.26f, 0.13f, 0.13f), kAgentRed, 4, 7, 1));
	flow_approval_reject->connect("pressed", callable_mp(this, &AgentDock::_reject_chat));
	flow_approval_buttons->add_child(flow_approval_reject);

	chat_view = memnew(RichTextLabel);
	chat_view->set_name(kChatLog);
	chat_view->set_selection_enabled(true);
	chat_view->set_fit_content(true);
	chat_view->set_scroll_active(false);
	chat_view->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	chat_view->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chat_view->set_visible(false);
	chat_body->add_child(chat_view);

	chat_status = memnew(Label);
	chat_status->set_name(kChatStatus);
	chat_status->set_text(TTR("No model configured. Open Settings to set the endpoint, model name, and API key."));
	chat_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	chat_status->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 14));
	chat_body->add_child(chat_status);

	PanelContainer *approval_card_panel = memnew(PanelContainer);
	approval_card_panel->set_name(kApprovalCard);
	Ref<StyleBoxFlat> approval_style = _agent_stylebox(
			Color(0.22f, 0.17f, 0.09f), Color(0.58f, 0.42f, 0.18f), 6, 8, 1);
	approval_card_panel->add_theme_style_override("panel", approval_style);
	approval_card_panel->set_visible(false);
	chat_main->add_child(approval_card_panel);
	approval_card = approval_card_panel;

	HBoxContainer *approval_box = memnew(HBoxContainer);
	approval_box->set_name(kApprovalRow);
	approval_box->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	approval_card_panel->add_child(approval_box);
	approval_row = approval_box;

	approval_label = memnew(Label);
	approval_label->set_name(kApprovalText);
	approval_label->set_text(TTR("Waiting for Approval"));
	approval_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	approval_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	approval_label->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	approval_label->set_modulate(kWarnGold);
	approval_row->add_child(approval_label);

	approval_approve = memnew(Button);
	approval_approve->set_name(kApprovalAllow);
	approval_approve->set_text(TTR("Allow"));
	approval_approve->set_focus_mode(Control::FOCUS_ALL);
	approval_approve->connect("pressed", callable_mp(this, &AgentDock::_approve_chat));
	approval_row->add_child(approval_approve);

	approval_reject = memnew(Button);
	approval_reject->set_name(kApprovalReject);
	approval_reject->set_text(TTR("Reject"));
	approval_reject->set_focus_mode(Control::FOCUS_ALL);
	approval_reject->connect("pressed", callable_mp(this, &AgentDock::_reject_chat));
	approval_row->add_child(approval_reject);

	approval_allow_always = memnew(Button);
	approval_allow_always->set_name(kApprovalAllowAlways);
	approval_allow_always->set_text(TTR("Always Allow"));
	approval_allow_always->set_focus_mode(Control::FOCUS_ALL);
	approval_allow_always->set_tooltip_text(TTR("Remember this tool for this chat and skip approval next time"));
	approval_allow_always->connect("pressed", callable_mp(this, &AgentDock::_approve_chat_always));
	approval_row->add_child(approval_allow_always);

	approval_reject_always = memnew(Button);
	approval_reject_always->set_name(kApprovalRejectAlways);
	approval_reject_always->set_text(TTR("Always Reject"));
	approval_reject_always->set_focus_mode(Control::FOCUS_ALL);
	approval_reject_always->set_tooltip_text(TTR("Remember this tool for this chat and reject it automatically next time"));
	approval_reject_always->connect("pressed", callable_mp(this, &AgentDock::_reject_chat_always));
	approval_row->add_child(approval_reject_always);

	approval_preferences = memnew(Label);
	approval_preferences->set_name(kApprovalPreferences);
	approval_preferences->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	approval_preferences->set_theme_type_variation(ui_theme_variants::font_size_variation(13));
	approval_preferences->add_theme_color_override("font_color", Color(0.65f, 0.75f, 0.85f));

	preference_panel = memnew(VBoxContainer);
	preference_panel->set_name(kPreferencePanel);
	preference_panel->add_theme_constant_override("separation", 2);
	preference_panel->set_visible(true);

	preference_list = memnew(ItemList);
	preference_list->set_name(kPreferenceList);
	preference_list->set_custom_minimum_size(Size2(0, 56));
	preference_list->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	preference_panel->add_child(preference_list);

	HBoxContainer *preference_actions = memnew(HBoxContainer);
	preference_actions->set_name(kPreferenceActions);
	preference_actions->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	preference_panel->add_child(preference_actions);

	preference_remove = memnew(Button);
	preference_remove->set_name(kPreferenceRemove);
	preference_remove->set_text(TTR("Remove Selected"));
	preference_remove->set_focus_mode(Control::FOCUS_ALL);
	preference_remove->set_tooltip_text(TTR("Remove this tool's allow or deny preference in this chat"));
	preference_remove->connect("pressed", callable_mp(this, &AgentDock::_remove_preference));
	preference_actions->add_child(preference_remove);

	preference_clear = memnew(Button);
	preference_clear->set_name(kPreferenceClear);
	preference_clear->set_text(TTR("Clear Preferences"));
	preference_clear->set_focus_mode(Control::FOCUS_ALL);
	preference_clear->set_tooltip_text(TTR("Clear all tool preferences in this chat"));
	preference_clear->connect("pressed", callable_mp(this, &AgentDock::_clear_preferences));
	preference_actions->add_child(preference_clear);

	// Approval preferences are a settings surface, not a permanent transcript
	// row. Keep the controls in a popup opened from the header ⋯ menu.
	preference_popup = memnew(PopupPanel);
	preference_popup->set_name(kPreferencePopup);
	// A fixed 400x260 settings popup: without this, the first popup_centered()
	// clamps to the hidden body's full-height cached minimum (820px).
	preference_popup->set_wrap_controls(false);
	chat_body->add_child(preference_popup);

	VBoxContainer *preference_popup_body = memnew(VBoxContainer);
	preference_popup_body->set_name(kPreferencePopupBody);
	preference_popup_body->set_custom_minimum_size(Size2(360, 40));
	preference_popup_body->set_theme_type_variation(ui_theme_variants::gap_variation(6));
	preference_popup->add_child(preference_popup_body);

	Label *preference_title = memnew(Label);
	preference_title->set_text(TTR("Approval Preferences"));
	preference_title->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 15));
	preference_popup_body->add_child(preference_title);

	Label *preference_hint = memnew(Label);
	preference_hint->set_text(TTR("Tool-level allow or deny preferences for this chat; the permission tier is unchanged."));
	preference_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	preference_hint->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	preference_popup_body->add_child(preference_hint);

	preference_popup_body->add_child(approval_preferences);
	preference_popup_body->add_child(preference_panel);

	approval_batch_row = memnew(HBoxContainer);
	approval_batch_row->set_name(kApprovalBatchRow);
	approval_batch_row->add_theme_constant_override("separation", 4);
	approval_batch_row->set_visible(false);
	chat_main->add_child(approval_batch_row);

	approval_batch_label = memnew(Label);
	approval_batch_label->set_name(kApprovalBatchText);
	approval_batch_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	approval_batch_label->set_theme_type_variation(ui_theme_variants::font_size_variation(13));
	approval_batch_label->set_modulate(Color(1, 0.75f, 0.35f));
	approval_batch_row->add_child(approval_batch_label);

	approval_allow_all = memnew(Button);
	approval_allow_all->set_name(kApprovalAllowAll);
	approval_allow_all->set_text(TTR("Allow All"));
	approval_allow_all->set_focus_mode(Control::FOCUS_ALL);
	approval_allow_all->set_tooltip_text(TTR("Approve all pending tool calls in every chat"));
	approval_allow_all->connect("pressed", callable_mp(this, &AgentDock::_approve_all_chats));
	approval_batch_row->add_child(approval_allow_all);

	approval_reject_all = memnew(Button);
	approval_reject_all->set_name(kApprovalRejectAll);
	approval_reject_all->set_text(TTR("Reject All"));
	approval_reject_all->set_focus_mode(Control::FOCUS_ALL);
	approval_reject_all->set_tooltip_text(TTR("Reject all pending tool calls in every chat"));
	approval_reject_all->connect("pressed", callable_mp(this, &AgentDock::_reject_all_chats));
	approval_batch_row->add_child(approval_reject_all);

	approval_row->set_visible(false);

	HBoxContainer *chat_model_bar = memnew(HBoxContainer);
	chat_model_bar->set_name(kChatModelBar);
	chat_model_bar->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	chat_main->add_child(chat_model_bar);

	Label *chat_model_caption = memnew(Label);
	chat_model_caption->set_text(TTR("Model"));
	chat_model_caption->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
	chat_model_bar->add_child(chat_model_caption);

	chat_model_button = memnew(Button);
	chat_model_button->set_name(kChatModelButton);
	chat_model_button->set_text(TTR("Model: Not Configured"));
	chat_model_button->set_flat(true);
	chat_model_button->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	chat_model_button->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_model_button->set_tooltip_text(TTR("Switch the model for this chat; new chats reuse the last choice"));
	chat_model_button->connect("pressed", callable_mp(this, &AgentDock::_open_chat_model_popup));
	chat_model_bar->add_child(chat_model_button);
	// G199: the model picker belongs in the composer toolbar, not on its own
	// row above the input. The row stays as a stable parent until the composer
	// exists, then the button is reparented and the row hidden.
	chat_model_bar->set_visible(false);

	chat_model_popup = memnew(PanelContainer);
	chat_model_popup->set_name(kChatModelPopup);
	chat_model_popup->set_visible(false);
	chat_model_popup->set_z_index(100);
	chat_model_popup->set_clip_contents(true);
	Ref<StyleBoxFlat> model_popup_style = _agent_stylebox(
			kPanelDeep, kSelectionWash, 12, 4, 1);
	model_popup_style->set_corner_radius_all(12);
	model_popup_style->set_shadow_color(kScrim);
	model_popup_style->set_shadow_size(14);
	chat_model_popup->add_theme_style_override("panel", model_popup_style);
	VBoxContainer *model_popup_box = memnew(VBoxContainer);
	model_popup_box->set_theme_type_variation(ui_theme_variants::gap_variation(2));
	chat_model_popup->add_child(model_popup_box);

	// DSH ModelSelect root: two drill-in rows (Model / Effort). The model and
	// effort lists are panes in the same card, never separate popups.
	chat_model_menu_root = memnew(VBoxContainer);
	chat_model_menu_root->set_name(kChatModelMenuRoot);
	chat_model_menu_root->add_theme_constant_override("separation", 2);
	model_popup_box->add_child(chat_model_menu_root);

	Button *chat_model_menu_model = _make_agent_menu_row(TTR("Model"), TTR("Select model"), true, &chat_model_menu_model_value);
	chat_model_menu_model->set_name(kChatModelMenuModel);
	chat_model_menu_model->connect("pressed", callable_mp(this, &AgentDock::_set_chat_model_menu_pane).bind(1));
	chat_model_menu_root->add_child(chat_model_menu_model);

	Button *chat_model_menu_effort = _make_agent_menu_row(TTR("Effort"), TTR("Default"), true, &chat_model_menu_effort_value);
	chat_model_menu_effort->set_name(kChatModelMenuEffort);
	chat_model_menu_effort->connect("pressed", callable_mp(this, &AgentDock::_set_chat_model_menu_pane).bind(2));
	chat_model_menu_root->add_child(chat_model_menu_effort);
	chat_model_menu_effort_row = chat_model_menu_effort;

	HSeparator *model_menu_separator = memnew(HSeparator);
	chat_model_menu_root->add_child(model_menu_separator);

	chat_manage_models = memnew(Button);
	chat_manage_models->set_name(kChatManageModels);
	chat_manage_models->set_text(TTR("Manage Models..."));
	chat_manage_models->set_text_alignment(HORIZONTAL_ALIGNMENT_LEFT);
	chat_manage_models->set_flat(false);
	chat_manage_models->set_focus_mode(Control::FOCUS_ALL);
	chat_manage_models->set_custom_minimum_size(Size2(0, 34));
	chat_manage_models->add_theme_style_override("normal", _agent_menu_row_style(kTransparent));
	chat_manage_models->add_theme_style_override("hover", _agent_menu_row_style(kWashA055));
	chat_manage_models->add_theme_style_override("pressed", _agent_menu_row_style(kWashA09));
	chat_manage_models->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 14));
	chat_manage_models->set_tooltip_text(TTR("Open provider settings to fetch the model catalog or add a model id manually"));
	chat_manage_models->connect("pressed", callable_mp(this, &AgentDock::_open_models_from_chat));
	chat_model_menu_root->add_child(chat_manage_models);

	// Model pane: a back row, a compact search, then provider-grouped models.
	chat_model_menu_models = memnew(VBoxContainer);
	chat_model_menu_models->set_name(kChatModelMenuModels);
	chat_model_menu_models->set_visible(false);
	chat_model_menu_models->add_theme_constant_override("separation", 4);
	model_popup_box->add_child(chat_model_menu_models);

	HBoxContainer *model_pane_head = memnew(HBoxContainer);
	model_pane_head->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	chat_model_menu_models->add_child(model_pane_head);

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

	chat_model_search = memnew(LineEdit);
	chat_model_search->set_name(kChatModelSearch);
	chat_model_search->set_placeholder(TTR("Search models..."));
	chat_model_search->set_clear_button_enabled(true);
	chat_model_search->set_custom_minimum_size(Size2(0, 30));
	chat_model_search->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	chat_model_search->connect("text_changed", callable_mp(this, &AgentDock::_on_chat_model_search_changed));
	chat_model_search->connect("gui_input", callable_mp(this, &AgentDock::_on_chat_model_search_gui_input));
	chat_model_menu_models->add_child(chat_model_search);

	chat_model_status = memnew(Label);
	chat_model_status->set_name(kChatModelStatus);
	chat_model_status->set_text(TTR("Choose from the current provider's catalog."));
	chat_model_status->set_autowrap_mode(TextServer::AUTOWRAP_OFF);
	chat_model_status->set_clip_text(true);
	chat_model_status->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	chat_model_status->set_custom_minimum_size(Size2(240, 0));
	chat_model_status->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	chat_model_menu_models->add_child(chat_model_status);

	ScrollContainer *model_menu_scroll = memnew(ScrollContainer);
	model_menu_scroll->set_name(kChatModelMenuScroll);
	model_menu_scroll->set_custom_minimum_size(Size2(0, 176));
	model_menu_scroll->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	model_menu_scroll->set_horizontal_scroll_mode(ScrollContainer::SCROLL_MODE_DISABLED);
	model_menu_scroll->set_vertical_scroll_mode(ScrollContainer::SCROLL_MODE_AUTO);
	chat_model_menu_models->add_child(model_menu_scroll);

	chat_model_group_list = memnew(VBoxContainer);
	chat_model_group_list->set_name(kChatModelGroupList);
	chat_model_group_list->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_model_group_list->add_theme_constant_override("separation", 1);
	model_menu_scroll->add_child(chat_model_group_list);

	// Compatibility mirror for older probes and for the selection callbacks:
	// it is never shown, but it still owns the filtered catalog indices.
	chat_model_list = memnew(ItemList);
	chat_model_list->set_name(kChatModelList);
	chat_model_list->set_visible(false);
	chat_model_list->set_select_mode(ItemList::SELECT_SINGLE);
	chat_model_list->connect("item_selected", callable_mp(this, &AgentDock::_on_chat_model_selected));
	chat_model_menu_models->add_child(chat_model_list);

	// Effort pane: the same drill-in geometry, with descriptions because
	// "auto / low / medium / high" alone does not tell a user what changes.
	chat_model_menu_efforts = memnew(VBoxContainer);
	chat_model_menu_efforts->set_name(kChatModelMenuEfforts);
	chat_model_menu_efforts->set_visible(false);
	chat_model_menu_efforts->add_theme_constant_override("separation", 2);
	model_popup_box->add_child(chat_model_menu_efforts);

	HBoxContainer *effort_pane_head = memnew(HBoxContainer);
	effort_pane_head->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	chat_model_menu_efforts->add_child(effort_pane_head);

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

	chat_model_effort_list = memnew(VBoxContainer);
	chat_model_effort_list->set_name(kChatModelEffortList);
	chat_model_effort_list->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_model_effort_list->add_theme_constant_override("separation", 1);
	chat_model_menu_efforts->add_child(chat_model_effort_list);

	// Backing controls kept for existing settings/callback code. The visible
	// effort rows forward their index here; programmatic select() emits nothing.
	chat_reasoning_select = memnew(OptionButton);
	chat_reasoning_select->set_name(kChatReasoningSelect);
	chat_reasoning_select->set_visible(false);
	chat_reasoning_select->add_item(TTR("Default"), 0);
	chat_reasoning_select->set_item_metadata(0, "auto");
	chat_reasoning_select->add_item(TTR("Low"), 1);
	chat_reasoning_select->set_item_metadata(1, "low");
	chat_reasoning_select->add_item(TTR("Medium"), 2);
	chat_reasoning_select->set_item_metadata(2, "medium");
	chat_reasoning_select->add_item(TTR("High"), 3);
	chat_reasoning_select->set_item_metadata(3, "high");
	chat_reasoning_select->connect("item_selected", callable_mp(this, &AgentDock::_on_chat_reasoning_selected));
	chat_model_menu_efforts->add_child(chat_reasoning_select);

	// dsh lists effort levels as plain names and leaves the provider default
	// unexplained in the menu; the hint only adds a second line of chrome.
	chat_reasoning_hint = memnew(Label);
	chat_reasoning_hint->set_name(kChatReasoningHint);
	chat_reasoning_hint->set_visible(false);
	chat_reasoning_hint->set_text(String());
	chat_reasoning_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	chat_reasoning_hint->set_custom_minimum_size(Size2(240, 0));
	chat_reasoning_hint->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	chat_model_menu_efforts->add_child(chat_reasoning_hint);

	// A CanvasLayer keeps this overlay out of the dock's MarginContainer
	// layout, so it stays a compact floating card instead of stretching to
	// the full dock height.
	CanvasLayer *model_popup_layer = memnew(CanvasLayer);
	model_popup_layer->set_layer(100);
	add_child(model_popup_layer);
	model_popup_layer->add_child(chat_model_popup);

	// DSH ui-commands popupSelect: one card anchored to the composer that lists
	// the '/' catalogue, filters it locally (the provider is never re-queried),
	// ranks plain-prefix matches first, and closes on Escape.
	chat_command_popup = memnew(PanelContainer);
	chat_command_popup->set_name(kChatCommandPopup);
	chat_command_popup->set_visible(false);
	chat_command_popup->set_z_index(120);
	chat_command_popup->set_clip_contents(true);
	Ref<StyleBoxFlat> command_style = _agent_stylebox(
			kPanelDeep, kSelectionWash, 12, 6, 1);
	command_style->set_corner_radius_all(12);
	command_style->set_shadow_color(kScrim);
	command_style->set_shadow_size(14);
	chat_command_popup->add_theme_style_override("panel", command_style);
	VBoxContainer *command_box = memnew(VBoxContainer);
	command_box->set_theme_type_variation(ui_theme_variants::gap_variation(3));
	chat_command_popup->add_child(command_box);

	Label *command_title = memnew(Label);
	command_title->set_name(kChatCommandTitle);
	command_title->set_text(TTR("Commands"));
	command_title->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
	command_box->add_child(command_title);

	chat_command_rows = memnew(VBoxContainer);
	chat_command_rows->set_name(kChatCommandRows);
	chat_command_rows->add_theme_constant_override("separation", 1);
	command_box->add_child(chat_command_rows);

	chat_command_hint = memnew(Label);
	chat_command_hint->set_name(kChatCommandHint);
	chat_command_hint->set_text(TTR("Up/Down move, Enter run, Esc close"));
	chat_command_hint->set_clip_text(true);
	chat_command_hint->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	command_box->add_child(chat_command_hint);

	model_popup_layer->add_child(chat_command_popup);

	// DSH ui-reference: one '@' popup with a files section and a sessions
	// section. Picking a file inserts an '@path' mention at the caret; a folder
	// keeps the quote open so completion can descend one level.
	chat_reference_popup = memnew(PanelContainer);
	chat_reference_popup->set_name(kChatReferencePopup);
	chat_reference_popup->set_visible(false);
	chat_reference_popup->set_z_index(120);
	chat_reference_popup->set_clip_contents(true);
	Ref<StyleBoxFlat> reference_style = _agent_stylebox(
			kPanelDeep, kSelectionWash, 12, 6, 1);
	reference_style->set_corner_radius_all(12);
	reference_style->set_shadow_color(kScrim);
	reference_style->set_shadow_size(14);
	chat_reference_popup->add_theme_style_override("panel", reference_style);
	VBoxContainer *reference_box = memnew(VBoxContainer);
	reference_box->set_theme_type_variation(ui_theme_variants::gap_variation(3));
	chat_reference_popup->add_child(reference_box);

	Label *reference_title = memnew(Label);
	reference_title->set_name(kChatReferenceTitle);
	reference_title->set_text(TTR("Reference"));
	reference_title->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
	reference_box->add_child(reference_title);

	chat_reference_rows = memnew(VBoxContainer);
	chat_reference_rows->set_name(kChatReferenceRows);
	chat_reference_rows->add_theme_constant_override("separation", 1);
	reference_box->add_child(chat_reference_rows);

	Label *reference_hint = memnew(Label);
	reference_hint->set_name(kChatReferenceHint);
	reference_hint->set_text(TTR("Up/Down move, Enter insert, Esc close"));
	reference_hint->set_clip_text(true);
	reference_hint->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	reference_box->add_child(reference_hint);

	model_popup_layer->add_child(chat_reference_popup);

	// DSH ui-jobs panel: one row per live job with a status dot, its label, the
	// status word and its progress. Local jobs are subagents, so progress is
	// steps taken rather than wall-clock time.
	chat_jobs_popup = memnew(PanelContainer);
	chat_jobs_popup->set_name(kChatJobsPopup);
	chat_jobs_popup->set_visible(false);
	chat_jobs_popup->set_z_index(120);
	chat_jobs_popup->set_clip_contents(true);
	Ref<StyleBoxFlat> jobs_style = _agent_stylebox(
			kPanelDeep, kSelectionWash, 12, 6, 1);
	jobs_style->set_corner_radius_all(12);
	jobs_style->set_shadow_color(kScrim);
	jobs_style->set_shadow_size(14);
	chat_jobs_popup->add_theme_style_override("panel", jobs_style);
	VBoxContainer *jobs_box = memnew(VBoxContainer);
	jobs_box->set_theme_type_variation(ui_theme_variants::gap_variation(3));
	chat_jobs_popup->add_child(jobs_box);

	Label *jobs_title = memnew(Label);
	jobs_title->set_text(TTR("Background work"));
	jobs_title->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
	jobs_box->add_child(jobs_title);

	chat_jobs_rows = memnew(VBoxContainer);
	chat_jobs_rows->set_name(kChatJobsRows);
	chat_jobs_rows->add_theme_constant_override("separation", 1);
	jobs_box->add_child(chat_jobs_rows);

	model_popup_layer->add_child(chat_jobs_popup);

	// G199 changes summary: files the model has actually written in this chat.
	// It points at the review view; it does not pretend to be a revertable
	// transaction, which is reserved for the explicit patch preview below.
	changes_bar = memnew(PanelContainer);
	changes_bar->set_name(kChatChangesBar);
	Ref<StyleBoxFlat> changes_style = _agent_stylebox(
			Color(0.09f, 0.13f, 0.18f), Color(0.22f, 0.38f, 0.56f), 4, 4, 1);
	changes_style->set_border_width(SIDE_TOP, 2);
	changes_bar->add_theme_style_override("panel", changes_style);
	changes_bar->set_custom_minimum_size(Size2(0, 32));
	changes_bar->set_visible(false);
	chat_main->add_child(changes_bar);

	HBoxContainer *changes_row = memnew(HBoxContainer);
	changes_row->set_name(kChatChangesRow);
	changes_row->set_theme_type_variation(ui_theme_variants::gap_variation(6));
	changes_bar->add_child(changes_row);

	Label *changes_caption = memnew(Label);
	changes_caption->set_text(TTR("Pending Review"));
	changes_caption->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	changes_caption->add_theme_color_override("font_color", kAgentAccent);
	changes_row->add_child(changes_caption);

	changes_label = memnew(Label);
	changes_label->set_name(kChatChangesLabel);
	changes_label->set_h_size_flags(Control::SIZE_SHRINK_BEGIN);
	changes_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	changes_label->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 12));
	changes_row->add_child(changes_label);

	changes_detail = memnew(Label);
	changes_detail->set_name(kChatChangesDetail);
	changes_detail->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	changes_detail->set_clip_text(true);
	changes_detail->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	changes_detail->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	changes_row->add_child(changes_detail);

	changes_review = memnew(Button);
	changes_review->set_name(kChatChangesReview);
	changes_review->set_text(TTR("View Changes"));
	changes_review->set_flat(true);
	changes_review->set_focus_mode(Control::FOCUS_ALL);
	changes_review->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	changes_review->add_theme_color_override("font_color", kInfoBlueMid);
	changes_review->set_tooltip_text(TTR("Locate the changed files in the editor"));
	changes_review->connect("pressed", callable_mp(this, &AgentDock::_review_changes_in_editor));
	changes_row->add_child(changes_review);

	changes_revert = memnew(Button);
	changes_revert->set_name(kChatChangesRevertAll);
	changes_revert->set_text(TTR("Revert All"));
	changes_revert->set_flat(true);
	changes_revert->set_focus_mode(Control::FOCUS_ALL);
	changes_revert->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	changes_revert->add_theme_color_override("font_color", kAgentRed);
	changes_revert->set_tooltip_text(TTR("Restore files written in this chat to their pre-write state; files changed afterward are skipped"));
	changes_revert->connect("pressed", callable_mp(this, &AgentDock::_revert_changes));
	changes_row->add_child(changes_revert);

	changes_keep = memnew(Button);
	changes_keep->set_name(kChatChangesKeepAll);
	changes_keep->set_text(TTR("Keep All"));
	changes_keep->set_flat(true);
	changes_keep->set_focus_mode(Control::FOCUS_ALL);
	changes_keep->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	changes_keep->add_theme_color_override("font_color", kOkGreenMutedAlt);
	changes_keep->set_tooltip_text(TTR("Confirm this round of changes is kept; you can still review them later"));
	changes_keep->connect("pressed", callable_mp(this, &AgentDock::_acknowledge_changes));
	changes_row->add_child(changes_keep);

	// G199 pending-changes bar. It is shown only when a diff preview is actually
	// waiting for a decision, so it is an action surface rather than decoration.
	pending_bar = memnew(PanelContainer);
	pending_bar->set_name(kPendingChangesBar);
	Ref<StyleBoxFlat> pending_style = _agent_stylebox(
			Color(0.17f, 0.14f, 0.09f), Color(0.55f, 0.42f, 0.16f), 4, 4, 1);
	pending_style->set_border_width(SIDE_TOP, 2);
	pending_bar->add_theme_style_override("panel", pending_style);
	pending_bar->set_custom_minimum_size(Size2(0, 34));
	pending_bar->set_visible(false);
	chat_main->add_child(pending_bar);

	HBoxContainer *pending_row = memnew(HBoxContainer);
	pending_row->set_name(kPendingChangesRow);
	pending_row->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	pending_bar->add_child(pending_row);

	Label *pending_caption = memnew(Label);
	pending_caption->set_text(TTR("Pending Review"));
	pending_caption->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	pending_caption->add_theme_color_override("font_color", kAgentAmber);
	pending_row->add_child(pending_caption);

	pending_label = memnew(Label);
	pending_label->set_name(kPendingChangesLabel);
	pending_label->set_text(TTR("1 patch pending review"));
	pending_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	pending_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	pending_label->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 12));
	pending_row->add_child(pending_label);

	pending_revert = memnew(Button);
	pending_revert->set_name(kPendingRevertAll);
	pending_revert->set_text(TTR("Revert All"));
	pending_revert->set_flat(true);
	pending_revert->set_focus_mode(Control::FOCUS_ALL);
	pending_revert->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	pending_revert->add_theme_color_override("font_color", kAgentRed);
	pending_revert->set_tooltip_text(TTR("Reject the current patch without writing to disk"));
	pending_revert->connect("pressed", callable_mp(this, &AgentDock::_reject_diff));
	pending_row->add_child(pending_revert);

	pending_keep = memnew(Button);
	pending_keep->set_name(kPendingKeepAll);
	pending_keep->set_text(TTR("Keep All"));
	pending_keep->set_flat(true);
	pending_keep->set_focus_mode(Control::FOCUS_ALL);
	pending_keep->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	pending_keep->add_theme_color_override("font_color", kOkGreenMutedAlt);
	pending_keep->set_tooltip_text(TTR("Accept the current patch and write it to disk"));
	pending_keep->connect("pressed", callable_mp(this, &AgentDock::_accept_diff));
	pending_row->add_child(pending_keep);

	// Team strip: the design's "several roles are working" line. It uses the
	// same roster data as the header badge but gets a full row so the running
	// and queued counts do not compete with the session title.
	chat_team_strip = memnew(PanelContainer);
	chat_team_strip->set_name(kChatTeamStrip);
	Ref<StyleBoxFlat> team_strip_style = _agent_stylebox(Color(0.16f, 0.13f, 0.25f), Color(0.42f, 0.34f, 0.62f), 5, 5, 1);
	team_strip_style->set_border_width(SIDE_TOP, 1);
	chat_team_strip->add_theme_style_override("panel", team_strip_style);
	chat_team_strip->set_custom_minimum_size(Size2(0, 32));
	chat_team_strip->set_visible(false);
	chat_main->add_child(chat_team_strip);

	HBoxContainer *team_strip_row = memnew(HBoxContainer);
	team_strip_row->set_name(kChatTeamStripRow);
	team_strip_row->set_theme_type_variation(ui_theme_variants::gap_variation(6));
	chat_team_strip->add_child(team_strip_row);

	Label *team_strip_dot = memnew(Label);
	team_strip_dot->set_text(String::utf8("◆"));
	team_strip_dot->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	team_strip_dot->add_theme_color_override("font_color", Color(0.68f, 0.62f, 1.0f));
	team_strip_row->add_child(team_strip_dot);

	chat_team_strip_label = memnew(Label);
	chat_team_strip_label->set_name(kChatTeamStripLabel);
	chat_team_strip_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_team_strip_label->set_clip_text(true);
	chat_team_strip_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	chat_team_strip_label->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	chat_team_strip_label->add_theme_color_override("font_color", Color(0.82f, 0.78f, 1.0f));
	team_strip_row->add_child(chat_team_strip_label);

	Button *team_strip_open = memnew(Button);
	team_strip_open->set_name(kChatTeamStripOpen);
	team_strip_open->set_text(TTR("Workbench >"));
	team_strip_open->set_flat(true);
	team_strip_open->set_focus_mode(Control::FOCUS_ALL);
	team_strip_open->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	team_strip_open->add_theme_color_override("font_color", Color(0.72f, 0.66f, 1.0f));
	team_strip_open->connect("pressed", callable_mp(this, &AgentDock::_open_workbench));
	team_strip_row->add_child(team_strip_open);

	chat_composer = memnew(PanelContainer);
	chat_composer->set_name(kChatComposer);
	Ref<StyleBoxFlat> composer_style = _agent_stylebox(kAgentPanel, kAgentBorder, 14, 10, 1);
	// A soft elevated card that belongs to the chat surface. Each world's shape
	// rule still tightens or rounds it through _agent_stylebox().
	composer_style->set_shadow_color(kScrimSoft);
	composer_style->set_shadow_size(3);
	composer_style->set_shadow_offset(Vector2(0, 2));
	chat_composer->add_theme_style_override("panel", composer_style);
	chat_main->add_child(chat_composer);

	VBoxContainer *composer_box = memnew(VBoxContainer);
	composer_box->set_theme_type_variation(ui_theme_variants::gap_variation(6));
	chat_composer->add_child(composer_box);

	// Vercel's chat UI only follows new tokens while the reader is already at
	// the bottom, and floats a way back when they are not. The button lives
	// just above the composer so it never scrolls out of reach.
	chat_jump_row = memnew(HBoxContainer);
	chat_jump_row->set_name(kChatJumpRow);
	chat_jump_row->set_alignment(BoxContainer::ALIGNMENT_END);
	chat_jump_row->set_visible(false);
	composer_box->add_child(chat_jump_row);

	chat_jump_latest = memnew(Button);
	chat_jump_latest->set_name(kChatJumpLatest);
	chat_jump_latest->set_text(String::utf8("Jump to latest"));
	chat_jump_latest->set_focus_mode(Control::FOCUS_ALL);
	chat_jump_latest->set_tooltip_text(String::utf8("Scroll the transcript to the newest message"));
	chat_jump_latest->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	chat_jump_latest->add_theme_color_override("font_hover_color", kAgentText);
	_agent_apply_outline_chip_styles(chat_jump_latest, 0, 8);
	chat_jump_latest->connect("pressed", callable_mp(this, &AgentDock::_jump_to_latest));
	chat_jump_row->add_child(chat_jump_latest);

	composer_attachments = memnew(VBoxContainer);
	composer_attachments->set_name(kComposerAttachments);
	composer_attachments->add_theme_constant_override("separation", 4);
	composer_attachments->set_visible(false);
	composer_box->add_child(composer_attachments);

	AgentComposerInput *composer_input = memnew(AgentComposerInput);
	chat_input = composer_input;
	chat_input->set_name(kChatInput);
	chat_input->set_placeholder(TTR("Describe a gameplay task, / for actions, @ to reference nodes..."));
	chat_input->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_input->set_custom_minimum_size(Size2(0, 52));
	chat_input->set_fit_content_height_enabled(true);
	chat_input->set_line_wrapping_mode(TextEdit::LINE_WRAPPING_BOUNDARY);
	chat_input->set_theme_type_variation(ui_theme_variants::font_size_variation(15));
	Ref<StyleBoxEmpty> composer_input_style;
	composer_input_style.instantiate();
	composer_input_style->set_content_margin(SIDE_LEFT, 6);
	composer_input_style->set_content_margin(SIDE_RIGHT, 6);
	composer_input_style->set_content_margin(SIDE_TOP, 4);
	composer_input_style->set_content_margin(SIDE_BOTTOM, 0);
	chat_input->add_theme_style_override("normal", composer_input_style);
	chat_input->add_theme_style_override("focus", composer_input_style);
	chat_input->add_theme_style_override("read_only", composer_input_style);
	composer_input->set_submit_callable(callable_mp(this, &AgentDock::_send_chat));
	composer_input->set_command_callable(callable_mp(this, &AgentDock::_handle_composer_popup_key));
	chat_input->connect("text_changed", callable_mp(this, &AgentDock::_on_chat_input_changed));
	composer_box->add_child(chat_input);

	// DSH composer: the textarea is the card; a single bottom row carries the
	// tools on the left and the model / send cluster on the right. Anything
	// that reads like a settings form above the input is deliberately gone.
	HBoxContainer *composer_toolbar = memnew(HBoxContainer);
	composer_toolbar->set_name(kChatComposerToolbar);
	composer_toolbar->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	composer_box->add_child(composer_toolbar);

	// DSH ui-plan seat: a pill that exists only while the conversation plans,
	// and whose click is exactly the '/plan off' command.
	chat_plan_chip = memnew(Button);
	chat_plan_chip->set_name(kChatPlanChip);
	chat_plan_chip->set_visible(false);
	chat_plan_chip->set_text(TTR("Plan"));
	chat_plan_chip->set_tooltip_text(TTR("Plan mode is on - click to turn off (/plan off)"));
	chat_plan_chip->set_focus_mode(Control::FOCUS_ALL);
	chat_plan_chip->set_clip_text(true);
	chat_plan_chip->set_custom_minimum_size(Size2(0, 22));
	chat_plan_chip->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	chat_plan_chip->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	chat_plan_chip->add_theme_color_override("font_color", Color(0.98f, 0.80f, 0.42f));
	chat_plan_chip->add_theme_color_override("font_hover_color", Color(1.0f, 0.90f, 0.64f));
	Ref<StyleBoxFlat> plan_normal = _agent_stylebox(Color(0.36f, 0.26f, 0.09f, 0.55f), Color(0.76f, 0.55f, 0.22f, 0.60f), 999, 8, 1);
	plan_normal->set_corner_radius_all(999);
	chat_plan_chip->add_theme_style_override("normal", plan_normal);
	Ref<StyleBoxFlat> plan_hover = _agent_stylebox(Color(0.46f, 0.33f, 0.11f, 0.70f), Color(0.88f, 0.64f, 0.26f, 0.75f), 999, 8, 1);
	plan_hover->set_corner_radius_all(999);
	chat_plan_chip->add_theme_style_override("hover", plan_hover);
	Ref<StyleBoxFlat> plan_pressed = _agent_stylebox(Color(0.30f, 0.22f, 0.08f, 0.80f), Color(0.76f, 0.55f, 0.22f, 0.85f), 999, 8, 1);
	plan_pressed->set_corner_radius_all(999);
	chat_plan_chip->add_theme_style_override("pressed", plan_pressed);
	chat_plan_chip->connect("pressed", callable_mp(this, &AgentDock::_on_chat_plan_chip_pressed));
	composer_toolbar->add_child(chat_plan_chip);

	// The transcript has four detail levels; without a visible chip the reader
	// never finds the one that shows thinking and every tool step.
	chat_view_button = memnew(Button);
	chat_view_button->set_name(kChatViewMode);
	chat_view_button->set_text(TTR("Standard"));
	chat_view_button->set_tooltip_text(TTR("Transcript detail. Click to cycle: Compact, Standard, Detailed, Verbose. Verbose shows thinking and every tool step."));
	chat_view_button->set_focus_mode(Control::FOCUS_ALL);
	chat_view_button->set_custom_minimum_size(Size2(58, 26));
	chat_view_button->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	chat_view_button->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	chat_view_button->add_theme_color_override("font_hover_color", kAgentText);
	chat_view_button->add_theme_color_override("font_pressed_color", kAgentText);
	Ref<StyleBoxFlat> view_normal = _agent_stylebox(kTransparent, kAgentBorder, kRadiusPill, 0, 1);
	view_normal->set_corner_radius_all(kRadiusPill);
	view_normal->set_content_margin(SIDE_LEFT, 10);
	view_normal->set_content_margin(SIDE_RIGHT, 10);
	view_normal->set_content_margin(SIDE_TOP, 3);
	view_normal->set_content_margin(SIDE_BOTTOM, 3);
	chat_view_button->add_theme_style_override("normal", view_normal);
	Ref<StyleBoxFlat> view_hover = _agent_stylebox(kWashA06, kAgentAccent, kRadiusPill, 0, 1);
	view_hover->set_corner_radius_all(kRadiusPill);
	view_hover->set_content_margin(SIDE_LEFT, 10);
	view_hover->set_content_margin(SIDE_RIGHT, 10);
	view_hover->set_content_margin(SIDE_TOP, 3);
	view_hover->set_content_margin(SIDE_BOTTOM, 3);
	chat_view_button->add_theme_style_override("hover", view_hover);
	Ref<StyleBoxFlat> view_pressed = _agent_stylebox(kWashA10, kAgentAccent, kRadiusPill, 0, 1);
	view_pressed->set_corner_radius_all(kRadiusPill);
	view_pressed->set_content_margin(SIDE_LEFT, 10);
	view_pressed->set_content_margin(SIDE_RIGHT, 10);
	view_pressed->set_content_margin(SIDE_TOP, 3);
	view_pressed->set_content_margin(SIDE_BOTTOM, 3);
	chat_view_button->add_theme_style_override("pressed", view_pressed);
	Ref<StyleBoxFlat> view_focus = _agent_stylebox(kTransparent, kAgentAccent, kRadiusPill, 0, 1);
	view_focus->set_corner_radius_all(kRadiusPill);
	view_focus->set_content_margin(SIDE_LEFT, 10);
	view_focus->set_content_margin(SIDE_RIGHT, 10);
	view_focus->set_content_margin(SIDE_TOP, 3);
	view_focus->set_content_margin(SIDE_BOTTOM, 3);
	chat_view_button->add_theme_style_override("focus", view_focus);
	chat_view_button->connect("pressed", callable_mp(this, &AgentDock::_cycle_chat_view_mode));
	composer_toolbar->add_child(chat_view_button);

	// dsh ui-jobs trigger, same tertiary treatment as the plan pill: it only
	// exists while this conversation has running or queued background work.
	chat_jobs_button = memnew(Button);
	chat_jobs_button->set_name(kChatJobsButton);
	chat_jobs_button->set_visible(false);
	chat_jobs_button->set_flat(true);
	chat_jobs_button->set_focus_mode(Control::FOCUS_ALL);
	chat_jobs_button->set_custom_minimum_size(Size2(0, 22));
	chat_jobs_button->set_theme_type_variation(ui_theme_variants::font_size_variation(13));
	chat_jobs_button->add_theme_color_override("font_color", kInfoBluePaleAlt);
	chat_jobs_button->add_theme_color_override("font_hover_color", kInfoBlueLight);
	chat_jobs_button->set_tooltip_text(TTR("Background work in this conversation"));
	chat_jobs_button->connect("pressed", callable_mp(this, &AgentDock::_toggle_chat_jobs_popup));
	composer_toolbar->add_child(chat_jobs_button);


	game_context_attach->set_text(String::utf8("@"));
	game_context_attach->set_button_icon(Ref<Texture2D>());
	game_context_attach->set_custom_minimum_size(Size2(28, 28));
	game_context_attach->set_flat(true);
	game_context_attach->add_theme_font_size_override("font_size", 16);
	game_context_attach->set_tooltip_text(TTR("Attach the current scene, selected node, and script to the input"));
	game_context_attach->reparent(composer_toolbar);
	_agent_apply_ghost_button_styles(game_context_attach);

	MenuButton *action_menu = memnew(MenuButton);
	action_menu->set_name(kChatActionMenu);
	action_menu->set_text(String::utf8("+"));
	action_menu->set_flat(true);
	action_menu->set_focus_mode(Control::FOCUS_ALL);
	action_menu->set_tooltip_text(TTR("Insert a common action; you can still edit it before sending"));
	action_menu->set_custom_minimum_size(Size2(28, 28));
	action_menu->set_theme_type_variation(ui_theme_variants::font_size_variation(18));
	PopupMenu *action_popup = action_menu->get_popup();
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
	_agent_apply_ghost_button_styles(action_menu);
	composer_toolbar->add_child(action_menu);

	tier_button = memnew(MenuButton);
	tier_button->set_name(kAgentTierButton);
	tier_button->set_text(TTR("Ask Every Time"));
	tier_button->set_flat(true);
	tier_button->set_focus_mode(Control::FOCUS_ALL);
	tier_button->set_clip_text(true);
	tier_button->set_tooltip_text(TTR("Current agent permission; click to switch. Reads run automatically; writes follow the selected policy."));
	tier_button->set_custom_minimum_size(Size2(0, 28));
	tier_button->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	tier_button->set_theme_type_variation(ui_theme_variants::font_size_variation(13));
	tier_button->add_theme_color_override("font_color", kTextSoft);
	tier_button->add_theme_color_override("font_hover_color", kAgentText);
	tier_button->add_theme_color_override("font_pressed_color", kAgentText);
	Ref<StyleBoxFlat> tier_normal = _agent_stylebox(kTransparent, kTransparent, kRadiusPill, 0, 0);
	tier_normal->set_corner_radius_all(kRadiusPill);
	tier_normal->set_content_margin(SIDE_LEFT, 8);
	tier_normal->set_content_margin(SIDE_RIGHT, 4);
	tier_normal->set_content_margin(SIDE_TOP, 3);
	tier_normal->set_content_margin(SIDE_BOTTOM, 3);
	tier_button->add_theme_style_override("normal", tier_normal);
	Ref<StyleBoxFlat> tier_hover = _agent_stylebox(kWashA06, kTransparent, kRadiusPill, 0, 0);
	tier_hover->set_corner_radius_all(kRadiusPill);
	tier_hover->set_content_margin(SIDE_LEFT, 8);
	tier_hover->set_content_margin(SIDE_RIGHT, 4);
	tier_hover->set_content_margin(SIDE_TOP, 3);
	tier_hover->set_content_margin(SIDE_BOTTOM, 3);
	tier_button->add_theme_style_override("hover", tier_hover);
	Ref<StyleBoxFlat> tier_pressed = _agent_stylebox(kWashA10, kTransparent, kRadiusPill, 0, 0);
	tier_pressed->set_corner_radius_all(kRadiusPill);
	tier_pressed->set_content_margin(SIDE_LEFT, 8);
	tier_pressed->set_content_margin(SIDE_RIGHT, 4);
	tier_pressed->set_content_margin(SIDE_TOP, 3);
	tier_pressed->set_content_margin(SIDE_BOTTOM, 3);
	tier_button->add_theme_style_override("pressed", tier_pressed);
	Ref<StyleBoxFlat> tier_focus = _agent_stylebox(kTransparent, kAgentAccent, kRadiusPill, 0, 1);
	tier_focus->set_corner_radius_all(kRadiusPill);
	tier_focus->set_content_margin(SIDE_LEFT, 8);
	tier_focus->set_content_margin(SIDE_RIGHT, 4);
	tier_focus->set_content_margin(SIDE_TOP, 3);
	tier_focus->set_content_margin(SIDE_BOTTOM, 3);
	tier_button->add_theme_style_override("focus", tier_focus);
	PopupMenu *tier_popup = tier_button->get_popup();
	tier_popup->set_name(kAgentTierPopup);
	tier_popup->add_item(TTR("Ask Every Time"), 1);
	tier_popup->set_item_tooltip(tier_popup->get_item_index(1), TTR("Ask before changing scenes, writing scripts, or running the game; reads run automatically."));
	tier_popup->add_item(TTR("Auto Approve"), 2);
	tier_popup->set_item_tooltip(tier_popup->get_item_index(2), TTR("Ask only for high-risk operations; routine changes run automatically."));
	tier_popup->add_item(TTR("Allow All"), 3);
	tier_popup->set_item_tooltip(tier_popup->get_item_index(3), TTR("No more confirmations; recommended only for controlled local projects."));
	tier_popup->connect("id_pressed", callable_mp(this, &AgentDock::_select_tier));
	composer_toolbar->add_child(tier_button);

	full_tier_dialog = memnew(ConfirmationDialog);
	full_tier_dialog->set_name(kFullTierDialog);
	full_tier_dialog->set_title(TTR("Allow All?"));
	full_tier_dialog->set_text(TTR("The agent will no longer ask before writing scenes, editing scripts, or running the game.\nUse this only in controlled local projects."));
	full_tier_dialog->get_ok_button()->set_text(TTR("Allow All"));
	full_tier_dialog->connect("confirmed", callable_mp(this, &AgentDock::_confirm_full_tier));
	add_child(full_tier_dialog);

	Control *composer_spacer = memnew(Control);
	composer_spacer->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	composer_toolbar->add_child(composer_spacer);

	chat_model_button->reparent(composer_toolbar);
	chat_model_button->set_text(String());
	chat_model_button->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_model_button->set_stretch_ratio(0.5f);
	chat_model_button->set_custom_minimum_size(Size2(kControlMd * 2 + kSpaceSm, kControlMd));
	chat_model_button->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	chat_model_button->set_clip_text(true);
	chat_model_button->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	Ref<StyleBoxFlat> model_chip_normal = _agent_stylebox(kTransparent, kTransparent, 14, 0, 0);
	model_chip_normal->set_corner_radius_all(14);
	model_chip_normal->set_content_margin(SIDE_LEFT, 8);
	model_chip_normal->set_content_margin(SIDE_RIGHT, 6);
	model_chip_normal->set_content_margin(SIDE_TOP, 3);
	model_chip_normal->set_content_margin(SIDE_BOTTOM, 3);
	Ref<StyleBoxFlat> model_chip_hover = _agent_stylebox(kWashA065, kTransparent, 14, 0, 0);
	model_chip_hover->set_corner_radius_all(14);
	model_chip_hover->set_content_margin(SIDE_LEFT, 8);
	model_chip_hover->set_content_margin(SIDE_RIGHT, 6);
	model_chip_hover->set_content_margin(SIDE_TOP, 3);
	model_chip_hover->set_content_margin(SIDE_BOTTOM, 3);
	chat_model_button->add_theme_style_override("normal", model_chip_normal);
	chat_model_button->add_theme_style_override("hover", model_chip_hover);
	chat_model_button->add_theme_style_override("pressed", model_chip_hover);
	chat_model_button->add_theme_style_override("focus", model_chip_normal);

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
	chat_model_button->add_child(model_chip_pad);

	HBoxContainer *model_chip_line = memnew(HBoxContainer);
	model_chip_line->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	model_chip_line->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	model_chip_pad->add_child(model_chip_line);

	chat_model_chip_name = memnew(Label);
	chat_model_chip_name->set_name(kChatModelChipName);
	chat_model_chip_name->set_text(TTR("Select model"));
	chat_model_chip_name->set_custom_minimum_size(Size2(0, 0));
	chat_model_chip_name->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_model_chip_name->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	chat_model_chip_name->set_clip_text(true);
	chat_model_chip_name->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	chat_model_chip_name->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	chat_model_chip_name->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
	chat_model_chip_name->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	chat_model_chip_name->add_theme_color_override("font_color", kTextSoft);
	model_chip_line->add_child(chat_model_chip_name);

	chat_model_chip_effort = memnew(Label);
	chat_model_chip_effort->set_name(kChatModelChipEffort);
	chat_model_chip_effort->set_text(TTR("Default"));
	chat_model_chip_effort->set_auto_translate_mode(Node::AUTO_TRANSLATE_MODE_DISABLED);
	chat_model_chip_effort->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	chat_model_chip_effort->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
	chat_model_chip_effort->set_h_size_flags(Control::SIZE_SHRINK_END);
	chat_model_chip_effort->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	chat_model_chip_effort->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	chat_model_chip_effort->add_theme_color_override("font_color", kMutedSoft);
	model_chip_line->add_child(chat_model_chip_effort);

	Label *model_chip_chevron = memnew(Label);
	model_chip_chevron->set_text(String::utf8("⌄"));
	model_chip_chevron->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
	model_chip_chevron->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	model_chip_chevron->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	model_chip_chevron->add_theme_color_override("font_color", kMutedSoft);
	model_chip_line->add_child(model_chip_chevron);

	chat_cancel = memnew(Button);
	chat_cancel->set_name(kChatCancel);
	// Same slot and the same circle as the send button: Stream Chat and Vercel
	// both swap Send for Stop in place, so the eye never has to hunt for a
	// second control while a run is in flight.
	chat_cancel->set_text(String::utf8("■"));
	chat_cancel->set_focus_mode(Control::FOCUS_ALL);
	chat_cancel->set_tooltip_text(TTR("Stop this run"));
	chat_cancel->set_custom_minimum_size(Size2(34, 34));
	chat_cancel->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	chat_cancel->connect("pressed", callable_mp(this, &AgentDock::_cancel_chat));
	chat_cancel->set_visible(false);
	composer_toolbar->add_child(chat_cancel);

	chat_send = memnew(Button);
	chat_send->set_name(kChatSend);
	chat_send->set_text(String::utf8("↑"));
	chat_send->set_focus_mode(Control::FOCUS_ALL);
	chat_send->set_tooltip_text(TTR("Send message"));
	chat_send->connect("pressed", callable_mp(this, &AgentDock::_send_chat));
	composer_toolbar->add_child(chat_send);

	// The left tools are quiet glyphs, not a row of colored settings labels.
	game_context_attach->add_theme_color_override("font_color", kTextSoft);
	game_context_attach->add_theme_color_override("font_hover_color", kAgentText);
	action_menu->add_theme_color_override("font_color", kTextSoft);
	action_menu->add_theme_color_override("font_hover_color", kAgentText);
	chat_model_button->add_theme_color_override("font_color", kTransparent);
	chat_model_button->add_theme_color_override("font_hover_color", kTransparent);
	chat_cancel->add_theme_color_override("font_color", Color(0.88f, 0.68f, 0.68f));

	// DSH's send control is a 34px circle with a single upward arrow. It stays
	// the only filled control in the composer, so the eye lands there.
	Ref<StyleBoxFlat> send_normal = _agent_stylebox(
			kAccentDeep, Color(0.4157f, 0.6000f, 0.9647f, 0.55f), 17, 0, 1);
	Ref<StyleBoxFlat> send_hover = _agent_stylebox(
			kAccentMid, Color(0.5176f, 0.6784f, 1.0f, 0.65f), 17, 0, 0);
	Ref<StyleBoxFlat> send_pressed = _agent_stylebox(
			kAccentDark, Color(0.3529f, 0.5216f, 0.8784f, 0.60f), 17, 0, 0);
	Ref<StyleBoxFlat> send_disabled = _agent_stylebox(
			Color(0.2000f, 0.2196f, 0.2588f), Color(0.2392f, 0.2588f, 0.3098f), 17, 0, 0);
	send_normal->set_corner_radius_all(17);
	send_hover->set_corner_radius_all(17);
	send_pressed->set_corner_radius_all(17);
	send_disabled->set_corner_radius_all(17);
	chat_send->add_theme_style_override("normal", send_normal);
	chat_send->add_theme_style_override("hover", send_hover);
	chat_send->add_theme_style_override("pressed", send_pressed);
	chat_send->add_theme_style_override("disabled", send_disabled);
	chat_send->add_theme_color_override("font_color", Color(0.98f, 0.99f, 1.0f));
	chat_send->add_theme_color_override("font_hover_color", kWhite);
	chat_send->add_theme_color_override("font_pressed_color", kWhite);
	chat_send->add_theme_color_override("font_disabled_color", Color(0.55f, 0.58f, 0.64f));
	chat_send->set_theme_type_variation(ui_theme_variants::font_size_variation(19));
	chat_send->set_custom_minimum_size(Size2(34, 34));

	// The stop disc mirrors the send disc in size and shape; only the hue says
	// "this ends the run instead of starting one".
	Ref<StyleBoxFlat> stop_normal = _agent_stylebox(
			Color(0.5647f, 0.2353f, 0.2549f), Color(0.8902f, 0.4549f, 0.4549f, 0.55f), 17, 0, 1);
	Ref<StyleBoxFlat> stop_hover = _agent_stylebox(
			Color(0.6941f, 0.2941f, 0.3137f), Color(0.9686f, 0.5333f, 0.5333f, 0.65f), 17, 0, 0);
	Ref<StyleBoxFlat> stop_pressed = _agent_stylebox(
			Color(0.4510f, 0.1882f, 0.2039f), Color(0.7608f, 0.3725f, 0.3725f, 0.60f), 17, 0, 0);
	chat_cancel->add_theme_style_override("normal", stop_normal);
	chat_cancel->add_theme_style_override("hover", stop_hover);
	chat_cancel->add_theme_style_override("pressed", stop_pressed);
	chat_cancel->add_theme_color_override("font_color", Color(1, 0.95f, 0.95f));
	chat_cancel->add_theme_color_override("font_hover_color", kWhite);

	HBoxContainer *chat_actions = memnew(HBoxContainer);
	chat_actions->set_name(kChatActions);
	chat_actions->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	composer_box->add_child(chat_actions);
	chat_actions->set_visible(false);

	chat_reset = memnew(Button);
	chat_reset->set_name(kChatReset);
	chat_reset->set_text(TTR("New Chat"));
	chat_reset->set_focus_mode(Control::FOCUS_ALL);
	chat_reset->connect("pressed", callable_mp(this, &AgentDock::_reset_chat));
	chat_actions->add_child(chat_reset);

	chat_settings = memnew(Button);
	chat_settings->set_name(kChatSettings);
	chat_settings->set_text(TTR("Settings"));
	chat_settings->set_focus_mode(Control::FOCUS_ALL);
	chat_settings->connect("pressed", callable_mp(this, &AgentDock::_open_settings));
	chat_actions->add_child(chat_settings);

	Label *composer_hint = memnew(Label);
	composer_hint->set_name(kComposerHint);
	composer_hint->set_text(TTR("Enter to send | Shift+Enter for a new line"));
	composer_hint->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_RIGHT);
	composer_hint->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	// DSH keeps the composer to one card. The hint remains in the tree for
	// keyboard discoverability and probes, but it does not add a second row.
	composer_hint->set_visible(false);
	composer_box->add_child(composer_hint);

	// G202: the run state belongs below the composer, like a status bar in a
	// chat client. It used to sit inside the scrolling thread, where it competed
	// with the transcript and disappeared when the user scrolled back.
	PanelContainer *status_bar = memnew(PanelContainer);
	status_bar->set_name(kChatStatusBar);
	Ref<StyleBoxFlat> status_style = _agent_stylebox(kAgentBg, kAgentBorder, 0, 0, 0);
	status_style->set_border_width(SIDE_TOP, 1);
	status_style->set_content_margin(SIDE_LEFT, 10);
	status_style->set_content_margin(SIDE_RIGHT, 10);
	status_style->set_content_margin(SIDE_TOP, 3);
	status_style->set_content_margin(SIDE_BOTTOM, 3);
	status_bar->add_theme_style_override("panel", status_style);
	status_bar->set_custom_minimum_size(Size2(0, 28));
	chat_main->add_child(status_bar);

	HBoxContainer *status_row = memnew(HBoxContainer);
	status_row->set_name(kChatStatusRow);
	status_row->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	status_row->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	status_bar->add_child(status_row);

	chat_status->reparent(status_row);
	chat_status->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_status->set_autowrap_mode(TextServer::AUTOWRAP_OFF);
	chat_status->set_clip_text(true);
	chat_status->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	chat_status->add_theme_font_size_override("font_size", 12);

	chat_status_meta = memnew(Label);
	chat_status_meta->set_name(kChatStatusMeta);
	chat_status_meta->set_text(TTR("Context 0% | 0 files | No Scene"));
	chat_status_meta->set_h_size_flags(Control::SIZE_SHRINK_END);
	chat_status_meta->set_clip_text(false);
	chat_status_meta->set_text_overrun_behavior(TextServer::OVERRUN_NO_TRIMMING);
	chat_status_meta->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	status_row->add_child(chat_status_meta);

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
	VBoxContainer *agents_tab = memnew(VBoxContainer);
	agents_tab->set_name(kAgents);
	agents_tab->set_theme_type_variation(ui_theme_variants::gap_variation(6));
	agents_tab->set_h_size_flags(Control::SIZE_EXPAND_FILL);

	// The team hero is the first thing the eye lands on: what team this is,
	// what the lead is doing, and how many members are busy. The cards below
	// are the roster, not the whole page.
	PanelContainer *team_hero = memnew(PanelContainer);
	team_hero->set_name(kPageHeader_Team);
	Ref<StyleBoxFlat> team_hero_style = _agent_stylebox(kAgentPanel, kAgentAccent, 8, 12, 0);
	team_hero_style->set_border_width(SIDE_LEFT, 3);
	team_hero->add_theme_style_override("panel", team_hero_style);
	agents_tab->add_child(team_hero);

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

	agents_status = memnew(Label);
	agents_status->set_name(kAgentsStatus);
	agents_status->set_text(TTR("Team is not ready yet."));
	agents_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	agents_status->set_theme_type_variation(ui_theme_variants::font_size_variation(13));
	agents_status->add_theme_color_override("font_color", Color(0.82f, 0.90f, 1.0f));
	team_hero_box->add_child(agents_status);

	agents_roster = memnew(Label);
	agents_roster->set_name(kAgentsRoster);
	agents_roster->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	agents_roster->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
	team_hero_box->add_child(agents_roster);

	HFlowContainer *agents_actions = memnew(HFlowContainer);
	agents_actions->set_name(kAgentsActions);
	agents_actions->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	agents_actions->add_theme_constant_override("h_separation", 6);
	agents_actions->add_theme_constant_override("v_separation", 6);
	agents_tab->add_child(agents_actions);

	agents_auto_resume = memnew(CheckBox);
	agents_auto_resume->set_name(kAgentsAutoResume);
	agents_auto_resume->set_text(TTR("Auto-resume"));
	agents_auto_resume->set_focus_mode(Control::FOCUS_ALL);
	agents_auto_resume->set_custom_minimum_size(Size2(0, kControlMd));
	agents_auto_resume->set_tooltip_text(TTR("When enabled, idle members automatically pick up queued tasks; after an editor restart, interrupted tasks are requeued. Turning it off only stops automatic pickup; existing queues are kept."));
	agents_auto_resume->connect("toggled", callable_mp(this, &AgentDock::_set_team_auto_resume));
	agents_actions->add_child(agents_auto_resume);

	agents_roster_toggle = memnew(Button);
	agents_roster_toggle->set_name(kAgentsRosterToggle);
	agents_roster_toggle->set_text(TTR("Role catalog"));
	agents_roster_toggle->set_toggle_mode(true);
	agents_roster_toggle->set_focus_mode(Control::FOCUS_ALL);
	agents_roster_toggle->set_custom_minimum_size(Size2(0, kControlMd));
	agents_roster_toggle->set_tooltip_text(TTR("By default only running or recently finished members are shown; expand to see all roles"));
	agents_roster_toggle->connect("toggled", callable_mp(this, &AgentDock::_toggle_agents_roster));
	agents_actions->add_child(agents_roster_toggle);

	agents_report = memnew(Button);
	agents_report->set_name(kAgentsReport);
	agents_report->set_text(TTR("Summary report"));
	agents_report->set_focus_mode(Control::FOCUS_ALL);
	agents_report->set_custom_minimum_size(Size2(0, kControlMd));
	agents_report->set_tooltip_text(TTR("Summarize team conclusions, evidence, and errors; read-only, no files changed"));
	agents_report->set_disabled(true);
	agents_report->connect("pressed", callable_mp(this, &AgentDock::_show_team_report));
	agents_actions->add_child(agents_report);

	agents_cancel = memnew(Button);
	agents_cancel->set_name(kAgentsCancel);
	agents_cancel->set_text(TTR("Cancel Selected"));
	agents_cancel->set_focus_mode(Control::FOCUS_ALL);
	agents_cancel->set_custom_minimum_size(Size2(0, kControlMd));
	agents_cancel->set_tooltip_text(TTR("Cancel the selected running team member; the lead and finished members are unaffected"));
	agents_cancel->set_disabled(true);
	agents_cancel->connect("pressed", callable_mp(this, &AgentDock::_cancel_selected_subagent));
	agents_actions->add_child(agents_cancel);

	// Human takeover for child writes. The team lead can still approve through
	// agent.team; this strip is the visible escape hatch for the person at the
	// keyboard when the lead is blocked waiting for a decision.
	team_approval_bar = memnew(VBoxContainer);
	team_approval_bar->set_name(kTeamApprovalBar);
	team_approval_bar->add_theme_constant_override("separation", 3);
	team_approval_bar->set_visible(false);
	agents_tab->add_child(team_approval_bar);

	team_approval_status = memnew(Label);
	team_approval_status->set_name(kTeamApprovalStatus);
	team_approval_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	team_approval_status->set_theme_type_variation(ui_theme_variants::font_size_variation(13));
	team_approval_status->add_theme_color_override("font_color", kWarnAmber);
	team_approval_bar->add_child(team_approval_status);

	HBoxContainer *team_approval_actions = memnew(HBoxContainer);
	team_approval_actions->set_name(kTeamApprovalActions);
	team_approval_actions->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	team_approval_bar->add_child(team_approval_actions);

	team_approval_allow = memnew(Button);
	team_approval_allow->set_name(kTeamWriteApprove);
	team_approval_allow->set_text(TTR("Approve Write"));
	team_approval_allow->set_focus_mode(Control::FOCUS_ALL);
	team_approval_allow->set_custom_minimum_size(Size2(0, kControlMd));
	team_approval_allow->set_tooltip_text(TTR("Approve this member's pending write as the current user; affects one call only"));
	team_approval_allow->connect("pressed", callable_mp(this, &AgentDock::_decide_team_write).bind(true));
	team_approval_actions->add_child(team_approval_allow);

	team_approval_deny = memnew(Button);
	team_approval_deny->set_name(kTeamWriteReject);
	team_approval_deny->set_text(TTR("Reject Write"));
	team_approval_deny->set_focus_mode(Control::FOCUS_ALL);
	team_approval_deny->set_custom_minimum_size(Size2(0, kControlMd));
	team_approval_deny->set_tooltip_text(TTR("Reject this member's pending write as the current user; the member continues but nothing is written"));
	team_approval_deny->connect("pressed", callable_mp(this, &AgentDock::_decide_team_write).bind(false));
	team_approval_actions->add_child(team_approval_deny);

	ScrollContainer *team_scroll = memnew(ScrollContainer);
	team_scroll->set_name(kTeamScroll);
	team_scroll->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	team_scroll->set_custom_minimum_size(Size2(0, 360));
	team_scroll->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	team_scroll->set_horizontal_scroll_mode(ScrollContainer::SCROLL_MODE_DISABLED);
	agents_tab->add_child(team_scroll);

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

	agents_active = memnew(VBoxContainer);
	agents_active->set_name(kAgentsActive);
	agents_active->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	agents_active->add_theme_constant_override("separation", 2);
	team_content->add_child(agents_active);

	agents_roster_cards = memnew(GridContainer);
	agents_roster_cards->set_name(kAgentsRosterCards);
	agents_roster_cards->set_columns(2);
	agents_roster_cards->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	agents_roster_cards->add_theme_constant_override("h_separation", 8);
	agents_roster_cards->add_theme_constant_override("v_separation", 8);
	agents_roster_cards->set_visible(false);
	agents_roster_cards->connect("resized", callable_mp(this, &AgentDock::_update_team_columns));
	team_content->add_child(agents_roster_cards);

	agents_list = memnew(ItemList);
	agents_list->set_name(kAgentsList);
	agents_list->set_allow_reselect(true);
	agents_list->set_custom_minimum_size(Size2(0, kListRowMinHeight));
	agents_list->add_theme_style_override("panel", _agent_stylebox(kAgentPanel, kAgentBorder, kRadiusSm, 6, 1));
	agents_list->add_theme_style_override("selected",
			_agent_stylebox(_agent_tinted_surface(kAgentAccent, 0.14f),
					_agent_tinted_border(kAgentAccent, 0.35f), kRadiusSm, 6, 1));
	agents_list->add_theme_style_override("selected_focus",
			_agent_stylebox(_agent_tinted_surface(kAgentAccent, 0.14f),
					_agent_tinted_border(kAgentAccent, 0.35f), kRadiusSm, 6, 1));
	agents_list->add_theme_style_override("hovered", _agent_stylebox(kAgentPanel2, kAgentBorder, kRadiusSm, 6, 1));
	agents_list->add_theme_color_override("font_color", kAgentText);
	agents_list->add_theme_color_override("font_selected_color", kAgentText);
	agents_list->add_theme_font_size_override("font_size", kFontMeta);
	agents_list->connect("item_selected", callable_mp(this, &AgentDock::_on_subagent_selected));
	team_content->add_child(agents_list);

	agents_log_section = memnew(VBoxContainer);
	agents_log_section->set_name(kAgentsLogSection);
	agents_log_section->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	agents_log_section->add_theme_constant_override("separation", kSpaceXs);
	team_content->add_child(agents_log_section);

	HBoxContainer *agents_log_header = memnew(HBoxContainer);
	agents_log_header->add_theme_constant_override("separation", kSpaceXs);
	agents_log_section->add_child(agents_log_header);

	Label *agents_log_title = memnew(Label);
	agents_log_title->set_text(TTR("Team log"));
	agents_log_title->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	agents_log_title->set_theme_type_variation(ui_theme_variants::role_font_variation(true, kFontMeta));
	agents_log_header->add_child(agents_log_title);

	agents_log_toggle = memnew(Button);
	agents_log_toggle->set_name(kAgentsLogToggle);
	agents_log_toggle->set_text(TTR("Expand log"));
	agents_log_toggle->set_flat(true);
	agents_log_toggle->set_focus_mode(Control::FOCUS_ALL);
	agents_log_toggle->set_custom_minimum_size(Size2(0, kControlMd));
	agents_log_toggle->set_tooltip_text(TTR("Show or hide the selected member's task, steps, and recent output"));
	agents_log_toggle->set_theme_type_variation(ui_theme_variants::font_size_variation(kFontMeta));
	agents_log_toggle->connect("pressed", callable_mp(this, &AgentDock::_toggle_agents_log));
	agents_log_header->add_child(agents_log_toggle);

	agents_view = memnew(RichTextLabel);
	agents_view->set_name(kAgentsLog);
	agents_view->set_selection_enabled(true);
	agents_view->set_scroll_follow(false);
	agents_view->set_custom_minimum_size(Size2(0, 160));
	Ref<StyleBoxEmpty> agents_log_style;
	agents_log_style.instantiate();
	agents_view->add_theme_style_override("normal", agents_log_style);
	agents_view->add_theme_color_override("default_color", kAgentText);
	agents_view->set_visible(false);
	agents_log_section->add_child(agents_view);

	// Approval Inbox section: migrated from the hidden Approvals tab into the
	// visible workbench drawer content (attached after workbench_content exists).
	PanelContainer *approvals_card = memnew(PanelContainer);
	approvals_card->set_name("WorkbenchApprovalsCard");
	approvals_card->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	approvals_card->add_theme_style_override("panel", _agent_stylebox(kAgentPanel2, kAgentBorder, 8, 12, 1));
	VBoxContainer *approvals_tab = memnew(VBoxContainer);
	approvals_tab->set_name(kApprovals);
	approvals_tab->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	approvals_card->add_child(approvals_tab);

	approvals_tab->add_child(_make_page_header(
			TTR("Approval Inbox"),
			TTR("Handle write requests from background chats here without switching back."),
			"Approvals"));

	approval_tray_status = memnew(Label);
	approval_tray_status->set_name(kApprovalsStatus);
	approval_tray_status->set_text(TTR("No calls waiting for approval."));
	approval_tray_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	approval_tray_status->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	approval_tray_status->set_modulate(Color(1, 1, 1, 0.76f));
	approvals_tab->add_child(approval_tray_status);

	approval_tray_list = memnew(ItemList);
	approval_tray_list->set_name(kApprovalsList);
	approval_tray_list->set_custom_minimum_size(Size2(0, 120));
	approval_tray_list->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	approval_tray_list->set_allow_reselect(true);
	approval_tray_list->connect("item_selected", callable_mp(this, &AgentDock::_on_approval_selected));
	approval_tray_list->connect("item_activated", callable_mp(this, &AgentDock::_on_approval_selected));
	approvals_tab->add_child(approval_tray_list);

	HBoxContainer *approval_tray_actions = memnew(HBoxContainer);
	approval_tray_actions->set_name(kApprovalsActions);
	approval_tray_actions->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	approvals_tab->add_child(approval_tray_actions);

	approval_tray_allow = memnew(Button);
	approval_tray_allow->set_name(kApprovalsAllow);
	approval_tray_allow->set_text(TTR("Allow"));
	approval_tray_allow->set_focus_mode(Control::FOCUS_ALL);
	approval_tray_allow->set_tooltip_text(TTR("Approve the selected chat's pending call without switching chats"));
	approval_tray_allow->connect("pressed", callable_mp(this, &AgentDock::_approve_selected_approval));
	approval_tray_actions->add_child(approval_tray_allow);

	approval_tray_reject = memnew(Button);
	approval_tray_reject->set_name(kApprovalsReject);
	approval_tray_reject->set_text(TTR("Reject"));
	approval_tray_reject->set_focus_mode(Control::FOCUS_ALL);
	approval_tray_reject->set_tooltip_text(TTR("Reject the selected chat's pending call without switching chats"));
	approval_tray_reject->connect("pressed", callable_mp(this, &AgentDock::_reject_selected_approval));
	approval_tray_actions->add_child(approval_tray_reject);

	approval_tray_open = memnew(Button);
	approval_tray_open->set_name(kApprovalsOpen);
	approval_tray_open->set_text(TTR("Open Chat"));
	approval_tray_open->set_focus_mode(Control::FOCUS_ALL);
	approval_tray_open->set_tooltip_text(TTR("Switch to the selected chat and return to the conversation"));
	approval_tray_open->connect("pressed", callable_mp(this, &AgentDock::_open_selected_approval));
	approval_tray_actions->add_child(approval_tray_open);
	_set_approval_tray_buttons_enabled(false);

	// Chat Resources section: migrated from the hidden Resources tab into the
	// visible workbench drawer content (attached after workbench_content exists).
	PanelContainer *resources_card = memnew(PanelContainer);
	resources_card->set_name("WorkbenchResourcesCard");
	resources_card->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	resources_card->add_theme_style_override("panel", _agent_stylebox(kAgentPanel2, kAgentBorder, 8, 12, 1));
	VBoxContainer *resources_tab = memnew(VBoxContainer);
	resources_tab->set_name(kResources);
	resources_tab->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	resources_card->add_child(resources_tab);

	resources_tab->add_child(_make_page_header(
			TTR("Chat Resources"),
			TTR("Files read, written, opened, or exported by tools, sorted by recent use."),
			"Resources"));

	resources_status = memnew(Label);
	resources_status->set_name(kResourcesStatus);
	resources_status->set_text(TTR("This chat has not touched any files yet."));
	resources_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	resources_status->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	resources_status->set_modulate(kWashA75);
	resources_tab->add_child(resources_status);

	resources_list = memnew(ItemList);
	resources_list->set_name(kResourcesList);
	resources_list->set_allow_reselect(true);
	resources_list->set_custom_minimum_size(Size2(0, 180));
	resources_list->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	resources_list->connect("item_activated", callable_mp(this, &AgentDock::_open_resource));
	resources_tab->add_child(resources_list);

	// Task plan lives in the visible workbench drawer (WorkbenchTaskCard); the
	// hidden legacy Tasks tab was removed once the drawer covered its content.
	// Turn Journal / Turn Trace section: migrated from the hidden Activity tab into
	// the visible workbench drawer content (attached after workbench_content exists).
	PanelContainer *activity_card = memnew(PanelContainer);
	activity_card->set_name("WorkbenchJournalCard");
	activity_card->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	activity_card->add_theme_style_override("panel", _agent_stylebox(kAgentPanel2, kAgentBorder, 8, 12, 1));
	VBoxContainer *activity_tab = memnew(VBoxContainer);
	activity_tab->set_name(kActivity);
	activity_tab->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	activity_card->add_child(activity_tab);

	activity_tab->add_child(_make_page_header(
			TTR("Activity"),
			TTR("Review tool calls, results, and key state changes over time."),
			"Activity"));

	activity_view = memnew(RichTextLabel);
	activity_view->set_name(kActivityLog);
	activity_view->set_selection_enabled(true);
	activity_view->set_scroll_follow(true);
	activity_view->set_custom_minimum_size(Size2(0, 240));
	activity_tab->add_child(activity_view);

	// Project Check section: migrated from the hidden Problems tab into the visible
	// workbench drawer content (attached after workbench_content exists).
	PanelContainer *problems_card = memnew(PanelContainer);
	problems_card->set_name("WorkbenchProblemsCard");
	problems_card->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	problems_card->add_theme_style_override("panel", _agent_stylebox(kAgentPanel2, kAgentBorder, 8, 12, 1));
	VBoxContainer *problems_tab = memnew(VBoxContainer);
	problems_tab->set_name(kProblems);
	problems_tab->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	problems_card->add_child(problems_tab);

	problems_tab->add_child(_make_page_header(
			TTR("Project Check"),
			TTR("Scan scripts in the current scene for errors; click an item to jump to it."),
			"Problems"));

	HBoxContainer *problems_row = memnew(HBoxContainer);
	problems_tab->add_child(problems_row);

	problems_scan = memnew(Button);
	problems_scan->set_name(kProblemsScan);
	problems_scan->set_text(TTR("Scan Current Scene Scripts"));
	problems_scan->set_focus_mode(Control::FOCUS_ALL);
	problems_scan->connect("pressed", callable_mp(this, &AgentDock::_scan_problems));
	problems_row->add_child(problems_scan);

	problems_status = memnew(Label);
	problems_status->set_name(kProblemsStatus);
	problems_status->set_text(String::utf8("—"));
	problems_status->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	problems_status->set_modulate(kWashA75);
	problems_row->add_child(problems_status);

	problems_view = memnew(RichTextLabel);
	problems_view->set_name(kProblemsLog);
	problems_view->set_selection_enabled(true);
	problems_view->set_meta_underline(true);
	problems_view->set_custom_minimum_size(Size2(0, 180));
	problems_view->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	problems_view->connect("meta_clicked", callable_mp(this, &AgentDock::_on_problem_clicked));
	problems_tab->add_child(problems_view);

	// Diff tab.
	VBoxContainer *diff_tab = memnew(VBoxContainer);
	diff_tab->set_name(kDiff);
	diff_tab->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	PanelContainer *review_card = memnew(PanelContainer);
	review_card->set_name("WorkbenchReviewCard");
	review_card->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	review_card->add_theme_style_override("panel", _agent_stylebox(kAgentPanel2, kAgentBorder, 8, 12, 1));
	review_card->add_child(diff_tab);

	diff_tab->add_child(_make_page_header(
			TTR("Review Changes"),
			TTR("Start with files written in this chat; paste a patch when you need precise control."),
			"Diff"));


	review_banner = memnew(PanelContainer);
	review_banner->set_name(kReviewBanner);
	Ref<StyleBoxFlat> review_banner_style = _agent_stylebox(
			Color(0.16f, 0.17f, 0.14f), Color(0.52f, 0.46f, 0.25f), 8, 8, 1);
	review_banner->add_theme_style_override("panel", review_banner_style);
	review_banner->set_custom_minimum_size(Size2(0, 54));
	diff_tab->add_child(review_banner);

	VBoxContainer *review_banner_box = memnew(VBoxContainer);
	review_banner_box->set_name(kReviewBannerBox);
	review_banner_box->set_theme_type_variation(ui_theme_variants::gap_variation(1));
	review_banner->add_child(review_banner_box);

	review_banner_title = memnew(Label);
	review_banner_title->set_name(kReviewBannerTitle);
	review_banner_title->set_text(TTR("Changes in this chat"));
	review_banner_title->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	review_banner_title->add_theme_color_override("font_color", kWarnGoldLight);
	review_banner_box->add_child(review_banner_title);

	review_status = memnew(Label);
	review_status->set_name(kReviewStatus);
	review_status->set_text(TTR("No files have been written in this chat yet."));
	review_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	review_status->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	review_banner_box->add_child(review_status);

	Label *review_files_title = memnew(Label);
	review_files_title->set_name(kReviewFileBarTitle);
	review_files_title->set_text(TTR("Changed Files"));
	review_files_title->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	diff_tab->add_child(review_files_title);

	ScrollContainer *review_file_scroll = memnew(ScrollContainer);
	review_file_scroll->set_name(kReviewFileScroll);
	review_file_scroll->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	review_file_scroll->set_custom_minimum_size(Size2(0, 34));
	review_file_scroll->set_horizontal_scroll_mode(ScrollContainer::SCROLL_MODE_AUTO);
	review_file_scroll->set_vertical_scroll_mode(ScrollContainer::SCROLL_MODE_DISABLED);
	diff_tab->add_child(review_file_scroll);

	review_file_bar = memnew(HBoxContainer);
	review_file_bar->set_name(kReviewFileBar);
	review_file_bar->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	review_file_bar->add_theme_constant_override("separation", 4);
	review_file_scroll->add_child(review_file_bar);

	// Review view: one narrow column. The stable HSplit node remains for probes
	// and old callers, but the file pane is hidden and the diff gets the width.
	// Files are selected from the horizontal bar above, matching the cockpit
	// design; the hidden ItemList keeps the existing data contract.
	HSplitContainer *review_split = memnew(HSplitContainer);
	review_split->set_name(kReviewSplit);
	review_split->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	review_split->set_custom_minimum_size(Size2(0, 300));
	diff_tab->add_child(review_split);

	VBoxContainer *review_left = memnew(VBoxContainer);
	review_left->set_name(kReviewFilePane);
	review_left->set_custom_minimum_size(Size2(190, 0));
	review_left->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	review_left->set_visible(false);
	review_split->add_child(review_left);

	review_files = memnew(ItemList);
	review_files->set_name(kReviewFiles);
	review_files->set_allow_reselect(true);
	review_files->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	review_files->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	review_files->set_custom_minimum_size(Size2(180, 220));
	review_files->set_tooltip_text(TTR("Files written or modified in this chat; double-click to reveal in the file system"));
	review_files->connect("item_selected", callable_mp(this, &AgentDock::_select_review_file));
	review_files->connect("item_activated", callable_mp(this, &AgentDock::_open_review_file));
	review_left->add_child(review_files);

	review_selected = memnew(Label);
	review_selected->set_name(kReviewSelected);
	review_selected->set_text(TTR("Select a file to show its path"));
	review_selected->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	review_selected->set_custom_minimum_size(Size2(0, 34));
	review_selected->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	review_left->add_child(review_selected);

	VBoxContainer *review_right = memnew(VBoxContainer);
	review_right->set_name(kReviewDiffPane);
	review_right->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	review_right->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	review_split->add_child(review_right);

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
	this->review_manual_toggle = manual_toggle_button;

	VBoxContainer *review_manual = memnew(VBoxContainer);
	review_manual->set_name(kReviewManualPatch);
	review_manual->set_visible(false);
	review_manual->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	review_right->add_child(review_manual);
	review_manual_patch = review_manual;
	manual_toggle_button->connect("pressed", callable_mp(this, &AgentDock::_toggle_review_manual_patch));

	diff_input = memnew(TextEdit);
	diff_input->set_name(kDiffInput);
	diff_input->set_placeholder(TTR("Paste a patch diff"));
	diff_input->set_custom_minimum_size(Size2(0, 80));
	review_manual->add_child(diff_input);

	HBoxContainer *diff_row = memnew(HBoxContainer);
	diff_row->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	review_manual->add_child(diff_row);

	diff_preview = memnew(Button);
	diff_preview->set_name(kDiffPreview);
	diff_preview->set_text(TTR("Preview"));
	diff_preview->set_focus_mode(Control::FOCUS_ALL);
	diff_preview->connect("pressed", callable_mp(this, &AgentDock::_preview_diff));
	diff_row->add_child(diff_preview);

	diff_accept = memnew(Button);
	diff_accept->set_name(kDiffAccept);
	diff_accept->set_text(TTR("Accept"));
	diff_accept->set_focus_mode(Control::FOCUS_ALL);
	diff_accept->connect("pressed", callable_mp(this, &AgentDock::_accept_diff));
	diff_row->add_child(diff_accept);

	diff_reject = memnew(Button);
	diff_reject->set_name(kDiffReject);
	diff_reject->set_text(TTR("Reject"));
	diff_reject->set_focus_mode(Control::FOCUS_ALL);
	diff_reject->connect("pressed", callable_mp(this, &AgentDock::_reject_diff));
	diff_row->add_child(diff_reject);

	diff_status = memnew(Label);
	diff_status->set_name(kDiffStatus);
	diff_status->set_text(String::utf8("—"));
	diff_status->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	diff_status->set_modulate(kWashA75);
	diff_row->add_child(diff_status);

	diff_view = memnew(RichTextLabel);
	diff_view->set_name(kDiffLog);
	diff_view->set_selection_enabled(true);
	diff_view->set_use_bbcode(true);
	diff_view->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	diff_view->set_custom_minimum_size(Size2(0, 180));
	diff_view->append_text(vformat("[center][color=#8f98a6]%s\n%s[/color][/center]",
			TTR("No files have been written in this chat yet."),
			TTR("Select a file above to see the real diff; changes are staged and only written to project files after you apply them.")));
	review_right->add_child(diff_view);

	review_meta = memnew(Label);
	review_meta->set_name(kReviewMeta);
	review_meta->set_text(TTR("Changes are staged; they are written to project files only after Apply. Revert discards the staging."));
	review_meta->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	review_meta->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	review_right->add_child(review_meta);

	HFlowContainer *review_actions = memnew(HFlowContainer);
	review_actions->set_name(kReviewActions);
	review_actions->set_theme_type_variation(ui_theme_variants::gap_variation(5));
	diff_tab->add_child(review_actions);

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

	review_ask = memnew(Button);
	review_ask->set_name(kReviewAsk);
	review_ask->set_text(TTR("Ask About the Diff"));
	review_ask->set_focus_mode(Control::FOCUS_ALL);
	review_ask->set_disabled(true);
	review_ask->connect("pressed", callable_mp(this, &AgentDock::_ask_about_review_diff));
	review_actions->add_child(review_ask);

	review_keep = memnew(Button);
	review_keep->set_name(kReviewKeep);
	review_keep->set_text(TTR("Apply 0 files"));
	review_keep->set_focus_mode(Control::FOCUS_ALL);
	review_keep->set_disabled(true);
	review_keep->connect("pressed", callable_mp(this, &AgentDock::_apply_review_changes));
	review_actions->add_child(review_keep);

	_set_diff_buttons_enabled(false);

	// G208: full-height workbench surface. The eight TabContainer pages remain
	// the stable contract, but the user-facing workbench is one vertical work
	// line: task → team → queue → activity, with a single back-to-chat action.
	workbench_surface = memnew(VBoxContainer);
	workbench_surface->set_name(kWorkbenchSurface);
	workbench_surface->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_surface->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_surface->add_theme_constant_override("separation", 0);
	workbench_surface->set_visible(false);
	box->add_child(workbench_surface);

	PanelContainer *workbench_head = memnew(PanelContainer);
	workbench_head->set_name(kWorkbenchHead);
	Ref<StyleBoxFlat> workbench_head_style = _agent_stylebox(kAgentPanel, kAgentBorder, 0, 8, 0);
	workbench_head_style->set_border_width(SIDE_BOTTOM, 1);
	workbench_head->add_theme_style_override("panel", workbench_head_style);
	workbench_head->set_custom_minimum_size(Size2(0, 50));
	workbench_surface->add_child(workbench_head);

	HBoxContainer *workbench_head_row = memnew(HBoxContainer);
	workbench_head_row->set_name(kWorkbenchHeadRow);
	workbench_head_row->set_theme_type_variation(ui_theme_variants::gap_variation(6));
	workbench_head->add_child(workbench_head_row);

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

	workbench_head_badge = memnew(Label);
	workbench_head_badge->set_name(kWorkbenchHeadBadge);
	workbench_head_badge->set_text(TTR("Standby"));
	workbench_head_badge->set_clip_text(true);
	workbench_head_badge->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	workbench_head_badge->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_head_badge->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	workbench_title_line->add_child(workbench_head_badge);

	workbench_subtitle = memnew(Label);
	workbench_subtitle->set_name(kWorkbenchSubtitle);
	workbench_subtitle->set_text(TTR("Overview of the current task, team and review state."));
	workbench_subtitle->set_clip_text(true);
	workbench_subtitle->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	workbench_subtitle->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	workbench_title_box->add_child(workbench_subtitle);

	workbench_auto_resume = memnew(CheckButton);
	workbench_auto_resume->set_name(kWorkbenchAutoResume);
	workbench_auto_resume->set_text(TTR("Auto-resume"));
	workbench_auto_resume->set_focus_mode(Control::FOCUS_ALL);
	workbench_auto_resume->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	workbench_auto_resume->set_tooltip_text(TTR("Automatically resume queued team tasks after a restart"));
	workbench_auto_resume->connect("toggled", callable_mp(this, &AgentDock::_on_workbench_auto_resume_toggled));
	workbench_head_row->add_child(workbench_auto_resume);

	workbench_more = memnew(MenuButton);
	workbench_more->set_name(kWorkbenchMore);
	workbench_more->set_text(String::utf8("⋯"));
	workbench_more->set_flat(true);
	workbench_more->set_focus_mode(Control::FOCUS_ALL);
	workbench_more->set_tooltip_text(TTR("More Workbench Actions"));
	workbench_more->get_popup()->add_item(TTR("View Chat History"), 0);
	workbench_more->get_popup()->add_item(TTR("Refresh Workbench"), 1);
	workbench_more->get_popup()->add_item(TTR("Back to Chat and Add a Goal"), 2);
	workbench_more->get_popup()->connect("id_pressed", callable_mp(this, &AgentDock::_on_workbench_more));
	workbench_head_row->add_child(workbench_more);

	MarginContainer *workbench_scope = memnew(MarginContainer);
	workbench_scope->set_name(kWorkbenchScope);
	workbench_scope->add_theme_constant_override("margin_left", 12);
	workbench_scope->add_theme_constant_override("margin_top", 4);
	workbench_scope->add_theme_constant_override("margin_right", 12);
	workbench_scope->add_theme_constant_override("margin_bottom", 4);
	workbench_surface->add_child(workbench_scope);

	workbench_scope_hint = memnew(Label);
	workbench_scope_hint->set_name(kWorkbenchScopeHint);
	workbench_scope_hint->set_text(TTR("Workbench") + String::utf8(" / ") + TTR("Overview"));
	workbench_scope_hint->set_clip_text(true);
	workbench_scope_hint->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	workbench_scope_hint->set_theme_type_variation(ui_theme_variants::role_font_variation(true, kFontMeta));
	workbench_scope_hint->add_theme_color_override("font_color", kAgentMuted);
	workbench_scope->add_child(workbench_scope_hint);

	ScrollContainer *workbench_scroll = memnew(ScrollContainer);
	workbench_scroll->set_name(kWorkbenchScroll);
	workbench_scroll->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_scroll->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_scroll->set_horizontal_scroll_mode(ScrollContainer::SCROLL_MODE_DISABLED);
	workbench_surface->add_child(workbench_scroll);

	MarginContainer *workbench_margin = memnew(MarginContainer);
	workbench_margin->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_margin->add_theme_constant_override("margin_left", 12);
	workbench_margin->add_theme_constant_override("margin_top", 12);
	workbench_margin->add_theme_constant_override("margin_right", 12);
	workbench_margin->add_theme_constant_override("margin_bottom", 12);
	workbench_scroll->add_child(workbench_margin);

	VBoxContainer *workbench_content = memnew(VBoxContainer);
	workbench_content->set_name(kWorkbenchContent);
	workbench_content->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_content->set_theme_type_variation(ui_theme_variants::gap_variation(12));
	workbench_margin->add_child(workbench_content);

	// Team roster/log and Turn Journal sections now live inside the visible drawer content.
	workbench_content->add_child(agents_tab);
	workbench_content->add_child(activity_card);
	workbench_content->add_child(problems_card);
	workbench_content->add_child(resources_card);
	workbench_content->add_child(approvals_card);
	workbench_content->add_child(review_card);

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

	auto make_workbench_card = [this, workbench_content, &add_workbench_status, &add_workbench_action](const String &p_name, const String &p_title, Label **r_title, Label **r_status, RichTextLabel **r_log, int p_min_height, Button **r_action, const String &p_action_text) -> void {
		PanelContainer *card = memnew(PanelContainer);
		card->set_name(p_name);
		card->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		card->add_theme_style_override("panel", _agent_stylebox(kAgentPanel2, kAgentBorder, 8, 12, 1));
		workbench_content->add_child(card);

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
	auto make_workbench_section = [this, workbench_content, &add_workbench_status, &add_workbench_action](const String &p_name, const String &p_title, Label **r_status, RichTextLabel **r_log, VBoxContainer **r_rows, Button **r_action, const String &p_action_text) -> void {
		PanelContainer *section_panel = memnew(PanelContainer);
		section_panel->set_name(p_name + "SectionPanel");
		section_panel->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		section_panel->add_theme_style_override("panel", _agent_stylebox(kAgentPanel, kAgentBorder, 8, 12, 1));
		workbench_content->add_child(section_panel);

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

	make_workbench_card("WorkbenchTaskCard", TTR("Current task"), &workbench_task_title, &workbench_task_status, &workbench_task_log, 36, nullptr, String());
	workbench_task_progress = memnew(ProgressBar);
	workbench_task_progress->set_name(kWorkbenchTaskProgress);
	workbench_task_progress->set_show_percentage(false);
	workbench_task_progress->set_custom_minimum_size(Size2(0, 4));
	workbench_task_progress->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_task_progress->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	workbench_task_progress->add_theme_style_override("background", _agent_stylebox(kAgentBg, kAgentBorder, 2, 0, 0));
	workbench_task_progress->add_theme_style_override("fill", _agent_stylebox(kAgentAccent, kAgentAccent, 2, 0, 0));
	workbench_task_progress->set_visible(false);
	workbench_task_log->get_parent()->add_child(workbench_task_progress);
	workbench_task_log->get_parent()->move_child(workbench_task_progress, 1);
	workbench_task_steps = memnew(Button);
	workbench_task_steps->set_name(kWorkbenchTaskSteps);
	workbench_task_steps->set_text(TTR("Steps"));
	workbench_task_steps->set_flat(true);
	workbench_task_steps->set_focus_mode(Control::FOCUS_ALL);
	workbench_task_steps->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	workbench_task_steps->set_tooltip_text(TTR("Expand or collapse all steps"));
	workbench_task_steps->connect("pressed", callable_mp(this, &AgentDock::_toggle_workbench_task_steps));
	HBoxContainer *task_head = Object::cast_to<HBoxContainer>(workbench_task_log->get_parent()->get_child(0));
	if (task_head != nullptr) {
		task_head->add_child(workbench_task_steps);
	}
	make_workbench_section("WorkbenchTeamCard", TTR("Current Team"), &workbench_team_status, &workbench_team_log, &workbench_team_rows, nullptr, String());
	workbench_team_rows->add_theme_constant_override("separation", kSpaceSm);
	make_workbench_section("WorkbenchQueueCard", TTR("Task Queue"), &workbench_queue_status, &workbench_queue_log, &workbench_queue_rows, &workbench_queue_all, "View all");
	make_workbench_section("WorkbenchActivityCard", TTR("Recent Activity"), &workbench_activity_status, &workbench_activity_log, &workbench_activity_rows, &workbench_activity_all, "View all");
	if (workbench_activity_status != nullptr) {
		workbench_activity_status->set_visible(false);
	}
	if (workbench_queue_all != nullptr) {
		workbench_queue_all->connect("pressed", callable_mp(this, &AgentDock::_toggle_workbench_queue));
	}
	if (workbench_activity_all != nullptr) {
		workbench_activity_all->connect("pressed", callable_mp(this, &AgentDock::_toggle_workbench_activity));
	}

	PanelContainer *workbench_next = memnew(PanelContainer);
	workbench_next->set_name(kWorkbenchNextCard);
	workbench_next->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_next->add_theme_style_override("panel", _agent_stylebox(
			_agent_tinted_surface(kAgentAccent, 0.12f),
			_agent_tinted_border(kAgentAccent, 0.32f), 8, 12, 1));
	workbench_content->add_child(workbench_next);

	HBoxContainer *workbench_next_box = memnew(HBoxContainer);
	workbench_next_box->set_theme_type_variation(ui_theme_variants::gap_variation(8));
	workbench_next->add_child(workbench_next_box);

	Label *workbench_next_title = memnew(Label);
	workbench_next_title->set_name(kWorkbenchNextTitle);
	workbench_next_title->set_text(TTR("Next Step"));
	workbench_next_title->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	workbench_next_title->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 14));
	workbench_next_box->add_child(workbench_next_title);

	workbench_next_log = memnew(RichTextLabel);
	workbench_next_log->set_name(kWorkbenchNextLog);
	workbench_next_log->set_selection_enabled(true);
	workbench_next_log->set_fit_content(true);
	workbench_next_log->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_next_log->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	workbench_next_log->set_custom_minimum_size(Size2(0, 28));
	workbench_next_log->add_theme_font_size_override("normal_font_size", 13);
	workbench_next_log->add_theme_color_override("default_color", kAgentText);
	workbench_next_box->add_child(workbench_next_log);

	workbench_next_action = memnew(Button);
	workbench_next_action->set_name(kWorkbenchNextAction);
	workbench_next_action->set_text(TTR("Run"));
	workbench_next_action->set_focus_mode(Control::FOCUS_ALL);
	workbench_next_action->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	workbench_next_action->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	workbench_next_action->set_tooltip_text(TTR("Send this suggestion now and start executing"));
	workbench_next_action->connect("pressed", callable_mp(this, &AgentDock::_use_workbench_next_step));
	workbench_next_box->add_child(workbench_next_action);

	// Workbench overview hub + drill-down pages. Existing cards keep their node
	// names and render functions; the hub only controls which page is shown.
	VBoxContainer *workbench_home = memnew(VBoxContainer);
	workbench_home->set_name(kWorkbenchHome);
	workbench_home->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_home->set_theme_type_variation(ui_theme_variants::gap_variation(10));
	workbench_content->add_child(workbench_home);
	workbench_content->move_child(workbench_home, 0);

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

	workbench_hub_summary = memnew(Label);
	workbench_hub_summary->set_name(kWorkbenchHubSummary);
	workbench_hub_summary->set_text(TTR("Standby"));
	workbench_hub_summary->set_clip_text(true);
	workbench_hub_summary->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	workbench_hub_summary->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 13));
	hub_summary_box->add_child(workbench_hub_summary);

	workbench_next->reparent(workbench_home, false);
	workbench_home->move_child(workbench_next, 1);

	auto make_workbench_page = [this, workbench_content](const String &p_name, const String &p_title, const String &p_subtitle) -> VBoxContainer * {
		VBoxContainer *page = memnew(VBoxContainer);
		page->set_name(p_name);
		page->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		page->set_theme_type_variation(ui_theme_variants::gap_variation(10));
		page->set_visible(false);
		workbench_content->add_child(page);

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
	add_page_child(workbench_content->find_child("WorkbenchTaskCard", false, false), page_tasks);
	add_page_child(workbench_content->find_child("WorkbenchQueueCardSectionPanel", false, false), page_tasks);

	VBoxContainer *page_team = make_workbench_page("WorkbenchPageTeam", TTR("Team"), String());
	add_page_child(workbench_content->find_child("WorkbenchTeamCardSectionPanel", false, false), page_team);
	add_page_child(agents_tab, page_team);

	VBoxContainer *page_activity = make_workbench_page("WorkbenchPageActivity", TTR("Recent Activity"), String());
	add_page_child(activity_card, page_activity);
	add_page_child(workbench_content->find_child("WorkbenchActivityCardSectionPanel", false, false), page_activity);

	VBoxContainer *page_problems = make_workbench_page("WorkbenchPageProblems", TTR("Project Check"), String());
	add_page_child(problems_card, page_problems);

	VBoxContainer *page_resources = make_workbench_page("WorkbenchPageResources", TTR("Chat Resources"), String());
	add_page_child(resources_card, page_resources);

	VBoxContainer *page_approvals = make_workbench_page("WorkbenchPageApprovals", TTR("Approval Inbox"), String());
	add_page_child(approvals_card, page_approvals);

	VBoxContainer *page_review = make_workbench_page("WorkbenchPageReview", TTR("Review Changes"), String());
	add_page_child(review_card, page_review);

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
	make_hub_entry("WorkbenchHubTasks", TTR("Current task"), 1, &workbench_hub_tasks_meta);
	make_hub_entry("WorkbenchHubTeam", TTR("Current Team"), 2, &workbench_hub_team_meta);
	make_hub_entry("WorkbenchHubActivity", TTR("Recent Activity"), 3, &workbench_hub_activity_meta);
	make_hub_entry("WorkbenchHubProblems", TTR("Project Check"), 4, &workbench_hub_problems_meta);
	make_hub_entry("WorkbenchHubResources", TTR("Chat Resources"), 5, &workbench_hub_resources_meta);
	make_hub_entry("WorkbenchHubApprovals", TTR("Approval Inbox"), 6, &workbench_hub_approvals_meta);
	make_hub_entry("WorkbenchHubReview", TTR("Review Changes"), 7, &workbench_hub_review_meta);

	Ref<StyleBoxEmpty> workbench_empty_log_style;
	workbench_empty_log_style.instantiate();
	workbench_task_log->set_focus_mode(Control::FOCUS_NONE);
	workbench_team_log->set_focus_mode(Control::FOCUS_NONE);
	workbench_queue_log->set_focus_mode(Control::FOCUS_NONE);
	workbench_activity_log->set_focus_mode(Control::FOCUS_NONE);
	workbench_next_log->set_focus_mode(Control::FOCUS_NONE);
	workbench_task_log->add_theme_style_override("normal", workbench_empty_log_style);
	workbench_team_log->add_theme_style_override("normal", workbench_empty_log_style);
	workbench_queue_log->add_theme_style_override("normal", workbench_empty_log_style);
	workbench_activity_log->add_theme_style_override("normal", workbench_empty_log_style);
	workbench_next_log->add_theme_style_override("normal", workbench_empty_log_style);

	PanelContainer *workbench_footer = memnew(PanelContainer);
	workbench_footer->set_name(kWorkbenchFooter);
	Ref<StyleBoxFlat> footer_style = _agent_stylebox(kAgentBg, kAgentBorder, 0, 5, 0);
	footer_style->set_border_width(SIDE_TOP, 1);
	workbench_footer->add_theme_style_override("panel", footer_style);
	workbench_footer->set_custom_minimum_size(Size2(0, 40));
	workbench_surface->add_child(workbench_footer);

	HBoxContainer *workbench_footer_row = memnew(HBoxContainer);
	workbench_footer_row->set_theme_type_variation(ui_theme_variants::gap_variation(6));
	workbench_footer->add_child(workbench_footer_row);

	workbench_footer_hint = memnew(Label);
	workbench_footer_hint->set_name(kWorkbenchFooterHint);
	workbench_footer_hint->set_text(TTR("Team state comes from the current chat; return to chat to add more goals."));
	workbench_footer_hint->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_footer_hint->set_clip_text(true);
	workbench_footer_hint->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	workbench_footer_hint->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	workbench_footer_row->add_child(workbench_footer_hint);

	Button *workbench_chat = memnew(Button);
	workbench_chat->set_name(kWorkbenchOpenChat);
	workbench_chat->set_text(TTR("Back to Chat and Add a Goal"));
	workbench_chat->set_focus_mode(Control::FOCUS_ALL);
	workbench_chat->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	workbench_chat->connect("pressed", callable_mp(this, &AgentDock::_close_workbench));
	workbench_footer_row->add_child(workbench_chat);

	workbench_queue_menu = memnew(PopupMenu);
	workbench_queue_menu->set_name(kWorkbenchQueueMenu);
	workbench_queue_menu->add_item(TTR("View Details"), 0);
	workbench_queue_menu->add_item(TTR("Move Up"), 1);
	workbench_queue_menu->add_item(TTR("Move Down"), 2);
	workbench_queue_menu->add_separator();
	workbench_queue_menu->add_item(TTR("Cancel Task"), 3);
	workbench_queue_menu->connect("id_pressed", callable_mp(this, &AgentDock::_on_workbench_queue_menu));
	workbench_surface->add_child(workbench_queue_menu);

	workbench_row_details = memnew(AcceptDialog);
	workbench_row_details->set_name(kWorkbenchRowDetails);
	workbench_row_details->set_title(TTR("Workbench details"));
	workbench_row_details->set_min_size(Size2i(460, 300));
	workbench_row_details->add_cancel_button("Close");
	workbench_surface->add_child(workbench_row_details);

	workbench_row_details_text = memnew(RichTextLabel);
	workbench_row_details_text->set_name(kWorkbenchRowDetailsText);
	workbench_row_details_text->set_selection_enabled(true);
	workbench_row_details_text->set_custom_minimum_size(Size2(420, 240));
	workbench_row_details_text->add_theme_font_size_override("normal_font_size", 14);
	workbench_row_details_text->add_theme_color_override("default_color", kAgentText);
	workbench_row_details->add_child(workbench_row_details_text);

	// Settings dialog.
	settings_dialog = memnew(AcceptDialog);
	settings_dialog->set_name(kLLMSettings);
	settings_dialog->set_title(TTR("Models"));
	settings_dialog->get_ok_button()->set_text(TTR("Save"));
	settings_dialog->add_cancel_button(TTR("Cancel"));
	settings_dialog->connect("confirmed", callable_mp(this, &AgentDock::_save_settings));
	add_child(settings_dialog);

	provider_model_request = memnew(HTTPRequest);
	provider_model_request->set_name(kLLMModelRequest);
	provider_model_request->set_timeout(15.0);
	provider_model_request->connect("request_completed", callable_mp(this, &AgentDock::_on_provider_models_fetched));
	add_child(provider_model_request);

	provider_chat_request = memnew(HTTPRequest);
	provider_chat_request->set_name(kLLMChatTestRequest);
	provider_chat_request->set_timeout(30.0);
	provider_chat_request->connect("request_completed", callable_mp(this, &AgentDock::_on_provider_chat_tested));
	add_child(provider_chat_request);

	HBoxContainer *settings_body = memnew(HBoxContainer);
	settings_body->set_name("LLMSettingsBody");
	settings_body->set_theme_type_variation(ui_theme_variants::gap_variation(12));
	settings_dialog->add_child(settings_body);

	VBoxContainer *settings_nav = memnew(VBoxContainer);
	settings_nav->set_name("LLMSettingsNav");
	settings_nav->set_custom_minimum_size(Size2(140, 0));
	settings_nav->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	settings_body->add_child(settings_nav);

	Ref<ButtonGroup> settings_nav_group;
	settings_nav_group.instantiate();

	settings_tabs = memnew(TabContainer);
	settings_tabs->set_name(kLLMSettingsTabs);
	settings_tabs->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	settings_tabs->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	settings_tabs->set_custom_minimum_size(Size2(0, 540));
	settings_tabs->set_tabs_visible(false);
	settings_body->add_child(settings_tabs);

	auto make_settings_page = [this, settings_nav, settings_nav_group](const String &p_title) -> VBoxContainer * {
		ScrollContainer *scroll = memnew(ScrollContainer);
		scroll->set_name(p_title + "Page");
		scroll->set_v_size_flags(Control::SIZE_EXPAND_FILL);
		settings_tabs->add_child(scroll);
		VBoxContainer *page = memnew(VBoxContainer);
		page->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		page->set_theme_type_variation(ui_theme_variants::gap_variation(6));
		scroll->add_child(page);
		// TabContainer's content index includes its internal TabBar, so the
		// just-added page is always the last tab, not the child index.
		const int tab_index = settings_tabs->get_tab_count() - 1;
		settings_tabs->set_tab_title(tab_index, p_title);
		Button *nav_button = memnew(Button);
		nav_button->set_name("LLMSettingsNav" + itos(tab_index));
		nav_button->set_text(p_title);
		nav_button->set_toggle_mode(true);
		nav_button->set_button_group(settings_nav_group);
		nav_button->set_custom_minimum_size(Size2(0, kListRowMinHeight));
		nav_button->set_text_alignment(HORIZONTAL_ALIGNMENT_LEFT);
		nav_button->set_flat(true);
		nav_button->connect("pressed", callable_mp(settings_tabs, &TabContainer::set_current_tab).bind(tab_index));
		if (tab_index == 0) {
			nav_button->set_pressed(true);
		}
		settings_nav->add_child(nav_button);
		return page;
	};

	VBoxContainer *model_page = make_settings_page(TTR("Model"));
	VBoxContainer *model_box = model_page;
	VBoxContainer *chat_box = make_settings_page(TTR("Chat"));
	VBoxContainer *advanced_box = make_settings_page(TTR("Mode & Cache"));
	VBoxContainer *appearance_box = make_settings_page(TTR("Appearance"));
	VBoxContainer *mcp_box = make_settings_page(TTR("MCP"));

	Label *mcp_hint = memnew(Label);
	mcp_hint->set_text(TTR("MCP servers come from .agent/mcp.json in this project, or user://agent_mcp.json as a fallback. Edit the JSON here; Save & Reload validates it before writing and restarting the servers."));
	mcp_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	mcp_hint->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 14));
	mcp_box->add_child(mcp_hint);

	mcp_config_path_label = memnew(Label);
	mcp_config_path_label->set_name(kMcpConfigPath);
	mcp_config_path_label->set_autowrap_mode(TextServer::AUTOWRAP_ARBITRARY);
	mcp_config_path_label->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
	mcp_box->add_child(mcp_config_path_label);

	mcp_status_label = memnew(Label);
	mcp_status_label->set_name(kMcpSettingsStatus);
	mcp_status_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	mcp_status_label->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	mcp_box->add_child(mcp_status_label);

	HBoxContainer *mcp_actions = memnew(HBoxContainer);
	mcp_actions->set_theme_type_variation(ui_theme_variants::gap_variation(8));
	mcp_box->add_child(mcp_actions);
	Button *mcp_edit_button = memnew(Button);
	mcp_edit_button->set_name(kMcpConfigEditButton);
	mcp_edit_button->set_text(TTR("Edit config"));
	mcp_edit_button->connect("pressed", callable_mp(this, &AgentDock::_on_mcp_config_open));
	mcp_actions->add_child(mcp_edit_button);
	Button *mcp_reload_button = memnew(Button);
	mcp_reload_button->set_name(kMcpReloadButton);
	mcp_reload_button->set_text(TTR("Reload MCP servers"));
	mcp_reload_button->connect("pressed", callable_mp(this, &AgentDock::_on_mcp_reload));
	mcp_actions->add_child(mcp_reload_button);

	mcp_server_list = memnew(VBoxContainer);
	mcp_server_list->set_name(kMcpServerList);
	mcp_server_list->add_theme_constant_override("separation", 4);
	mcp_box->add_child(mcp_server_list);

	mcp_config_dialog = memnew(AcceptDialog);
	mcp_config_dialog->set_name(kMcpConfigDialog);
	mcp_config_dialog->set_title(TTR("MCP configuration"));
	mcp_config_dialog->set_hide_on_ok(false);
	mcp_config_dialog->get_ok_button()->set_name(kMcpConfigSaveButton);
	mcp_config_dialog->get_ok_button()->set_text(TTR("Save & Reload"));
	mcp_config_dialog->add_cancel_button(TTR("Cancel"));
	mcp_config_dialog->connect("confirmed", callable_mp(this, &AgentDock::_on_mcp_config_save));
	VBoxContainer *mcp_config_box = memnew(VBoxContainer);
	mcp_config_box->set_custom_minimum_size(Size2(680, 480));
	mcp_config_box->set_theme_type_variation(ui_theme_variants::gap_variation(8));
	mcp_config_dialog->add_child(mcp_config_box);
	Label *mcp_config_hint = memnew(Label);
	mcp_config_hint->set_text(TTR("Either { \"servers\": [...] } or Claude Desktop's { \"mcpServers\": {...} } is accepted. Invalid JSON or missing names/commands are rejected without touching the file."));
	mcp_config_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	mcp_config_hint->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 14));
	mcp_config_box->add_child(mcp_config_hint);
	mcp_config_dialog_path = memnew(Label);
	mcp_config_dialog_path->set_name(kMcpConfigDialogPath);
	mcp_config_dialog_path->set_autowrap_mode(TextServer::AUTOWRAP_ARBITRARY);
	mcp_config_dialog_path->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
	mcp_config_box->add_child(mcp_config_dialog_path);
	mcp_config_edit = memnew(TextEdit);
	mcp_config_edit->set_name(kMcpConfigText);
	mcp_config_edit->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	mcp_config_edit->set_custom_minimum_size(Size2(0, 360));
	mcp_config_edit->set_line_wrapping_mode(TextEdit::LINE_WRAPPING_BOUNDARY);
	mcp_config_edit->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	mcp_config_box->add_child(mcp_config_edit);
	mcp_config_error = memnew(Label);
	mcp_config_error->set_name(kMcpConfigError);
	mcp_config_error->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	mcp_config_error->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	mcp_config_error->add_theme_color_override("font_color", Color(0.92f, 0.42f, 0.38f));
	mcp_config_error->set_visible(false);
	mcp_config_box->add_child(mcp_config_error);
	// Parent the editor under the settings window: two sibling exclusive
	// dialogs under /root would fight over the same transient parent.
	settings_dialog->add_child(mcp_config_dialog);

	Label *theme_hint = memnew(Label);
	theme_hint->set_text(TTR("Applies to the entire editor: docks, menus, the main workspace and this panel. Graphite keeps the static neutral theme."));
	theme_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	theme_hint->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 14));
	appearance_box->add_child(theme_hint);

	Label *theme_label = memnew(Label);
	theme_label->set_text(TTR("Theme"));
	theme_label->set_tooltip_text(TTR("Theme changes apply immediately."));
	appearance_box->add_child(theme_label);

	ui_theme_select = memnew(OptionButton);
	ui_theme_select->set_name(kAgentUiTheme);
	ui_theme_select->set_tooltip_text(TTR("Theme changes apply immediately."));
	ui_theme_select->add_item(TTR("Graphite"), 0);
	ui_theme_select->add_item(TTR("Starry Night"), 1);
	ui_theme_select->add_item(TTR("Deep Ocean"), 2);
	ui_theme_select->add_item(TTR("Sakura Night"), 3);
	ui_theme_select->add_item(TTR("Midnight Arcade"), 4);
	ui_theme_select->add_item(TTR("Copper Forge"), 5);
	ui_theme_select->add_item(TTR("Nordic Frost"), 6);
	ui_theme_select->add_item(TTR("Kyoto Ink"), 7);
	ui_theme_select->connect("item_selected", callable_mp(this, &AgentDock::_on_ui_theme_selected));
	appearance_box->add_child(ui_theme_select);

	theme_preview_panel = memnew(PanelContainer);
	theme_preview_panel->set_name(kAgentUiThemePreview);
	theme_preview_panel->set_custom_minimum_size(Size2(0, 190));
	appearance_box->add_child(theme_preview_panel);

	Control *theme_preview_canvas = memnew(Control);
	theme_preview_canvas->set_clip_contents(true);
	theme_preview_panel->add_child(theme_preview_canvas);

	theme_preview_atmosphere = memnew(AgentAtmosphere);
	theme_preview_atmosphere->set_z_index(0);
	theme_preview_atmosphere->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	theme_preview_canvas->add_child(theme_preview_atmosphere);

	MarginContainer *theme_preview_margin = memnew(MarginContainer);
	theme_preview_margin->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	theme_preview_margin->add_theme_constant_override("margin_left", 16);
	theme_preview_margin->add_theme_constant_override("margin_right", 16);
	theme_preview_margin->add_theme_constant_override("margin_top", 14);
	theme_preview_margin->add_theme_constant_override("margin_bottom", 14);
	theme_preview_canvas->add_child(theme_preview_margin);

	VBoxContainer *theme_preview_text = memnew(VBoxContainer);
	theme_preview_text->set_theme_type_variation(ui_theme_variants::gap_variation(5));
	theme_preview_margin->add_child(theme_preview_text);

	Label *theme_preview_kicker = memnew(Label);
	theme_preview_kicker->set_text(TTR("Live theme preview"));
	theme_preview_kicker->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	theme_preview_text->add_child(theme_preview_kicker);

	theme_preview_title = memnew(Label);
	theme_preview_title->set_name(kAgentUiThemePreviewTitle);
	theme_preview_title->set_theme_type_variation(ui_theme_variants::font_size_variation(25));
	theme_preview_text->add_child(theme_preview_title);

	theme_preview_desc = memnew(Label);
	theme_preview_desc->set_name(kAgentUiThemePreviewDescription);
	theme_preview_desc->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	theme_preview_desc->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 14));
	theme_preview_text->add_child(theme_preview_desc);

	Label *model_page_title = memnew(Label);
	model_page_title->set_name(kLLMModelsPageTitle);
	model_page_title->set_text(TTR("Models"));
	model_page_title->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 23));
	model_page->add_child(model_page_title);

	Label *model_hint = memnew(Label);
	model_hint->set_text(TTR("Connect a provider once, then switch models and reasoning effort right above the composer."));
	model_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	model_hint->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 14));
	model_page->add_child(model_hint);

	// DSH Models page: one provider card owns connection details. The model
	// catalog is a second surface, not another wall of labels on this page.
	PanelContainer *provider_card = memnew(PanelContainer);
	provider_card->set_name(kLLMProviderCard);
	Ref<StyleBoxFlat> provider_card_style = _agent_stylebox(
			Color(0.070f, 0.082f, 0.104f, 0.94f), Color(1, 1, 1, 0.075f), 12, 12, 1);
	provider_card_style->set_corner_radius_all(12);
	provider_card->add_theme_style_override("panel", provider_card_style);
	model_page->add_child(provider_card);

	VBoxContainer *provider_card_box = memnew(VBoxContainer);
	provider_card_box->set_name(kLLMProviderCardBody);
	provider_card_box->set_theme_type_variation(ui_theme_variants::gap_variation(7));
	provider_card->add_child(provider_card_box);

	HBoxContainer *provider_card_head = memnew(HBoxContainer);
	provider_card_head->set_theme_type_variation(ui_theme_variants::gap_variation(8));
	provider_card_box->add_child(provider_card_head);

	Label *provider_card_title = memnew(Label);
	provider_card_title->set_text(TTR("Connection"));
	provider_card_title->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	provider_card_title->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 15));
	provider_card_head->add_child(provider_card_title);

	Label *provider_card_badge = memnew(Label);
	provider_card_badge->set_text(TTR("ACTIVE PROVIDER"));
	provider_card_badge->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	provider_card_badge->add_theme_color_override("font_color", kInfoBlueSoft);
	provider_card_head->add_child(provider_card_badge);

	model_box = provider_card_box;

	// G-DSH2: the dsh CustomProviderCard surface. Saved routes are rows above a
	// single shared form; editing a row loads it, saving writes a fresh profile.
	Label *profiles_title = memnew(Label);
	profiles_title->set_text(TTR("Saved providers"));
	profiles_title->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
	model_box->add_child(profiles_title);

	profiles_rows_box = memnew(VBoxContainer);
	profiles_rows_box->set_name(kLLMProfiles);
	profiles_rows_box->add_theme_constant_override("separation", 2);
	model_box->add_child(profiles_rows_box);

	HBoxContainer *profiles_actions = memnew(HBoxContainer);
	profiles_actions->set_theme_type_variation(ui_theme_variants::gap_variation(8));
	Button *profiles_new_button = memnew(Button);
	profiles_new_button->set_name(kLLMProfileNew);
	profiles_new_button->set_text(TTR("Add provider"));
	profiles_new_button->connect("pressed", callable_mp(this, &AgentDock::_on_profile_new_pressed));
	profiles_actions->add_child(profiles_new_button);
	model_box->add_child(profiles_actions);

	profile_form = memnew(VBoxContainer);
	profile_form->set_name(kLLMProfileForm);
	profile_form->set_visible(false);
	profile_form->add_theme_constant_override("separation", 6);
	model_box->add_child(profile_form);

	auto add_profile_row = [&](const String &p_label, Control *p_field) {
		HBoxContainer *row = memnew(HBoxContainer);
		row->set_theme_type_variation(ui_theme_variants::gap_variation(8));
		Label *label = memnew(Label);
		label->set_text(p_label);
		label->set_custom_minimum_size(Size2(76, 0));
		row->add_child(label);
		p_field->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		row->add_child(p_field);
		profile_form->add_child(row);
	};

	profile_route_edit = memnew(LineEdit);
	profile_route_edit->set_name(kLLMProfileRoute);
	profile_route_edit->set_placeholder("my-gateway");
	profile_route_edit->set_tooltip_text(TTR("Lowercase letters, digits and single dashes: ^[a-z][a-z0-9]*(-[a-z0-9]+)*$"));
	add_profile_row(TTR("Route"), profile_route_edit);

	profile_name_edit = memnew(LineEdit);
	profile_name_edit->set_name(kLLMProfileName);
	profile_name_edit->set_placeholder(TTR("Display name"));
	add_profile_row(TTR("Name"), profile_name_edit);

	profile_endpoint_edit = memnew(LineEdit);
	profile_endpoint_edit->set_name(kLLMProfileEndpoint);
	profile_endpoint_edit->set_placeholder("https://api.example.com/v1");
	add_profile_row(TTR("Endpoint"), profile_endpoint_edit);

	profile_style_select = memnew(OptionButton);
	profile_style_select->set_name(kLLMProfileStyle);
	profile_style_select->add_item(TTR("OpenAI Compatible"));
	profile_style_select->add_item(TTR("Anthropic Messages"));
	add_profile_row(TTR("Protocol"), profile_style_select);

	profile_key_edit = memnew(LineEdit);
	profile_key_edit->set_name(kLLMProfileKey);
	profile_key_edit->set_secret(true);
	profile_key_edit->set_placeholder(TTR("API key (or leave empty to inherit the key env var)"));
	add_profile_row(TTR("API key"), profile_key_edit);

	profile_model_edit = memnew(LineEdit);
	profile_model_edit->set_name(kLLMProfileModel);
	profile_model_edit->set_placeholder(TTR("Default model id"));
	add_profile_row(TTR("Model"), profile_model_edit);

	HBoxContainer *profile_buttons = memnew(HBoxContainer);
	profile_buttons->set_theme_type_variation(ui_theme_variants::gap_variation(8));
	profile_save_button = memnew(Button);
	profile_save_button->set_name(kLLMProfileSave);
	profile_save_button->set_text(TTR("Save provider"));
	profile_save_button->connect("pressed", callable_mp(this, &AgentDock::_on_profile_save_pressed));
	profile_buttons->add_child(profile_save_button);
	profile_delete_button = memnew(Button);
	profile_delete_button->set_name(kLLMProfileDelete);
	profile_delete_button->set_text(TTR("Delete"));
	profile_delete_button->connect("pressed", callable_mp(this, &AgentDock::_on_profile_delete_pressed));
	profile_buttons->add_child(profile_delete_button);
	profile_status_label = memnew(Label);
	profile_status_label->set_name(kLLMProfileStatus);
	profile_status_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	profile_status_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	profile_status_label->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	profile_buttons->add_child(profile_status_label);
	profile_form->add_child(profile_buttons);

	HBoxContainer *provider_row = memnew(HBoxContainer);
	provider_row->set_name(kLLMProviderRow);
	provider_row->set_theme_type_variation(ui_theme_variants::gap_variation(8));
	Label *provider_label = memnew(Label);
	provider_label->set_text(TTR("Provider"));
	provider_label->set_custom_minimum_size(Size2(48, 0));
	provider_row->add_child(provider_label);

	provider_select = memnew(OptionButton);
	provider_select->set_name(kLLMProvider);
	provider_select->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	const Vector<LlmProviderInfo> &providers = llm_provider_catalog();
	for (int i = 0; i < providers.size(); i++) {
		provider_select->add_item(providers[i].label);
		provider_select->set_item_metadata(i, providers[i].id);
	}
	provider_select->add_item(TTR("Custom Endpoint"));
	provider_select->set_item_metadata(provider_select->get_item_count() - 1, "custom");
	provider_select->connect("item_selected", callable_mp(this, &AgentDock::_on_provider_changed));
	provider_row->add_child(provider_select);

	Label *style_label = memnew(Label);
	style_label->set_text(TTR("Protocol"));
	style_label->set_custom_minimum_size(Size2(40, 0));
	provider_row->add_child(style_label);
	provider_api_style_select = memnew(OptionButton);
	provider_api_style_select->set_name(kLLMProviderApiStyle);
	provider_api_style_select->add_item(TTR("OpenAI Compatible"));
	provider_api_style_select->add_item(TTR("Anthropic Messages"));
	provider_api_style_select->set_custom_minimum_size(Size2(180, 0));
	provider_api_style_select->set_tooltip_text(TTR("The protocol is fixed for built-in providers; Custom Endpoint can use OpenAI-compatible or Anthropic Messages."));
	provider_api_style_select->connect("item_selected", callable_mp(this, &AgentDock::_on_provider_style_changed));
	provider_row->add_child(provider_api_style_select);
	model_box->add_child(provider_row);

	Label *provider_endpoint_label = memnew(Label);
	provider_endpoint_label->set_text(TTR("Endpoint (base URL or full URL)"));
	provider_endpoint_label->set_tooltip_text(TTR("A base URL ending at /v1 is enough; pasting a full /chat/completions or /messages URL is normalized on save."));
	model_box->add_child(provider_endpoint_label);

	provider_endpoint_edit = memnew(LineEdit);
	provider_endpoint_edit->set_name(kLLMProviderEndpoint);
	provider_endpoint_edit->set_placeholder("https://api.openai.com/v1");
	provider_endpoint_edit->set_tooltip_text(TTR("The editor appends the chat and model-catalog paths automatically; pasting a full chat URL is normalized back to the base URL."));
	provider_endpoint_edit->connect("text_changed", callable_mp(this, &AgentDock::_on_provider_endpoint_changed));
	model_box->add_child(provider_endpoint_edit);

	provider_endpoint_hint = memnew(Label);
	provider_endpoint_hint->set_name(kLLMEndpointHint);
	provider_endpoint_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	provider_endpoint_hint->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	provider_endpoint_hint->set_modulate(Color(0.6f, 0.78f, 1.0f, 0.85f));
	model_box->add_child(provider_endpoint_hint);

	Label *provider_key_label = memnew(Label);
	provider_key_label->set_text(TTR("API Key"));
	model_box->add_child(provider_key_label);

	provider_key_edit = memnew(LineEdit);
	provider_key_edit->set_name(kLLMProviderKey);
	provider_key_edit->set_secret(true);
	provider_key_edit->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	provider_key_edit->connect("text_changed", callable_mp(this, &AgentDock::_on_provider_key_changed));
	model_box->add_child(provider_key_edit);

	provider_key_status = memnew(Label);
	provider_key_status->set_name(kLLMProviderKeyStatus);
	provider_key_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	provider_key_status->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	provider_key_status->set_modulate(kWarnAmberSoft);
	model_box->add_child(provider_key_status);

	provider_key_required_check = memnew(CheckButton);
	provider_key_required_check->set_name(kLLMKeyRequired);
	provider_key_required_check->set_text(TTR("This endpoint does not require an API key (local service)"));
	provider_key_required_check->set_tooltip_text(TTR("Only shown for Custom Endpoint; built-in provider key requirements come from the catalog."));
	provider_key_required_check->set_visible(false);
	provider_key_required_check->connect("toggled", callable_mp(this, &AgentDock::_on_provider_key_required_toggled));
	model_box->add_child(provider_key_required_check);

	provider_env_hint = memnew(Label);
	provider_env_hint->set_name(kLLMProviderEnvHint);
	provider_env_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	provider_env_hint->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	provider_env_hint->set_modulate(Color(1, 1, 1, 0.55f));
	model_box->add_child(provider_env_hint);

	provider_advanced_toggle = memnew(CheckButton);
	provider_advanced_toggle->set_name(kLLMProviderAdvancedToggle);
	provider_advanced_toggle->set_text(TTR("Advanced Settings"));
	provider_advanced_toggle->set_tooltip_text(TTR("Fallback model and retry policy; most users can keep the defaults"));
	provider_advanced_toggle->connect("toggled", callable_mp(this, &AgentDock::_toggle_provider_advanced));
	model_box->add_child(provider_advanced_toggle);

	provider_advanced_box = memnew(VBoxContainer);
	provider_advanced_box->set_name(kLLMProviderAdvanced);
	provider_advanced_box->add_theme_constant_override("separation", 6);
	provider_advanced_box->set_visible(false);
	model_box->add_child(provider_advanced_box);

	Label *fallback_label = memnew(Label);
	fallback_label->set_text(TTR("Fallback Model (optional)"));
	provider_advanced_box->add_child(fallback_label);
	fallback_edit = memnew(LineEdit);
	fallback_edit->set_name(kLLMFallbackModel);
	fallback_edit->set_placeholder(TTR("Retry once if the primary model connection/request fails"));
	fallback_edit->set_tooltip_text(TTR("Fallback model name under the same endpoint; leave empty to disable fallback"));
	provider_advanced_box->add_child(fallback_edit);

	Label *retry_label = memnew(Label);
	retry_label->set_text(TTR("Retry Policy"));
	provider_advanced_box->add_child(retry_label);

	retry_policy_select = memnew(OptionButton);
	retry_policy_select->set_name(kLLMRetryPolicy);
	retry_policy_select->add_item(TTR("Default (transient errors only)"), 0);
	retry_policy_select->add_item(TTR("Always (retry same or fallback model)"), 1);
	retry_policy_select->add_item(TTR("Off (no retry on failure)"), 2);
	retry_policy_select->set_tooltip_text(TTR("Only affects connection/streaming failures before the first chunk; requests are not replayed after content arrives"));
	provider_advanced_box->add_child(retry_policy_select);

	HSeparator *provider_separator = memnew(HSeparator);
	model_page->add_child(provider_separator);
	model_box = model_page;

	HBoxContainer *model_summary = memnew(HBoxContainer);
	model_summary->set_name(kLLMModelSummary);
	model_summary->set_theme_type_variation(ui_theme_variants::gap_variation(6));
	Label *default_model_caption = memnew(Label);
	default_model_caption->set_text(TTR("Default Model"));
	model_summary->add_child(default_model_caption);
	default_model_label = memnew(Label);
	default_model_label->set_name(kLLMDefaultModel);
	default_model_label->set_text(TTR("Not configured"));
	default_model_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	default_model_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	default_model_label->set_tooltip_text(TTR("Chat view can switch models per session from the current provider's catalog."));
	default_model_label->set_theme_type_variation(ui_theme_variants::kMutedText);
	model_summary->add_child(default_model_label);
	manage_models_button = memnew(Button);
	manage_models_button->set_name(kLLMManageModels);
	manage_models_button->set_text(TTR("Manage Models..."));
	manage_models_button->set_tooltip_text(TTR("Fetch server models, add model IDs manually, test chat"));
	manage_models_button->connect("pressed", callable_mp(this, &AgentDock::_open_models_dialog));
	model_summary->add_child(manage_models_button);
	model_box->add_child(model_summary);

	Label *model_summary_hint = memnew(Label);
	model_summary_hint->set_text(TTR("Settings only handle connectivity; switch models per chat above the composer."));
	model_summary_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	model_summary_hint->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
	model_box->add_child(model_summary_hint);

	models_dialog = memnew(AcceptDialog);
	models_dialog->set_name(kLLMModelsDialog);
	models_dialog->set_title(TTR("Model Catalog"));
	models_dialog->set_wrap_controls(false);
	models_dialog->get_ok_button()->set_text(TTR("Close"));
	models_dialog->set_min_size(Size2i(680, 620));
	add_child(models_dialog);

	MarginContainer *models_margin = memnew(MarginContainer);
	models_margin->set_name(kLLMModelsMargin);
	models_margin->add_theme_constant_override("margin_left", 18);
	models_margin->add_theme_constant_override("margin_right", 18);
	models_margin->add_theme_constant_override("margin_top", 16);
	models_margin->add_theme_constant_override("margin_bottom", 14);
	models_dialog->add_child(models_margin);

	VBoxContainer *models_box = memnew(VBoxContainer);
	models_box->set_custom_minimum_size(Size2(640, 520));
	models_box->set_theme_type_variation(ui_theme_variants::gap_variation(8));
	models_margin->add_child(models_box);

	Label *models_page_title = memnew(Label);
	models_page_title->set_name(kLLMModelsPageTitle);
	models_page_title->set_text(TTR("Model Catalog"));
	models_page_title->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 21));
	models_box->add_child(models_page_title);

	Label *models_hint = memnew(Label);
	models_hint->set_text(TTR("A catalog belongs to the current provider. Fetching replaces server entries and keeps ids you added by hand."));
	models_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	models_hint->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
	models_box->add_child(models_hint);

	HBoxContainer *models_body = memnew(HBoxContainer);
	models_body->set_name("LLMModelsBody");
	models_body->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	models_body->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	models_body->set_theme_type_variation(ui_theme_variants::gap_variation(12));
	models_box->add_child(models_body);

	VBoxContainer *models_providers = memnew(VBoxContainer);
	models_providers->set_name("LLMModelProviderList");
	models_providers->set_custom_minimum_size(Size2(150, 0));
	models_providers->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	models_body->add_child(models_providers);

	Label *models_providers_title = memnew(Label);
	models_providers_title->set_name("LLMModelProviderListTitle");
	models_providers_title->set_text(TTR("Providers"));
	models_providers_title->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	models_providers->add_child(models_providers_title);

	VBoxContainer *models_provider_rows = memnew(VBoxContainer);
	models_provider_rows->set_name("LLMModelProviderRows");
	models_provider_rows->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	models_provider_rows->add_theme_constant_override("separation", 2);
	models_providers->add_child(models_provider_rows);

	VBoxContainer *models_right = memnew(VBoxContainer);
	models_right->set_name("LLMModelsDetail");
	models_right->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	models_right->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	models_right->set_theme_type_variation(ui_theme_variants::gap_variation(8));
	models_body->add_child(models_right);

	HBoxContainer *model_header = memnew(HBoxContainer);
	model_header->set_name(kLLMModelHeader);
	model_header->set_theme_type_variation(ui_theme_variants::gap_variation(6));
	Label *model_catalog_label = memnew(Label);
	model_catalog_label->set_text(TTR("Available Models"));
	model_catalog_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	model_catalog_label->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 15));
	model_header->add_child(model_catalog_label);
	provider_fetch_models = memnew(Button);
	provider_fetch_models->set_name(kLLMFetchModels);
	provider_fetch_models->set_text(TTR("Fetch Models"));
	provider_fetch_models->set_tooltip_text(TTR("Request /models with the current base URL and key; on success, replace the catalog with server models"));
	provider_fetch_models->set_flat(true);
	provider_fetch_models->set_theme_type_variation(ui_theme_variants::font_size_variation(13));
	provider_fetch_models->connect("pressed", callable_mp(this, &AgentDock::_fetch_provider_models));
	model_header->add_child(provider_fetch_models);
	provider_test_chat = memnew(Button);
	provider_test_chat->set_name(kLLMTestChat);
	provider_test_chat->set_text(TTR("Test Chat"));
	provider_test_chat->set_tooltip_text(TTR("Send a minimal request to the current chat endpoint to verify the URL, key, and model"));
	provider_test_chat->set_flat(true);
	provider_test_chat->set_theme_type_variation(ui_theme_variants::font_size_variation(13));
	provider_test_chat->connect("pressed", callable_mp(this, &AgentDock::_test_provider_chat));
	model_header->add_child(provider_test_chat);
	models_right->add_child(model_header);

	provider_model_search = memnew(LineEdit);
	provider_model_search->set_name("LLMModelSearch");
	provider_model_search->set_placeholder(TTR("Search models..."));
	provider_model_search->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	provider_model_search->set_custom_minimum_size(Size2(0, 32));
	provider_model_search->set_clear_button_enabled(true);
	provider_model_search->set_tooltip_text(TTR("Filter the model list by id or name"));
	provider_model_search->connect("text_changed", callable_mp(this, &AgentDock::_on_provider_model_filter_changed));
	models_right->add_child(provider_model_search);

	provider_model_status = memnew(Label);
	provider_model_status->set_name(kLLMModelStatus);
	provider_model_status->set_text(TTR("Select a model, or enter a model ID"));
	provider_model_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	provider_model_status->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
	models_right->add_child(provider_model_status);

	PanelContainer *model_panel = memnew(PanelContainer);
	model_panel->set_name(kLLMModelPanel);
	Ref<StyleBoxFlat> model_panel_style;
	model_panel_style.instantiate();
	model_panel_style->set_bg_color(kTransparent);
	model_panel_style->set_border_width_all(0);
	model_panel_style->set_content_margin_all(0);
	model_panel->add_theme_style_override("panel", model_panel_style);
	models_right->add_child(model_panel);

	provider_model_list = memnew(ItemList);
	provider_model_list->set_name(kLLMModelList);
	provider_model_list->set_custom_minimum_size(Size2(0, 268));
	provider_model_list->set_select_mode(ItemList::SELECT_SINGLE);
	provider_model_list->set_allow_reselect(true);
	provider_model_list->set_theme_type_variation(ui_theme_variants::font_size_variation(15));
	provider_model_list->add_theme_constant_override("v_separation", 8);
	provider_model_list->add_theme_constant_override("item_margin", 12);
	Ref<StyleBoxFlat> model_list_style = _agent_stylebox(
			Color(0.045f, 0.054f, 0.070f, 0.92f), kWashA10, 9, 5, 1);
	model_list_style->set_corner_radius_all(9);
	provider_model_list->add_theme_style_override("panel", model_list_style);
	Ref<StyleBoxFlat> model_selected_style = _agent_stylebox(kWashA07, kTransparent, 6, 6, 0);
	model_selected_style->set_corner_radius_all(6);
	model_selected_style->set_border_width(SIDE_LEFT, 2);
	model_selected_style->set_border_color(kAgentAccent);
	provider_model_list->add_theme_style_override("selected", model_selected_style);
	provider_model_list->add_theme_style_override("selected_focus", model_selected_style);
	provider_model_list->add_theme_color_override("font_selected_color", Color(0.96f, 0.97f, 1.0f));
	provider_model_list->set_tooltip_text(TTR("Select a model; when none is selected, the model ID below is used"));
	provider_model_list->connect("item_selected", callable_mp(this, &AgentDock::_on_provider_model_selected));
	provider_model_list->set_visible(false);
	model_panel->add_child(provider_model_list);

	// DSH's catalog surface: borderless rows inside the card, a 10px hover wash
	// and an 18px check for the current entry. The native ItemList above is kept
	// hidden only as the index-addressable model the tests and dialogs drive.
	PanelContainer *model_rows_panel = memnew(PanelContainer);
	model_rows_panel->set_name(kLLMModelRowsPanel);
	Ref<StyleBoxFlat> rows_panel_style = _agent_stylebox(
			Color(0.045f, 0.054f, 0.070f, 0.92f), kWashA10, 9, 5, 1);
	rows_panel_style->set_corner_radius_all(9);
	model_rows_panel->add_theme_style_override("panel", rows_panel_style);
	model_panel->add_child(model_rows_panel);

	provider_model_rows = memnew(ScrollContainer);
	provider_model_rows->set_name(kLLMModelRows);
	provider_model_rows->set_custom_minimum_size(Size2(0, 268));
	provider_model_rows->set_horizontal_scroll_mode(ScrollContainer::SCROLL_MODE_DISABLED);
	model_rows_panel->add_child(provider_model_rows);

	provider_model_rows_box = memnew(VBoxContainer);
	provider_model_rows_box->set_name(kLLMModelRowsBox);
	provider_model_rows_box->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	provider_model_rows_box->add_theme_constant_override("separation", 0);
	provider_model_rows->add_child(provider_model_rows_box);

	HBoxContainer *add_model_row = memnew(HBoxContainer);
	add_model_row->set_name(kLLMAddModelRow);
	add_model_row->set_theme_type_variation(ui_theme_variants::gap_variation(8));
	Label *model_id_label = memnew(Label);
	model_id_label->set_text(TTR("Model ID"));
	model_id_label->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
	add_model_row->add_child(model_id_label);
	provider_new_model_edit = memnew(LineEdit);
	provider_new_model_edit->set_name(kLLMNewModel);
	provider_new_model_edit->set_placeholder(TTR("Select from the list, or enter e.g. gpt-4o"));
	provider_new_model_edit->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	provider_new_model_edit->set_custom_minimum_size(Size2(0, 34));
	add_model_row->add_child(provider_new_model_edit);
	provider_add_model_confirm = memnew(Button);
	provider_add_model_confirm->set_name(kLLMAddModelConfirm);
	provider_add_model_confirm->set_text(TTR("Add"));
	provider_add_model_confirm->set_custom_minimum_size(Size2(52, 34));
	provider_add_model_confirm->set_tooltip_text(TTR("Add the entered model ID to the catalog and select it"));
	provider_add_model_confirm->connect("pressed", callable_mp(this, &AgentDock::_add_provider_model));
	add_model_row->add_child(provider_add_model_confirm);
	models_right->add_child(add_model_row);

	VBoxContainer *settings_box = chat_box;

	Label *steps_label = memnew(Label);
	steps_label->set_text(TTR("Max Steps"));
	settings_box->add_child(steps_label);
	steps_spin = memnew(SpinBox);
	steps_spin->set_name(kLLMSteps);
	steps_spin->set_min(1);
	steps_spin->set_max(64);
	steps_spin->set_step(1);
	steps_spin->set_value(8);
	settings_box->add_child(steps_spin);

	Label *context_label = memnew(Label);
	context_label->set_text(TTR("Context Budget (tokens)"));
	settings_box->add_child(context_label);
	context_spin = memnew(SpinBox);
	context_spin->set_name(kLLMContextBudget);
	context_spin->set_min(1024);
	context_spin->set_max(128000);
	context_spin->set_step(1024);
	context_spin->set_value(12000);
	settings_box->add_child(context_spin);

	Label *vision_label = memnew(Label);
	vision_label->set_text(TTR("Visual Evidence"));
	settings_box->add_child(vision_label);

	vision_select = memnew(OptionButton);
	vision_select->set_name(kLLMVision);
	vision_select->add_item(TTR("Auto (send tool screenshots per model capabilities)"), 0);
	vision_select->add_item(TTR("Always (send even if capabilities do not declare vision)"), 1);
	vision_select->add_item(TTR("Off (do not send images to the model)"), 2);
	vision_select->set_tooltip_text(TTR("Controls whether tool screenshots are sent as image content; off saves tokens but the model cannot see the screen"));
	settings_box->add_child(vision_select);

	Label *vision_hint = memnew(Label);
	vision_hint->set_text(TTR("Auto follows the model capability table; Always ignores the vision flag; this switch only controls the send policy."));
	vision_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	vision_hint->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	vision_hint->set_modulate(kWashA65);
	settings_box->add_child(vision_hint);

	Label *images_label = memnew(Label);
	images_label->set_text(TTR("Max Images per Step"));
	settings_box->add_child(images_label);
	images_spin = memnew(SpinBox);
	images_spin->set_name(kLLMMaxImages);
	images_spin->set_min(0);
	images_spin->set_max(8);
	images_spin->set_step(1);
	images_spin->set_value(4);
	images_spin->set_tooltip_text(TTR("Maximum tool screenshots attached to one step; 0 disables images without changing the vision switch"));
	settings_box->add_child(images_spin);

	Label *turn_images_label = memnew(Label);
	turn_images_label->set_text(TTR("Max Images per Turn"));
	settings_box->add_child(turn_images_label);
	turn_images_spin = memnew(SpinBox);
	turn_images_spin->set_name(kLLMImagesPerTurn);
	turn_images_spin->set_min(0);
	turn_images_spin->set_max(64);
	turn_images_spin->set_step(1);
	turn_images_spin->set_value(0);
	turn_images_spin->set_tooltip_text(TTR("Maximum tool screenshots across all steps of one prompt; 0 means unlimited, bounded only by the per-step limit"));
	settings_box->add_child(turn_images_spin);

	Label *rate_label = memnew(Label);
	rate_label->set_text(TTR("Max Requests per Minute"));
	settings_box->add_child(rate_label);
	rate_spin = memnew(SpinBox);
	rate_spin->set_name(kLLMMaxRequests);
	rate_spin->set_min(0);
	rate_spin->set_max(120);
	rate_spin->set_step(1);
	rate_spin->set_value(0);
	rate_spin->set_tooltip_text(TTR("Maximum model requests per session per minute; 0 means unlimited; over the limit the request waits in a rate-limited state"));
	settings_box->add_child(rate_spin);

	Label *budget_label = memnew(Label);
	budget_label->set_text(TTR("Session Cost Budget (USD, 0 = unlimited)"));
	settings_box->add_child(budget_label);
	session_budget_spin = memnew(SpinBox);
	session_budget_spin->set_name(kLLMSessionBudget);
	session_budget_spin->set_min(0);
	session_budget_spin->set_max(1000);
	session_budget_spin->set_step(0.01);
	session_budget_spin->set_value(0);
	session_budget_spin->set_tooltip_text(TTR("Estimates cost from input/output prices; once the limit is reached, the next request is blocked without discarding received answers"));
	settings_box->add_child(session_budget_spin);

	settings_box = advanced_box;

	Label *cache_label = memnew(Label);
	cache_label->set_text(TTR("Model Response Cache"));
	settings_box->add_child(cache_label);

	cache_check = memnew(CheckBox);
	cache_check->set_name(kLLMCacheEnabled);
	cache_check->set_text(TTR("Enable exact-request cache"));
	cache_check->set_tooltip_text(TTR("Only caches final answers with no tool calls and no images; hits require the same endpoint, key, and request body"));
	settings_box->add_child(cache_check);

	Label *cache_ttl_label = memnew(Label);
	cache_ttl_label->set_text(TTR("Cache TTL (seconds, 0 = never expires)"));
	settings_box->add_child(cache_ttl_label);
	cache_ttl_spin = memnew(SpinBox);
	cache_ttl_spin->set_name(kLLMCacheTTL);
	cache_ttl_spin->set_min(0);
	cache_ttl_spin->set_max(86400);
	cache_ttl_spin->set_step(30);
	cache_ttl_spin->set_value(300);
	settings_box->add_child(cache_ttl_spin);

	Label *cache_entries_label = memnew(Label);
	cache_entries_label->set_text(TTR("Max Cache Entries"));
	settings_box->add_child(cache_entries_label);
	cache_entries_spin = memnew(SpinBox);
	cache_entries_spin->set_name(kLLMCacheEntries);
	cache_entries_spin->set_min(0);
	cache_entries_spin->set_max(256);
	cache_entries_spin->set_step(1);
	cache_entries_spin->set_value(32);
	settings_box->add_child(cache_entries_spin);

	cache_status = memnew(Label);
	cache_status->set_name(kLLMCacheStats);
	cache_status->set_text(TTR("Cache: disabled"));
	cache_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	cache_status->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	cache_status->set_modulate(kWashA72);
	settings_box->add_child(cache_status);

	Button *cache_clear = memnew(Button);
	cache_clear->set_name(kLLMCacheClear);
	cache_clear->set_text(TTR("Clear Response Cache"));
	cache_clear->set_tooltip_text(TTR("Discard all cached answers immediately; model settings are unchanged"));
	cache_clear->connect("pressed", callable_mp(this, &AgentDock::_clear_llm_cache));
	settings_box->add_child(cache_clear);

	capability_status = memnew(Label);
	capability_status->set_name(kLLMCapabilities);
	capability_status->set_text(TTR("Model capabilities: not declared"));
	capability_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	capability_status->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	capability_status->set_modulate(kWashA72);
	capability_status->set_tooltip_text(TTR("From the model capability table; when tool capability is off, requests omit tool descriptions"));
	settings_box->add_child(capability_status);

	Label *work_mode_label = memnew(Label);
	work_mode_label->set_text(TTR("Work Mode (team and roles)"));
	settings_box->add_child(work_mode_label);

	work_mode_select = memnew(OptionButton);
	work_mode_select->set_name(kWorkMode);
	work_mode_select->add_item(TTR("Game Development (gameplay, levels, narrative, art, QA)"), 0);
	work_mode_select->add_item(TTR("Engine Development (source, rendering, physics, build, patches)"), 1);
	work_mode_select->add_item(TTR("Project Policy (follow .agent/team_policy.json)"), 2);
	settings_box->add_child(work_mode_select);

	Label *work_mode_hint = memnew(Label);
	work_mode_hint->set_text(TTR("Mode determines team roles, responsibilities, and work prompts; the tier separately controls write access. Switching modes resets every session's current role to that mode's default lead."));
	work_mode_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	work_mode_hint->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	work_mode_hint->set_modulate(kWashA65);
	settings_box->add_child(work_mode_hint);

	Label *tier_label = memnew(Label);
	tier_label->set_text(TTR("Agent permissions for this editor session"));
	settings_box->add_child(tier_label);

	tier_select = memnew(OptionButton);
	tier_select->set_name(kLLMTier);
	tier_select->add_item(TTR("Read-only"), 0);
	tier_select->add_item(TTR("Writable (each tool write needs approval)"), 1);
	tier_select->add_item(TTR("Dangerous (runtime control / input injection)"), 2);
	tier_select->add_item(TTR("Full (no confirmation; subagents also full)"), 3);
	settings_box->add_child(tier_select);

	Label *tier_hint = memnew(Label);
	tier_hint->set_text(TTR("Full mode skips write confirmation and team approval and gives subagents all tools; applies only to this editor process."));
	tier_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	tier_hint->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	tier_hint->set_modulate(kWashA65);
	settings_box->add_child(tier_hint);

	Label *team_label = memnew(Label);
	team_label->set_text(TTR("Team Policy (project-level)"));
	settings_box->add_child(team_label);

	team_policy_reload = memnew(Button);
	team_policy_reload->set_name(kTeamPolicyReload);
	team_policy_reload->set_text(TTR("Reload Project Policy (switch to Project Policy mode)"));
	team_policy_reload->set_tooltip_text(TTR("Read .agent/team_policy.json and switch work mode to Project Policy; if the file is invalid, all tools are denied"));
	team_policy_reload->connect("pressed", callable_mp(this, &AgentDock::_reload_team_policy));
	settings_box->add_child(team_policy_reload);

	Label *team_hint = memnew(Label);
	team_hint->set_text(TTR("When Work Mode is Project Policy, roles decide which tools this session can see and run; deny overrides allow, and tools not matched by an allow rule are denied by default."));
	team_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	team_hint->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	team_hint->set_modulate(kWashA65);
	settings_box->add_child(team_hint);

	// Session rename dialog. Enter submits as well as the OK button, so the
	// Workbench stays usable from the keyboard.
	rename_dialog = memnew(AcceptDialog);
	rename_dialog->set_name(kChatRenameDialog);
	rename_dialog->set_title(TTR("Rename Session"));
	rename_dialog->get_ok_button()->set_text(TTR("Save"));
	rename_dialog->connect("confirmed", callable_mp(this, &AgentDock::_apply_rename_chat));
	add_child(rename_dialog);

	VBoxContainer *rename_box = memnew(VBoxContainer);
	rename_box->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	rename_dialog->add_child(rename_box);

	Label *rename_label = memnew(Label);
	rename_label->set_text(TTR("Session Title"));
	rename_box->add_child(rename_label);

	rename_edit = memnew(LineEdit);
	rename_edit->set_name(kChatRenameInput);
	rename_edit->set_placeholder(TTR("Enter a session title"));
	rename_edit->connect("text_submitted", callable_mp(this, &AgentDock::_apply_rename_chat).unbind(1));
	rename_box->add_child(rename_edit);

	delete_dialog = memnew(ConfirmationDialog);
	delete_dialog->set_name(kChatDeleteDialog);
	delete_dialog->set_title(TTR("Delete Session"));
	delete_dialog->get_ok_button()->set_text(TTR("Delete"));
	delete_dialog->connect("confirmed", callable_mp(this, &AgentDock::_apply_delete_chat));
	add_child(delete_dialog);

	clear_finished_dialog = memnew(ConfirmationDialog);
	clear_finished_dialog->set_name(kChatClearFinishedDialog);
	clear_finished_dialog->set_title(TTR("Clear Finished Sessions"));
	clear_finished_dialog->get_ok_button()->set_text(TTR("Clear All"));
	clear_finished_dialog->connect("confirmed", callable_mp(this, &AgentDock::_apply_clear_finished_chats));
	add_child(clear_finished_dialog);

	card_dialog = memnew(PanelContainer);
	card_dialog->set_name(kCardDetailsDialog);
	card_dialog->set_z_index(100);
	card_dialog->set_visible(false);
	card_dialog->set_mouse_filter(Control::MOUSE_FILTER_STOP);
	card_dialog->add_theme_style_override("panel",
			_agent_stylebox(Color(kAgentPanel.r, kAgentPanel.g, kAgentPanel.b, 0.985f),
					Color(kAgentBorder.r, kAgentBorder.g, kAgentBorder.b, 0.95f), 8, 10, 1));
	add_child(card_dialog);
	card_dialog->set_anchors_preset(Control::PRESET_BOTTOM_WIDE);
	card_dialog->set_offset(SIDE_LEFT, 6);
	card_dialog->set_offset(SIDE_RIGHT, -6);
	card_dialog->set_offset(SIDE_TOP, -310);
	card_dialog->set_offset(SIDE_BOTTOM, -6);

	VBoxContainer *card_box = memnew(VBoxContainer);
	card_box->add_theme_constant_override("separation", 6);
	card_dialog->add_child(card_box);

	HBoxContainer *card_head = memnew(HBoxContainer);
	card_head->add_theme_constant_override("separation", 6);
	card_box->add_child(card_head);

	card_detail_title = memnew(Label);
	card_detail_title->set_name(kCardDetailsTitle);
	card_detail_title->set_text(TTR("Card Details"));
	card_detail_title->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	card_detail_title->set_clip_text(true);
	card_detail_title->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	card_detail_title->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 14));
	card_head->add_child(card_detail_title);

	Button *card_close = memnew(Button);
	card_close->set_name(kCardDetailsClose);
	card_close->set_text(TTR("Close"));
	card_close->set_flat(true);
	card_close->set_focus_mode(Control::FOCUS_ALL);
	card_close->connect("pressed", callable_mp(this, &AgentDock::_close_card_details));
	card_head->add_child(card_close);

	card_detail = memnew(RichTextLabel);
	card_detail->set_name(kCardDetailsText);
	card_detail->set_selection_enabled(true);
	card_detail->set_scroll_active(true);
	card_detail->set_custom_minimum_size(Size2(0, 210));
	card_detail->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	card_box->add_child(card_detail);

	card_retry_edit = memnew(Button);
	card_retry_edit->set_name(kCardRetryEdit);
	card_retry_edit->set_text(TTR("Edit Arguments and Retry"));
	card_retry_edit->set_focus_mode(Control::FOCUS_ALL);
	card_retry_edit->set_tooltip_text(TTR("Edit the arguments of this failed call and run it again"));
	card_retry_edit->set_visible(false);
	card_retry_edit->connect("pressed", callable_mp(this, &AgentDock::_open_retry_editor));
	card_box->add_child(card_retry_edit);

	retry_dialog = memnew(AcceptDialog);
	retry_dialog->set_name(kToolRetryDialog);
	retry_dialog->set_title(TTR("Edit Tool Arguments"));
	retry_dialog->get_ok_button()->set_text(TTR("Close"));
	add_child(retry_dialog);

	VBoxContainer *retry_box = memnew(VBoxContainer);
	retry_box->set_theme_type_variation(ui_theme_variants::gap_variation(6));
	retry_dialog->add_child(retry_box);

	Label *retry_hint = memnew(Label);
	retry_hint->set_text(TTR("Arguments must be an object. Only edit the arguments, not the tool name or call ID."));
	retry_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	retry_box->add_child(retry_hint);

	retry_args_edit = memnew(TextEdit);
	retry_args_edit->set_name(kToolRetryArgs);
	retry_args_edit->set_custom_minimum_size(Size2(540, 220));
	retry_args_edit->set_line_wrapping_mode(TextEdit::LINE_WRAPPING_BOUNDARY);
	retry_box->add_child(retry_args_edit);

	retry_status = memnew(Label);
	retry_status->set_name(kToolRetryStatus);
	retry_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	retry_status->set_modulate(Color(0.95f, 0.55f, 0.45f));
	retry_box->add_child(retry_status);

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
	artifact_drop_overlay = memnew(Control);
	artifact_drop_overlay->set_name(kArtifactDropOverlay);
	artifact_drop_overlay->set_as_top_level(true);
	artifact_drop_overlay->set_mouse_filter(Control::MOUSE_FILTER_STOP);
	artifact_drop_overlay->set_drag_forwarding(Callable(),
			callable_mp(this, &AgentDock::_can_drop_artifact),
			callable_mp(this, &AgentDock::_drop_artifact));
	artifact_drop_overlay->set_visible(false);
	add_child(artifact_drop_overlay);

	artifact_drop_panel = memnew(PanelContainer);
	artifact_drop_panel->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	artifact_drop_overlay->add_child(artifact_drop_panel);
	artifact_drop_panel->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	Ref<StyleBoxFlat> drop_style = _agent_stylebox(
			Color(kAgentPanel2.r, kAgentPanel2.g, kAgentPanel2.b, 0.985f),
			kAgentAccent, 8, 18, 2);
	artifact_drop_panel->add_theme_style_override("panel", drop_style);

	CenterContainer *drop_center = memnew(CenterContainer);
	drop_center->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	artifact_drop_panel->add_child(drop_center);

	VBoxContainer *drop_box = memnew(VBoxContainer);
	drop_box->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	drop_box->set_theme_type_variation(ui_theme_variants::gap_variation(5));
	drop_center->add_child(drop_box);

	artifact_drop_icon = memnew(Label);
	artifact_drop_icon->set_text(String::utf8("↓"));
	artifact_drop_icon->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	artifact_drop_icon->set_theme_type_variation(ui_theme_variants::font_size_variation(29));
	artifact_drop_icon->add_theme_color_override("font_color", kAgentAccent);
	drop_box->add_child(artifact_drop_icon);

	artifact_drop_title = memnew(Label);
	artifact_drop_title->set_text(TTR("Hand Nodes / Files / Resources / Parameters to the Agent"));
	artifact_drop_title->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	artifact_drop_title->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 17));
	drop_box->add_child(artifact_drop_title);

	artifact_drop_detail = memnew(Label);
	artifact_drop_detail->set_text(TTR("Drop to insert into the input; it will not send automatically"));
	artifact_drop_detail->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	artifact_drop_detail->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 14));
	drop_box->add_child(artifact_drop_detail);

	artifact_drop_preview = memnew(Label);
	artifact_drop_preview->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	artifact_drop_preview->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	artifact_drop_preview->set_custom_minimum_size(Size2(380, 0));
	artifact_drop_preview->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	artifact_drop_preview->add_theme_color_override("font_color",
			Color(kAgentText.r, kAgentText.g, kAgentText.b, 0.78f));
	artifact_drop_preview->hide();
	drop_box->add_child(artifact_drop_preview);

	// Atmosphere sits behind the page stack but inside the content root. Keeping
	// it behind the pages lets the translucent dock surfaces act as glass over
	// the moving scene instead of painting particles across labels and cards.
	atmosphere = memnew(AgentAtmosphere);
	content_root->add_child(atmosphere);
	content_root->move_child(atmosphere, 0);
	_sync_theme_from_settings();

	// G199 history drawer: a real left overlay instead of a strip that pushes
	// the conversation down. The scrim closes on click; the drawer keeps the
	// existing session controls, which continue to be the single source of
	// truth for switching, renaming and deleting chats.
	history_overlay = memnew(Control);
	history_overlay->set_name(kChatHistoryOverlay);
	history_overlay->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	history_overlay->set_visible(false);
	add_child(history_overlay);

	history_scrim = memnew(ColorRect);
	history_scrim->set_name(kChatHistoryScrim);
	history_scrim->set_color(kScrim);
	history_scrim->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	history_scrim->set_mouse_filter(Control::MOUSE_FILTER_STOP);
	history_scrim->connect("gui_input", callable_mp(this, &AgentDock::_on_history_scrim_input));
	history_overlay->add_child(history_scrim);

	history_drawer = memnew(PanelContainer);
	history_drawer->set_name(kChatHistoryDrawer);
	Ref<StyleBoxFlat> drawer_style = _agent_stylebox(kAgentOverlay, kAgentBorder, 0, 10, 0);
	drawer_style->set_border_width(SIDE_RIGHT, 1);
	drawer_style->set_shadow_color(kScrimSoft);
	drawer_style->set_shadow_size(8);
	drawer_style->set_shadow_offset(Vector2(2, 0));
	history_drawer->add_theme_style_override("panel", drawer_style);
	history_drawer->set_anchors_preset(Control::PRESET_LEFT_WIDE);
	history_drawer->set_offset(SIDE_LEFT, 0);
	history_drawer->set_offset(SIDE_TOP, 0);
	history_drawer->set_offset(SIDE_BOTTOM, 0);
	history_drawer->set_offset(SIDE_RIGHT, 460);
	history_drawer->set_custom_minimum_size(Size2(400, 420));
	history_overlay->add_child(history_drawer);

	chat_sidebar_panel->reparent(history_drawer);
	chat_sidebar_panel->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	chat_sidebar_panel->set_visible(false);

	// G232 team drawer: team/task/queue detail overlays the right dock instead
	// of replacing the conversation or taking a permanent page tab. Scripts,
	// scenes, diffs, and run logs stay in the editor's own panels.
	team_overlay = memnew(Control);
	team_overlay->set_name(kTeamOverlay);
	team_overlay->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	team_overlay->set_visible(false);
	add_child(team_overlay);

	team_scrim = memnew(ColorRect);
	team_scrim->set_name(kTeamOverlayScrim);
	team_scrim->set_color(kScrim);
	team_scrim->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	team_scrim->set_mouse_filter(Control::MOUSE_FILTER_STOP);
	team_scrim->connect("gui_input", callable_mp(this, &AgentDock::_on_team_scrim_input));
	team_overlay->add_child(team_scrim);

	team_drawer = memnew(PanelContainer);
	team_drawer->set_name(kTeamDrawer);
	Ref<StyleBoxFlat> team_drawer_style = _agent_stylebox(kAgentOverlay, kAgentBorder, 0, 8, 1);
	team_drawer_style->set_corner_radius_all(kRadiusMd);
	team_drawer_style->set_shadow_color(kScrimSoft);
	team_drawer_style->set_shadow_size(10);
	team_drawer_style->set_shadow_offset(Vector2(0, 3));
	team_drawer->add_theme_style_override("panel", team_drawer_style);
	team_drawer->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	team_drawer->set_offset(SIDE_LEFT, 8);
	team_drawer->set_offset(SIDE_TOP, 8);
	team_drawer->set_offset(SIDE_RIGHT, -8);
	team_drawer->set_offset(SIDE_BOTTOM, -8);
	team_drawer->set_custom_minimum_size(Size2(300, 360));
	team_overlay->add_child(team_drawer);

	workbench_surface->reparent(team_drawer);
	workbench_surface->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	workbench_surface->set_visible(false);

	AgentDockResizeHandle *resize_handle = memnew(AgentDockResizeHandle);
	resize_handle->set_name(kAgentDockResizeHandle);
	resize_handle->set_mouse_filter(Control::MOUSE_FILTER_STOP);
	resize_handle->set_default_cursor_shape(Control::CURSOR_HSIZE);
	resize_handle->set_tooltip_text(TTR("Drag to resize the Agent dock (360-520px). Double-click to reset."));
	add_child(resize_handle);
	resize_handle->set_as_top_level(true);
	resize_handle->connect("gui_input", callable_mp(this, &AgentDock::_on_dock_resize_handle_input));
	dock_resize_handle = resize_handle;

	EditorNode *editor_node = EditorNode::get_singleton();
	if (editor_node != nullptr) {
		editor_node->connect("scene_changed", callable_mp(this, &AgentDock::_refresh_game_context));
		if (editor_node->get_editor_selection() != nullptr) {
			editor_node->get_editor_selection()->connect("selection_changed", callable_mp(this, &AgentDock::_refresh_game_context));
		}
	}

	_build_shift_ui();
}

} // namespace agent

#endif // TOOLS_ENABLED
