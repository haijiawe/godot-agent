#pragma once

#include "../core/capability.h"
#include "../core/tool.h"
#include "../workspace/patch.h"
#include "tests/test_macros.h"

namespace TestAgent {

static agent::ToolDef make_tool(const StringName &p_name, const String &p_capability, const String &p_tier, const Vector<String> &p_requires = Vector<String>()) {
	agent::ToolDef def;
	def.name = p_name;
	def.capability = p_capability;
	def.tier = p_tier;
	def.requires = p_requires;
	return def;
}

TEST_CASE("[Agent][Capability] tier masks and effective tier") {
	using namespace agent;

	CHECK(CapabilitySet::tier_rank("read-only") == 1);
	CHECK(CapabilitySet::tier_rank("T2") == 2);
	CHECK(CapabilitySet::tier_rank("danger") == 3);
	CHECK(CapabilitySet::tier_rank("full") == 4);
	CHECK(CapabilitySet::tier_rank("bogus") == 0);

	CHECK(CapabilitySet::effective_tier_rank("full", "read-only") == 1);
	CHECK(CapabilitySet::effective_tier_rank("danger", "write") == 2);
	CHECK(CapabilitySet::effective_tier_rank("T1", "T3") == 1);
	CHECK(CapabilitySet::effective_tier_rank("bogus", "danger") == 0);

	const CapabilitySet read_only = CapabilitySet::read_only();
	CHECK(read_only.has(Capability::WORKSPACE_READ));
	CHECK_FALSE(read_only.has(Capability::WORKSPACE_WRITE));
	CHECK(read_only.names().size() == 6);

	const CapabilitySet write = CapabilitySet::write();
	CHECK(write.has(Capability::WORKSPACE_WRITE));
	CHECK_FALSE(write.has(Capability::RUNTIME_CONTROL));
	CHECK(write.names().size() == 10);

	const CapabilitySet danger = CapabilitySet::danger();
	CHECK(danger.has(Capability::RUNTIME_CONTROL));
	CHECK(danger.has(Capability::GIT_WRITE));
	CHECK(danger.names().size() == 12);

	const CapabilitySet full = CapabilitySet::full();
	CHECK(full.has_all(Vector<String>{ "workspace.read", "workspace.write", "runtime.control", "git.write" }));
	CHECK(full.names().size() == 12);

	const CapabilitySet overlap = read_only.intersect(write);
	CHECK(overlap.has(Capability::WORKSPACE_READ));
	CHECK_FALSE(overlap.has(Capability::WORKSPACE_WRITE));
	CHECK(overlap.names().size() == 6);
}

TEST_CASE("[Agent][Capability] tool visibility gates tier, capability and requires") {
	using namespace agent;

	const ToolDef patch = make_tool("workspace.apply_patch", "workspace.write", "T2", Vector<String>{ "workspace.read" });
	CHECK_FALSE(tool_visible(CapabilitySet::read_only(), 1, patch));
	CHECK_FALSE(tool_visible(CapabilitySet::read_only(), 2, patch));
	CHECK_FALSE(tool_visible(CapabilitySet::write(), 1, patch));
	CHECK(tool_visible(CapabilitySet::write(), 2, patch));

	const ToolDef runtime = make_tool("runtime.run", "runtime.control", "T3");
	CHECK_FALSE(tool_visible(CapabilitySet::write(), 2, runtime));
	CHECK(tool_visible(CapabilitySet::danger(), 3, runtime));

	const ToolDef needs_git = make_tool("workspace.read", "workspace.read", "T1", Vector<String>{ "git.write" });
	CHECK_FALSE(tool_visible(CapabilitySet::read_only(), 1, needs_git));
	CHECK(tool_visible(CapabilitySet::danger(), 1, needs_git));

	ToolDef editor_mutate = make_tool("scene.mutate", "scene.write", "T2");
	editor_mutate.editor_only = true;
	CHECK_FALSE(tool_visible(CapabilitySet::write(), 2, editor_mutate, false));
	CHECK(tool_visible(CapabilitySet::write(), 2, editor_mutate, true));
}

TEST_CASE("[Agent][Tool] validate_args converges defaults, numbers and string arrays") {
	using namespace agent;

	ToolDef def;
	def.name = "test.args";
	def.capability = "workspace.read";
	def.tier = "T1";

	ParamSpec query("query", ParamType::STRING, true);
	ParamSpec limit("limit", ParamType::INT, false);
	limit = limit.with_default(3).with_range(1, 5);
	ParamSpec paths("paths", ParamType::ARRAY_STRING, false);
	paths = paths.with_default(Array());
	ParamSpec dry_run("dry_run", ParamType::BOOL, false);
	dry_run = dry_run.with_default(false);
	ParamSpec operations("operations", ParamType::ARRAY, false);
	operations = operations.with_default(Array());
	def.params.push_back(query);
	def.params.push_back(limit);
	def.params.push_back(paths);
	def.params.push_back(dry_run);
	def.params.push_back(operations);

	ToolRegistry registry;
	Dictionary validated;
	String param;
	String expected;
	String got;
	String reason;

	Dictionary args;
	args["query"] = "needle";
	CHECK(registry.validate_args(def, args, validated, param, expected, got, reason));
	CHECK(validated.has("query"));
	CHECK(validated["limit"].get_type() == Variant::INT);
	CHECK(int64_t(validated["limit"]) == 3);
	CHECK(validated["paths"].get_type() == Variant::ARRAY);
	CHECK(Array(validated["paths"]).is_empty());
	CHECK(validated["dry_run"].get_type() == Variant::BOOL);
	CHECK_FALSE(bool(validated["dry_run"]));

	args["limit"] = 2.0;
	CHECK(registry.validate_args(def, args, validated, param, expected, got, reason));
	CHECK(validated["limit"].get_type() == Variant::INT);
	CHECK(int64_t(validated["limit"]) == 2);

	args["limit"] = 2;
	PackedStringArray packed;
	packed.push_back("a.txt");
	packed.push_back("b.txt");
	args["paths"] = packed;
	CHECK(registry.validate_args(def, args, validated, param, expected, got, reason));
	CHECK(Array(validated["paths"]).size() == 2);
	CHECK(String(Array(validated["paths"])[0]) == "a.txt");
	CHECK(String(Array(validated["paths"])[1]) == "b.txt");
	CHECK(Array(validated["operations"]).is_empty());

	Array operation_list;
	Dictionary create_op;
	create_op["op"] = "create";
	operation_list.push_back(create_op);
	args["operations"] = operation_list;
	CHECK(registry.validate_args(def, args, validated, param, expected, got, reason));
	CHECK(Array(validated["operations"]).size() == 1);
	CHECK(String(Dictionary(Array(validated["operations"])[0]).get("op", "")) == "create");

	args["operations"] = "not-an-array";
	CHECK_FALSE(registry.validate_args(def, args, validated, param, expected, got, reason));
	CHECK(param == "operations");
	CHECK(expected == "array");
	args["operations"] = operation_list;

	args["limit"] = 2.5;
	CHECK_FALSE(registry.validate_args(def, args, validated, param, expected, got, reason));
	CHECK(param == "limit");
	CHECK(reason == "expected integer");

	args["limit"] = 6;
	CHECK_FALSE(registry.validate_args(def, args, validated, param, expected, got, reason));
	CHECK(param == "limit");
	CHECK(reason == "integer outside allowed range");

	args["limit"] = 2;
	args["extra"] = true;
	CHECK_FALSE(registry.validate_args(def, args, validated, param, expected, got, reason));
	CHECK(param == "extra");
	CHECK(reason == "unknown argument");

	Dictionary missing;
	CHECK_FALSE(registry.validate_args(def, missing, validated, param, expected, got, reason));
	CHECK(param == "query");
	CHECK(got == "missing");

	Dictionary wrong_type;
	wrong_type["query"] = 42;
	CHECK_FALSE(registry.validate_args(def, wrong_type, validated, param, expected, got, reason));
	CHECK(param == "query");
	CHECK(expected == "string");
	CHECK(got == "int");

	Dictionary bad_array;
	bad_array["query"] = "needle";
	Array mixed;
	mixed.push_back(1);
	bad_array["paths"] = mixed;
	CHECK_FALSE(registry.validate_args(def, bad_array, validated, param, expected, got, reason));
	CHECK(param == "paths");
	CHECK(expected == "array<string>");

	Dictionary explicit_null;
	explicit_null["query"] = Variant();
	CHECK_FALSE(registry.validate_args(def, explicit_null, validated, param, expected, got, reason));
	CHECK(param == "query");
	CHECK(got == "missing");
}

TEST_CASE("[Agent][Tool] args digest is stable across key order and float normalization") {
	using namespace agent;

	Dictionary first;
	first["beta"] = 2.0;
	first["alpha"] = 1;

	Dictionary second;
	second["alpha"] = 1;
	second["beta"] = 2;

	const String digest = args_digest(first);
	CHECK(digest == args_digest(second));
	CHECK(digest.length() == 64);

	Dictionary changed = first.duplicate();
	changed["beta"] = 3;
	CHECK(digest != args_digest(changed));

	Array floats;
	floats.push_back(1.0);
	Array ints;
	ints.push_back(1);
	Dictionary nested_float;
	nested_float["items"] = floats;
	Dictionary nested_int;
	nested_int["items"] = ints;
	CHECK(args_digest(nested_float) == args_digest(nested_int));
}

TEST_CASE("[Agent][Patch] line splitting and unified diff parsing") {
	using namespace agent;

	Vector<String> lines;
	bool final_newline = false;
	CHECK(split_text_lines("alpha\r\nbeta\n", lines, final_newline));
	CHECK(lines.size() == 2);
	CHECK(lines[0] == "alpha");
	CHECK(lines[1] == "beta");
	CHECK(final_newline);
	CHECK(join_lines(lines, true) == "alpha\nbeta\n");

	CHECK(split_text_lines("alpha\nbeta", lines, final_newline));
	CHECK(lines.size() == 2);
	CHECK_FALSE(final_newline);
	CHECK(join_lines(lines, false) == "alpha\nbeta");

	const String patch =
			"diff --git a/notes.txt b/notes.txt\n"
			"--- a/notes.txt\n"
			"+++ b/notes.txt\n"
			"@@ -1,2 +1,2 @@\n"
			" alpha\n"
			"-beta\n"
			"+gamma\n";

	PatchParseResult parsed;
	CHECK(parse_unified_diff(patch, parsed));
	CHECK(parsed.ok);
	CHECK(parsed.files.size() == 1);
	const PatchFile &file = parsed.files[0];
	CHECK(file.target_path == "notes.txt");
	CHECK(file.added == 1);
	CHECK(file.removed == 1);
	CHECK(file.hunks.size() == 1);
	CHECK(file.hunks[0].old_start == 1);
	CHECK(file.hunks[0].old_count == 2);
	CHECK(file.hunks[0].new_start == 1);
	CHECK(file.hunks[0].new_count == 2);
	CHECK(file.hunks[0].lines.size() == 3);

	PatchParseResult empty;
	CHECK_FALSE(parse_unified_diff(String(), empty));
	CHECK(empty.code == "invalid_patch");

	PatchParseResult rename;
	CHECK_FALSE(parse_unified_diff("--- a/old.txt\n+++ b/new.txt\n@@ -1 +1 @@\n-old\n+new\n", rename));
	CHECK(rename.code == "invalid_patch");
	CHECK(rename.message.contains("renames are not supported"));
}

} // namespace TestAgent
