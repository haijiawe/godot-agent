#pragma once

#include "core/string/ustring.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"

namespace agent {

class AgentHost;
class LlmAgent;
struct AgentSession;
struct ToolDef;
struct ToolRegistry;

// BridgeService (S2-C3): external bridge surface, game commands, acceptance reports, evidence export and MCP config.
// AgentHost keeps one-line forwards so ClassDB bindings and C++ callers stay unchanged.
class BridgeService {
public:
	explicit BridgeService(AgentHost *p_host) : host(p_host) {}

	bool register_game_command(const StringName &p_name, const Dictionary &p_schema, const Callable &p_handler);
	bool unregister_game_command(const StringName &p_name);
	Array list_game_commands() const;
	Dictionary acceptance_report() const;
	void record_playtest(const Dictionary &p_record);
	Dictionary last_playtest() const;
	Dictionary acceptance_report_for_chat(const String &p_chat_id) const;
	Array describe_game_commands(const String &p_name = String()) const;
	Dictionary call_game_command(const StringName &p_name, const Dictionary &p_args, String &r_code, String &r_message, Array &r_available);
	Dictionary export_execution_evidence(const String &p_chat_id = String());
	String get_tools_json() const;
	Dictionary mcp_status() const;
	Dictionary mcp_reload();
	Dictionary mcp_config_text() const;
	Dictionary mcp_save_config(const String &p_text);

private:
	AgentHost *host = nullptr;
};

} // namespace agent
