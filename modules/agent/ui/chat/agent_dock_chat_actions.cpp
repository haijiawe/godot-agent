/**************************************************************************/
/*  agent_dock_chat_actions.cpp                                           */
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

#include "ui/dock/agent_dock.h"
#include "ui/shared/ui_detail.h"
#include "ui/shared/ui_names.h"
#include "ui/shared/ui_theme_variants.h"
#include "ui/shared/ui_tokens.h"
#include "ui/widgets/agent_atmosphere_control.h"
#include "ui/widgets/agent_composer_input.h"
#include "ui/widgets/agent_dock_resize_handle.h"

#ifdef TOOLS_ENABLED

#include "agent_host.h"
#include "llm/llm_providers.h"
#include "llm/message_content_util.h"
#include "visual/execution_presentation.h"
#include "visual/preview_service.h"

#include "core/agent_prompt.h"
#include "core/config/project_settings.h"
#include "core/input/input_event.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/http_client.h"
#include "core/io/image.h"
#include "core/io/json.h"
#include "core/io/resource.h"
#include "core/io/resource_loader.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/object/message_queue.h"
#include "core/object/script_language.h"
#include "core/os/os.h"
#include "core/os/time.h"
#include "core/string/translation_server.h"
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
#include "scene/gui/tree.h"
#include "scene/main/canvas_layer.h"
#include "scene/main/http_request.h"
#include "scene/main/node.h"
#include "scene/main/scene_tree.h"
#include "scene/main/window.h"
#include "scene/resources/animation.h"
#include "scene/resources/gradient.h"
#include "scene/resources/gradient_texture.h"
#include "scene/resources/image_texture.h"
#include "scene/resources/style_box_flat.h"
#include "scene/resources/theme.h"
#include "servers/audio/audio_server.h"
#include "servers/display/display_server.h"

namespace agent {

using namespace ui_names;
using namespace ui_tokens;
using namespace ui_detail;

void AgentDock::_send_chat() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || chat_ui.input == nullptr) {
		return;
	}
	_hide_artifact_preview();
	const String typed_prompt = chat_ui.input->get_text().strip_edges();
	// dsh routes every '/' command through the popupSelect catalog, so the
	// send path must not special-case one name. A bare leading token opens the
	// same card the composer already showed, and Enter picks the highlight.
	// '/plan off' is the one command that takes an argument: it is the exact
	// line the plan chip submits, so it must resolve without the menu.
	if (typed_prompt == "/plan off") {
		AgentHost *plan_host = AgentHost::get_singleton();
		const Dictionary plan_out = plan_host->llm_set_chat_plan_mode(plan_host->chat_active_id(), false);
		chat_ui.input->set_text(String());
		_close_chat_command_popup();
		_refresh_chat_plan_chip();
		if (chat_ui.status != nullptr) {
			chat_ui.status->set_text(bool(plan_out.get("ok", false))
							? TTR("Plan mode off. The next message executes.")
							: TTR("Could not exit plan mode: {v}").format(Dictionary({ { "v", _error_message_label(String(plan_out.get("message", ""))) } })));
		}
		return;
	}
	if (typed_prompt.begins_with("/") && !typed_prompt.contains(" ") && !typed_prompt.contains("\n")) {
		const String command_body = typed_prompt.substr(1);
		chat_ui.input->set_text(String());
		_open_chat_command_popup(command_body);
		if (chat_ui.status != nullptr) {
			chat_ui.status->set_text(TTR("Pick a command, or press Enter to run the highlighted one."));
		}
		return;
	}
	const String attachment_context = _composer_attachment_context();
	const Array attachment_files = _composer_attachment_files();
	const int rejected = _composer_attachment_rejected_count();
	if (typed_prompt.is_empty() && attachment_context.is_empty()) {
		if (rejected > 0) {
			chat_ui.status->set_text(TTR("Unsupported attachment format; nothing was sent. Supported: images, PDF, WAV/MP3, MP4/WEBM/MOV."));
		}
		return;
	}
	const String prompt = typed_prompt.is_empty()
			? attachment_context
			: (attachment_context.is_empty() ? typed_prompt : typed_prompt + "\n\n" + attachment_context);
	Dictionary described = host->llm_describe();
	if (!bool(described.get("configured", false))) {
		// The host may have been created before EditorSettings was ready. Retry
		// the saved endpoint/key on the first send instead of rejecting a user
		// who already configured the model in a previous editor session.
		host->llm_reload_settings();
		described = host->llm_describe();
	}
	if (!bool(described.get("configured", false))) {
		// 不要打断对话：只在输入框上方提示，让用户自己点“设置”。
		// 自动弹出整页配置窗会遮住聊天，也让人不知道哪些是必填。
		chat_ui.status->set_text(TTR("Configure a model first: open Settings and enter the endpoint, model name, and API key."));
		return;
	}
	// dsh blocks a conversation whose route cannot route; sending anyway would
	// only produce a guaranteed failure the user has to decode.
	const Dictionary route_state = host->llm_route_status(String(described.get("provider", "")));
	if (bool(route_state.get("ok", false)) && !bool(route_state.get("routable", true))) {
		chat_ui.status->set_text(TTR("This provider cannot send requests: {v}").format(Dictionary({ { "v", String(route_state.get("reason", "")) } })));
		return;
	}
	// dsh `steer`: a message typed while a turn is running is appended after the
	// current tool round and before the next model request. It is different from
	// next-turn queueing: the model can still change its plan for this turn.
	const Dictionary live_state = host->llm_state();
	const String live_phase = String(live_state.get("phase", ""));
	if (live_phase == "streaming" || live_phase == "waiting_approval") {
		const Dictionary steer_out = host->llm_steer(prompt, String(), attachment_files, host->chat_active_id());
		if (!bool(steer_out.get("ok", false))) {
			chat_ui.status->set_text(TTR("Steer failed: {v}: {v1}").format(Dictionary({ { "v", String(steer_out.get("code", "error")) }, { "v1", _error_message_label(String(steer_out.get("message", ""))) } })));
			return;
		}
		Dictionary item;
		item["prompt"] = prompt;
		item["input"] = typed_prompt;
		item["attachments"] = attachment_files;
		if (bool(steer_out.get("queued", false))) {
			chat_ui.steer_queue.push_back(item);
			chat_ui.input->set_text(String());
			chat_ui.composer_attachment_data.clear();
			_rebuild_composer_attachments();
			if (chat_ui.status != nullptr) {
				chat_ui.status->set_text(TTR("Next step | {v} steering. It joins after the current tool round.").format(Dictionary({ { "v", chat_ui.steer_queue.size() } })));
			}
			render_ui.last_cards_signature = String();
			_render_chat(host);
			return;
		}
		// The turn ended between the check and the steer call; it was sent as a
		// normal ask instead, so just clear the composer and re-render.
		chat_ui.input->set_text(String());
		chat_ui.composer_attachment_data.clear();
		_rebuild_composer_attachments();
		render_ui.last_cards_signature = String();
		_render_chat(host);
		return;
	}
	_start_chat_request(prompt, attachment_files, typed_prompt, rejected);
}

