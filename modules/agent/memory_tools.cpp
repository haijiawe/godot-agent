#include "memory_tools.h"

#include "agent_host.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/os/time.h"
#include "core/string/ustring.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"

namespace agent {

namespace {

constexpr int MEMORY_MAX_TEXT = 8000;
constexpr int MEMORY_MAX_FILE = 262144;

// The four files the host injects (AgentHost::design_memory). A name outside
// this list is refused, so the tool can never be used as a general file writer.
const char *MEMORY_FILES[] = { "design.md", "style.md", "assets.toml", "decisions.log", nullptr };

String canonical_name(const String &p_input) {
	String name = p_input.strip_edges().to_lower();
	if (name.is_empty()) {
		return String();
	}
	if (!name.contains(".")) {
		name += name == "decisions" ? ".log" : ".md";
	}
	for (int i = 0; MEMORY_FILES[i] != nullptr; i++) {
		if (name == MEMORY_FILES[i]) {
			return name;
		}
	}
	return String();
}

String file_stub(const String &p_name, const String &p_project) {
	if (p_name == "design.md") {
		return "# " + (p_project.is_empty() ? String("Project") : p_project) + " — design\n\nWhat this game is, who it is for, and the rules the team agreed on.\n";
	}
	if (p_name == "style.md") {
		return "# Style\n\nPalette, typography, spacing and tone. Keep entries short and concrete.\n";
	}
	if (p_name == "assets.toml") {
		return "# Asset naming and import conventions\n";
	}
	return String();
}

String entry_for(const String &p_name, const String &p_text, const String &p_stamp, const String &p_session) {
	if (p_name == "decisions.log") {
		return p_stamp + " | " + p_session + " | " + p_text + "\n";
	}
	String header = "\n\n### " + p_stamp;
	if (!p_session.is_empty()) {
		header += " · " + p_session;
	}
	return header + "\n\n" + p_text + "\n";
}

} // namespace

ToolResult tool_memory_append(ToolContext &p_ctx) {
	const String name = canonical_name(p_ctx.args.has("file") ? String(p_ctx.args["file"]) : String());
	if (name.is_empty()) {
		Dictionary data;
		data["param"] = "file";
		data["expected"] = "design | style | assets | decisions (or design.md / style.md / assets.toml / decisions.log)";
		return ToolResult::failure("invalid_params", "memory.append only writes the four design memory files", data);
	}
	if (!p_ctx.args.has("text") || String(p_ctx.args["text"]).strip_edges().is_empty()) {
		return ToolResult::failure("invalid_params", "memory.append needs text", Dictionary());
	}
	String text = String(p_ctx.args["text"]).strip_edges();
	if (text.length() > MEMORY_MAX_TEXT) {
		Dictionary data;
		data["length"] = text.length();
		data["limit"] = MEMORY_MAX_TEXT;
		return ToolResult::failure("too_large", "memory entry is too long; one decision per call", data);
	}

	const Dictionary memory = p_ctx.host->design_memory();
	const String project = String(p_ctx.host->project_root_path()).get_file();
	const String absolute = String(p_ctx.host->project_root_path()).path_join(".agent").path_join(name);
	const String logical = "res://.agent/" + name;

	String before_text;
	bool before_exists = false;
	bool from_overlay = false;
	if (!p_ctx.session_id.is_empty()) {
		bool exists = false;
		String staged;
		if (p_ctx.host->get_staged_text(p_ctx.session_id, logical, staged, exists)) {
			from_overlay = true;
			before_exists = exists;
			before_text = exists ? staged : String();
		}
	}
	if (!from_overlay) {
		before_exists = FileAccess::exists(absolute);
		if (before_exists) {
			Ref<FileAccess> file = FileAccess::open(absolute, FileAccess::READ);
			if (file.is_null()) {
				Dictionary data;
				data["path"] = logical;
				return ToolResult::failure("precondition_failed", "design memory file could not be read", data);
			}
			if (file->get_length() > MEMORY_MAX_FILE) {
				Dictionary data;
				data["path"] = logical;
				data["limit"] = MEMORY_MAX_FILE;
				return ToolResult::failure("too_large", "design memory file is larger than the append budget", data);
			}
			before_text = file->get_as_utf8_string();
		}
	}

	const String stamp = Time::get_singleton()->get_datetime_string_from_system(false, true);
	String session = p_ctx.session_id;
	if (session.length() > 8) {
		session = session.substr(0, 8);
	}
	const String entry = entry_for(name, text, stamp, session);

	Dictionary data;
	data["file"] = name;
	data["path"] = logical;
	data["chars_before"] = before_text.length();
	data["entry_chars"] = entry.length();
	data["created"] = !before_exists;

	// Writing the same line twice adds nothing and usually means the model lost
	// track of what it already recorded.
	if (before_exists && before_text.contains(text)) {
		data["duplicate"] = true;
		data["written"] = false;
		data["staged"] = false;
		data["chars_after"] = before_text.length();
		data["hint"] = "An identical entry is already in this file; nothing was appended.";
		return ToolResult::success(data);
	}

	String after = before_exists ? before_text : file_stub(name, project);
	if (!after.is_empty() && !after.ends_with("\n")) {
		after += "\n";
	}
	after += entry;
	if (after.length() > MEMORY_MAX_FILE) {
		Dictionary payload;
		payload["path"] = logical;
		payload["limit"] = MEMORY_MAX_FILE;
		payload["chars_after"] = after.length();
		return ToolResult::failure("too_large", "appending would push the design memory past its size limit", payload);
	}
	data["chars_after"] = after.length();
	data["dry_run"] = p_ctx.dry_run;
	if (p_ctx.dry_run) {
		data["entry_preview"] = entry.strip_edges();
		return ToolResult::success(data);
	}

	if (p_ctx.stage_writes && !p_ctx.session_id.is_empty()) {
		String error;
		if (!p_ctx.host->stage_text_file(p_ctx.session_id, logical, absolute,
					before_exists ? before_text : String(), before_exists, false, after, true, false, error)) {
			Dictionary payload;
			payload["path"] = logical;
			payload["reason"] = error;
			return ToolResult::failure("write_failed", error, payload);
		}
		data["staged"] = true;
		data["written"] = false;
		data["pending"] = p_ctx.host->list_staged_files(p_ctx.session_id).size();
		data["next"] = "call changes.keep to write the staged memory entry to disk (changes.revert discards it)";
		return ToolResult::success(data);
	}

	Ref<DirAccess> dir = DirAccess::open(String(p_ctx.host->project_root_path()).path_join(".agent"));
	if (dir.is_null()) {
		const Error made = DirAccess::make_dir_recursive_absolute(String(p_ctx.host->project_root_path()).path_join(".agent"));
		if (made != OK) {
			Dictionary payload;
			payload["path"] = logical;
			payload["error"] = int(made);
			return ToolResult::failure("write_failed", "the .agent directory could not be created", payload);
		}
	}
	Ref<FileAccess> file = FileAccess::open(absolute, FileAccess::WRITE);
	if (file.is_null()) {
		Dictionary payload;
		payload["path"] = logical;
		return ToolResult::failure("write_failed", "design memory file could not be opened for writing", payload);
	}
	file->store_string(after);
	file->flush();
	data["staged"] = false;
	data["written"] = true;
	return ToolResult::success(data);
}

} // namespace agent