/**************************************************************************/
/*  git_tools.cpp                                                         */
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

#include "workspace/git_tools.h"

#include "agent_host.h"
#include "workspace/git_service.h"

#include "core/path_sandbox.h"
#include "core/tool_args.h"

namespace agent {

namespace {

bool collect_paths(ToolContext &p_ctx, Vector<String> &r_paths, Dictionary &r_error) {
	if (!p_ctx.args.has("paths")) {
		return true;
	}
	const Array paths = p_ctx.args["paths"];
	for (int i = 0; i < paths.size(); i++) {
		const String given = paths[i];
		const PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(given);
		if (!resolved.ok) {
			r_error["path"] = given;
			r_error["reason"] = resolved.error_message;
			return false;
		}
		r_paths.push_back(resolved.logical);
	}
	return true;
}

} // namespace

ToolResult tool_git_checkpoint(ToolContext &p_ctx) {
	Vector<String> paths;
	Dictionary path_error;
	if (!collect_paths(p_ctx, paths, path_error)) {
		return ToolResult::failure("path_denied", "checkpoint path is outside the project sandbox", path_error);
	}
	const String message = ArgsView(p_ctx.args).str("message");
	return p_ctx.host->get_git_service().checkpoint(message, paths, p_ctx.dry_run);
}

ToolResult tool_git_restore(ToolContext &p_ctx) {
	Vector<String> paths;
	Dictionary path_error;
	if (!collect_paths(p_ctx, paths, path_error)) {
		return ToolResult::failure("path_denied", "restore path is outside the project sandbox", path_error);
	}
	const ArgsView args(p_ctx.args);
	const String checkpoint_id = args.str("checkpoint_id");
	const bool force = args.boolean("force");
	return p_ctx.host->get_git_service().restore(checkpoint_id, paths, p_ctx.dry_run, force);
}

ToolResult tool_git_status(ToolContext &p_ctx) {
	return p_ctx.host->get_git_service().status();
}

ToolResult tool_git_diff(ToolContext &p_ctx) {
	Vector<String> paths;
	Dictionary path_error;
	if (!collect_paths(p_ctx, paths, path_error)) {
		return ToolResult::failure("path_denied", "diff path is outside the project sandbox", path_error);
	}
	return p_ctx.host->get_git_service().diff(paths, ArgsView(p_ctx.args).boolean("stat"));
}

ToolResult tool_git_log(ToolContext &p_ctx) {
	const int limit = p_ctx.args.has("limit") ? int(p_ctx.args["limit"]) : 20;
	return p_ctx.host->get_git_service().log(limit);
}

ToolResult tool_git_commit(ToolContext &p_ctx) {
	Vector<String> paths;
	Dictionary path_error;
	if (!collect_paths(p_ctx, paths, path_error)) {
		return ToolResult::failure("path_denied", "commit path is outside the project sandbox", path_error);
	}
	const String message = ArgsView(p_ctx.args).str("message");
	return p_ctx.host->get_git_service().commit(message, paths, p_ctx.dry_run, p_ctx.confirmed);
}

} // namespace agent