bool AgentDock::_start_chat_request(const String &p_prompt, const Array &p_attachments, const String &p_title_seed, int p_rejected) {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return false;
	}
	// Snapshot write counts before the run so the receipt below the final answer
	// only lists files touched by this request, not every file in the session.
	_capture_run_resource_baseline(host->llm_state());
	const Dictionary out = host->llm_ask(p_prompt, String(), p_attachments);
	if (!bool(out.get("ok", false))) {
		// A failed start used to land only in the hidden raw log; the panel then
		// looked frozen while the user waited for a reply that never came.
		if (chat_ui.status != nullptr) {
			chat_ui.status->set_text(TTR("Send failed: {v}: {v1}").format(Dictionary({ { "v", String(out.get("code", "error")) }, { "v1", _error_message_label(String(out.get("message", ""))) } })));
		}
		chat_ui.view->push_color(kFailRedWarm);
		chat_ui.view->add_text(TTR("\n[Startup Failed] {v}: {v1}\n").format(Dictionary({ { "v", String(out.get("code", "error")) }, { "v1", _error_message_label(String(out.get("message", ""))) } })));
		chat_ui.view->pop();
		return false;
	}
	// A substantial run should not stay labeled "New Chat" in the header and
	// history drawer. Name it from the first request, but never overwrite a
	// title the user already chose.
	const String active_chat = host->chat_active_id();
	const String current_title = host->chat_title(active_chat);
	if (!active_chat.is_empty() && (current_title.is_empty() || current_title == "New Chat" || current_title == "New Chat" || current_title == "新会话")) {
		String derived = p_title_seed.strip_edges().replace("\r", " ").replace("\n", " ");
		if (derived.length() > 24) {
			derived = derived.substr(0, 24) + String::utf8("…");
		}
		if (!derived.is_empty()) {
			host->llm_rename_chat(active_chat, derived);
		}
	}
	if (p_rejected > 0) {
		chat_ui.status->set_text(TTR("Sent; ignored {v} unsupported attachments.").format(Dictionary({ { "v", p_rejected } })));
	}
	chat_ui.input->set_text(String());
	chat_ui.composer_attachment_data.clear();
	_rebuild_composer_attachments();
	// A new request always belongs at the tail: re-enable following even if the
	// user was reading history before pressing send.
	chat_ui.follow_bottom = true;
	// The transcript is normally rebuilt by the refresh tick. A send must not
	// wait for it: if the signature guard still matches the previous turn the
	// panel sits on the old transcript while tokens are already burning.
	render_ui.last_cards_signature = String();
	_render_chat(host);
	return true;
}

