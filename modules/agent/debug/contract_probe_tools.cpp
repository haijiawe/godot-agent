/**************************************************************************/
/*  contract_probe_tools.cpp                                              */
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

#include "agent_host.h"
#include "register_tools.h"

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
		def.
			requires
		= { "git.write" };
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
		def.
			requires
		= { "workspace.read" };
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
