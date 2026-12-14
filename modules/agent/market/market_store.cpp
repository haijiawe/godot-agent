#include "market/market_store.h"

#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/json.h"

namespace agent {

namespace {

const char *DEFAULT_PATH = "user://agent_market.json";

} // namespace

Dictionary MarketInstalled::to_dict() const {
	Dictionary out;
	out["id"] = id;
	out["version"] = version;
	out["sha256"] = sha256;
	out["source"] = source;
	out["kind"] = kind;
	out["target"] = target;
	out["files"] = files;
	out["installedAt"] = installed_at;
	out["bytes"] = bytes;
	return out;
}

bool MarketInstalled::from_dict(const Dictionary &p_dict, MarketInstalled &r_out, String &r_error) {
	r_out = MarketInstalled();
	r_out.id = String(p_dict.get("id", "")).strip_edges();
	if (r_out.id.is_empty()) {
		r_error = "an installed row without an id cannot be tracked";
		return false;
	}
	r_out.version = String(p_dict.get("version", "")).strip_edges();
	r_out.sha256 = String(p_dict.get("sha256", "")).strip_edges();
	r_out.source = String(p_dict.get("source", "")).strip_edges();
	r_out.kind = String(p_dict.get("kind", "")).strip_edges();
	r_out.target = String(p_dict.get("target", "")).strip_edges();
	r_out.installed_at = int64_t(p_dict.get("installedAt", 0));
	r_out.bytes = int64_t(p_dict.get("bytes", 0));
	const Variant files = p_dict.get("files", Array());
	if (files.get_type() == Variant::ARRAY) {
		r_out.files = files;
	}
	return true;
}

MarketStore::MarketStore(const String &p_path) {
	path = p_path.is_empty() ? String(DEFAULT_PATH) : p_path;
}

bool MarketStore::load(Vector<MarketInstalled> &r_rows, String &r_error) const {
	r_rows.clear();
	if (!FileAccess::exists(path)) {
		// Nothing installed yet is the normal first state.
		return true;
	}
	Ref<FileAccess> file = FileAccess::open(path, FileAccess::READ);
	if (file.is_null()) {
		r_error = "cannot open " + path;
		return false;
	}
	const String text = file->get_as_text();
	// An empty file is a truncated write, not an empty list: reading it as "nothing
	// is installed" would orphan every directory the record was tracking.
	if (text.strip_edges().is_empty()) {
		r_error = path + " is empty, not an install list";
		return false;
	}
	JSON json;
	if (json.parse(text) != OK) {
		r_error = path + " is not an install list: " + json.get_error_message() + " at line " + itos(json.get_error_line());
		return false;
	}
	const Variant root = json.get_data();
	if (root.get_type() != Variant::DICTIONARY) {
		r_error = path + " is not an install list: the root is not an object";
		return false;
	}
	const Variant raw = Dictionary(root).get("packages", Array());
	if (raw.get_type() != Variant::ARRAY) {
		r_error = path + " is not an install list: `packages` is not an array";
		return false;
	}
	const Array rows = raw;
	for (int i = 0; i < rows.size(); i++) {
		if (rows[i].get_type() != Variant::DICTIONARY) {
			r_error = path + " row " + itos(i) + " is not an object";
			return false;
		}
		MarketInstalled row;
		String row_error;
		if (!MarketInstalled::from_dict(rows[i], row, row_error)) {
			r_error = path + " row " + itos(i) + ": " + row_error;
			return false;
		}
		r_rows.push_back(row);
	}
	return true;
}

bool MarketStore::save(const Vector<MarketInstalled> &p_rows, String &r_error) const {
	Array rows;
	for (int i = 0; i < p_rows.size(); i++) {
		rows.push_back(p_rows[i].to_dict());
	}
	Dictionary root;
	root["schema"] = 1;
	root["packages"] = rows;
	String text = JSON::stringify(root, "\t");
	text += "\n";

	const String dir_path = path.get_base_dir();
	const String base = path.get_file();
	const String temp = base + ".tmp";
	{
		Ref<FileAccess> file = FileAccess::open(dir_path.path_join(temp), FileAccess::WRITE);
		if (file.is_null()) {
			r_error = "cannot open " + dir_path.path_join(temp) + " for writing";
			return false;
		}
		file->store_string(text);
		file->flush();
	}
	Ref<DirAccess> dir = DirAccess::open(dir_path);
	if (dir.is_null()) {
		r_error = "cannot open " + dir_path;
		return false;
	}
	if (dir->file_exists(base) && dir->remove(base) != OK) {
		r_error = "cannot replace " + path;
		return false;
	}
	if (dir->rename(temp, base) != OK) {
		dir->remove(temp);
		r_error = "cannot replace " + path;
		return false;
	}
	return true;
}

bool MarketStore::get(const String &p_id, MarketInstalled &r_row, bool &r_found, String &r_error) const {
	r_found = false;
	Vector<MarketInstalled> rows;
	if (!load(rows, r_error)) {
		return false;
	}
	for (int i = 0; i < rows.size(); i++) {
		if (rows[i].id == p_id) {
			r_row = rows[i];
			r_found = true;
			return true;
		}
	}
	return true;
}

bool MarketStore::record(const MarketInstalled &p_row, String &r_error) const {
	if (p_row.id.is_empty()) {
		r_error = "the package id is empty";
		return false;
	}
	Vector<MarketInstalled> rows;
	if (!load(rows, r_error)) {
		return false;
	}
	bool replaced = false;
	for (int i = 0; i < rows.size(); i++) {
		if (rows[i].id == p_row.id) {
			rows.write[i] = p_row;
			replaced = true;
			break;
		}
	}
	if (!replaced) {
		rows.push_back(p_row);
	}
	return save(rows, r_error);
}

bool MarketStore::forget(const String &p_id, String &r_error) const {
	Vector<MarketInstalled> rows;
	if (!load(rows, r_error)) {
		return false;
	}
	Vector<MarketInstalled> kept;
	for (int i = 0; i < rows.size(); i++) {
		if (rows[i].id != p_id) {
			kept.push_back(rows[i]);
		}
	}
	if (kept.size() == rows.size()) {
		r_error = "no installed package " + p_id;
		return false;
	}
	return save(kept, r_error);
}

} // namespace agent