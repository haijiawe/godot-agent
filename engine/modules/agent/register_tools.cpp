#include "register_tools.h"

#include "runtime/runtime_tool.h"
#include "scene/scene_query.h"
#include "workspace/diagnostics.h"
#include "workspace/patch_tool.h"
#include "workspace/workspace_read.h"

namespace agent {

void register_g0_tools(ToolRegistry &r_registry) {
	{
		ToolDef def;
		def.name = "workspace.read";
		def.summary = "Read a UTF-8 project file inside the sandbox";
		def.capability = "workspace.read";
		def.tier = "T1";
		def.thread = "main";
		def.params = {
			ParamSpec("path", ParamType::STRING, true),
			ParamSpec("offset", ParamType::INT).with_default(0).with_range(0, 1 << 30),
			ParamSpec("limit", ParamType::INT).with_default(12000).with_range(1, 64000),
		};
		def.fn = tool_workspace_read;
		r_registry.add(def);
	}
	{
		ToolDef def;
		def.name = "workspace.apply_patch";
		def.summary = "Apply a unified diff atomically inside the project sandbox";
		def.capability = "workspace.write";
		def.requires = { "workspace.read" };
		def.tier = "T2";
		def.dry_run = true;
		def.requires_confirmation = true;
		def.thread = "main";
		def.params = {
			ParamSpec("patch", ParamType::STRING, true),
			ParamSpec("dry_run", ParamType::BOOL, false).with_default(true),
			ParamSpec("base_hashes", ParamType::OBJECT, false),
		};
		def.fn = tool_workspace_apply_patch;
		r_registry.add(def);
	}
	{
		ToolDef def;
		def.name = "workspace.diagnostics";
		def.summary = "Parse GDScript files and return static diagnostics";
		def.capability = "workspace.read";
		def.tier = "T1";
		def.thread = "main";
		def.params = {
			ParamSpec("paths", ParamType::ARRAY_STRING, false).with_default(Array()),
		};
		def.fn = tool_workspace_diagnostics;
		r_registry.add(def);
	}
	{
		ToolDef def;
		def.name = "scene.query";
		def.summary = "Read a node tree from the edited scene or a PackedScene";
		def.capability = "scene.read";
		def.tier = "T1";
		def.thread = "main";
		def.params = {
			ParamSpec("root", ParamType::STRING, false),
			ParamSpec("depth", ParamType::INT).with_default(2).with_range(0, 8),
			ParamSpec("include_properties", ParamType::BOOL).with_default(false),
			ParamSpec("scene_path", ParamType::STRING, false),
		};
		def.fn = tool_scene_query;
		r_registry.add(def);
	}
	{
		ToolDef def;
		def.name = "runtime.run";
		def.summary = "Start, query, capture or stop a separate Godot game process";
		def.capability = "runtime.control";
		def.requires = { "runtime.read" };
		def.tier = "T3";
		def.async = true;
		def.thread = "main";
		def.params = {
			ParamSpec("action", ParamType::STRING, true),
			ParamSpec("scene", ParamType::STRING, false),
			ParamSpec("timeout_ms", ParamType::INT, false).with_default(30000).with_range(1000, 600000),
			ParamSpec("run_id", ParamType::STRING, false),
			ParamSpec("capture", ParamType::BOOL, false).with_default(false),
			ParamSpec("stop", ParamType::BOOL, false).with_default(false),
			ParamSpec("ready_marker", ParamType::STRING, false).with_default(""),
			ParamSpec("args", ParamType::ARRAY_STRING, false).with_default(Array()),
		};
		def.fn = tool_runtime_run;
		r_registry.add(def);
	}
}

} // namespace agent