void AgentDock::_flush_chat_queue() {
	chat_ui.queue_flush_pending = false;
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || (chat_ui.queue.is_empty() && chat_ui.steer_queue.is_empty())) {
		return;
	}
	const Dictionary state = host->llm_state();
	const String phase = String(state.get("phase", ""));
	if (phase == "streaming" || phase == "waiting_approval" || phase == "paused") {
		return;
	}
	if (chat_ui.queue.is_empty() && !chat_ui.steer_queue.is_empty()) {
		// A steering message that never reached a tool round (step budget, pause,
		// or a failed stream) must not be silently stranded in the agent queue.
		// Take it out and send it as the next normal turn.
		Dictionary item = chat_ui.steer_queue[0];
		const Dictionary removed = host->llm_steer_remove(host->chat_active_id(), 0);
		if (bool(removed.get("ok", false))) {
			item["prompt"] = String(removed.get("prompt", String(item.get("prompt", ""))));
		}
		chat_ui.steer_queue.remove_at(0);
		const bool started = _start_chat_request(String(item.get("prompt", "")), item.get("attachments", Array()),
				String(item.get("input", "")), 0);
		if (!started) {
			chat_ui.steer_queue.insert(0, item);
		}
		render_ui.last_cards_signature = String();
		_render_chat(host);
		return;
	}
	if (chat_ui.queue.is_empty()) {
		return;
	}
	const Dictionary item = chat_ui.queue[0];
	chat_ui.queue.remove_at(0);
	const bool started = _start_chat_request(String(item.get("prompt", "")), item.get("attachments", Array()),
			String(item.get("input", "")), 0);
	if (!started) {
		chat_ui.queue.insert(0, item);
	}
	render_ui.last_cards_signature = String();
	_render_chat(host);
}

void AgentDock::_cancel_queued(int p_index) {
	AgentHost *host = AgentHost::get_singleton();
	if (p_index < 0) {
		const int steer_index = -p_index - 1;
		if (host == nullptr || steer_index >= chat_ui.steer_queue.size()) {
			return;
		}
		host->llm_steer_remove(host->chat_active_id(), steer_index);
		chat_ui.steer_queue.remove_at(steer_index);
		render_ui.last_cards_signature = String();
		_render_chat(host);
		if (chat_ui.status != nullptr) {
			chat_ui.status->set_text(chat_ui.steer_queue.is_empty()
							? TTR("Next-step queue cleared.")
							: TTR("Next step | {v} steering.").format(Dictionary({ { "v", chat_ui.steer_queue.size() } })));
		}
		return;
	}
	if (p_index >= chat_ui.queue.size()) {
		return;
	}
	chat_ui.queue.remove_at(p_index);
	render_ui.last_cards_signature = String();
	if (host != nullptr) {
		_render_chat(host);
	}
	if (chat_ui.status != nullptr) {
		chat_ui.status->set_text(chat_ui.queue.is_empty()
						? TTR("Queue cleared.")
						: TTR("Queued | {v} waiting.").format(Dictionary({ { "v", chat_ui.queue.size() } })));
	}
}

void AgentDock::_edit_queued(int p_index) {
	AgentHost *host = AgentHost::get_singleton();
	if (p_index < 0) {
		const int steer_index = -p_index - 1;
		if (host == nullptr || steer_index >= chat_ui.steer_queue.size() || chat_ui.input == nullptr) {
			return;
		}
		const Dictionary removed = host->llm_steer_remove(host->chat_active_id(), steer_index);
		if (!bool(removed.get("ok", false))) {
			return;
		}
		chat_ui.steer_queue.remove_at(steer_index);
		chat_ui.input->set_text(String(removed.get("prompt", "")));
		chat_ui.input->grab_focus();
		if (chat_ui.status != nullptr) {
			chat_ui.status->set_text(TTR("Editing a next-step message. Send again to put it back."));
		}
		render_ui.last_cards_signature = String();
		_render_chat(host);
		return;
	}
	if (p_index >= chat_ui.queue.size() || chat_ui.input == nullptr) {
		return;
	}
	const Dictionary item = chat_ui.queue[p_index];
	chat_ui.queue.remove_at(p_index);
	const String input = String(item.get("input", ""));
	chat_ui.input->set_text(input.is_empty() ? String(item.get("prompt", "")) : input);
	chat_ui.input->grab_focus();
	if (chat_ui.status != nullptr) {
		chat_ui.status->set_text(TTR("Editing a queued message. Send again to put it back."));
	}
	render_ui.last_cards_signature = String();
	if (host != nullptr) {
		_render_chat(host);
	}
}

void AgentDock::_open_edit_message(int p_index) {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || p_index < 0) {
		return;
	}
	const Array history = host->llm_history();
	if (p_index >= history.size() || history[p_index].get_type() != Variant::DICTIONARY) {
		return;
	}
	const Dictionary message = history[p_index];
	if (String(message.get("role", "")) != "user") {
		return;
	}
	// Edit happens in place on the user bubble: remember the draft and let the
	// card renderer swap the bubble text for an inline editor.
	chat_ui.edit_message_index = p_index;
	chat_ui.edit_message_input = nullptr;
	chat_ui.edit_message_draft = message_content_text(message.get("content", Variant()));
	render_ui.last_cards_signature = String();
	_render_chat(host);
	if (chat_ui.edit_message_input != nullptr) {
		chat_ui.edit_message_input->grab_focus();
		chat_ui.edit_message_input->set_caret_line(chat_ui.edit_message_input->get_line_count() - 1);
		chat_ui.edit_message_input->set_caret_column(chat_ui.edit_message_input->get_line(chat_ui.edit_message_input->get_line_count() - 1).length());
	}
}

