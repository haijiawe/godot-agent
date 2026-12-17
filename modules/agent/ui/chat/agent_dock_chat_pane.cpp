#include "ui/dock/agent_dock.h"
#include "ui/shared/ui_names.h"
#include "ui/shared/ui_detail.h"
#include "ui/shared/ui_tokens.h"
#include "ui/widgets/agent_composer_input.h"
#include "ui/widgets/agent_dock_resize_handle.h"
#include "ui/widgets/agent_atmosphere_control.h"

#ifdef TOOLS_ENABLED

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
#include "scene/resources/theme.h"
#include "servers/audio/audio_server.h"
#include "servers/display/display_server.h"


namespace agent {

using namespace ui_names;
using namespace ui_tokens;
using namespace ui_detail;


void AgentDock::_refresh_chat_team_strip(AgentHost *p_host) {
	if (chat_team_strip == nullptr || chat_team_strip_label == nullptr || p_host == nullptr) {
		return;
	}
	const Array members = p_host->llm_subagents(p_host->chat_active_id());
	const Dictionary roster = p_host->llm_team_roster(p_host->chat_active_id());
	const Array queue = roster.get("queue", Array());
	if (members.is_empty() && queue.is_empty()) {
		chat_team_strip->set_visible(false);
		return;
	}
	int running = 0;
	int done = 0;
	int failed = 0;
	for (int i = 0; i < members.size(); i++) {
		if (members[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const String status = String(Dictionary(members[i]).get("status", ""));
		if (status == "running") {
			running++;
		} else if (status == "done") {
			done++;
		} else if (status == "failed" || status == "timeout") {
			failed++;
		}
	}
	String text = vformat(TTR("Team Activity | %d members | running %d | done %d"), members.size(), running, done);
	if (failed > 0) {
		text += vformat(TTR(" | failed %d"), failed);
	}
	if (!queue.is_empty()) {
		text += vformat(TTR(" | queued %d"), queue.size());
	}
	chat_team_strip_label->set_text(text);
	chat_team_strip->set_tooltip_text(TTR("A team activity card appears at the end of the chat; the workbench Team tab has the full roster, approvals, and history."));
	chat_team_strip->set_visible(true);
}

void AgentDock::_sync_steer_queue(AgentHost *p_host, const Dictionary *p_state) {
	const Dictionary state = p_state != nullptr ? *p_state : p_host->llm_state();
	const Array pending = state.get("steer_pending_items", Array());
	Array rebuilt;
	for (int i = 0; i < pending.size(); i++) {
		if (pending[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary item = pending[i];
		const String prompt = String(item.get("prompt", ""));
		Dictionary row;
		row["prompt"] = prompt;
		Dictionary previous;
		if (i < chat_steer_queue.size() && chat_steer_queue[i].get_type() == Variant::DICTIONARY) {
			previous = chat_steer_queue[i];
		}
		row["input"] = String(previous.get("prompt", "")) == prompt && !previous.is_empty()
				? String(previous.get("input", prompt))
				: prompt;
		row["attachments"] = item.get("attachments", Array());
		rebuilt.push_back(row);
	}
	chat_steer_queue = rebuilt;
}

void AgentDock::_render_chat(AgentHost *p_host, const Dictionary *p_state, const Array *p_cards) {
	_sync_steer_queue(p_host, p_state);
	_render_chat_model(p_host);
	_render_chat_list(p_host);
	_render_roles(p_host);
	_refresh_chat_team_strip(p_host);
	const Dictionary state = p_state != nullptr ? *p_state : p_host->llm_state();
	if (model_setup_banner != nullptr) {
		const bool model_ready = bool(state.get("configured", false));
		model_setup_banner->set_visible(!model_ready);
		if (!model_ready && model_setup_detail != nullptr) {
			const bool has_endpoint = !String(state.get("endpoint", "")).is_empty();
			const bool has_key = bool(state.get("api_key_set", false));
			if (has_endpoint && !has_key) {
				model_setup_detail->set_text(TTR("The endpoint is saved, but no API key is set. Add the key once to start a conversation."));
			} else {
				model_setup_detail->set_text(TTR("No API key is configured yet. Add an endpoint, model, and key once; the Agent will remember them for this editor."));
			}
		}
	}
	if (chat_status_meta != nullptr) {
		const Dictionary context = state.get("context", Dictionary());
		const int budget_tokens = int(context.get("budget_tokens", 0));
		const int used_tokens = int(context.get("used_tokens", 0));
		const int context_percent = budget_tokens > 0 ? CLAMP((used_tokens * 100) / budget_tokens, 0, 100) : 0;
		int pending_files = 0;
		const Array resources = state.get("resources", Array());
		for (int i = 0; i < resources.size(); i++) {
			if (resources[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary resource = resources[i];
			if (String(resource.get("action", "")) == "write" && !bool(resource.get("reverted", false))) {
				pending_files++;
			}
		}
		const Dictionary snapshot = p_host->get_snapshot();
		const String edited_scene = String(snapshot.get("edited_scene", ""));
		const String scene_name = edited_scene.is_empty() ? TTR("No Scene") : edited_scene.get_file();
		chat_status_meta->set_text(vformat(TTR("Context %d%% | %d files | %s"),
				context_percent, pending_files, scene_name));
		// A near-full window is the quiet quota notice an editor needs: amber,
		// not a modal, and it clears itself once the run ends.
		chat_status_meta->add_theme_color_override("font_color",
				context_percent >= 85 ? kAgentAmber : kAgentMuted);
		chat_status_meta->set_tooltip_text(vformat(
				TTR("Context %d/%d tokens | %d files pending review | %s"),
				used_tokens, budget_tokens, pending_files, edited_scene));
	}
	const String phase = String(state.get("phase", "idle"));
	const String previous_phase = last_render_phase;
	if (phase == "streaming" &&
			(last_render_phase.is_empty() || last_render_phase == "idle" ||
					last_render_phase == "done" || last_render_phase == "completed" ||
					last_render_phase == "failed" || last_render_phase == "error")) {
		_capture_run_resource_baseline(state);
	}
	last_render_phase = phase;
	if (chat_phase != nullptr) {
		String phase_text = TTR("Idle");
		Color phase_color = kAgentMuted;
		if (phase == "streaming") {
			phase_text = TTR("Streaming");
			phase_color = kAgentAccent;
		} else if (phase == "done" || phase == "completed") {
			phase_text = TTR("Completed");
			phase_color = kOkGreen;
		} else if (phase == "failed" || phase == "error") {
			phase_text = TTR("Failed");
			phase_color = kFailRed;
		} else if (phase == "waiting_approval") {
			phase_text = TTR("Waiting for Approval");
			phase_color = kWarnGoldSoft;
		}
		chat_phase->set_text(phase_text);
		chat_phase->add_theme_color_override("font_color", phase_color);
	}

	// Make the dock's own tab carry the run state, so Agent activity is
	// visible from the editor's dock strip without opening the panel. Approval
	// is the one blocking state that also brings the workspace to the front.
	String dock_phase_text = TTR("Idle");
	Color dock_title_color = kAgentText;
	if (phase == "streaming") {
		dock_phase_text = TTR("Streaming");
		dock_title_color = kAgentAccent;
	} else if (phase == "done" || phase == "completed") {
		dock_phase_text = TTR("Completed");
		dock_title_color = kOkGreen;
	} else if (phase == "failed" || phase == "error") {
		dock_phase_text = TTR("Failed");
		dock_title_color = kFailRed;
	} else if (phase == "waiting_approval") {
		dock_phase_text = TTR("Waiting for Approval");
		dock_title_color = kWarnGoldSoft;
	}
	set_title_color(dock_title_color);
	set_tooltip_text(vformat(TTR("Agent — %s. Editor views follow approved scene, script and file actions."),
			dock_phase_text));
	if (phase == "waiting_approval" && previous_phase != "waiting_approval") {
		make_visible();
	}
	const String streaming_text = String(state.get("assistant_text", ""));
	Array cards = p_cards != nullptr ? Array(*p_cards) : p_host->llm_cards();
	// ChatPresentation builds cards from committed messages, so an in-flight
	// assistant delta is not in the history yet. Grow the last assistant bubble
	// in place when the committed text is already a prefix of the delta; only a
	// genuinely new answer earns its own streaming bubble. Otherwise a step
	// boundary that reports streaming while the message is on disk paints the
	// same answer twice.
	if (phase == "streaming" && !streaming_text.is_empty()) {
		int last_user_card = -1;
		for (int i = cards.size() - 1; i >= 0; i--) {
			if (cards[i].get_type() == Variant::DICTIONARY && String(Dictionary(cards[i]).get("role", "")) == "user") {
				last_user_card = i;
				break;
			}
		}
		bool merged = false;
		for (int i = cards.size() - 1; i > last_user_card; i--) {
			if (cards[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			Dictionary card = cards[i];
			if (String(card.get("kind", "")) != "message" || String(card.get("role", "")) != "assistant") {
				continue;
			}
			const String committed = String(card.get("content", "")).strip_edges();
			const String live = streaming_text.strip_edges();
			if (live.begins_with(committed) || committed.begins_with(live)) {
				if (live.length() > committed.length()) {
					card["content"] = streaming_text;
				}
				card["status"] = "streaming";
				cards[i] = card;
				merged = true;
			}
			break;
		}
		if (!merged) {
			Dictionary streaming_card;
			streaming_card["kind"] = "message";
			streaming_card["role"] = "assistant";
			streaming_card["title"] = "Agent | Streaming";
			streaming_card["content"] = streaming_text;
			streaming_card["status"] = "streaming";
			streaming_card["tool"] = String();
			streaming_card["args"] = Dictionary();
			streaming_card["call_id"] = String();
			streaming_card["collapsed"] = false;
			cards.push_back(streaming_card);
		}
	}
	// Messages typed while a run is in flight are not in the host history yet;
	// they sit here as queued rows until the current turn settles.
	for (int qi = 0; qi < chat_queue.size(); qi++) {
		if (chat_queue[qi].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary item = chat_queue[qi];
		String summary = String(item.get("input", ""));
		if (summary.is_empty()) {
			summary = String(item.get("prompt", ""));
		}
		Dictionary queued;
		queued["kind"] = "queued";
		queued["status"] = "queued";
		queued["queue_label"] = TTR("Queued");
		queued["summary"] = _shorten(summary.replace("\n", " ").strip_edges(), 90);
		queued["queue_index"] = qi;
		queued["has_attachments"] = !Array(item.get("attachments", Array())).is_empty();
		cards.push_back(queued);
	}
	// Next-step steering is not a next-turn queue: it is already inside the
	// running agent and will join after the current tool round. Show it
	// separately with a negative index so the same Edit/Cancel controls can be
	// routed to the agent's steering queue.
	for (int qi = 0; qi < chat_steer_queue.size(); qi++) {
		if (chat_steer_queue[qi].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary item = chat_steer_queue[qi];
		String summary = String(item.get("input", ""));
		if (summary.is_empty()) {
			summary = String(item.get("prompt", ""));
		}
		Dictionary queued;
		queued["kind"] = "queued";
		queued["status"] = "next_step";
		queued["queue_label"] = TTR("Next step");
		queued["summary"] = _shorten(summary.replace("\n", " ").strip_edges(), 90);
		queued["queue_index"] = -qi - 1;
		queued["has_attachments"] = !Array(item.get("attachments", Array())).is_empty();
		cards.push_back(queued);
	}
	// Subagents are part of the conversation, not a separate dashboard. Show
	// the currently running roles plus the most recent results as one compact
	// inline card; idle roster entries stay in the Workbench catalog.
	const Array children = p_host->llm_subagents(p_host->chat_active_id());
	const Dictionary team_roster = p_host->llm_team_roster(p_host->chat_active_id());
	const Array team_queue = team_roster.get("queue", Array());
	const Array team_history = team_roster.get("history", Array());
	Array team_activity;
	int team_running = 0;
	int team_done = 0;
	int team_failed = 0;
	auto append_team_row = [&](const Dictionary &p_child) {
		Dictionary row;
		const Array child_roles = p_child.get("roles", Array());
		row["role"] = !child_roles.is_empty()
				? String(child_roles[0])
				: String(p_child.get("role", ""));
		row["role_label"] = String(p_child.get("role_label", _role_label(String(row["role"]))));
		row["child_id"] = String(p_child.get("child_id", ""));
		row["key"] = !String(p_child.get("child_id", "")).is_empty()
				? String("team:") + String(p_child.get("child_id", ""))
				: String("team:row:") + String(row["role"]);
		row["status"] = String(p_child.get("status", ""));
		row["steps"] = int(p_child.get("steps", 0));
		row["max_steps"] = int(p_child.get("max_steps", 0));
		row["tool_call_count"] = int(p_child.get("tool_call_count", 0));
		row["recent_tools"] = p_child.get("recent_tools", Array());
		row["elapsed_ms"] = int(p_child.get("elapsed_ms", 0));
		row["task"] = String(p_child.get("task", ""));
		row["text"] = String(p_child.get("text", ""));
		row["error"] = String(p_child.get("error", ""));
		row["write_enabled"] = bool(p_child.get("write_enabled", false));
		row["pending_write"] = p_child.get("pending_write", Dictionary());
		team_activity.push_back(row);
	};
	for (int pass = 0; pass < 2; pass++) {
		for (int i = 0; i < children.size(); i++) {
			if (children[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary child = children[i];
			const String status = String(child.get("status", ""));
			const bool active = status == "running" || status == "queued" ||
					!Dictionary(child.get("pending_write", Dictionary())).is_empty();
			const bool recent = status == "done" || status == "failed" || status == "timeout" ||
					status == "cancelled" || status == "interrupted";
			if (pass == 0 && active) {
				append_team_row(child);
			} else if (pass == 1 && recent) {
				append_team_row(child);
			}
		}
	}
	for (int i = 0; team_activity.is_empty() && i < team_history.size() && team_activity.size() < 8; i++) {
		if (team_history[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary task = team_history[i];
		Dictionary row;
		row["role"] = String(task.get("role", ""));
		row["role_label"] = String(task.get("role_label", _role_label(String(row["role"]))));
		row["key"] = String("team:history:") + itos(i);
		row["status"] = String(task.get("status", ""));
		row["steps"] = int(task.get("steps", 0));
		row["max_steps"] = int(task.get("max_steps", 0));
		row["tool_call_count"] = int(task.get("tool_call_count", 0));
		row["recent_tools"] = task.get("recent_tools", Array());
		row["elapsed_ms"] = int(task.get("elapsed_ms", 0));
		row["task"] = String(task.get("task", ""));
		row["text"] = String(task.get("text", ""));
		row["error"] = String(task.get("error", ""));
		row["write_enabled"] = bool(task.get("write", false));
		row["pending_write"] = Dictionary();
		team_activity.push_back(row);
	}
	for (int i = 0; i < team_activity.size(); i++) {
		const String status = String(Dictionary(team_activity[i]).get("status", ""));
		if (status == "running") {
			team_running++;
		} else if (status == "done") {
			team_done++;
		} else if (status == "failed" || status == "timeout") {
			team_failed++;
		}
	}
	if (!team_activity.is_empty()) {
		Dictionary team_card;
		team_card["kind"] = "team";
		team_card["title"] = TTR("Team Activity");
		team_card["status"] = team_failed > 0 ? "failed" : (team_running > 0 ? "running" : "done");
		team_card["summary"] = vformat(TTR("Running %d | done %d%s%s"),
				team_running, team_done,
				team_failed > 0 ? vformat(TTR(" | failed %d"), team_failed) : String(),
				team_queue.is_empty() ? String() : vformat(TTR(" | queued %d"), team_queue.size()));
		team_card["members"] = team_activity;
		team_card["collapsed"] = false;
		cards.push_back(team_card);
	}
	// Resolved approvals are history, not live conversation. Keeping them in the
	// transcript pushes the actual result and the artifact receipt below the
	// fold; the Approvals workbench still holds the full decision log.
	Array visible_cards;
	for (int i = 0; i < cards.size(); i++) {
		if (cards[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary card = cards[i];
		if (String(card.get("kind", "")) == "approval" &&
				String(card.get("status", "")) != "pending" &&
				String(card.get("status", "")) != "waiting") {
			continue;
		}
		visible_cards.push_back(card);
	}
	cards = visible_cards;
	const Dictionary artifact_receipt = _artifact_receipt(state, cards);
	if (!artifact_receipt.is_empty()) {
		cards.push_back(artifact_receipt);
	}
	// dsh keeps a compaction visible as a transcript row instead of a silent
	// drop; the host already knows how many earlier messages left the window.
	const Dictionary context_state = p_host->llm_context();
	const int dropped_messages = int(context_state.get("dropped_messages", 0));
	if (dropped_messages > 0) {
		Dictionary context_card;
		context_card["kind"] = "context";
		context_card["status"] = "info";
		context_card["summary"] = vformat(String::utf8("Context compacted · %d earlier messages dropped"), dropped_messages);
		cards.push_back(context_card);
	}
	_render_cards(cards);
	_render_turn_rail(cards);
	if ((!chat_queue.is_empty() || !chat_steer_queue.is_empty()) && !chat_queue_flush_pending) {
		const String queue_phase = String(state.get("phase", ""));
		if (queue_phase == "idle" || queue_phase == "done" || queue_phase == "completed" ||
				queue_phase == "failed" || queue_phase == "cancelled") {
			chat_queue_flush_pending = true;
			callable_mp(this, &AgentDock::_flush_chat_queue).call_deferred();
		}
	}
	chat_view->clear();
	const Array history = p_host->llm_history();
	for (int i = 0; i < history.size(); i++) {
		if (history[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary message = history[i];
		const String role = String(message.get("role", ""));
		if (role == "system") {
			continue;
		}
		const String content = String(message.get("content", ""));
		if (!content.is_empty()) {
			const String message_role = role == "assistant" ? TTR("Agent") : role == "user" ? TTR("User") : role == "tool" ? TTR("Tool") : role;
			chat_view->push_color(_role_color(role));
			chat_view->add_text(vformat("[%s]\n", message_role));
			chat_view->pop();
			chat_view->add_text(_shorten(content, 6000) + "\n\n");
		}
		if (role == "assistant" && message.get("tool_calls", Variant()).get_type() == Variant::ARRAY) {
			const Array calls = message["tool_calls"];
			for (int c = 0; c < calls.size(); c++) {
				if (calls[c].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary call = calls[c];
				const Dictionary function = call.get("function", Dictionary());
				chat_view->push_color(Color(0.7f, 0.7f, 0.95f));
				chat_view->add_text(vformat(String::utf8("  → %s %s\n"),
						String(function.get("name", "?")),
						_shorten(String(function.get("arguments", "")), 500)));
				chat_view->pop();
			}
		}
	}
	if (phase == "streaming" && !streaming_text.is_empty()) {
		chat_view->push_color(Color(0.65f, 0.9f, 0.65f));
		chat_view->add_text(TTR("[Agent | Streaming]\n"));
		chat_view->pop();
		chat_view->add_text(streaming_text + "\n");
	}
	const Variant approval_value = state.get("pending_approval", Variant());
	Dictionary approval;
	if (approval_value.get_type() == Variant::DICTIONARY) {
		approval = approval_value;
	}
	const bool has_approval = !approval.is_empty();
	if (approval_row != nullptr) {
		approval_row->set_visible(false);
	}
	if (approval_card != nullptr) {
		// G220: the legacy pinned card is kept as a node contract only. The
		// transcript card below carries the same decision.
		approval_card->set_visible(false);
	}
	if (flow_approval_card != nullptr) {
		flow_approval_card->set_visible(has_approval && !chat_raw_visible);
		if (has_approval && !chat_raw_visible && chat_body_scroll != nullptr) {
			// The execution stage sits above the transcript, so a new approval can
			// be below the fold. Scroll it into view instead of making the user hunt
			// for the buttons.
			chat_body_scroll->call_deferred("ensure_control_visible", flow_approval_card);
		}
	}
	if (chat_cards_margin != nullptr) {
		chat_cards_margin->set_visible(!chat_raw_visible &&
				(has_approval || (chat_cards != nullptr && chat_cards->get_child_count() > 0)));
	}
	if (chat_empty != nullptr && has_approval) {
		chat_empty->set_visible(false);
	}
	if (has_approval && flow_approval_title != nullptr) {
		const int timeout_ms = int(approval.get("timeout_ms", approval.get("expires_in_ms", 0)));
		const String expiry = timeout_ms > 0
				? vformat(TTR(" auto-deny after %d seconds."), MAX(1, (timeout_ms + 999) / 1000))
				: String();
		flow_approval_title->set_text(TTR("Waiting for Your Approval"));
		const String approval_tool = String(approval.get("tool", ""));
		const bool staged_approval = approval_tool == "workspace.apply_patch";
		const bool mixed_batch_approval = approval_tool == "workspace.batch";
		const bool resource_staged_approval = approval_tool == "resource.save";
		const bool project_staged_approval = approval_tool == "project.setting";
		const bool scene_staged_approval = approval_tool == "scene.save";
		String approval_meta_suffix = TTR(" | runs after approval");
		String approval_detail = TTR("Runs after approval; this tool writes directly to project files.");
		if (staged_approval) {
			approval_meta_suffix = TTR(" | staged after approval");
			approval_detail = TTR("After approval it is staged; project files are written when applied.");
		} else if (mixed_batch_approval) {
			approval_meta_suffix = TTR(" | text changes staged");
			approval_detail = TTR("Text writes, copies, moves, and deletes are staged; binary writes and directory creation run directly.");
		} else if (resource_staged_approval) {
			approval_meta_suffix = TTR(" | text resources staged");
			approval_detail = TTR("Text resources are staged; binary resources and compressed saves write directly to project files.");
		} else if (scene_staged_approval) {
			approval_meta_suffix = TTR(" | current scene text staged");
			approval_detail = TTR("The current .tscn is staged; Save As, .scn, preview thumbnails, or externally edited resources write directly.");
		} else if (project_staged_approval) {
			approval_meta_suffix = TTR(" | project configuration");
			approval_detail = TTR("For new projects, the three text files are staged; settings changes and erases write directly to project files.");
		}
		if (flow_approval_meta != nullptr) {
			flow_approval_meta->set_text(_approval_summary(approval) + approval_meta_suffix);
		}
		if (flow_approval_detail != nullptr) {
			flow_approval_detail->set_text(approval_detail + expiry);
		}
		if (approval_label != nullptr) {
			approval_label->set_text(vformat(TTR("Pending approval: %s"), String(approval.get("tool", "?"))));
		}
	}
	if (approval_preferences != nullptr) {
		const Dictionary preferences = state.get("tool_preferences", Dictionary());
		_render_preferences(preferences);
	}
	const Array pending_approvals = p_host->llm_pending_approvals();
	if (approval_batch_row != nullptr) {
		const bool show_batch = pending_approvals.size() > 1;
		approval_batch_row->set_visible(show_batch);
		if (show_batch && approval_batch_label != nullptr) {
			Vector<String> names;
			for (int i = 0; i < pending_approvals.size() && i < 4; i++) {
				const Dictionary item = pending_approvals[i];
				names.push_back(String(item.get("title", item.get("chat_id", "?"))));
			}
			approval_batch_label->set_text(vformat(TTR("%d chats pending approval: %s"),
					pending_approvals.size(), String(", ").join(names)));
		}
	}
	if (!String(state.get("last_error", "")).is_empty()) {
		chat_view->push_color(kFailRedWarm);
		chat_view->add_text("[Error] " + _error_message_label(String(state.get("last_error", ""))) + "\n");
		chat_view->pop();
	}

	const uint64_t status_now_ms = OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_msec() : 0;
	const bool busy = phase == "streaming" || phase == "waiting_approval";
	const String status_phase = _status_label(phase);
	const int status_step = int(state.get("step_count", 0));
	const int status_tools = int(state.get("tool_call_count", 0));
	const int status_prompt_tokens = int(state.get("prompt_tokens", 0));
	const int status_completion_tokens = int(state.get("completion_tokens", 0));
	String status;
	if (phase == "idle" && status_step == 0 && status_tools == 0 && status_prompt_tokens == 0 && status_completion_tokens == 0) {
		status = status_phase;
	} else {
		status = vformat(TTR("%s | step %d | %d tools | tokens %d/%d"),
				status_phase, status_step, status_tools, status_prompt_tokens, status_completion_tokens);
	}
	if (int(state.get("retry_count", 0)) > 0) {
		status += String::utf8("  ·  retries ") + itos(int(state.get("retry_count", 0)));
	}
	const Dictionary retry_state = state.get("retry", Dictionary());
	if (bool(retry_state.get("active", false))) {
		const int wait_s = MAX(0, int(retry_state.get("delay_ms", 0)) / 1000);
		status += String::utf8("  ·  retrying ") +
				vformat("%d/%d in %ds", int(retry_state.get("attempt", 1)), int(retry_state.get("max", 1)), wait_s);
	}
	const String stop_suffix = _status_suffix(String(state.get("status", "")));
	if (!chat_queue.is_empty()) {
		status += String::utf8(" · ") + vformat(TTR("%d queued"), chat_queue.size());
	}
	if (!chat_steer_queue.is_empty()) {
		status += String::utf8(" · ") + vformat(TTR("%d next step"), chat_steer_queue.size());
	}
	if (!stop_suffix.is_empty()) {
		status += String::utf8(" · ") + stop_suffix;
	}
	// dsh puts a live clock next to the running indicator. The dock keeps the
	// base line so the frame loop can repaint only the elapsed part.
	if (busy) {
		if (chat_run_started_ms == 0) {
			chat_run_started_ms = status_now_ms;
		}
		chat_status_base = status;
		chat_status_live = true;
		status += String::utf8(" · ") + _run_elapsed_label(status_now_ms - chat_run_started_ms);
	} else {
		chat_run_started_ms = 0;
		chat_status_live = false;
	}
	if (status_now_ms >= status_hold_ms) {
		chat_status->set_text(status);
	}
	_refresh_chat_view_button();
	// Stream Chat and Vercel both swap Send for Stop in the same slot, so the
	// controls never sit side by side and the eye never has to move. A draft
	// typed during a run brings Send back: pressing it queues the ask instead of
	// being a dead button next to Stop.
	const bool has_draft = chat_input != nullptr && !chat_input->get_text().strip_edges().is_empty();
	chat_send->set_visible(!busy || has_draft);
	chat_send->set_disabled(false);
	chat_send->set_tooltip_text(busy ? TTR("Queue this message for when the run ends") : TTR("Send message"));
	chat_cancel->set_disabled(!busy);
	chat_cancel->set_visible(busy);
	chat_select->set_disabled(false);
	chat_reset->set_disabled(false);
	if (chat_delete != nullptr) {
		chat_delete->set_disabled(busy || chat_count <= 1);
	}
}

void AgentDock::_render_tasks(const Dictionary &p_task) {
	if (task_status == nullptr || task_view == nullptr) {
		return;
	}
	task_view->clear();
	task_step_lines.clear();
	if (p_task.is_empty()) {
		task_status->set_text(TTR("No task plan yet."));
		task_view->add_text(TTR("After the agent calls task.plan, plan steps, failure reasons, and acceptance items appear here.\n"));
		return;
	}

	const String task_id = p_task.get("task_id", "?");
	const String plan_title = p_task.get("title", "");
	const String state = p_task.get("state", "planning");
	const Array steps = p_task.get("steps", Array());
	const Array acceptance = p_task.get("acceptance", Array());
	int done_steps = 0;
	int failed_steps = 0;
	for (int i = 0; i < steps.size(); i++) {
		if (steps[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const String step_state = Dictionary(steps[i]).get("state", "pending");
		if (step_state == "done") {
			done_steps++;
		} else if (step_state == "failed") {
			failed_steps++;
		}
	}
	task_status->set_text(vformat(TTR("Task %s | %s | %d/%d steps | verification %d/%d"),
			task_id, _status_label(state), done_steps, steps.size(),
			int(p_task.get("acceptance_passed", 0)), int(p_task.get("acceptance_count", 0))));

	task_view->push_color(_task_state_color(state));
	task_view->add_text(plan_title + "\n");
	task_view->pop();
	task_view->add_text(vformat(TTR("Status %s"), _status_label(state)) +
			(failed_steps > 0 ? vformat(TTR(" | failed steps %d"), failed_steps) : String()) + "\n\n");

	task_view->add_text(TTR("Steps\n"));
	for (int i = 0; i < steps.size(); i++) {
		if (steps[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary step = steps[i];
		const String step_state = step.get("state", "pending");
		const String step_id = String(step.get("id", ""));
		if (!step_id.is_empty()) {
			task_step_lines[step_id] = task_view->get_line_count();
		}
		String icon = String::utf8("·");
		if (step_state == "done") {
			icon = String::utf8("✓");
		} else if (step_state == "running") {
			icon = String::utf8("→");
		} else if (step_state == "failed") {
			icon = String::utf8("!");
		}
		task_view->push_color(_task_state_color(step_state));
		task_view->add_text(vformat(String::utf8("  %s %s  %s\n"), icon,
				String(step.get("id", "?")), String(step.get("intent", ""))));
		task_view->pop();

		const String tool = step.get("tool", String());
		const Dictionary match = step.get("match", Dictionary());
		String detail = vformat(TTR("     %s | %s | attempt %d"),
				tool.is_empty() ? TTR("(no tool)") : tool,
				_status_label(step_state), int(step.get("attempts", 0)));
		if (!match.is_empty()) {
			detail += TTR(" | match ") + _shorten(JSON::stringify(match), 120);
		}
		task_view->add_text(detail + "\n");
		const String error_code = step.get("error_code", String());
		if (!error_code.is_empty()) {
			task_view->add_text(vformat(TTR("     Error %s | first %s\n"),
					error_code, String(step.get("first_error_code", error_code))));
		}
	}

	if (!acceptance.is_empty()) {
		task_view->add_text(TTR("\nVerification\n"));
		for (int i = 0; i < acceptance.size(); i++) {
			if (acceptance[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary item = acceptance[i];
			const bool passed = bool(item.get("passed", false));
			task_view->push_color(passed ? kOkGreen : kNeutralLight);
			task_view->add_text(vformat(String::utf8("  %s %s\n"),
					passed ? String::utf8("✓") : String::utf8("·"),
					String(item.get("description", ""))));
			task_view->pop();
		}
	}

	const Dictionary last = p_task.get("last_tool", Dictionary());
	if (!last.is_empty()) {
		task_view->add_text(vformat(TTR("\nRecent tools %s | %s | %s\n"),
				String(last.get("tool", "?")),
				bool(last.get("ok", false)) ? TTR("Success") : TTR("Failed"),
				String(last.get("code", ""))));
	}
}

} // namespace agent

#endif // TOOLS_ENABLED
