/**************************************************************************/
/*  mcp_client.cpp                                                        */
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

#include "mcp/mcp_client.h"

#include "core/io/json.h"
#include "core/os/os.h"
#include "core/poll_wait.h"

namespace agent {

static String _mcp_sanitize(const String &p_text) {
	String out;
	for (int i = 0; i < p_text.length(); i++) {
		const char32_t c = p_text[i];
		if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_') {
			out += String::chr(c);
		} else {
			out += "_";
		}
	}
	return out.strip_edges();
}

McpClient::~McpClient() {
	stop();
}

Dictionary McpClient::status() const {
	Dictionary out;
	out["name"] = name;
	out["transport"] = transport;
	out["running"] = running;
	out["tools"] = remote_tools.size();
	out["error"] = last_error;
	if (!url.is_empty()) {
		out["url"] = url;
	}
	return out;
}

bool McpClient::start(const Dictionary &p_config) {
	stop();
	config = p_config.duplicate(true);
	name = String(p_config.get("name", "mcp"));
	name = _mcp_sanitize(name);
	if (name.is_empty()) {
		name = "mcp";
	}
	transport = String(p_config.get("transport", p_config.has("url") ? "http" : "stdio")).to_lower();
	url = String(p_config.get("url", ""));
	command = String(p_config.get("command", ""));
	args.clear();
	const Array arg_array = p_config.get("args", Array());
	for (int i = 0; i < arg_array.size(); i++) {
		args.push_back(String(arg_array[i]));
	}
	env = p_config.get("env", Dictionary());
	timeout_sec = double(p_config.get("timeout_sec", 30.0));
	if (timeout_sec < 1.0) {
		timeout_sec = 1.0;
	}
	if (!p_config.get("enabled", true)) {
		last_error = "disabled";
		return false;
	}
	if (transport != "stdio" && transport != "http") {
		last_error = vformat("unsupported MCP transport: %s", transport);
		return false;
	}
	if (transport == "stdio" && command.is_empty()) {
		last_error = "stdio MCP server has no command";
		return false;
	}
	if (transport == "http" && url.is_empty()) {
		last_error = "http MCP server has no url";
		return false;
	}
	const bool started = transport == "stdio" ? _start_stdio() : _start_http();
	if (!started) {
		return false;
	}

	Dictionary init_params;
	init_params["protocolVersion"] = "2024-11-05";
	init_params["capabilities"] = Dictionary();
	Dictionary client_info;
	client_info["name"] = "godot-agent";
	client_info["version"] = "1.0";
	init_params["clientInfo"] = client_info;
	const Dictionary init = _request("initialize", init_params, int(timeout_sec * 1000.0));
	if (!init.has("result")) {
		last_error = String(init.get("error", "MCP initialize failed"));
		stop();
		return false;
	}
	const Dictionary init_result = init.get("result", Dictionary());
	server_capabilities = init_result.get("capabilities", Dictionary());
	Dictionary initialized;
	initialized["jsonrpc"] = "2.0";
	initialized["method"] = "notifications/initialized";
	if (transport == "stdio") {
		_send_stdio(initialized);
	} else {
		_http_request(initialized, int(timeout_sec * 1000.0));
	}

	const Dictionary listed = _request("tools/list", Dictionary(), int(timeout_sec * 1000.0));
	if (!listed.has("result")) {
		last_error = String(listed.get("error", "MCP tools/list failed"));
		stop();
		return false;
	}
	const Dictionary result = listed.get("result", Dictionary());
	remote_tools = result.get("tools", Array());
	running = true;
	last_error = String();
	return true;
}

void McpClient::stop() {
	_stop_stdio();
	running = false;
	remote_tools.clear();
	server_capabilities.clear();
	session_id = String();
	read_buffer.clear();
	stderr_tail.clear();
}