void AgentDock::_confirm_edit_message() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || chat_ui.edit_message_index < 0) {
		return;
	}
	const String edited = chat_ui.edit_message_input != nullptr ? chat_ui.edit_message_input->get_text() : chat_ui.edit_message_draft;
	const String prompt = edited.strip_edges();
	if (prompt.is_empty()) {
		if (chat_ui.status != nullptr) {
			chat_ui.status->set_text(TTR("The edited message cannot be empty."));
		}
		return;
	}
	const Dictionary out = host->llm_fork(String(), chat_ui.edit_message_index, prompt, _composer_attachment_files());
	if (!bool(out.get("ok", false))) {
		if (chat_ui.status != nullptr) {
			chat_ui.status->set_text(TTR("Resend from here failed: {v}: {v1}").format(Dictionary({ { "v", String(out.get("code", "error")) }, { "v1", _error_message_label(String(out.get("message", ""))) } })));
		}
		return;
	}
	chat_ui.edit_message_index = -1;
	chat_ui.edit_message_input = nullptr;
	chat_ui.edit_message_draft = String();
	render_ui.last_cards_signature = String();
	chat_ui.composer_attachment_data.clear();
	_rebuild_composer_attachments();
	_render_chat(host);
}

void AgentDock::_cancel_edit_message() {
	AgentHost *host = AgentHost::get_singleton();
	chat_ui.edit_message_index = -1;
	chat_ui.edit_message_input = nullptr;
	chat_ui.edit_message_draft = String();
	if (host != nullptr) {
		render_ui.last_cards_signature = String();
		_render_chat(host);
	}
}

void AgentDock::_on_edit_message_text_changed() {
	if (chat_ui.edit_message_input != nullptr) {
		chat_ui.edit_message_draft = chat_ui.edit_message_input->get_text();
	}
}

void AgentDock::_retry_failed_steps() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary out = host->llm_retry_failed_tools();
	if (!bool(out.get("ok", false))) {
		if (chat_ui.status != nullptr) {
			chat_ui.status->set_text(TTR("Retrying the failed step failed: {v}: {v1}").format(Dictionary({ { "v", String(out.get("code", "error")) }, { "v1", _error_message_label(String(out.get("message", ""))) } })));
		}
	}
}

void AgentDock::_retry_chat() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary out = host->llm_retry();
	if (!bool(out.get("ok", false))) {
		if (chat_ui.status != nullptr) {
			chat_ui.status->set_text(TTR("Retry failed: {v}: {v1}").format(Dictionary({ { "v", String(out.get("code", "error")) }, { "v1", _error_message_label(String(out.get("message", ""))) } })));
		}
		return;
	}
	if (chat_ui.status != nullptr) {
		chat_ui.status->set_text(TTR("Retried the previous request."));
	}
}

void AgentDock::_retry_tool(const String &p_call_id) {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary out = host->llm_retry_tool(p_call_id);
	if (!bool(out.get("ok", false))) {
		if (chat_ui.status != nullptr) {
			chat_ui.status->set_text(TTR("Retrying the tool failed: {v}: {v1}").format(Dictionary({ { "v", String(out.get("code", "error")) }, { "v1", _error_message_label(String(out.get("message", ""))) } })));
		}
		return;
	}
	if (chat_ui.status != nullptr) {
		chat_ui.status->set_text(TTR("Re-ran the failed tool."));
	}
}

void AgentDock::_open_retry_editor() {
	if (flow_ui.retry_dialog == nullptr || flow_ui.retry_args_edit == nullptr || flow_ui.retry_status == nullptr || flow_ui.card_retry_payload.is_empty()) {
		return;
	}
	flow_ui.retry_call_id = String(flow_ui.card_retry_payload.get("call_id", ""));
	flow_ui.retry_args_edit->set_text(JSON::stringify(flow_ui.card_retry_payload.get("args", Dictionary()), "  "));
	flow_ui.retry_status->set_text(String());
	if (flow_ui.card_dialog != nullptr) {
		// AcceptDialog children are exclusive; close the details window before
		// opening the editor or the second popup is refused by the engine.
		flow_ui.card_dialog->hide();
	}
	flow_ui.retry_dialog->popup_centered(Size2i(580, 400));
}

void AgentDock::_submit_retry_args() {
	if (flow_ui.retry_args_edit == nullptr || flow_ui.retry_status == nullptr || flow_ui.retry_call_id.is_empty()) {
		return;
	}
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const String raw = flow_ui.retry_args_edit->get_text().strip_edges();
	if (raw.is_empty()) {
		flow_ui.retry_status->set_text(TTR("Arguments cannot be empty; use at least {}."));
		return;
	}
	JSON json;
	if (json.parse(raw) != OK) {
		flow_ui.retry_status->set_text(TTR("Failed to parse arguments: {v}").format(Dictionary({ { "v", json.get_error_message() } })));
		return;
	}
	if (json.get_data().get_type() != Variant::DICTIONARY) {
		flow_ui.retry_status->set_text(TTR("Arguments must be a JSON object value."));
		return;
	}
	const Dictionary edited_args = json.get_data();
	const Dictionary out = host->llm_retry_tool(flow_ui.retry_call_id, edited_args, true);
	if (!bool(out.get("ok", false))) {
		flow_ui.retry_status->set_text(TTR("Retry failed: {v}: {v1}").format(Dictionary({ { "v", String(out.get("code", "error")) }, { "v1", _error_message_label(String(out.get("message", ""))) } })));
		return;
	}
	flow_ui.retry_dialog->hide();
	if (chat_ui.status != nullptr) {
		chat_ui.status->set_text(TTR("Re-ran the failed tool with the edited arguments."));
	}
}

