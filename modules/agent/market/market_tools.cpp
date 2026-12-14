#include "market/market_tools.h"

#include "market/market_install.h"
#include "market/market_index.h"
#include "market/market_store.h"

namespace agent {

namespace {

Dictionary _entry_view(const MarketEntry &p_entry) {
	Dictionary out;
	out["id"] = p_entry.id;
	out["version"] = p_entry.version;
	out["description"] = p_entry.description;
	out["kind"] = p_entry.kind;
	out["url"] = p_entry.url;
	out["size"] = p_entry.size;
	out["sha256"] = p_entry.sha256;
	return out;
}

} // namespace

ToolResult tool_market_search(ToolContext &p_ctx) {
	const String source = String(p_ctx.args.get("index", "")).strip_edges();
	const String query = String(p_ctx.args.get("query", "")).strip_edges();
	const int limit = int(p_ctx.args.get("limit", 20));

	MarketIndex index;
	String error;
	if (!market_load_index(source, index, error)) {
		return ToolResult::failure("market_index_failed", error);
	}
	const Vector<MarketEntry> hits = market_search(index, query, limit);
	Array rows;
	for (int i = 0; i < hits.size(); i++) {
		rows.push_back(_entry_view(hits[i]));
	}
	Dictionary data;
	data["ok"] = true;
	data["index"] = source;
	if (!index.name.is_empty()) {
		data["index_name"] = index.name;
	}
	data["count"] = rows.size();
	data["packages"] = rows;
	if (rows.is_empty()) {
		data["note"] = query.is_empty() ? "the index lists no packages" : "no package matches " + query;
	}
	return ToolResult::success(data);
}

ToolResult tool_market_install(ToolContext &p_ctx) {
	const String id = String(p_ctx.args.get("id", "")).strip_edges();
	const String source = String(p_ctx.args.get("index", "")).strip_edges();
	const String version = String(p_ctx.args.get("version", "")).strip_edges();
	const String target = String(p_ctx.args.get("target", "")).strip_edges();
	const bool strip_root = bool(p_ctx.args.get("strip_root", true));
	const int timeout_sec = int(p_ctx.args.get("timeout_sec", 60));

	if (id.is_empty()) {
		return ToolResult::failure("bad_args", "id is required: the package to install");
	}
	if (source.is_empty()) {
		return ToolResult::failure("bad_args", "index is required: the URL or path of the package index");
	}

	MarketIndex index;
	String error;
	if (!market_load_index(source, index, error)) {
		return ToolResult::failure("market_index_failed", error);
	}

	MarketEntry entry;
	bool found = false;
	if (version.is_empty()) {
		found = market_latest(index, id, entry);
	} else {
		const Vector<MarketEntry> versions = market_versions(index, id);
		for (int i = 0; i < versions.size(); i++) {
			if (versions[i].version == version) {
				entry = versions[i];
				found = true;
				break;
			}
		}
	}
	if (!found) {
		Dictionary data;
		data["id"] = id;
		data["requested_version"] = version;
		Array available;
		const Vector<MarketEntry> versions = market_versions(index, id);
		for (int i = 0; i < versions.size(); i++) {
			available.push_back(versions[i].version);
		}
		data["available_versions"] = available;
		return ToolResult::failure("market_not_found",
				version.is_empty() ? id + " is not in this index" : id + " has no version " + version, data);
	}

	const MarketInstallOutcome outcome = market_install(entry, target, strip_root, timeout_sec);
	Dictionary data;
	data["id"] = outcome.id;
	data["version"] = outcome.version;
	data["target"] = outcome.target;
	data["sha256"] = outcome.sha256;
	data["files"] = outcome.files;
	data["bytes"] = outcome.bytes;
	if (!outcome.ok) {
		data["code"] = outcome.code;
		data["message"] = outcome.message;
		return ToolResult::failure(outcome.code.is_empty() ? String("market_install_failed") : outcome.code, outcome.message, data);
	}
	data["ok"] = true;
	data["written"] = outcome.written;
	data["note"] = "the files are on disk; Godot picks up a new addon on the next filesystem scan";
	return ToolResult::success(data);
}

ToolResult tool_market_list(ToolContext &p_ctx) {
	MarketStore store;
	Vector<MarketInstalled> rows;
	String error;
	if (!store.load(rows, error)) {
		return ToolResult::failure("market_store_failed", error);
	}
	Array out;
	for (int i = 0; i < rows.size(); i++) {
		Dictionary row;
		row["id"] = rows[i].id;
		row["version"] = rows[i].version;
		row["kind"] = rows[i].kind;
		row["target"] = rows[i].target;
		row["source"] = rows[i].source;
		row["sha256"] = rows[i].sha256;
		row["files"] = rows[i].files.size();
		row["bytes"] = rows[i].bytes;
		row["installedAt"] = rows[i].installed_at;
		out.push_back(row);
	}
	Dictionary data;
	data["ok"] = true;
	data["path"] = store.get_path();
	data["count"] = out.size();
	data["packages"] = out;
	if (out.is_empty()) {
		data["note"] = "nothing is installed through the market yet";
	}
	return ToolResult::success(data);
}

ToolResult tool_market_uninstall(ToolContext &p_ctx) {
	const String id = String(p_ctx.args.get("id", "")).strip_edges();
	if (id.is_empty()) {
		return ToolResult::failure("bad_args", "id is required: the package to remove");
	}
	MarketStore store;
	MarketInstalled row;
	bool found = false;
	String error;
	if (!store.get(id, row, found, error)) {
		return ToolResult::failure("market_store_failed", error);
	}
	if (!found) {
		Dictionary data;
		data["id"] = id;
		return ToolResult::failure("market_not_found", "no installed package " + id, data);
	}
	int removed = 0;
	if (!market_uninstall(row, removed, error)) {
		return ToolResult::failure("market_uninstall_failed", error);
	}
	if (!store.forget(id, error)) {
		return ToolResult::failure("market_store_failed", error);
	}
	Dictionary data;
	data["ok"] = true;
	data["id"] = id;
	data["removed"] = removed;
	data["target"] = row.target;
	data["note"] = "only the files this install wrote were deleted";
	return ToolResult::success(data);
}

} // namespace agent