bool McpClient::_start_stdio() {
	List<String> arg_list;
	for (int i = 0; i < args.size(); i++) {
		arg_list.push_back(args[i]);
	}
	// OS.execute_with_pipe has no per-process env parameter. Apply the config's
	// env only around spawn, then restore the editor process environment.
	Array env_keys = env.keys();
	Dictionary old_env;
	for (int i = 0; i < env_keys.size(); i++) {
		const String key = String(env_keys[i]);
		old_env[key] = OS::get_singleton()->get_environment(key);
		OS::get_singleton()->set_environment(key, String(env[key]));
	}
	const Dictionary ret = OS::get_singleton()->execute_with_pipe(command, arg_list, false);
	for (int i = 0; i < env_keys.size(); i++) {
		const String key = String(env_keys[i]);
		const String old = String(old_env[key]);
		if (old.is_empty()) {
			OS::get_singleton()->unset_environment(key);
		} else {
			OS::get_singleton()->set_environment(key, old);
		}
	}
	if (ret.is_empty() || !ret.has("stdio")) {
		last_error = vformat("cannot start MCP process: %s", command);
		return false;
	}
	stdio = ret.get("stdio", Ref<FileAccess>());
	stderr_pipe = ret.get("stderr", Ref<FileAccess>());
	pid = int(ret.get("pid", -1));
	if (stdio.is_null() || !stdio->is_open()) {
		last_error = "MCP stdio pipe is not open";
		_stop_stdio();
		return false;
	}
	return true;
}

bool McpClient::_start_http() {
	// HTTP is stateless at the transport layer; each request creates its own
	// connection and carries the session id returned by initialize.
	return true;
}

void McpClient::_stop_stdio() {
	if (stdio.is_valid()) {
		stdio.unref();
	}
	if (stderr_pipe.is_valid()) {
		stderr_pipe.unref();
	}
	if (pid > 0 && OS::get_singleton() != nullptr) {
		OS::get_singleton()->kill(pid);
		pid = -1;
	}
}

bool McpClient::_send_stdio(const Dictionary &p_message) {
	if (stdio.is_null() || !stdio->is_open()) {
		return false;
	}
	stdio->store_line(JSON::stringify(p_message, "", false));
	stdio->flush();
	return true;
}

void McpClient::_drain_stdio_stderr() {
	if (stderr_pipe.is_null() || !stderr_pipe->is_open()) {
		return;
	}
	const int64_t available = int64_t(stderr_pipe->get_length());
	if (available <= 0) {
		return;
	}
	const int to_read = int(MIN<int64_t>(available, 8192));
	PackedByteArray bytes;
	bytes.resize(to_read);
	const int64_t read = stderr_pipe->get_buffer(bytes.ptrw(), to_read);
	if (read <= 0) {
		return;
	}
	if (read < to_read) {
		bytes.resize(int(read));
	}
	// Keep only a bounded tail: a chatty server must never grow memory here,
	// but recent diagnostics are still useful when the next request times out.
	stderr_tail.append_array(bytes);
	const int max_tail = 4096;
	if (stderr_tail.size() > max_tail) {
		stderr_tail = stderr_tail.slice(stderr_tail.size() - max_tail, stderr_tail.size());
	}
}

Dictionary McpClient::_parse_line(const String &p_line, int64_t p_id) {
	const String trimmed = p_line.strip_edges();
	if (trimmed.is_empty()) {
		return Dictionary();
	}
	const Variant parsed = JSON::parse_string(trimmed);
	if (parsed.get_type() != Variant::DICTIONARY) {
		return Dictionary();
	}
	const Dictionary message = parsed;
	if (p_id > 0 && int64_t(message.get("id", 0)) != p_id) {
		return Dictionary();
	}
	return message;
}