void AgentDock::_cancel_chat() {
	AgentHost *host = AgentHost::get_singleton();
	if (host != nullptr) {
		host->llm_cancel();
		// The cancelled run is already idle, but the panel repaints on the next
		// host event. Without this the Stop button looks ignored and the sliding
		// answer keeps saying Streaming until something else happens.
		render_ui.last_cards_signature = String();
		_render_chat(host);
	}
}

void AgentDock::_reset_chat() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary out = host->llm_new_chat();
	if (!bool(out.get("ok", false))) {
		if (chat_ui.status != nullptr) {
			chat_ui.status->set_text(TTR("Failed to create chat: {v}").format(Dictionary({ { "v", _error_message_label(String(out.get("message", ""))) } })));
		}
		return;
	}
	render_ui.last_chat_list_signature = String();
	if (chat_ui.view != nullptr) {
		chat_ui.view->clear();
	}
	_close_chat_history();
	chat_ui.composer_attachment_data.clear();
	_rebuild_composer_attachments();
	_render_chat(host);
}

void AgentDock::_select_chat(int p_index) {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || chat_ui.select == nullptr || p_index < 0) {
		return;
	}
	_select_chat_by_id(String(chat_ui.select->get_item_metadata(p_index)));
}

void AgentDock::_select_chat_by_id(const String &p_chat_id) {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || p_chat_id.is_empty()) {
		return;
	}
	const Dictionary out = host->llm_select_chat(p_chat_id);
	if (!bool(out.get("ok", false))) {
		if (chat_ui.status != nullptr) {
			chat_ui.status->set_text(TTR("Failed to switch chat: {v}").format(Dictionary({ { "v", _error_message_label(String(out.get("message", ""))) } })));
		}
		return;
	}
	_close_chat_history();
	_hide_artifact_preview();
	render_ui.last_chat_list_signature = String();
	chat_ui.composer_attachment_data.clear();
	_rebuild_composer_attachments();
	_render_chat(host);
}

void AgentDock::_on_chat_search_changed(const String &p_text) {
	(void)p_text;
	render_ui.last_chat_list_signature = String();
	AgentHost *host = AgentHost::get_singleton();
	if (host != nullptr) {
		_render_chat_list(host);
	}
}

void AgentDock::_open_rename_chat() {
	AgentHost *host = AgentHost::get_singleton();
	if (chat_ui.rename_dialog == nullptr || chat_ui.rename_edit == nullptr) {
		return;
	}
	const String chat_id = _selected_chat_id(host, chat_ui.select);
	if (chat_id.is_empty()) {
		return;
	}
	const Dictionary chats_data = host->llm_chats();
	const Array chats = chats_data.get("chats", Array());
	chat_ui.rename_chat_id = chat_id;
	chat_ui.rename_edit->set_text(_chat_title_from_list(chats, chat_id));
	chat_ui.rename_dialog->popup_centered(Size2i(380, 140));
	chat_ui.rename_edit->grab_focus();
	chat_ui.rename_edit->select_all();
}

void AgentDock::_apply_rename_chat() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || chat_ui.rename_chat_id.is_empty() || chat_ui.rename_edit == nullptr) {
		return;
	}
	const Dictionary out = host->llm_rename_chat(chat_ui.rename_chat_id, chat_ui.rename_edit->get_text());
	if (!bool(out.get("ok", false))) {
		if (chat_ui.status != nullptr) {
			chat_ui.status->set_text(TTR("Rename failed: {v}").format(Dictionary({ { "v", _error_message_label(String(out.get("message", ""))) } })));
		}
		return;
	}
	if (chat_ui.rename_dialog != nullptr) {
		chat_ui.rename_dialog->hide();
	}
	chat_ui.rename_chat_id = String();
	render_ui.last_chat_list_signature = String();
	_render_chat_list(host);
	if (chat_ui.status != nullptr) {
		chat_ui.status->set_text(TTR("Chat renamed to {v}").format(Dictionary({ { "v", String(out.get("title", "")) } })));
	}
}

void AgentDock::_open_delete_chat() {
	AgentHost *host = AgentHost::get_singleton();
	if (chat_ui.delete_dialog == nullptr) {
		return;
	}
	const String chat_id = _selected_chat_id(host, chat_ui.select);
	if (chat_id.is_empty()) {
		return;
	}
	const Dictionary chats_data = host->llm_chats();
	const Array chats = chats_data.get("chats", Array());
	if (chats.size() <= 1) {
		if (chat_ui.status != nullptr) {
			chat_ui.status->set_text(TTR("Keep at least one chat; create a new chat before deleting this one."));
		}
		return;
	}
	chat_ui.delete_chat_id = chat_id;
	chat_ui.delete_dialog->set_text(TTR("Delete chat {v}? This cannot be undone.").format(Dictionary({ { "v", _chat_title_from_list(chats, chat_id) } })));
	chat_ui.delete_dialog->popup_centered(Size2i(440, 160));
}

