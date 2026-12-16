#pragma once

#include "core/string/string_name.h"
#include "core/string/ustring.h"
#include "core/templates/hash_map.h"
#include "core/templates/local_vector.h"
#include "core/templates/vector.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"
#include "core/variant/variant.h"

#include <cstdint>
#include <functional>
#include <initializer_list>

namespace agent {

class AgentHost;
class CancelToken;
struct CapabilitySet;
struct AgentSession;

enum class ParamType {
	STRING,
	BOOL,
	INT,
	FLOAT,
	ARRAY,
	ARRAY_STRING,
	OBJECT,
	// Accepts any Variant as given: for settings whose value is a string, a number
	// or {"type":"int","value":1920}, the shape is decided by the tool, not the
	// argument schema, so the schema must not reject a scalar up front.
	ANY,
};

struct ParamSpec {
	StringName name;
	ParamType type = ParamType::STRING;
	bool required = false;
	bool has_default = false;
	Variant default_value;

	int64_t min_value = INT64_MIN;
	int64_t max_value = INT64_MAX;
	String description;
	Vector<String> enum_values;

	ParamSpec() = default;
	ParamSpec(const StringName &p_name, ParamType p_type, bool p_required = false) :
			name(p_name), type(p_type), required(p_required) {}

	ParamSpec with_default(const Variant &p_value) {
		has_default = true;
		default_value = p_value;
		return *this;
	}

	ParamSpec with_range(int64_t p_min, int64_t p_max) {
		min_value = p_min;
		max_value = p_max;
		return *this;
	}

	ParamSpec with_description(const String &p_description) {
		description = p_description;
		return *this;
	}

	ParamSpec with_enum(std::initializer_list<const char *> p_values) {
		enum_values.clear();
		for (const char *value : p_values) {
			enum_values.push_back(String::utf8(value));
		}
		return *this;
	}
};

struct ToolCall {
	StringName name;
	Dictionary args;
	String call_id;
	bool dry_run = true;
	bool confirmed = false;
	uint64_t deadline_ms = 0;
};

struct ToolResult {
	bool ok = false;
	String code = "ok";
	String message;
	Dictionary data;
	String call_id;
	uint64_t undo_seq = 0;
	int64_t elapsed_ms = 0;
	Array warnings;

	static ToolResult success(const Dictionary &p_data = Dictionary(), const Array &p_warnings = Array()) {
		ToolResult r;
		r.ok = true;
		r.code = "ok";
		r.data = p_data;
		r.warnings = p_warnings;
		return r;
	}

	static ToolResult failure(const String &p_code, const String &p_message, const Dictionary &p_data = Dictionary()) {
		ToolResult r;
		r.ok = false;
		r.code = p_code;
		r.message = p_message;
		r.data = p_data;
		return r;
	}

	Dictionary to_dictionary() const {
		Dictionary d;
		d["ok"] = ok;
		d["code"] = code;
		d["message"] = message;
		d["data"] = data;
		d["call_id"] = call_id;
		d["undo_seq"] = int64_t(undo_seq);
		d["elapsed_ms"] = elapsed_ms;
		d["warnings"] = warnings;
		return d;
	}
};

struct ToolContext {
	AgentHost *host = nullptr;
	AgentSession *session = nullptr;
	const CancelToken *cancel = nullptr;
	Dictionary args;
	bool dry_run = true;
	bool confirmed = false;
	// G222: LLM-initiated writes go to the session overlay first. Tools that
	// support staging must not touch the project until AgentHost applies it.
	bool stage_writes = false;
	String call_id;
	String session_id;
	String chat_id;
	uint64_t deadline_ms = 0;

	bool is_cancelled() const;
	bool is_past_deadline() const;
};

using ToolFn = ToolResult (*)(ToolContext &);

struct ToolDef {
	StringName name;
	String summary;
	String capability;
	Vector<String> requires;
	String tier = "T1";
	bool undo = false;
	bool dry_run = false;
	bool requires_confirmation = false;
	bool async = false;
	// A tool may opt into a parallel read-only batch. Writes, approvals and
	// editor mutation stay exclusive: the scheduler never parallelizes them.
	bool parallel_safe = false;
	bool editor_only = false;
	String thread = "main";
	Vector<ParamSpec> params;
	ToolFn fn = nullptr;
	// MCP/plugin tools do not share the module's static function-table ABI: a
	// closure carries the server and remote tool name. Exactly one of fn/handler
	// is set for an executable tool.
	std::function<ToolResult(ToolContext &)> handler;
	// Raw JSON Schema for tools whose argument shape cannot be represented by
	// ParamSpec (MCP inputSchema). When passthrough_args is true the registry
	// accepts the model's object as-is; the remote server validates it.
	Dictionary schema;
	bool passthrough_args = false;
};

class ToolRegistry {
	Vector<ToolDef> defs;
	HashMap<StringName, int> index;

public:
	void add(const ToolDef &p_def);
	void remove_prefix(const String &p_prefix);
	// Rewrites the advertised summary of a registered tool. Used by the skill
	// roster so the installed list stays visible in the tool description without
	// re-registering (and without a duplicate-definition error).
	bool set_summary(const StringName &p_name, const String &p_summary);
	const ToolDef *find(const StringName &p_name) const;
	void list_sorted(LocalVector<const ToolDef *> &r_out) const;
	bool validate_args(const ToolDef &p_def, const Dictionary &p_args, Dictionary &r_out, String &r_param, String &r_expected, String &r_got, String &r_reason) const;
};

String param_type_name(ParamType p_type);
bool variant_matches(ParamType p_type, const Variant &p_value);
Variant normalize_json_value(const Variant &p_value);
String args_digest(const Dictionary &p_args);
bool tool_visible(const CapabilitySet &p_capabilities, int p_max_tier, const ToolDef &p_def, bool p_editor_mode = true);
void append_param_json_schema(const Array &p_params, Dictionary &r_properties, Array &r_required,
		bool p_default_description_to_name = false);

} // namespace agent