Dictionary McpClient::_read_stdio_response(int64_t p_id, uint64_t p_deadline_ms) {
	while (OS::get_singleton()->get_ticks_msec() < p_deadline_ms) {
		_drain_stdio_stderr();
		const int64_t available = stdio.is_valid() ? int64_t(stdio->get_length()) : 0;
		if (available > 0) {
			PackedByteArray bytes;
			bytes.resize(int(available));
			const int64_t read = stdio->get_buffer(bytes.ptrw(), available);
			if (read > 0) {
				if (read < int64_t(bytes.size())) {
					bytes.resize(int(read));
				}
				read_buffer.append_array(bytes);
				while (true) {
					const int newline = read_buffer.find(10);
					if (newline < 0) {
						break;
					}
					const String line = String::utf8((const char *)read_buffer.ptr(), newline);
					read_buffer = read_buffer.slice(newline + 1, read_buffer.size());
					const Dictionary message = _parse_line(line, p_id);
					if (!message.is_empty()) {
						return message;
					}
				}
			}
		} else {
			OS::get_singleton()->delay_usec(2000);
		}
	}
	return Dictionary();
}

Dictionary McpClient::_request(const String &p_method, const Dictionary &p_params, int p_timeout_ms) {
	const int64_t id = next_id++;
	Dictionary message;
	message["jsonrpc"] = "2.0";
	message["id"] = id;
	message["method"] = p_method;
	if (!p_params.is_empty()) {
		message["params"] = p_params;
	}
	if (transport == "stdio") {
		if (!_send_stdio(message)) {
			Dictionary failure;
			failure["error"] = "MCP stdio write failed";
			return failure;
		}
		const uint64_t deadline = OS::get_singleton()->get_ticks_msec() + uint64_t(MAX(1, p_timeout_ms));
		const Dictionary response = _read_stdio_response(id, deadline);
		if (response.is_empty()) {
			Dictionary failure;
			failure["error"] = vformat("MCP request timed out: %s", p_method);
			if (!stderr_tail.is_empty()) {
				failure["stderr"] = String::utf8((const char *)stderr_tail.ptr(), stderr_tail.size()).strip_edges();
			}
			return failure;
		}
		return response;
	}
	return _http_request(message, p_timeout_ms);
}

Dictionary McpClient::_parse_http_body(const String &p_body, int64_t p_id) {
	const String trimmed = p_body.strip_edges();
	if (trimmed.is_empty()) {
		return Dictionary();
	}
	// Only parse a plain JSON body directly. SSE frames begin with `event:`
	// or `data:` and would make JSON::parse_string log a parse error.
	if (!trimmed.begins_with("data:") && !trimmed.begins_with("event:")) {
		const Variant direct = JSON::parse_string(p_body);
		if (direct.get_type() == Variant::DICTIONARY) {
			const Dictionary message = direct;
			if (p_id <= 0 || int64_t(message.get("id", 0)) == p_id) {
				return message;
			}
		}
	}
	// Streamable HTTP servers may answer with SSE frames (`data: {...}`).
	const Vector<String> lines = p_body.split("\n");
	for (int i = 0; i < lines.size(); i++) {
		const String line = String(lines[i]).strip_edges();
		if (!line.begins_with("data:")) {
			continue;
		}
		const Dictionary message = _parse_line(line.substr(5).strip_edges(), p_id);
		if (!message.is_empty()) {
			return message;
		}
	}
	return Dictionary();
}