void AgentDock::_apply_delete_chat() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || chat_ui.delete_chat_id.is_empty()) {
		return;
	}
	const Dictionary out = host->llm_delete_chat(chat_ui.delete_chat_id);
	if (!bool(out.get("ok", false))) {
		if (chat_ui.status != nullptr) {
			chat_ui.status->set_text(TTR("Delete failed: {v}").format(Dictionary({ { "v", _error_message_label(String(out.get("message", ""))) } })));
		}
		return;
	}
	if (chat_ui.delete_dialog != nullptr) {
		chat_ui.delete_dialog->hide();
	}
	chat_ui.delete_chat_id = String();
	render_ui.last_chat_list_signature = String();
	render_ui.last_cards_signature = String();
	if (chat_ui.view != nullptr) {
		chat_ui.view->clear();
	}
	_render_chat(host);
	if (chat_ui.status != nullptr) {
		chat_ui.status->set_text(TTR("Chat deleted."));
	}
}

void AgentDock::_open_clear_finished_chats() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || chat_ui.clear_finished_dialog == nullptr) {
		return;
	}
	const Dictionary chats_data = host->llm_chats();
	const Array chats = chats_data.get("chats", Array());
	const String active = String(chats_data.get("active_id", ""));
	int finished = 0;
	for (int i = 0; i < chats.size(); i++) {
		if (chats[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary chat = chats[i];
		if (String(chat.get("id", "")) == active || bool(chat.get("busy", false))) {
			continue;
		}
		finished++;
	}
	if (finished == 0) {
		if (chat_ui.status != nullptr) {
			chat_ui.status->set_text(TTR("No finished chats to clear."));
		}
		return;
	}
	chat_ui.clear_finished_dialog->set_text(TTR("Delete {v} chats that are not running or current? This cannot be undone.").format(Dictionary({ { "v", finished } })));
	chat_ui.clear_finished_dialog->popup_centered(Size2i(460, 170));
}

void AgentDock::_apply_clear_finished_chats() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary chats_data = host->llm_chats();
	const Array chats = chats_data.get("chats", Array());
	const String active = String(chats_data.get("active_id", ""));
	int deleted = 0;
	for (int i = 0; i < chats.size(); i++) {
		if (chats[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary chat = chats[i];
		const String id = String(chat.get("id", ""));
		if (id.is_empty() || id == active || bool(chat.get("busy", false))) {
			continue;
		}
		const Dictionary out = host->llm_delete_chat(id);
		if (bool(out.get("ok", false))) {
			deleted++;
		}
	}
	if (chat_ui.clear_finished_dialog != nullptr) {
		chat_ui.clear_finished_dialog->hide();
	}
	render_ui.last_chat_list_signature = String();
	render_ui.last_cards_signature = String();
	if (chat_ui.status != nullptr) {
		chat_ui.status->set_text(TTR("Cleared {v} finished chats.").format(Dictionary({ { "v", deleted } })));
	}
	_render_chat(host);
}

void AgentDock::_approve_chat() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary out = host->llm_approve(true);
	if (!bool(out.get("ok", false))) {
		chat_ui.status->set_text(TTR("Approval failed: {v}").format(Dictionary({ { "v", _error_message_label(String(out.get("message", ""))) } })));
	}
}

void AgentDock::_reject_chat() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary out = host->llm_approve(false, TTR("User rejected this tool call in the agent workbench"));
	if (!bool(out.get("ok", false))) {
		chat_ui.status->set_text(TTR("Rejection failed: {v}").format(Dictionary({ { "v", _error_message_label(String(out.get("message", ""))) } })));
	}
}

void AgentDock::_approve_chat_always() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary out = host->llm_approve(true, String(), true, "allow");
	if (!bool(out.get("ok", false))) {
		chat_ui.status->set_text(TTR("Approval failed: {v}").format(Dictionary({ { "v", _error_message_label(String(out.get("message", ""))) } })));
	}
}

void AgentDock::_reject_chat_always() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary out = host->llm_approve(false, TTR("User permanently rejected this tool in the agent workbench"), true, "deny");
	if (!bool(out.get("ok", false))) {
		chat_ui.status->set_text(TTR("Rejection failed: {v}").format(Dictionary({ { "v", _error_message_label(String(out.get("message", ""))) } })));
	}
}

void AgentDock::_approve_all_chats() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary out = host->llm_approve_all(true);
	if (!bool(out.get("ok", false))) {
		chat_ui.status->set_text(TTR("Bulk approval failed: {v}").format(Dictionary({ { "v", _error_message_label(String(out.get("message", ""))) } })));
	} else {
		chat_ui.status->set_text(TTR("Approved pending tools in {v} chats.").format(Dictionary({ { "v", int(out.get("approved", 0)) } })));
	}
}

