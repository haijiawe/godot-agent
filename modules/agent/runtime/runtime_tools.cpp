/**************************************************************************/
/*  runtime_tools.cpp                                                     */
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

#include "runtime/runtime_tools.h"

#include "agent_host.h"
#include "project/acceptance.h"
#include "runtime/runtime_manager.h"

#include "core/config/project_settings.h"
#include "core/os/time.h"

namespace agent {

ToolResult tool_runtime_run(ToolContext &p_ctx) {
	if (p_ctx.host == nullptr || p_ctx.host->get_runtime() == nullptr) {
		return ToolResult::failure("runtime_unavailable", "runtime manager is not initialized");
	}
	return p_ctx.host->get_runtime()->run(p_ctx.args, p_ctx.session_id);
}

ToolResult tool_runtime_input(ToolContext &p_ctx) {
	if (p_ctx.host == nullptr || p_ctx.host->get_runtime() == nullptr) {
		return ToolResult::failure("runtime_unavailable", "runtime manager is not initialized");
	}
	return p_ctx.host->get_runtime()->input(p_ctx.args, p_ctx.session_id);
}

ToolResult tool_runtime_time(ToolContext &p_ctx) {
	if (p_ctx.host == nullptr || p_ctx.host->get_runtime() == nullptr) {
		return ToolResult::failure("runtime_unavailable", "runtime manager is not initialized");
	}
	return p_ctx.host->get_runtime()->time(p_ctx.args, p_ctx.session_id);
}

ToolResult tool_runtime_scene(ToolContext &p_ctx) {
	if (p_ctx.host == nullptr || p_ctx.host->get_runtime() == nullptr) {
		return ToolResult::failure("runtime_unavailable", "runtime manager is not initialized");
	}
	return p_ctx.host->get_runtime()->scene(p_ctx.args, p_ctx.session_id);
}

ToolResult tool_runtime_step(ToolContext &p_ctx) {
	if (p_ctx.host == nullptr || p_ctx.host->get_runtime() == nullptr) {
		return ToolResult::failure("runtime_unavailable", "runtime manager is not initialized");
	}
	return p_ctx.host->get_runtime()->step(p_ctx.args, p_ctx.session_id);
}

ToolResult tool_runtime_command(ToolContext &p_ctx) {
	if (p_ctx.host == nullptr || p_ctx.host->get_runtime() == nullptr) {
		return ToolResult::failure("runtime_unavailable", "runtime manager is not initialized");
	}
	return p_ctx.host->get_runtime()->command(p_ctx.args, p_ctx.session_id);
}

ToolResult tool_runtime_script(ToolContext &p_ctx) {
	if (p_ctx.host == nullptr || p_ctx.host->get_runtime() == nullptr) {
		return ToolResult::failure("runtime_unavailable", "runtime manager is not initialized");
	}
	if (p_ctx.dry_run) {
		Dictionary data;
		data["run_id"] = p_ctx.args.get("run_id", String());
		data["path"] = p_ctx.args.get("path", String());
		data["method"] = p_ctx.args.get("method", "run");
		data["args_count"] = Array(p_ctx.args.get("args", Array())).size();
		data["would_run"] = true;
		data["applied"] = false;
		data["dry_run"] = true;
		return ToolResult::success(data);
	}
	if (!p_ctx.confirmed) {
		Dictionary data;
		data["run_id"] = p_ctx.args.get("run_id", String());
		data["path"] = p_ctx.args.get("path", String());
		data["confirm_request"] = "run a GDScript inside the live game";
		return ToolResult::failure("confirmation_required", "running game scripts needs confirmation", data);
	}
	return p_ctx.host->get_runtime()->script(p_ctx.args, p_ctx.session_id);
}

ToolResult tool_runtime_audio(ToolContext &p_ctx) {
	if (p_ctx.host == nullptr || p_ctx.host->get_runtime() == nullptr) {
		return ToolResult::failure("runtime_unavailable", "runtime manager is not initialized");
	}
	const String action = p_ctx.args.has("action") ? String(p_ctx.args["action"]).strip_edges().to_lower() : String("state");
	if (action != "state" && !p_ctx.confirmed && !p_ctx.dry_run) {
		Dictionary data;
		data["run_id"] = p_ctx.args.get("run_id", String());
		data["action"] = action;
		data["bus"] = p_ctx.args.get("bus", String());
		data["player"] = p_ctx.args.get("player", String());
		data["confirm_request"] = "change live game audio";
		return ToolResult::failure("confirmation_required", "changing live game audio needs confirmation", data);
	}
	return p_ctx.host->get_runtime()->audio(p_ctx.args, p_ctx.session_id, p_ctx.dry_run);
}

ToolResult tool_runtime_animation(ToolContext &p_ctx) {
	if (p_ctx.host == nullptr || p_ctx.host->get_runtime() == nullptr) {
		return ToolResult::failure("runtime_unavailable", "runtime manager is not initialized");
	}
	const String action = p_ctx.args.has("action") ? String(p_ctx.args["action"]).strip_edges().to_lower() : String("state");
	const bool read_only = action == "state" || action == "tree_state";
	if (!read_only && !p_ctx.confirmed && !p_ctx.dry_run) {
		Dictionary data;
		data["run_id"] = p_ctx.args.get("run_id", String());
		data["action"] = action;
		data["player"] = p_ctx.args.get("player", String());
		data["tree"] = p_ctx.args.get("tree", String());
		data["animation"] = p_ctx.args.get("animation", String());
		data["confirm_request"] = "change live game animation playback";
		return ToolResult::failure("confirmation_required", "changing live game animation needs confirmation", data);
	}
	return p_ctx.host->get_runtime()->animation(p_ctx.args, p_ctx.session_id, p_ctx.dry_run);
}

ToolResult tool_runtime_object(ToolContext &p_ctx) {
	if (p_ctx.host == nullptr || p_ctx.host->get_runtime() == nullptr) {
		return ToolResult::failure("runtime_unavailable", "runtime manager is not initialized");
	}
	return p_ctx.host->get_runtime()->object(p_ctx.args, p_ctx.session_id, p_ctx.confirmed, p_ctx.dry_run);
}

ToolResult tool_runtime_ui(ToolContext &p_ctx) {
	if (p_ctx.host == nullptr || p_ctx.host->get_runtime() == nullptr) {
		return ToolResult::failure("runtime_unavailable", "runtime manager is not initialized");
	}
	return p_ctx.host->get_runtime()->ui(p_ctx.args, p_ctx.session_id, p_ctx.dry_run);
}

ToolResult tool_runtime_capture(ToolContext &p_ctx) {
	if (p_ctx.host == nullptr || p_ctx.host->get_runtime() == nullptr) {
		return ToolResult::failure("runtime_unavailable", "runtime manager is not initialized");
	}
	return p_ctx.host->get_runtime()->capture(p_ctx.args, p_ctx.session_id);
}

ToolResult tool_runtime_pick(ToolContext &p_ctx) {
	if (p_ctx.host == nullptr || p_ctx.host->get_runtime() == nullptr) {
		return ToolResult::failure("runtime_unavailable", "runtime manager is not initialized");
	}
	return p_ctx.host->get_runtime()->pick(p_ctx.args, p_ctx.session_id);
}

ToolResult tool_runtime_wait(ToolContext &p_ctx) {
	if (p_ctx.host == nullptr || p_ctx.host->get_runtime() == nullptr) {
		return ToolResult::failure("runtime_unavailable", "runtime manager is not initialized");
	}
	return p_ctx.host->get_runtime()->wait(p_ctx.args, p_ctx.session_id);
}

ToolResult tool_runtime_stats(ToolContext &p_ctx) {
	if (p_ctx.host == nullptr || p_ctx.host->get_runtime() == nullptr) {
		return ToolResult::failure("runtime_unavailable", "runtime manager is not initialized");
	}
	const String action = String(p_ctx.args.get("action", "snapshot"));
	if (action == "script_start" || action == "script_stop" || action == "script") {
		return p_ctx.host->get_runtime()->script_profile(p_ctx.args, p_ctx.session_id);
	}
	const int frames = int(p_ctx.args.get("frames", 0));
	if (frames > 0) {
		return p_ctx.host->get_runtime()->profile(p_ctx.args, p_ctx.session_id);
	}
	return p_ctx.host->get_runtime()->stats(p_ctx.args, p_ctx.session_id);
}

ToolResult tool_runtime_multiplayer(ToolContext &p_ctx) {
	if (p_ctx.host == nullptr || p_ctx.host->get_runtime() == nullptr) {
		return ToolResult::failure("runtime_unavailable", "runtime manager is not initialized");
	}
	return p_ctx.host->get_runtime()->multiplayer(p_ctx.args, p_ctx.session_id);
}

ToolResult tool_runtime_xr(ToolContext &p_ctx) {
	if (p_ctx.host == nullptr || p_ctx.host->get_runtime() == nullptr) {
		return ToolResult::failure("runtime_unavailable", "runtime manager is not initialized");
	}
	return p_ctx.host->get_runtime()->xr(p_ctx.args, p_ctx.session_id);
}

namespace {

String _playtest_step_type(const Dictionary &p_step) {
	return p_step.has("type") ? String(p_step["type"]).strip_edges().to_lower() : String();
}

Dictionary _playtest_step_args(const Dictionary &p_step, const String &p_run_id) {
	Dictionary args = p_step.duplicate();
	args.erase("type");
	args.erase("label");
	args.erase("expect");
	args["run_id"] = p_run_id;
	return args;
}

bool _playtest_value_equal(const Variant &p_a, const Variant &p_b) {
	const Variant::Type a_type = p_a.get_type();
	const Variant::Type b_type = p_b.get_type();
	const bool a_number = a_type == Variant::INT || a_type == Variant::FLOAT;
	const bool b_number = b_type == Variant::INT || b_type == Variant::FLOAT;
	if (a_number && b_number) {
		// The wire format turns JSON numbers into floats, while a typed
		// command can return an int. Compare numerically, not by Variant type.
		return double(p_a) == double(p_b);
	}
	return p_a == p_b;
}

bool _playtest_expect(const Dictionary &p_actual, const Dictionary &p_expected, String &r_key, Variant &r_got) {
	const Array keys = p_expected.keys();
	for (int i = 0; i < keys.size(); i++) {
		const String key = String(keys[i]);
		if (!p_actual.has(key)) {
			r_key = key;
			r_got = Variant();
			return false;
		}
		if (!_playtest_value_equal(p_actual[key], p_expected[key])) {
			r_key = key;
			r_got = p_actual[key];
			return false;
		}
	}
	return true;
}

Dictionary _playtest_assertion_actual(const Dictionary &p_command_data) {
	// runtime.command wraps the game's return value as {"value": ...}.
	// Expectations describe the game state, not the transport envelope.
	const Variant value = p_command_data.get("value", Variant());
	return value.get_type() == Variant::DICTIONARY ? Dictionary(value) : p_command_data;
}

Dictionary _playtest_step_report(int p_index, const String &p_type, const Dictionary &p_step, const ToolResult &p_result) {
	Dictionary report;
	report["index"] = p_index;
	report["type"] = p_type;
	report["ok"] = p_result.ok;
	if (p_step.has("label")) {
		report["label"] = String(p_step["label"]);
	}
	if (p_result.ok) {
		report["data"] = p_result.data;
	} else {
		report["code"] = p_result.code;
		report["message"] = p_result.message;
		report["data"] = p_result.data;
	}
	return report;
}

} // namespace

ToolResult tool_playtest_run(ToolContext &p_ctx) {
	if (p_ctx.host == nullptr || p_ctx.host->get_runtime() == nullptr) {
		return ToolResult::failure("runtime_unavailable", "runtime manager is not initialized");
	}
	RuntimeManager *runtime = p_ctx.host->get_runtime();
	const Array steps = p_ctx.args.has("steps") && p_ctx.args["steps"].get_type() == Variant::ARRAY
			? Array(p_ctx.args["steps"])
			: Array();
	if (steps.is_empty()) {
		return ToolResult::failure("precondition_failed", "playtest.run needs a non-empty steps array");
	}
	if (steps.size() > 128) {
		return ToolResult::failure("invalid_params", "playtest.run accepts at most 128 steps");
	}
	for (int i = 0; i < steps.size(); i++) {
		if (steps[i].get_type() != Variant::DICTIONARY) {
			return ToolResult::failure("invalid_params", "every playtest step must be an object");
		}
		const Dictionary step = steps[i];
		const String type = _playtest_step_type(step);
		if (type != "wait" && type != "input" && type != "capture" && type != "command" && type != "step") {
			Dictionary data;
			data["index"] = i;
			data["type"] = type;
			return ToolResult::failure("invalid_params", "playtest step type must be wait, input, capture, command or step", data);
		}
	}
	// G295: when the project ships an acceptance contract, it owns the command
	// names. The G293 model invented `breakout_state`, self-tested with it, and
	// its own playtest passed while the harness looked for `playtest_state`. A
	// refusal here turns that silent mismatch into an in-loop error that names
	// the commands the contract accepts.
	Array contract_commands;
	String contract_path;
	{
		const ProjectSettings *settings = ProjectSettings::get_singleton();
		const String root = settings != nullptr ? settings->globalize_path("res://") : String();
		if (!root.is_empty()) {
			const Dictionary loaded = acceptance_load_contract(root);
			if (bool(loaded.get("present", false))) {
				contract_path = loaded.get("path", String());
				const Dictionary body = loaded.get("contract", Dictionary());
				contract_commands = body.get("commands", Array());
			}
		}
	}
	if (!contract_commands.is_empty()) {
		Array requested;
		for (int i = 0; i < steps.size(); i++) {
			const Dictionary step = steps[i];
			if (_playtest_step_type(step) != "command") {
				continue;
			}
			const String name = String(step.get("command", step.get("name", ""))).strip_edges();
			if (!name.is_empty() && !requested.has(name)) {
				requested.push_back(name);
			}
		}
		Array unknown;
		for (int i = 0; i < requested.size(); i++) {
			if (!contract_commands.has(requested[i])) {
				unknown.push_back(requested[i]);
			}
		}
		if (!unknown.is_empty()) {
			Dictionary data;
			data["contract"] = contract_path;
			data["required_commands"] = contract_commands;
			data["requested_commands"] = requested;
			data["unknown_commands"] = unknown;
			data["fix"] = TTR("This project's acceptance contract only accepts these commands: {contract_commands}. Change the playtest step command to a contract name; if the game has not registered it, register the same name in the root script's _ready.").format(Dictionary({ { "contract_commands", contract_commands } }));
			return ToolResult::failure("invalid_params",
					TTR("playtest.run used a command that is not in the contract: {unknown}").format(Dictionary({ { "unknown", unknown } })), data);
		}
	}
	if (p_ctx.dry_run) {
		Array plan;
		for (int i = 0; i < steps.size(); i++) {
			const Dictionary step = steps[i];
			Dictionary item;
			item["index"] = i;
			item["type"] = _playtest_step_type(step);
			if (step.has("label")) {
				item["label"] = String(step["label"]);
			}
			plan.push_back(item);
		}
		Dictionary data;
		data["would_run"] = true;
		data["scene"] = p_ctx.args.get("scene", String());
		data["step_count"] = steps.size();
		data["steps"] = plan;
		return ToolResult::success(data);
	}

	const int64_t start_timeout_ms = p_ctx.args.has("timeout_ms") ? int64_t(p_ctx.args["timeout_ms"]) : 30000;
	Dictionary start_args;
	start_args["action"] = "start";
	if (p_ctx.args.has("scene")) {
		start_args["scene"] = p_ctx.args["scene"];
	}
	start_args["timeout_ms"] = start_timeout_ms;
	if (p_ctx.args.has("ready_marker")) {
		start_args["ready_marker"] = p_ctx.args["ready_marker"];
	}
	ToolResult started = runtime->run(start_args, p_ctx.session_id);
	if (!started.ok) {
		return started;
	}
	const String run_id = String(started.data.get("run_id", ""));
	if (run_id.is_empty()) {
		return ToolResult::failure("runtime_unavailable", "playtest.run start returned no run_id", started.data);
	}
	auto stop_run = [&]() -> ToolResult {
		Dictionary stop_args;
		stop_args["action"] = "query";
		stop_args["run_id"] = run_id;
		stop_args["stop"] = true;
		return runtime->run(stop_args, p_ctx.session_id);
	};

	const uint64_t ready_deadline = Time::get_singleton()->get_ticks_msec() + uint64_t(MAX<int64_t>(1000, start_timeout_ms));
	String ready_status = "starting";
	while (Time::get_singleton()->get_ticks_msec() < ready_deadline) {
		if (p_ctx.is_cancelled() || p_ctx.is_past_deadline()) {
			stop_run();
			return ToolResult::failure("cancelled", "playtest.run was cancelled while waiting for the game", started.data);
		}
		Dictionary query_args;
		query_args["action"] = "query";
		query_args["run_id"] = run_id;
		query_args["capture"] = false;
		query_args["stop"] = false;
		ToolResult queried = runtime->run(query_args, p_ctx.session_id);
		if (!queried.ok) {
			stop_run();
			Dictionary data = queried.data;
			data["run_id"] = run_id;
			return ToolResult::failure(queried.code, queried.message, data);
		}
		ready_status = String(queried.data.get("status", "starting"));
		if (ready_status == "ready") {
			break;
		}
		if (ready_status == "exited" || ready_status == "stopped" || ready_status == "timeout") {
			stop_run();
			Dictionary data = queried.data;
			data["run_id"] = run_id;
			return ToolResult::failure("not_running", "game ended before the playtest became ready", data);
		}
		OS::get_singleton()->delay_usec(20000);
	}
	if (ready_status != "ready") {
		const ToolResult stopped = stop_run();
		Dictionary data;
		data["run_id"] = run_id;
		data["status"] = ready_status;
		data["timeout_ms"] = start_timeout_ms;
		data["stopped"] = stopped.ok;
		return ToolResult::failure("timeout", "game did not become ready before timeout_ms", data);
	}

	Array report_steps;
	int failed_index = -1;
	String failure_code;
	String failure_message;
	for (int i = 0; i < steps.size(); i++) {
		if (p_ctx.is_cancelled() || p_ctx.is_past_deadline()) {
			failed_index = i;
			failure_code = "cancelled";
			failure_message = "playtest.run was cancelled";
			break;
		}
		const Dictionary step = steps[i];
		const String type = _playtest_step_type(step);
		ToolResult step_result;
		if (type == "wait") {
			step_result = runtime->wait(_playtest_step_args(step, run_id), p_ctx.session_id);
			// A2 made runtime.wait resumable: after its short inline window it
			// returns ok + status="running" + wait_id instead of blocking. A
			// playtest step is a blocking step, so keep driving the same wait job
			// until it finishes, times out or the call is cancelled.
			while (step_result.ok && String(step_result.data.get("status", "")) == "running" && step_result.data.has("wait_id")) {
				if (p_ctx.is_cancelled() || p_ctx.is_past_deadline()) {
					step_result = ToolResult::failure("cancelled", "playtest.run was cancelled while waiting");
					break;
				}
				Dictionary resume;
				resume["wait_id"] = step_result.data["wait_id"];
				step_result = runtime->wait(resume, p_ctx.session_id);
			}
		} else if (type == "input") {
			step_result = runtime->input(_playtest_step_args(step, run_id), p_ctx.session_id);
		} else if (type == "capture") {
			step_result = runtime->capture(_playtest_step_args(step, run_id), p_ctx.session_id);
		} else if (type == "step") {
			step_result = runtime->step(_playtest_step_args(step, run_id), p_ctx.session_id);
		} else {
			step_result = runtime->command(_playtest_step_args(step, run_id), p_ctx.session_id);
			if (step_result.ok && step.has("expect") && step["expect"].get_type() == Variant::DICTIONARY) {
				String key;
				Variant got;
				const Dictionary expected = step["expect"];
				if (!_playtest_expect(_playtest_assertion_actual(step_result.data), expected, key, got)) {
					Dictionary data = step_result.data;
					data["expected"] = expected;
					data["expected_key"] = key;
					data["got"] = got;
					step_result = ToolResult::failure("assertion_failed",
							vformat("playtest command expectation failed at %s", key), data);
				}
			}
		}
		report_steps.push_back(_playtest_step_report(i, type, step, step_result));
		if (!step_result.ok) {
			failed_index = i;
			failure_code = step_result.code;
			failure_message = step_result.message;
			break;
		}
	}

	Dictionary query_args;
	query_args["action"] = "query";
	query_args["run_id"] = run_id;
	query_args["capture"] = false;
	query_args["stop"] = bool(p_ctx.args.get("stop", true));
	ToolResult final = runtime->run(query_args, p_ctx.session_id);

	Dictionary data;
	data["run_id"] = run_id;
	data["scene"] = started.data.get("scene", String());
	data["step_count"] = steps.size();
	data["completed_steps"] = report_steps.size();
	data["steps"] = report_steps;
	data["failed_step"] = failed_index;
	// Informational, never a failure: commands can register a frame after the
	// run reports ready, and the step results already say what is missing.
	if (!contract_commands.is_empty() && p_ctx.host != nullptr) {
		const Array available = p_ctx.host->list_game_commands();
		Array missing;
		for (int i = 0; i < contract_commands.size(); i++) {
			if (!available.has(contract_commands[i])) {
				missing.push_back(contract_commands[i]);
			}
		}
		if (!missing.is_empty()) {
			data["contract_commands_missing"] = missing;
			data["contract_commands_available"] = available;
		}
	}
	if (!failure_code.is_empty()) {
		data["failure_code"] = failure_code;
		data["failure_message"] = failure_message;
	}
	if (final.ok) {
		data["status"] = final.data.get("status", String());
		data["elapsed_ms"] = final.data.get("elapsed_ms", 0);
		data["logs_tail"] = final.data.get("logs_tail", Array());
		data["logs_truncated"] = final.data.get("logs_truncated", false);
		data["logs_source"] = final.data.get("logs_source", String());
		data["log_path"] = final.data.get("log_path", String());
		data["errors"] = final.data.get("errors", Array());
		data["screenshot"] = final.data.get("screenshot", Dictionary());
	} else {
		data["final_query_code"] = final.code;
		data["final_query_message"] = final.message;
	}
	// G296: keep the verdict for the team turn gate. "Files exist" is not the
	// same claim as "the delivered build ran and answered its own commands"; a
	// team could otherwise finish without anyone starting the game.
	if (p_ctx.host != nullptr) {
		Array commands_ok;
		for (int i = 0; i < report_steps.size(); i++) {
			const Dictionary item = report_steps[i];
			if (String(item.get("type", "")) != "command" || !bool(item.get("ok", false))) {
				continue;
			}
			const int idx = int(item.get("index", -1));
			if (idx < 0 || idx >= steps.size()) {
				continue;
			}
			const Dictionary step = steps[idx];
			const String name = String(step.get("command", step.get("name", ""))).strip_edges();
			if (!name.is_empty() && !commands_ok.has(name)) {
				commands_ok.push_back(name);
			}
		}
		Dictionary record;
		const bool passed = failure_code.is_empty() && final.ok;
		record["ok"] = passed;
		record["chat_id"] = p_ctx.chat_id;
		record["scene"] = data.get("scene", String());
		record["commands_ok"] = commands_ok;
		record["steps"] = report_steps.size();
		record["failed_step"] = failed_index;
		record["message"] = passed ? String() : (failure_message.is_empty() ? final.message : failure_message);
		record["finished_unix"] = Time::get_singleton()->get_unix_time_from_system();
		p_ctx.host->record_playtest(record);
	}
	if (!failure_code.is_empty()) {
		return ToolResult::failure(failure_code, failure_message, data);
	}
	if (!final.ok) {
		return ToolResult::failure(final.code, final.message, data);
	}
	return ToolResult::success(data, final.warnings);
}

} // namespace agent
