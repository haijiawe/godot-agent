#include "playbook/playbook_tools.h"

#include "agent_host.h"
#include "playbook/playbook_scan.h"

namespace agent {

namespace {

// A body is procedure text, not a data dump: 60k characters is roughly fifteen
// thousand tokens, which is already the largest single block worth spending on
// advice. Beyond that the playbook is a book, and a book has to be split.
constexpr int MAX_BODY_CHARS = 60000;

Array _to_array(const Vector<String> &p_list) {
	Array out;
	for (int i = 0; i < p_list.size(); i++) {
		out.push_back(p_list[i]);
	}
	return out;
}

Dictionary _view(const Playbook &p_book) {
	Dictionary out;
	out["name"] = p_book.slug;
	out["title"] = p_book.title;
	out["summary"] = p_book.summary;
	out["when"] = p_book.when;
	out["roles"] = _to_array(p_book.roles);
	out["tools"] = _to_array(p_book.tools);
	out["see"] = _to_array(p_book.see);
	out["source"] = p_book.source;
	out["path"] = p_book.path;
	out["body_bytes"] = p_book.body_bytes;
	return out;
}

PlaybookScan _scan(const ToolContext &p_ctx) {
	return scan_playbooks(default_playbook_roots(p_ctx.host != nullptr ? p_ctx.host->project_root_path() : String()));
}

} // namespace

ToolResult tool_playbook_list(ToolContext &p_ctx) {
	const String role = String(p_ctx.args.get("role", "")).strip_edges();
	const String query = String(p_ctx.args.get("query", "")).strip_edges().to_lower();
	const int limit = CLAMP(int(p_ctx.args.get("limit", 24)), 1, 64);

	const PlaybookScan scan = _scan(p_ctx);
	Array rows;
	for (int i = 0; i < scan.books.size() && rows.size() < limit; i++) {
		const Playbook &book = scan.books[i];
		if (!role.is_empty() && !book.roles.is_empty()) {
			bool matches = false;
			for (int j = 0; j < book.roles.size(); j++) {
				if (book.roles[j] == role) {
					matches = true;
					break;
				}
			}
			if (!matches) {
				continue;
			}
		}
		if (!query.is_empty()) {
			const String haystack = (book.slug + " " + book.title + " " + book.summary + " " + book.when).to_lower();
			if (!haystack.contains(query)) {
				continue;
			}
		}
		rows.push_back(_view(book));
	}

	Dictionary data;
	data["ok"] = true;
	data["count"] = rows.size();
	data["total"] = scan.books.size();
	data["playbooks"] = rows;
	data["problems"] = _to_array(scan.problems);
	data["overrides"] = _to_array(scan.overrides);
	data["roots"] = _to_array(default_playbook_roots(p_ctx.host != nullptr ? p_ctx.host->project_root_path() : String()));
	if (rows.is_empty()) {
		data["note"] = "no playbook matches; call playbook.list without filters to see the shipped set";
	}
	return ToolResult::success(data);
}

ToolResult tool_playbook_load(ToolContext &p_ctx) {
	const String name = String(p_ctx.args.get("name", "")).strip_edges();
	if (name.is_empty()) {
		return ToolResult::failure("bad_args", "name is required, e.g. \"scene-authoring\"");
	}
	const PlaybookScan scan = _scan(p_ctx);
	const Playbook *book = find_playbook(scan, name);
	if (book == nullptr) {
		Array available;
		for (int i = 0; i < scan.books.size(); i++) {
			available.push_back(scan.books[i].slug);
		}
		Dictionary data;
		data["ok"] = false;
		data["available"] = available;
		ToolResult result = ToolResult::failure("unknown_playbook", vformat("no playbook named \"%s\"; call playbook.list to see the index", name));
		result.data = data;
		return result;
	}

	String error;
	String body = load_playbook_body(*book, error);
	if (!error.is_empty()) {
		return ToolResult::failure("unreadable", error);
	}
	Dictionary data = _view(*book);
	data["ok"] = true;
	data["body"] = body;
	Array warnings;
	if (body.length() > MAX_BODY_CHARS) {
		body = body.substr(0, MAX_BODY_CHARS) + "\n… [truncated]";
		warnings.push_back(vformat("body truncated to %d characters; read the file directly for the rest", MAX_BODY_CHARS));
		data["body"] = body;
	}
	return ToolResult::success(data, warnings);
}

ToolResult tool_playbook_check(ToolContext &p_ctx) {
	const String name = String(p_ctx.args.get("name", "")).strip_edges();
	const PlaybookScan scan = _scan(p_ctx);
	if (!name.is_empty() && find_playbook(scan, name) == nullptr) {
		return ToolResult::failure("unknown_playbook", vformat("no playbook named \"%s\"", name));
	}

	const bool policy_loaded = p_ctx.host != nullptr && p_ctx.host->get_team_policy().is_loaded();
	Array problems;
	Array role_warnings;
	Array checked;
	int unknown_tools = 0;
	int unknown_roles = 0;
	for (int i = 0; i < scan.books.size(); i++) {
		const Playbook &book = scan.books[i];
		if (!name.is_empty() && book.slug != name) {
			continue;
		}
		checked.push_back(book.slug);
		for (int j = 0; j < book.tools.size(); j++) {
			// The registry is the only authority on what exists. A playbook that
			// names a tool the editor does not register teaches the model to call
			// something that will fail, which is worse than having no playbook.
			if (p_ctx.host == nullptr || !p_ctx.host->has_registered_tool(book.tools[j])) {
				unknown_tools++;
				Dictionary row;
				row["playbook"] = book.slug;
				row["kind"] = "unknown_tool";
				row["value"] = book.tools[j];
				row["fix"] = "register the tool or remove it from the playbook's tools: line";
				problems.push_back(row);
			}
		}
		if (policy_loaded) {
			for (int j = 0; j < book.roles.size(); j++) {
				if (!p_ctx.host->get_team_policy().has_role(book.roles[j])) {
					unknown_roles++;
					Dictionary row;
					row["playbook"] = book.slug;
					row["kind"] = "unknown_role";
					row["value"] = book.roles[j];
					row["fix"] = "the active preset does not define this role; the playbook still applies, use playbook.list role= to filter";
					role_warnings.push_back(row);
				}
			}
		}
	}

	Array scan_problems = _to_array(scan.problems);
	Dictionary data;
	// Checking one playbook answers a question about that playbook, so an
	// unrelated broken file elsewhere in the tree does not make the answer "no".
	// Checking everything does include them: that is the whole-tree verdict.
	data["ok"] = problems.is_empty() && (name.is_empty() ? scan_problems.is_empty() : true);
	data["checked"] = checked;
	data["problems"] = problems;
	// A role name belongs to a preset, and presets legitimately differ, so a name
	// the current policy does not define is reported but does not fail the check.
	// A tool name belongs to the build, and there is no such legitimate variance.
	data["role_warnings"] = role_warnings;
	data["scan_problems"] = scan_problems;
	data["unknown_tools"] = unknown_tools;
	data["unknown_roles"] = unknown_roles;
	data["roles_verified"] = policy_loaded;
	if (!policy_loaded) {
		// Not a pass: without a policy there is nothing to compare against, and the
		// answer says so instead of reporting a clean bill of health.
		data["note"] = "no team policy is loaded, so role names were not verified";
	}
	return ToolResult::success(data);
}

} // namespace agent