void AgentDock::_reject_all_chats() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary out = host->llm_approve_all(false, TTR("User rejected all pending tools in the agent workbench"));
	if (!bool(out.get("ok", false))) {
		chat_ui.status->set_text(TTR("Bulk rejection failed: {v}").format(Dictionary({ { "v", _error_message_label(String(out.get("message", ""))) } })));
	} else {
		chat_ui.status->set_text(TTR("Rejected pending tools in {v} chats.").format(Dictionary({ { "v", int(out.get("rejected", 0)) } })));
	}
}

void AgentDock::_remove_preference() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || profile_ui.preference_list == nullptr) {
		return;
	}
	Vector<int> selected = profile_ui.preference_list->get_selected_items();
	if (selected.is_empty()) {
		chat_ui.status->set_text(TTR("Select a tool preference first."));
		return;
	}
	const int index = int(selected[0]);
	if (index < 0 || index >= profile_ui.preference_list->get_item_count()) {
		return;
	}
	const String tool = String(profile_ui.preference_list->get_item_metadata(index));
	if (tool.is_empty()) {
		return;
	}
	const Dictionary out = host->llm_forget_preference(tool);
	if (!bool(out.get("ok", false))) {
		chat_ui.status->set_text(TTR("Failed to remove preference: {v}").format(Dictionary({ { "v", _error_message_label(String(out.get("message", ""))) } })));
	} else {
		chat_ui.status->set_text(TTR("Removed the approval preference for {v}.").format(Dictionary({ { "v", tool } })));
	}
	render_ui.last_preferences_signature = String();
	_render_preferences(host->chat_tool_preferences(String()));
}

void AgentDock::_clear_preferences() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary out = host->llm_clear_preferences();
	if (!bool(out.get("ok", false))) {
		chat_ui.status->set_text(TTR("Failed to clear preferences: {v}").format(Dictionary({ { "v", _error_message_label(String(out.get("message", ""))) } })));
	} else {
		chat_ui.status->set_text(TTR("Cleared {v} tool preferences.").format(Dictionary({ { "v", int(out.get("removed", 0)) } })));
	}
	render_ui.last_preferences_signature = String();
	_render_preferences(host->chat_tool_preferences(String()));
}

void AgentDock::_render_preferences(const Dictionary &p_preferences) {
	if (approval_ui.preferences == nullptr || profile_ui.preference_panel == nullptr || profile_ui.preference_list == nullptr) {
		return;
	}
	const String signature = JSON::stringify(p_preferences);
	if (signature == render_ui.last_preferences_signature) {
		return;
	}
	render_ui.last_preferences_signature = signature;
	profile_ui.preference_list->clear();
	Array keys = p_preferences.keys();
	keys.sort();
	for (int i = 0; i < keys.size(); i++) {
		const String tool = String(keys[i]);
		const String mode = String(p_preferences.get(tool, ""));
		const int index = profile_ui.preference_list->add_item(vformat(String::utf8("%s · %s"), tool, mode));
		profile_ui.preference_list->set_item_metadata(index, tool);
	}
	const bool has_preferences = keys.size() > 0;
	approval_ui.preferences->set_visible(true);
	profile_ui.preference_panel->set_visible(true);
	approval_ui.preferences->set_text(has_preferences
					? TTR("{v} approval preferences in this chat").format(Dictionary({ { "v", keys.size() } }))
					: TTR("No approval preferences in this chat yet."));
	profile_ui.preference_remove->set_disabled(!has_preferences);
	profile_ui.preference_clear->set_disabled(!has_preferences);
}

void AgentDock::_open_preference_popup() {
	if (profile_ui.preference_popup == nullptr) {
		return;
	}
	AgentHost *host = AgentHost::get_singleton();
	if (host != nullptr) {
		render_ui.last_preferences_signature = String();
		_render_preferences(host->chat_tool_preferences(String()));
	}
	profile_ui.preference_popup->popup_centered(Size2(400, 260));
}

void AgentDock::_set_approval_tray_buttons_enabled(bool p_enabled) {
	if (approval_ui.tray_allow != nullptr) {
		approval_ui.tray_allow->set_disabled(!p_enabled);
	}
	if (approval_ui.tray_reject != nullptr) {
		approval_ui.tray_reject->set_disabled(!p_enabled);
	}
	if (approval_ui.tray_open != nullptr) {
		approval_ui.tray_open->set_disabled(!p_enabled);
	}
}

String AgentDock::_selected_approval_chat() const {
	if (approval_ui.tray_list == nullptr) {
		return String();
	}
	const Vector<int> selected = approval_ui.tray_list->get_selected_items();
	if (selected.is_empty()) {
		return String();
	}
	const int index = int(selected[0]);
	if (index < 0 || index >= approval_ui.tray_list->get_item_count()) {
		return String();
	}
	return String(approval_ui.tray_list->get_item_metadata(index));
}

