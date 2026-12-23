/**************************************************************************/
/*  mcp_client.h                                                          */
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

// Minimal MCP client for the Agent host. It supports the two transports that
// matter for a local-first editor: newline-delimited JSON over a child process
// stdio pipe, and JSON-RPC over Streamable HTTP (including SSE responses).
//
// MCP tools are registered into the same ToolRegistry as native tools, but they
// carry a closure instead of a static ToolFn. Their inputSchema is passed
// through untouched so nested MCP arguments are not flattened by ParamSpec.

#include "core/io/file_access.h"
#include "core/io/http_client.h"
#include "core/string/ustring.h"
#include "core/tool.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"
#include "core/variant/variant.h"

namespace agent {

class ToolRegistry;

class McpClient {
public:
	McpClient() = default;
	~McpClient();

	// Start the transport, run initialize + tools/list, and return the remote
	// tool definitions. `p_config` follows either the array form or the
	// Claude-Desktop `mcpServers` map normalized by McpManager.
	bool start(const Dictionary &p_config);
	void stop();
	bool is_running() const { return running; }
	Array tools() const { return remote_tools; }
	Dictionary status() const;
	String get_name() const { return name; }
	String get_last_error() const { return last_error; }
	ToolResult call_tool(const String &p_remote_name, const Dictionary &p_args);
	// MCP resources/prompts are exposed as read-only agent tools because the
	// model only understands tools; the client keeps the real MCP method names.
	ToolResult list_resources();
	ToolResult read_resource(const String &p_uri);
	ToolResult list_prompts();
	ToolResult get_prompt(const String &p_name, const Dictionary &p_arguments);
	Dictionary get_capabilities() const { return server_capabilities; }

private:
	bool _start_stdio();
	bool _start_http();
	void _stop_stdio();
	Dictionary _request(const String &p_method, const Dictionary &p_params, int p_timeout_ms = 30000);
	bool _send_stdio(const Dictionary &p_message);
	void _drain_stdio_stderr();
	Dictionary _read_stdio_response(int64_t p_id, uint64_t p_deadline_ms);
	Dictionary _http_request(const Dictionary &p_message, int p_timeout_ms);
	Dictionary _parse_http_body(const String &p_body, int64_t p_id);
	ToolResult _meta_tool(const String &p_method, const Dictionary &p_params);
	static Dictionary _parse_line(const String &p_line, int64_t p_id);
	static String _schema_or_empty(const Variant &p_schema);

	Dictionary config;
	String name;
	String transport = "stdio";
	String command;
	Vector<String> args;
	Dictionary env;
	String url;
	String session_id;
	Dictionary server_capabilities;
	double timeout_sec = 30.0;
	int64_t pid = -1;
	Ref<FileAccess> stdio;
	Ref<FileAccess> stderr_pipe;
	PackedByteArray read_buffer;
	PackedByteArray stderr_tail;
	int64_t next_id = 1;
	bool running = false;
	String last_error;
	Array remote_tools;
};

class McpManager {
public:
	~McpManager();
	// Load `.agent/mcp.json` from the project root (and user://agent_mcp.json as
	// a project-independent fallback), start servers, and register tools.
	Dictionary load(const String &p_project_root, ToolRegistry *p_registry);
	void stop();
	int client_count() const { return clients.size(); }
	Array status() const;

private:
	Vector<McpClient *> clients;
	// Stopped clients stay alive because their ToolDef closures may still be
	// referenced by a loaded tool list; they answer mcp_not_running instead of
	// dereferencing freed memory after a reload.
	Vector<McpClient *> owned_clients;
};

} // namespace agent