Dictionary McpClient::_http_request(const Dictionary &p_message, int p_timeout_ms) {
	if (url.is_empty()) {
		Dictionary failure;
		failure["error"] = "MCP HTTP url is empty";
		return failure;
	}
	const int scheme_end = url.find("://");
	const String scheme = scheme_end > 0 ? url.substr(0, scheme_end).to_lower() : String("http");
	const String rest = scheme_end > 0 ? url.substr(scheme_end + 3) : url;
	const int path_start = rest.find("/");
	const String host_port = path_start >= 0 ? rest.substr(0, path_start) : rest;
	const String path = path_start >= 0 ? rest.substr(path_start) : String("/");
	const int colon = host_port.rfind(":");
	const String host = colon > 0 ? host_port.substr(0, colon) : host_port;
	const int port = colon > 0 ? String(host_port.substr(colon + 1)).to_int() : (scheme == "https" ? 443 : 80);
	Ref<HTTPClient> client = HTTPClient::create();
	if (client.is_null()) {
		Dictionary failure;
		failure["error"] = "HTTPClient is unavailable";
		return failure;
	}
	Ref<TLSOptions> tls;
	if (scheme == "https") {
		tls = TLSOptions::client();
	}
	Error err = client->connect_to_host(host, port, tls);
	if (err != OK) {
		Dictionary failure;
		failure["error"] = vformat("MCP HTTP connect failed: %d", int(err));
		return failure;
	}
	const uint64_t deadline = OS::get_singleton()->get_ticks_msec() + uint64_t(MAX(1, p_timeout_ms));
	PollBackoff wait(8);
	while (client->get_status() == HTTPClient::STATUS_CONNECTING || client->get_status() == HTTPClient::STATUS_RESOLVING) {
		client->poll();
		if (OS::get_singleton()->get_ticks_msec() > deadline) {
			client->close();
			Dictionary failure;
			failure["error"] = "MCP HTTP connect timed out";
			return failure;
		}
		wait.wait();
	}
	if (client->get_status() != HTTPClient::STATUS_CONNECTED) {
		client->close();
		Dictionary failure;
		failure["error"] = "MCP HTTP is not connected";
		return failure;
	}
	PackedStringArray headers;
	headers.push_back("Content-Type: application/json");
	headers.push_back("Accept: application/json, text/event-stream");
	if (!session_id.is_empty()) {
		headers.push_back("Mcp-Session-Id: " + session_id);
	}
	const String body = JSON::stringify(p_message, "", false);
	const CharString body_utf8 = body.utf8();
	err = client->request(HTTPClient::METHOD_POST, path, headers, (const uint8_t *)body_utf8.get_data(), body_utf8.length());
	if (err != OK) {
		client->close();
		Dictionary failure;
		failure["error"] = vformat("MCP HTTP request failed: %d", int(err));
		return failure;
	}
	while (client->get_status() == HTTPClient::STATUS_REQUESTING) {
		client->poll();
		if (OS::get_singleton()->get_ticks_msec() > deadline) {
			client->close();
			Dictionary failure;
			failure["error"] = "MCP HTTP request timed out";
			return failure;
		}
		wait.wait();
	}
	if (client->get_status() != HTTPClient::STATUS_BODY) {
		client->close();
		Dictionary failure;
		failure["error"] = "MCP HTTP response has no body";
		return failure;
	}
	List<String> response_headers;
	client->get_response_headers(&response_headers);
	for (const String &header : response_headers) {
		const String lower = header.to_lower();
		if (lower.begins_with("mcp-session-id:")) {
			session_id = header.substr(header.find(":") + 1).strip_edges();
		}
	}
	const int64_t expected_body = client->get_response_body_length();
	int64_t received_body = 0;
	PackedByteArray response_bytes;
	while (client->get_status() == HTTPClient::STATUS_BODY) {
		client->poll();
		const PackedByteArray chunk = client->read_response_body_chunk();
		if (chunk.is_empty()) {
			if (expected_body >= 0 && received_body >= expected_body) {
				break;
			}
			if (OS::get_singleton()->get_ticks_msec() > deadline) {
				break;
			}
			wait.wait();
			continue;
		}
		wait.reset();
		response_bytes.append_array(chunk);
		received_body += chunk.size();
		if (expected_body >= 0 && received_body >= expected_body) {
			break;
		}
		if (OS::get_singleton()->get_ticks_msec() > deadline) {
			break;
		}
	}
	client->close();
	const String response_body = response_bytes.is_empty() ? String() : String::utf8((const char *)response_bytes.ptr(), int(response_bytes.size()));
	const int64_t id = int64_t(p_message.get("id", 0));
	if (id <= 0) {
		return Dictionary();
	}
	const Dictionary response = _parse_http_body(response_body, id);
	if (response.is_empty()) {
		Dictionary failure;
		failure["error"] = "MCP HTTP response did not contain the matching JSON-RPC id";
		return failure;
	}
	return response;
}

