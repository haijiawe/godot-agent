/**************************************************************************/
/*  execution_presentation.cpp                                            */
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

#include "visual/execution_presentation.h"

#include "core/string/ustring.h"
#include "core/variant/variant.h"

#include <initializer_list>

namespace agent {

namespace {

constexpr int kMaxPresentationNodePaths = 16;

Dictionary _dict(const Variant &p_value) {
	return p_value.get_type() == Variant::DICTIONARY ? Dictionary(p_value) : Dictionary();
}

Array _array(const Variant &p_value) {
	return p_value.get_type() == Variant::ARRAY ? Array(p_value) : Array();
}

String _string(const Dictionary &p_values, const char *p_key, const String &p_fallback = String()) {
	const Variant value = p_values.get(p_key, Variant());
	return value.get_type() == Variant::STRING ? String(value) : p_fallback;
}

String _short(const String &p_text, int p_limit) {
	const String text = p_text.strip_edges();
	if (text.length() <= p_limit) {
		return text;
	}
	return text.substr(0, p_limit) + String::utf8("…");
}

String _first_arg(const Dictionary &p_args, const std::initializer_list<const char *> &p_keys) {
	for (const char *key : p_keys) {
		const String value = _string(p_args, key);
		if (!value.is_empty()) {
			return value;
		}
	}
	return String();
}

bool _is_read_tool(const String &p_tool) {
	return p_tool == "editor.view" || p_tool == "runtime.capture" ||
			p_tool == "workspace.read" || p_tool == "workspace.list" ||
			p_tool == "scene.query" || p_tool == "scene.tree.get" ||
			p_tool == "scene.node.get" || p_tool == "resource.get" ||
			p_tool == "resource.query" || p_tool == "script.read" ||
			p_tool == "script.query" || p_tool == "logs.tail" ||
			p_tool == "runtime.stats";
}

String _status_label(const String &p_phase, bool p_has_cards) {
	if (p_phase == "waiting_approval") {
		return TTR("Waiting for Approval");
	}
	if (p_phase == "streaming") {
		return TTR("Executing");
	}
	if (p_phase == "paused") {
		return TTR("Paused");
	}
	if (p_phase == "failed" || p_phase == "error") {
		return TTR("Failed");
	}
	if (p_phase == "done" || p_phase == "completed") {
		return TTR("Completed");
	}
	if (p_has_cards) {
		return TTR("Recent Activity");
	}
	return TTR("Standby");
}

String _status_kind(const String &p_phase, bool p_has_cards) {
	if (p_phase == "waiting_approval") {
		return "waiting";
	}
	if (p_phase == "streaming") {
		return "running";
	}
	if (p_phase == "paused") {
		return "paused";
	}
	if (p_phase == "failed" || p_phase == "error") {
		return "failed";
	}
	if (p_phase == "done" || p_phase == "completed") {
		return "done";
	}
	return p_has_cards ? "done" : "idle";
}

Array _effects_for_args(const Dictionary &p_args) {
	Array effects;
	int added = 0;
	int modified = 0;
	int removed = 0;
	const Array operations = _array(p_args.get("operations", Variant()));
	for (int i = 0; i < operations.size(); i++) {
		if (operations[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary op = operations[i];
		String action = _string(op, "op");
		if (action.is_empty()) {
			action = _string(op, "action");
		}
		if (action == "create" || action == "add" || action == "instantiate" || action == "new") {
			added++;
		} else if (action == "remove" || action == "delete" || action == "erase") {
			removed++;
		} else {
			modified++;
		}
	}
	const Variant properties_value = p_args.get("properties", Variant());
	if (properties_value.get_type() == Variant::DICTIONARY) {
		const Dictionary properties = properties_value;
		modified += properties.size();
	} else if (properties_value.get_type() == Variant::ARRAY) {
		modified += Array(properties_value).size();
	} else if (!_string(p_args, "property").is_empty()) {
		modified++;
	}
	const Array files = _array(p_args.get("files", Variant()));
	modified += files.size();
	if (added > 0) {
		Dictionary effect;
		effect["kind"] = "added";
		effect["label"] = TTR("+{added} added").format(Dictionary({ { "added", added } }));
		effects.push_back(effect);
	}
	if (modified > 0) {
		Dictionary effect;
		effect["kind"] = "modified";
		effect["label"] = TTR("~{modified} modified").format(Dictionary({ { "modified", modified } }));
		effects.push_back(effect);
	}
	if (removed > 0) {
		Dictionary effect;
		effect["kind"] = "removed";
		effect["label"] = TTR("-{removed} removed").format(Dictionary({ { "removed", removed } }));
		effects.push_back(effect);
	}
	return effects;
}

Array _nodes_for_args(const Dictionary &p_args) {
	Array nodes;
	const String direct = _first_arg(p_args, { "node_path", "node", "target", "parent", "path" });
	if (!direct.is_empty()) {
		nodes.push_back(_short(direct, 80));
	}
	const Variant properties_value = p_args.get("properties", Variant());
	if (properties_value.get_type() == Variant::DICTIONARY) {
		const Array keys = Dictionary(properties_value).keys();
		for (int i = 0; i < keys.size() && nodes.size() < 4; i++) {
			nodes.push_back(TTR("Property ") + String(keys[i]));
		}
	}
	const Array operations = _array(p_args.get("operations", Variant()));
	for (int i = 0; i < operations.size() && nodes.size() < 4; i++) {
		if (operations[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary op = operations[i];
		String label = _first_arg(op, { "path", "node", "name", "parent" });
		const String action = _string(op, "op", _string(op, "action"));
		if (!action.is_empty()) {
			label = action + String::utf8(" ") + label;
		}
		if (!label.strip_edges().is_empty()) {
			nodes.push_back(_short(label, 80));
		}
	}
	return nodes;
}

// Full node paths for the 3D overlay. The display labels above are shortened and
// can contain "属性 …" entries that are not resolvable, so keep a separate list
// instead of trying to parse them back.
} // namespace

Array ExecutionPresentation::node_paths_for_args(const Dictionary &p_args) {
	Array paths;
	auto add_path = [&](const String &p_value) {
		const String path = p_value.strip_edges();
		if (path.is_empty() || paths.size() >= kMaxPresentationNodePaths || paths.has(path)) {
			return;
		}
		paths.push_back(path);
	};
	auto add_target = [&](const Dictionary &p_target_args) {
		const String parent = _string(p_target_args, "parent").strip_edges();
		const String name = _string(p_target_args, "name").strip_edges();
		if (!parent.is_empty() && !name.is_empty()) {
			String parent_base = parent;
			if (parent_base.ends_with("/")) {
				parent_base = parent_base.substr(0, parent_base.length() - 1);
			}
			add_path(parent_base + "/" + name);
			return;
		}
		add_path(_first_arg(p_target_args, { "node_path", "node", "target", "parent", "path" }));
	};
	add_target(p_args);
	const Array operations = _array(p_args.get("operations", Variant()));
	for (int i = 0; i < operations.size() && paths.size() < 8; i++) {
		if (operations[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		add_target(operations[i]);
	}
	return paths;
}

namespace {

String _target_for_args(const Dictionary &p_args) {
	return _first_arg(p_args, { "scene_path", "path", "node_path", "node", "resource_path", "script_path", "target" });
}

Array _timeline_from_cards(const Array &p_cards, const Dictionary &p_pending) {
	Array timeline;
	int seq = 0;
	for (int i = 0; i < p_cards.size(); i++) {
		if (p_cards[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary card = p_cards[i];
		if (String(card.get("kind", "")) != "tool") {
			continue;
		}
		seq++;
		Dictionary row;
		row["seq"] = seq;
		row["tool"] = String(card.get("tool", "?"));
		row["status"] = String(card.get("status", "info"));
		row["ms"] = int(card.get("ms", 0));
		row["call_id"] = String(card.get("call_id", ""));
		// The target answers "where did the agent go", which the tool name alone
		// cannot: editor.open alone looks identical whether it opened a scene or a
		// script. It is kept per row so the history stays readable, not just the
		// latest call.
		row["target"] = _target_for_args(_dict(card.get("args", Variant())));
		const Variant actions = card.get("editor_actions", Variant());
		row["actions"] = actions.get_type() == Variant::ARRAY ? Array(actions) : Array();
		row["label"] = vformat("#%d %s", seq, String(row["tool"]));
		timeline.push_back(row);
	}
	if (!p_pending.is_empty()) {
		seq++;
		Dictionary row;
		row["seq"] = seq;
		row["tool"] = String(p_pending.get("tool", "?"));
		row["status"] = "pending";
		row["ms"] = 0;
		row["call_id"] = String(p_pending.get("call_id", ""));
		row["target"] = _target_for_args(_dict(p_pending.get("args", Variant())));
		row["actions"] = Array();
		row["label"] = vformat("#%d %s", seq, String(row["tool"]));
		timeline.push_back(row);
	}
	while (timeline.size() > 12) {
		timeline.remove_at(0);
	}
	return timeline;
}

Array _history_from_execution(const Dictionary &p_execution) {
	Array out;
	const Array history = p_execution.get("history", Array());
	for (int i = 0; i < history.size(); i++) {
		if (history[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary entry = history[i];
		const Dictionary before = _dict(entry.get("before", Variant()));
		const Dictionary after = _dict(entry.get("after", Variant()));
		const String before_path = String(before.get("path", ""));
		const String after_path = String(after.get("path", ""));
		const bool before_ok = String(before.get("status", "")) == "ok" && !before_path.is_empty();
		const bool after_ok = String(after.get("status", "")) == "ok" && !after_path.is_empty();
		String status = String(entry.get("status", "pending"));
		if (after_ok) {
			status = "ok";
		} else if (status != "failed" && status != "missing") {
			status = "pending";
		}
		Dictionary row;
		row["call_id"] = String(entry.get("call_id", ""));
		row["tool"] = String(entry.get("tool", "?"));
		row["status"] = status;
		row["before_path"] = before_ok ? before_path : String();
		row["after_path"] = after_ok ? after_path : String();
		row["undo_seq"] = int64_t(entry.get("undo_seq", 0));
		row["at"] = int64_t(entry.get("at", 0));
		row["label"] = vformat(String::utf8("#%d %s"), i + 1, String(row["tool"]));
		out.push_back(row);
	}
	while (out.size() > 12) {
		out.remove_at(0);
	}
	return out;
}

Dictionary _team_summary(const Array &p_subagents, const Array &p_queue) {
	int running = 0;
	int done = 0;
	int failed = 0;
	for (int i = 0; i < p_subagents.size(); i++) {
		if (p_subagents[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const String status = String(Dictionary(p_subagents[i]).get("status", ""));
		if (status == "running") {
			running++;
		} else if (status == "done") {
			done++;
		} else if (status == "failed" || status == "timeout") {
			failed++;
		}
	}
	Dictionary team;
	team["members"] = p_subagents.size();
	team["running"] = running;
	team["done"] = done;
	team["failed"] = failed;
	team["queued"] = p_queue.size();
	return team;
}

String _stage_kind_for(const String &p_role, const String &p_tool) {
	const String tool = p_tool.to_lower();
	if (tool.begins_with("scene.") || tool.begins_with("tilemap.") || tool.begins_with("gridmap.") ||
			tool.begins_with("material.") || tool.begins_with("world.")) {
		return "scene";
	}
	if (tool.begins_with("animation.")) {
		return "motion";
	}
	if (tool.begins_with("audio.")) {
		return "audio";
	}
	if (tool.begins_with("ui.") || tool.begins_with("theme.")) {
		return "interface";
	}
	if (tool.begins_with("runtime.") || tool.begins_with("playtest.")) {
		return "runtime";
	}
	if (tool.begins_with("agent.")) {
		return "team";
	}
	if (tool.begins_with("localization.") || tool.begins_with("narrative.")) {
		return "text";
	}
	if (tool.begins_with("script.") || tool.begins_with("workspace.") || tool.begins_with("engine.") ||
			tool.begins_with("git.") || tool.begins_with("project.")) {
		return "code";
	}

	const String role = p_role.to_lower();
	if (role == "animation") {
		return "motion";
	}
	if (role == "audio") {
		return "audio";
	}
	if (role == "ui") {
		return "interface";
	}
	if (role == "engine-dev" || role == "program-lead" || role == "server" ||
			role == "performance" || role == "release") {
		return "code";
	}
	if (role == "qa" || role == "combat" || role == "designer" || role == "numeric") {
		return "runtime";
	}
	if (role == "orchestrator") {
		return "team";
	}
	if (role == "narrative" || role == "localization") {
		return "text";
	}
	if (role == "godot" || role == "level" || role == "environment" || role == "art" ||
			role == "tech-art" || role == "model-3d" || role == "concept") {
		return "scene";
	}
	return "events";
}

String _stage_label_for(const String &p_kind) {
	if (p_kind == "scene") {
		return TTR("Scene Stage");
	}
	if (p_kind == "motion") {
		return TTR("Animation Stage");
	}
	if (p_kind == "audio") {
		return TTR("Audio Stage");
	}
	if (p_kind == "interface") {
		return TTR("UI Stage");
	}
	if (p_kind == "code") {
		return TTR("Code Stage");
	}
	if (p_kind == "runtime") {
		return TTR("Runtime Stage");
	}
	if (p_kind == "team") {
		return TTR("Team Stage");
	}
	if (p_kind == "text") {
		return TTR("Text Stage");
	}
	return TTR("Event Stage");
}

String _last_recent_tool(const Dictionary &p_row) {
	const Array recent = _array(p_row.get("recent_tools", Variant()));
	if (recent.is_empty()) {
		return String();
	}
	const Variant last = recent[recent.size() - 1];
	if (last.get_type() == Variant::DICTIONARY) {
		return _string(Dictionary(last), "tool", _string(Dictionary(last), "name", String()));
	}
	return last.get_type() == Variant::STRING ? String(last) : String();
}

Dictionary _lane_for(const Dictionary &p_row, const String &p_status, const String &p_task) {
	Dictionary lane;
	lane["id"] = _string(p_row, "child_id", _string(p_row, "id", _string(p_row, "task_id", String())));
	const Array roles = _array(p_row.get("roles", Variant()));
	String role = _string(p_row, "role", String());
	if (role.is_empty() && !roles.is_empty()) {
		role = String(roles[0]);
	}
	lane["role"] = role;
	lane["status"] = p_status;
	lane["steps"] = int(p_row.get("steps", 0));
	lane["max_steps"] = int(p_row.get("max_steps", 0));
	lane["tool"] = _last_recent_tool(p_row);
	lane["task"] = _short(p_task.is_empty() ? _string(p_row, "task", String()) : p_task, 60);
	lane["depth"] = int(p_row.get("depth", 0));
	const Dictionary pending = _dict(p_row.get("pending_write", Variant()));
	lane["waiting_approval"] = !pending.is_empty();
	return lane;
}

Array _lanes_for(const Array &p_subagents, const Array &p_queue) {
	Array lanes;
	for (int i = 0; i < p_subagents.size() && lanes.size() < 8; i++) {
		if (p_subagents[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary row = p_subagents[i];
		lanes.push_back(_lane_for(row, _string(row, "status", "running"), String()));
	}
	for (int i = 0; i < p_queue.size() && lanes.size() < 8; i++) {
		if (p_queue[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary row = p_queue[i];
		Dictionary lane = _lane_for(row, "queued", _string(row, "task", String()));
		lane["id"] = _string(row, "task_id", lane.get("id", String()));
		lanes.push_back(lane);
	}
	return lanes;
}

} // namespace

Dictionary ExecutionPresentation::build(const Dictionary &p_state, const Dictionary &p_task,
		const Array &p_cards, const Array &p_subagents, const Array &p_queue,
		const Dictionary &p_execution) {
	const String phase = String(p_state.get("phase", "idle"));
	const Dictionary pending = _dict(p_state.get("pending_approval", Variant()));
	const bool has_cards = !p_cards.is_empty();
	const bool visible = phase != "idle" || !pending.is_empty() ||
			int(p_state.get("step_count", 0)) > 0;

	Dictionary out;
	out["visible"] = visible;
	out["phase"] = phase;
	out["status"] = _status_kind(phase, has_cards);
	out["status_label"] = _status_label(phase, has_cards);
	out["chat_id"] = String(p_execution.get("chat_id", ""));

	// The pending write is the most useful current action: it is the thing the
	// user has to decide on, even if the last completed card was a screenshot.
	Dictionary current;
	if (!pending.is_empty()) {
		current["tool"] = String(pending.get("tool", ""));
		current["args"] = _dict(pending.get("args", Variant()));
		current["status"] = "pending";
	} else {
		for (int i = p_cards.size() - 1; i >= 0; i--) {
			if (p_cards[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary card = p_cards[i];
			if (String(card.get("kind", "")) == "tool") {
				current = card;
				break;
			}
		}
	}
	if (!pending.is_empty()) {
		out["status"] = "waiting";
		out["status_label"] = TTR("Waiting for Approval");
	} else if (String(current.get("status", "")) == "failed" &&
			phase != "done" && phase != "completed") {
		// A failed tool from an earlier step must not keep the whole finished
		// run looking broken. Completed runs keep their completion status; the
		// failed call remains visible in the timeline and evidence.
		out["status"] = "failed";
		out["status_label"] = TTR("Tool Failed");
	}

	Dictionary last_write;
	for (int i = p_cards.size() - 1; i >= 0; i--) {
		if (p_cards[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary card = p_cards[i];
		if (String(card.get("kind", "")) != "tool") {
			continue;
		}
		if (!_is_read_tool(String(card.get("tool", "")))) {
			last_write = card;
			break;
		}
	}

	const Dictionary before_frame = _dict(p_execution.get("before", Variant()));
	const Dictionary after_frame = _dict(p_execution.get("after", Variant()));
	const String before_path = String(before_frame.get("path", ""));
	const String after_path = String(after_frame.get("path", ""));
	const bool before_ok = String(before_frame.get("status", "")) == "ok" && !before_path.is_empty();
	const bool after_ok = String(after_frame.get("status", "")) == "ok" && !after_path.is_empty();
	const String execution_call = String(p_execution.get("call_id", ""));
	int execution_index = -1;
	int image_index = -1;
	for (int i = 0; i < p_cards.size(); i++) {
		if (p_cards[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary card = p_cards[i];
		if (!execution_call.is_empty() && String(card.get("call_id", "")) == execution_call) {
			execution_index = i;
		}
		if (!String(card.get("image_path", "")).is_empty()) {
			image_index = i;
		}
	}
	const bool card_is_newer = image_index >= 0 && image_index > execution_index;

	String preview_path;
	Dictionary preview_card;
	String preview_label = TTR("Latest Evidence");
	if (!pending.is_empty() && after_ok) {
		// Approval happens before dispatch, so the last completed "after" frame
		// is the world the user is being asked to change. Freeze on it instead
		// of showing the older "before" frame of that previous write.
		preview_path = after_path;
		preview_label = TTR("Current frame | approval frozen");
	} else if (!pending.is_empty() && before_ok) {
		preview_path = before_path;
		preview_label = TTR("Before | approval frozen");
	} else if (card_is_newer) {
		const Dictionary card = p_cards[image_index];
		preview_path = String(card.get("image_path", ""));
		preview_card = card;
		preview_label = TTR("Latest Evidence");
	} else if (after_ok) {
		preview_path = after_path;
		preview_label = TTR("After");
	} else if (before_ok) {
		preview_path = before_path;
		preview_label = TTR("Before");
	} else {
		for (int i = p_cards.size() - 1; i >= 0; i--) {
			if (p_cards[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary card = p_cards[i];
			const String image_path = String(card.get("image_path", ""));
			if (!image_path.is_empty()) {
				preview_path = image_path;
				preview_card = card;
				break;
			}
		}
	}
	if (preview_card.is_empty() && !preview_path.is_empty()) {
		for (int i = p_cards.size() - 1; i >= 0; i--) {
			if (p_cards[i].get_type() == Variant::DICTIONARY &&
					String(Dictionary(p_cards[i]).get("image_path", "")) == preview_path) {
				preview_card = p_cards[i];
				break;
			}
		}
	}

	const Dictionary args = _dict(current.get("args", Variant()));
	const Dictionary write_args = last_write.is_empty() ? args : _dict(last_write.get("args", Variant()));
	const Dictionary effect_args = last_write.is_empty() ? args : write_args;

	out["tool"] = String(current.get("tool", ""));
	out["tool_status"] = String(current.get("status", ""));
	out["elapsed_ms"] = int(current.get("ms", 0));
	out["target"] = _target_for_args(args);
	if (String(out["target"]).is_empty()) {
		out["target"] = _target_for_args(write_args);
	}
	out["effects"] = _effects_for_args(effect_args);
	out["nodes"] = _nodes_for_args(effect_args);
	out["node_paths"] = node_paths_for_args(effect_args);
	// What the editor actually did on screen for the latest call: opened a script,
	// selected a node, revealed a file. The dock shows these next to the tool row
	// so "it only wrote a file" and "the editor moved" stop looking the same.
	Array editor_actions;
	const Variant exec_actions = p_execution.get("editor_actions", Variant());
	if (exec_actions.get_type() == Variant::ARRAY) {
		editor_actions = Array(exec_actions);
	}
	if (editor_actions.is_empty()) {
		for (int i = p_cards.size() - 1; i >= 0; i--) {
			if (p_cards[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Variant value = Dictionary(p_cards[i]).get("editor_actions", Variant());
			if (value.get_type() == Variant::ARRAY && Array(value).size() > 0) {
				editor_actions = Array(value);
				break;
			}
		}
	}
	out["editor_actions"] = editor_actions;
	out["step"] = int(p_state.get("step_count", 0));
	out["max_steps"] = int(p_state.get("max_steps", 0));
	out["read_tool_calls"] = int(p_state.get("read_tool_calls", 0));
	out["write_tool_calls"] = int(p_state.get("write_tool_calls", 0));
	out["write_ok_calls"] = int(p_state.get("write_ok_calls", 0));
	out["read_only_streak"] = int(p_state.get("read_only_streak", 0));
	out["last_tool_name"] = String(p_state.get("last_tool_name", String()));
	out["stop_summary"] = String(p_state.get("stop_summary", String()));
	out["role"] = String(p_state.get("team_role", String()));
	out["model"] = String(p_state.get("request_model", String()));
	out["timeline"] = _timeline_from_cards(p_cards, pending);
	out["history"] = _history_from_execution(p_execution);
	out["team"] = _team_summary(p_subagents, p_queue);
	out["preview_path"] = preview_path;
	out["preview_label"] = preview_label;
	out["before_path"] = before_ok ? before_path : String();
	out["after_path"] = after_ok ? after_path : String();
	out["compare_available"] = before_ok && after_ok && pending.is_empty();
	out["frozen"] = !pending.is_empty();
	out["undo_seq"] = int64_t(p_execution.get("undo_seq", 0));
	out["preview_tool"] = preview_card.is_empty() ? String() : String(preview_card.get("tool", ""));
	out["preview_status"] = preview_card.is_empty() ? String() : String(preview_card.get("status", ""));
	out["preview_missing"] = preview_path.is_empty()
			? TTR("No visual evidence yet. Run editor.view screenshot or runtime.capture to show it here.")
			: String();

	const String stage_role = String(p_state.get("team_role", String()));
	String stage_tool = String(current.get("tool", ""));
	if (!last_write.is_empty() && (_is_read_tool(stage_tool) || stage_tool.is_empty())) {
		stage_tool = String(last_write.get("tool", ""));
	}
	const String stage_kind = _stage_kind_for(stage_role, stage_tool);
	out["stage_kind"] = stage_kind;
	out["stage_label"] = _stage_label_for(stage_kind);

	Array lanes;
	if (!p_subagents.is_empty() || !p_queue.is_empty()) {
		Dictionary root_lane;
		root_lane["id"] = "root";
		root_lane["role"] = stage_role.is_empty() ? String("orchestrator") : stage_role;
		root_lane["status"] = String(out["status"]);
		root_lane["steps"] = int(p_state.get("step_count", 0));
		root_lane["max_steps"] = int(p_state.get("max_steps", 0));
		root_lane["tool"] = String(current.get("tool", ""));
		root_lane["depth"] = 0;
		root_lane["waiting_approval"] = !pending.is_empty();
		lanes.push_back(root_lane);
		const Array child_lanes = _lanes_for(p_subagents, p_queue);
		for (int i = 0; i < child_lanes.size(); i++) {
			lanes.push_back(child_lanes[i]);
		}
	}
	out["lanes"] = lanes;

	Array evidence;
	if (before_ok) {
		Dictionary item;
		item["kind"] = "screenshot";
		item["label"] = TTR("Before");
		item["path"] = before_path;
		evidence.push_back(item);
	}
	if (after_ok) {
		Dictionary item;
		item["kind"] = "screenshot";
		item["label"] = TTR("After");
		item["path"] = after_path;
		evidence.push_back(item);
	}
	const int64_t undo_seq = int64_t(p_execution.get("undo_seq", 0));
	if (undo_seq > 0) {
		Dictionary item;
		item["kind"] = "undo";
		item["label"] = TTR("Undo #{v}").format(Dictionary({ { "v", int(undo_seq) } }));
		item["undo_seq"] = undo_seq;
		evidence.push_back(item);
	}
	if (preview_card.is_empty() && !preview_path.is_empty()) {
		Dictionary item;
		item["kind"] = "screenshot";
		item["label"] = preview_label;
		item["path"] = preview_path;
		evidence.push_back(item);
	}
	out["evidence"] = evidence;

	out["approval_target"] = _target_for_args(_dict(pending.get("args", Variant())));
	out["approval_summary"] = pending.is_empty() ? String()
												 : TTR("Will write {v}").format(Dictionary({ { "v", String(out["approval_target"]).is_empty() ? String(pending.get("tool", "")) : String(out["approval_target"]) } }));
	Dictionary actions;
	actions["compare"] = bool(out["compare_available"]);
	actions["undo"] = undo_seq > 0;
	out["actions"] = actions;

	out["approval"] = pending.duplicate(true);
	out["task_title"] = String(p_task.get("title", String()));
	out["task_state"] = String(p_task.get("state", String()));
	const Array task_steps = _array(p_task.get("steps", Variant()));
	int task_done = 0;
	for (int i = 0; i < task_steps.size(); i++) {
		if (task_steps[i].get_type() == Variant::DICTIONARY &&
				String(Dictionary(task_steps[i]).get("state", "")) == "done") {
			task_done++;
		}
	}
	out["task_steps"] = task_steps.size();
	out["task_done"] = task_done;
	if (!pending.is_empty()) {
		out["approval_timeout_ms"] = int(pending.get("timeout_ms", 0));
	}
	return out;
}

} // namespace agent
