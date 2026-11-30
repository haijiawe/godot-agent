#include "workspace/workspace_read.h"

#include "agent_host.h"
#include "core/math/math_funcs.h"
#include "workspace/text.h"
#include "workspace/workspace_util.h"

namespace agent {

ToolResult tool_workspace_read(ToolContext &p_ctx) {
	const String path = p_ctx.args["path"];
	const int64_t offset = p_ctx.args.has("offset") ? int64_t(p_ctx.args["offset"]) : 0;
	const int64_t limit = p_ctx.args.has("limit") ? int64_t(p_ctx.args["limit"]) : 12000;

	const PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(path);
	if (!resolved.ok) {
		return ToolResult::failure(resolved.error_code, resolved.error_message, Dictionary());
	}
	TextFile file;
	String code;
	String message;
	if (!read_text_file(resolved.absolute, 4 * 1024 * 1024, file, code, message)) {
		return ToolResult::failure(code, message);
	}

	const int64_t total_chars = file.text.length();
	if (offset < 0 || offset > total_chars) {
		Dictionary d;
		d["path"] = resolved.logical;
		d["total_chars"] = total_chars;
		return ToolResult::failure("invalid_params", "offset is beyond the end of the file", d);
	}
	const int64_t take = MIN(limit, total_chars - offset);
	const bool truncated = offset + take < total_chars;
	Dictionary data;
	data["path"] = resolved.logical;
	data["text"] = file.text.substr(int(offset), int(take));
	data["offset"] = offset;
	data["next_offset"] = offset + take;
	data["truncated"] = truncated;
	data["bytes"] = int64_t(file.bytes.size());
	data["total_chars"] = total_chars;
	data["sha256"] = workspace_util::sha256_hex(file.bytes);
	data["encoding"] = file.bom ? "utf-8-bom" : "utf-8";
	return ToolResult::success(data);
}

} // namespace agent
