#include "register_tools.h"

#include "agent_host.h"
#include "core/errors.h"

namespace agent {

// Contract-probe tools are registered only when --agent-contract-probe is set.
// They are not part of the product tool surface; they exist so the G1 acceptance
// probe can exercise `requires[]` and the serial-write lock through the real ABI.

static ToolResult tool_probe_requires_git(ToolContext &p_ctx) {
	Dictionary data;
	data["session_id"] = p_ctx.session_id;
	data["requires"] = "git.write";
	return ToolResult::success(data);
}

static ToolResult tool_probe_reenter_write(ToolContext &p_ctx) {
	const bool nested = p_ctx.args.get("nested", false);
	if (nested) {
		Dictionary data;
		data["nested"] = true;
		return ToolResult::success(data);
	}
	Dictionary inner_args;
	inner_args["nested"] = true;
	Dictionary options;
	options["dry_run"] = false;
	const Dictionary inner = p_ctx.host->call_tool_ex(p_ctx.session_id, "probe.reenter_write", inner_args, options);
	const String code = inner.get("code", "");
	Dictionary data;
	data["inner_code"] = code;
	data["inner"] = inner;
	if (code == err::BUSY) {
		return ToolResult::failure(err::BUSY, "nested write was rejected by the session write lock", data);
	}
	return ToolResult::success(data);
}

void register_probe_tools(ToolRegistry &r_registry) {
	{
		ToolDef def;
		def.name = "probe.requires_git";
		def.summary = "Contract probe: visible only when git.write is also granted";
		def.capability = "workspace.read";
		def.requires = { "git.write" };
		def.tier = "T1";
		def.thread = "main";
		def.fn = tool_probe_requires_git;
		r_registry.add(def);
	}
	{
		ToolDef def;
		def.name = "probe.reenter_write";
		def.summary = "Contract probe: re-enter a write tool to exercise the busy path";
		def.capability = "workspace.write";
		def.requires = { "workspace.read" };
		def.tier = "T2";
		def.dry_run = false;
		def.thread = "main";
		def.params = {
			ParamSpec("nested", ParamType::BOOL, false).with_default(false),
		};
		def.fn = tool_probe_reenter_write;
		r_registry.add(def);
	}
}

} // namespace agent