ToolResult McpClient::call_tool(const String &p_remote_name, const Dictionary &p_args) {
	if (!running) {
		return ToolResult::failure("mcp_not_running", vformat("MCP server %s is not running", name));
	}
	Dictionary params;
	params["name"] = p_remote_name;
	params["arguments"] = p_args;
	const Dictionary response = _request("tools/call", params, int(timeout_sec * 1000.0));
	if (response.has("error")) {
		Dictionary data;
		data["server"] = name;
		data["tool"] = p_remote_name;
		data["error"] = response["error"];
		return ToolResult::failure("mcp_error", "MCP tool call failed", data);
	}
	const Dictionary result = response.get("result", Dictionary());
	const bool is_error = bool(result.get("isError", false));
	const Array content = result.get("content", Array());
	String text;
	for (int i = 0; i < content.size(); i++) {
		if (content[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary part = content[i];
		const String part_text = String(part.get("text", ""));
		if (!part_text.is_empty()) {
			if (!text.is_empty()) {
				text += "\n";
			}
			text += part_text;
		}
	}
	Dictionary data;
	data["server"] = name;
	data["tool"] = p_remote_name;
	data["content"] = content;
	if (result.has("structuredContent")) {
		data["structuredContent"] = result["structuredContent"];
	}
	if (is_error) {
		return ToolResult::failure("mcp_tool_error", text.is_empty() ? "MCP tool returned isError" : text, data);
	}
	ToolResult out = ToolResult::success(data);
	out.message = text;
	return out;
}

ToolResult McpClient::_meta_tool(const String &p_method, const Dictionary &p_params) {
	if (!running) {
		return ToolResult::failure("mcp_not_running", vformat("MCP server %s is not running", name));
	}
	const Dictionary response = _request(p_method, p_params, int(timeout_sec * 1000.0));
	if (!response.has("result")) {
		Dictionary data;
		data["server"] = name;
		data["method"] = p_method;
		data["error"] = response.get("error", Variant());
		return ToolResult::failure("mcp_error", vformat("MCP %s failed", p_method), data);
	}
	const Dictionary result = response.get("result", Dictionary());
	return ToolResult::success(result);
}

ToolResult McpClient::list_resources() {
	return _meta_tool("resources/list", Dictionary());
}

ToolResult McpClient::read_resource(const String &p_uri) {
	Dictionary params;
	params["uri"] = p_uri;
	return _meta_tool("resources/read", params);
}

ToolResult McpClient::list_prompts() {
	return _meta_tool("prompts/list", Dictionary());
}

ToolResult McpClient::get_prompt(const String &p_name, const Dictionary &p_arguments) {
	Dictionary params;
	params["name"] = p_name;
	params["arguments"] = p_arguments;
	return _meta_tool("prompts/get", params);
}

McpManager::~McpManager() {
	stop();
	for (int i = 0; i < owned_clients.size(); i++) {
		delete owned_clients[i];
	}
	owned_clients.clear();
}

void McpManager::stop() {
	for (int i = 0; i < clients.size(); i++) {
		if (clients[i] != nullptr) {
			clients[i]->stop();
		}
	}
	clients.clear();
}

Array McpManager::status() const {
	Array out;
	for (int i = 0; i < clients.size(); i++) {
		if (clients[i] != nullptr) {
			out.push_back(clients[i]->status());
		}
	}
	return out;
}

Dictionary McpManager::load(const String &p_project_root, ToolRegistry *p_registry) {
	if (p_registry != nullptr) {
		p_registry->remove_prefix("mcp.");
	}
	stop();
	Dictionary report;
	report["servers"] = Array();
	report["tools"] = 0;
	report["errors"] = Array();
	if (p_registry == nullptr) {
		report["error"] = "no tool registry";
		return report;
	}
	String config_path;
	const String project_config = p_project_root.is_empty() ? String() : p_project_root.path_join(".agent").path_join("mcp.json");
	if (!project_config.is_empty() && FileAccess::exists(project_config)) {
		config_path = project_config;
	} else if (FileAccess::exists("user://agent_mcp.json")) {
		config_path = "user://agent_mcp.json";
	} else {
		report["configured"] = false;
		return report;
	}
	Ref<FileAccess> file = FileAccess::open(config_path, FileAccess::READ);
	if (file.is_null()) {
		report["error"] = "cannot read " + config_path;
		return report;
	}
	const String text = file->get_as_text();
	file.unref();
	const Variant parsed = JSON::parse_string(text);
	if (parsed.get_type() != Variant::DICTIONARY) {
		report["error"] = "invalid JSON in " + config_path;
		return report;
	}
	const Dictionary root = parsed;
	Array servers;
	if (root.get("servers", Variant()).get_type() == Variant::ARRAY) {
		servers = root.get("servers", Array());
	} else if (root.get("mcpServers", Variant()).get_type() == Variant::DICTIONARY) {
		const Dictionary map = root.get("mcpServers", Dictionary());
		const Array names = map.keys();
		for (int i = 0; i < names.size(); i++) {
			const String server_name = String(names[i]);
			Dictionary server = Dictionary(map[server_name]).duplicate(true);
			server["name"] = server_name;
			servers.push_back(server);
		}
	}
	report["configured"] = true;
	report["path"] = config_path;
	Array errors;
	Array statuses;
	for (int i = 0; i < servers.size(); i++) {
		if (servers[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		McpClient *client = new McpClient();
		if (!client->start(servers[i])) {
			errors.push_back(vformat("%s: %s", String(Dictionary(servers[i]).get("name", "mcp")), client->get_last_error()));
			statuses.push_back(client->status());
			delete client;
			continue;
		}
		owned_clients.push_back(client);
		clients.push_back(client);
		const String server_name = client->get_name();
		const Array tools = client->tools();
		for (int t = 0; t < tools.size(); t++) {
			if (tools[t].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary tool = tools[t];
			const String remote_name = String(tool.get("name", ""));
			if (remote_name.is_empty()) {
				continue;
			}
			const String local_name = "mcp." + server_name + "." + _mcp_sanitize(remote_name);
			if (p_registry->find(StringName(local_name)) != nullptr) {
				continue;
			}
			const Dictionary annotations = tool.get("annotations", Dictionary());
			const bool read_only = bool(annotations.get("readOnlyHint", false));
			ToolDef def;
			def.name = StringName(local_name);
			def.summary = "[MCP:" + server_name + "] " + String(tool.get("description", "MCP tool " + remote_name)).substr(0, 300);
			def.capability = read_only ? "mcp.read" : "mcp.write";
			def.tier = read_only ? "T1" : "T2";
			def.requires_confirmation = !read_only;
			def.dry_run = false;
			def.parallel_safe = read_only;
			def.schema = tool.get("inputSchema", Dictionary()).duplicate(true);
			if (def.schema.is_empty()) {
				Dictionary schema;
				schema["type"] = "object";
				schema["properties"] = Dictionary();
				def.schema = schema;
			}
			def.passthrough_args = true;
			McpClient *captured = client;
			const String captured_remote = remote_name;
			const bool captured_read_only = read_only;
			def.handler = [captured, captured_remote, captured_read_only](ToolContext &p_context) {
				if (p_context.dry_run && !captured_read_only) {
					Dictionary preview;
					preview["dry_run"] = true;
					preview["server"] = captured->get_name();
					preview["tool"] = captured_remote;
					return ToolResult::success(preview);
				}
				return captured->call_tool(captured_remote, p_context.args);
			};
			p_registry->add(def);
			report["tools"] = int(report.get("tools", 0)) + 1;
		}
		const Dictionary server_caps = client->get_capabilities();
		if (server_caps.has("resources")) {
			const String list_name = "mcp." + server_name + ".list_resources";
			if (p_registry->find(StringName(list_name)) == nullptr) {
				ToolDef def;
				def.name = StringName(list_name);
				def.summary = "[MCP:" + server_name + "] List resources exposed by this server.";
				def.capability = "mcp.read";
				def.tier = "T1";
				def.parallel_safe = true;
				Dictionary schema;
				schema["type"] = "object";
				schema["properties"] = Dictionary();
				def.schema = schema;
				def.passthrough_args = true;
				McpClient *captured = client;
				def.handler = [captured](ToolContext &) {
					return captured->list_resources();
				};
				p_registry->add(def);
				report["tools"] = int(report.get("tools", 0)) + 1;
			}
			const String read_name = "mcp." + server_name + ".read_resource";
			if (p_registry->find(StringName(read_name)) == nullptr) {
				ToolDef def;
				def.name = StringName(read_name);
				def.summary = "[MCP:" + server_name + "] Read one resource by URI.";
				def.capability = "mcp.read";
				def.tier = "T1";
				def.parallel_safe = true;
				Dictionary schema;
				schema["type"] = "object";
				Dictionary properties;
				Dictionary uri;
				uri["type"] = "string";
				uri["description"] = "Resource URI from list_resources.";
				properties["uri"] = uri;
				schema["properties"] = properties;
				Array required;
				required.push_back("uri");
				schema["required"] = required;
				def.schema = schema;
				def.passthrough_args = true;
				McpClient *captured = client;
				def.handler = [captured](ToolContext &p_context) {
					return captured->read_resource(String(p_context.args.get("uri", "")));
				};
				p_registry->add(def);
				report["tools"] = int(report.get("tools", 0)) + 1;
			}
			report["resources"] = true;
		}
		if (server_caps.has("prompts")) {
			const String list_name = "mcp." + server_name + ".list_prompts";
			if (p_registry->find(StringName(list_name)) == nullptr) {
				ToolDef def;
				def.name = StringName(list_name);
				def.summary = "[MCP:" + server_name + "] List prompts exposed by this server.";
				def.capability = "mcp.read";
				def.tier = "T1";
				def.parallel_safe = true;
				Dictionary schema;
				schema["type"] = "object";
				schema["properties"] = Dictionary();
				def.schema = schema;
				def.passthrough_args = true;
				McpClient *captured = client;
				def.handler = [captured](ToolContext &) {
					return captured->list_prompts();
				};
				p_registry->add(def);
				report["tools"] = int(report.get("tools", 0)) + 1;
			}
			const String get_name = "mcp." + server_name + ".get_prompt";
			if (p_registry->find(StringName(get_name)) == nullptr) {
				ToolDef def;
				def.name = StringName(get_name);
				def.summary = "[MCP:" + server_name + "] Render a named prompt with arguments.";
				def.capability = "mcp.read";
				def.tier = "T1";
				def.parallel_safe = true;
				Dictionary schema;
				schema["type"] = "object";
				Dictionary properties;
				Dictionary name_prop;
				name_prop["type"] = "string";
				properties["name"] = name_prop;
				Dictionary args_prop;
				args_prop["type"] = "object";
				args_prop["additionalProperties"] = true;
				properties["arguments"] = args_prop;
				schema["properties"] = properties;
				Array required;
				required.push_back("name");
				schema["required"] = required;
				def.schema = schema;
				def.passthrough_args = true;
				McpClient *captured = client;
				def.handler = [captured](ToolContext &p_context) {
					return captured->get_prompt(String(p_context.args.get("name", "")), p_context.args.get("arguments", Dictionary()));
				};
				p_registry->add(def);
				report["tools"] = int(report.get("tools", 0)) + 1;
			}
			report["prompts"] = true;
		}
		statuses.push_back(client->status());
	}
	report["servers"] = statuses;
	report["errors"] = errors;
	return report;
}

} // namespace agent