String AgentDock::_approval_summary(const Dictionary &p_approval) const {
	const String tool = String(p_approval.get("tool", "?"));
	const Dictionary args = p_approval.get("args", Dictionary());
	String path = String(args.get("path", ""));
	if (path.is_empty() && args.get("files", Variant()).get_type() == Variant::ARRAY) {
		const Array files = args.get("files", Array());
		if (!files.is_empty()) {
			path = String(Dictionary(files[0]).get("path", ""));
		}
	}
	if (path.is_empty() && args.get("operations", Variant()).get_type() == Variant::ARRAY) {
		const Array operations = args.get("operations", Array());
		for (int i = 0; i < operations.size(); i++) {
			if (operations[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const String candidate = String(Dictionary(operations[i]).get("path", ""));
			if (!candidate.is_empty()) {
				path = candidate;
				break;
			}
		}
	}
	if (path.is_empty()) {
		const String patch_arg = String(args.get("patch", ""));
		if (!patch_arg.is_empty()) {
			const PackedStringArray patch_lines = patch_arg.split("\n");
			for (int i = 0; i < patch_lines.size(); i++) {
				const String line = patch_lines[i];
				if (line.begins_with("+++ b/")) {
					path = line.substr(6).strip_edges();
					break;
				}
			}
		}
	}

	int files = 1;
	if (args.get("files", Variant()).get_type() == Variant::ARRAY) {
		const Array files_array = args.get("files", Array());
		files = MAX(1, files_array.size());
	} else if (args.get("operations", Variant()).get_type() == Variant::ARRAY) {
		Vector<String> unique_paths;
		const Array operations = args.get("operations", Array());
		for (int i = 0; i < operations.size(); i++) {
			if (operations[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const String candidate = String(Dictionary(operations[i]).get("path", ""));
			if (!candidate.is_empty() && !unique_paths.has(candidate)) {
				unique_paths.push_back(candidate);
			}
		}
		files = MAX(1, unique_paths.size());
	} else {
		const String patch_arg = String(args.get("patch", ""));
		if (!patch_arg.is_empty()) {
			int patch_files = 0;
			const PackedStringArray patch_lines = patch_arg.split("\n");
			for (int i = 0; i < patch_lines.size(); i++) {
				if (patch_lines[i].begins_with("+++ b/")) {
					patch_files++;
				}
			}
			files = MAX(1, patch_files);
		}
	}

	int added = 0;
	int removed = 0;
	const String patch = String(args.get("patch", ""));
	if (!patch.is_empty()) {
		const PackedStringArray lines = patch.split("\n");
		for (int i = 0; i < lines.size(); i++) {
			const String line = lines[i];
			if (line.begins_with("+++") || line.begins_with("---")) {
				continue;
			}
			if (line.begins_with("+")) {
				added++;
			} else if (line.begins_with("-")) {
				removed++;
			}
		}
	} else if (args.get("content", Variant()).get_type() == Variant::STRING) {
		const String content = args.get("content", "");
		added = content.is_empty() ? 0 : content.split("\n").size();
	}

	String summary;
	if (tool.contains("apply_patch") || tool.contains("write") || tool.contains("edit") || tool.contains("batch")) {
		summary = TTR("Write");
	} else if (tool.contains("delete") || tool.contains("remove")) {
		summary = TTR("Delete");
	} else if (tool.contains("run") || tool.contains("exec") || tool.contains("build")) {
		summary = TTR("Execute");
	} else {
		summary = tool;
	}
	summary += TTR(" {v} files").format(Dictionary({ { "v", files } }));
	if (files == 1 && !path.is_empty()) {
		summary += String::utf8(" · ") + path.get_file();
	}
	if (added > 0 || removed > 0) {
		summary += vformat(String::utf8(" · +%d −%d"), added, removed);
	}
	return summary;
}

void AgentDock::_toggle_review_manual_patch() {
	if (review_ui.manual_patch == nullptr) {
		return;
	}
	const bool show = !review_ui.manual_patch->is_visible();
	review_ui.manual_patch->set_visible(show);
	if (review_ui.manual_toggle != nullptr) {
		review_ui.manual_toggle->set_text(show ? TTR("Manual Patch (up)") : TTR("Manual Patch (down)"));
	}
}

void AgentDock::_update_review_file_bar() {
	if (review_ui.file_bar == nullptr) {
		return;
	}
	while (review_ui.file_bar->get_child_count() > 0) {
		Node *child = review_ui.file_bar->get_child(0);
		review_ui.file_bar->remove_child(child);
		child->queue_free();
	}
	if (review_ui.files == nullptr || review_ui.files->get_item_count() == 0) {
		Label *empty = memnew(Label);
		empty->set_text(TTR("No changed files"));
		empty->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
		review_ui.file_bar->add_child(empty);
		return;
	}
	const int selected = review_ui.files->get_current();
	for (int i = 0; i < review_ui.files->get_item_count(); i++) {
		Button *chip = memnew(Button);
		chip->set_name(vformat("ReviewFileChip%d", i));
		chip->set_text(review_ui.files->get_item_text(i));
		chip->set_toggle_mode(true);
		chip->set_pressed_no_signal(i == selected);
		chip->set_flat(true);
		chip->set_focus_mode(Control::FOCUS_ALL);
		chip->set_tooltip_text(review_ui.files->get_item_tooltip(i));
		chip->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
		chip->connect("pressed", callable_mp(this, &AgentDock::_select_review_file).bind(i));
		review_ui.file_bar->add_child(chip);
	}
}

} // namespace agent

#endif // TOOLS_ENABLED
