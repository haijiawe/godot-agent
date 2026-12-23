/**************************************************************************/
/*  agent_dock_construct.cpp                                              */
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

	DockBuildCtx ctx;
	_build_dock_frame(ctx);
	_build_header_identity(ctx);
	_build_header_tools(ctx);
	_build_page_frame(ctx);
	_build_chat_sidebar(ctx);
	_build_chat_header(ctx);
	_build_chat_scroll_body(ctx);
	_build_chat_empty_state(ctx);
	_build_artifact_preview(ctx);
	_build_approval_surfaces(ctx);
	_build_chat_model_bar(ctx);
	_build_chat_model_menu_panes(ctx);
	_build_chat_popups(ctx);
	_build_chat_status_bars(ctx);
	_build_team_strip(ctx);
	_build_composer_box(ctx);
	_build_composer_tier_button(ctx);
	_build_composer_model_chip(ctx);
	_build_composer_send_controls(ctx);
	_build_team_tab(ctx);
	_build_team_roster_panel(ctx);
	_build_team_cards(ctx);
	_build_review_card(ctx);
	_build_review_diff_pane(ctx);
	_build_workbench_head(ctx);
	_build_workbench_content(ctx);
	_build_workbench_next_card(ctx);
	_build_workbench_pages(ctx);
	_build_workbench_footer(ctx);
	_build_settings_shell(ctx);
	_build_settings_mcp_page(ctx);
	_build_settings_provider_card(ctx);
	_build_settings_provider_options(ctx);
	_build_settings_models_pane(ctx);
	_build_settings_chat_page(ctx);
	_build_settings_cache_page(ctx);
	_build_rename_delete_dialogs(ctx);
	_build_dialogs_and_overlays(ctx);

	_build_shift_ui();
}

} // namespace agent

#endif // TOOLS_ENABLED
