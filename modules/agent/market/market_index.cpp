#include "market/market_index.h"

#include "core/io/json.h"

namespace agent {

namespace {

bool _read_str(const Dictionary &p_dict, const char *p_key, String &r_out, bool p_required, const String &p_context, String &r_error) {
	const String value = String(p_dict.get(p_key, "")).strip_edges();
	if (value.is_empty() && p_required) {
		r_error = p_context + " has no " + String(p_key);
		return false;
	}
	r_out = value;
	return true;
}

bool _sha256_looks_real(const String &p_value) {
	if (p_value.length() != 64) {
		return false;
	}
	for (int i = 0; i < p_value.length(); i++) {
		const char32_t c = p_value[i];
		const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
		if (!hex) {
			return false;
		}
	}
	return true;
}

} // namespace

int market_compare_versions(const String &p_left, const String &p_right) {
	const Vector<String> left = p_left.split(".");
	const Vector<String> right = p_right.split(".");
	const int count = MAX(left.size(), right.size());
	for (int i = 0; i < count; i++) {
		const String a = i < left.size() ? left[i] : String("0");
		const String b = i < right.size() ? right[i] : String("0");
		if (a.is_valid_int() && b.is_valid_int()) {
			const int64_t na = a.to_int();
			const int64_t nb = b.to_int();
			if (na != nb) {
				return na < nb ? -1 : 1;
			}
			continue;
		}
		// "1.2.0-rc1" is not arithmetic; fall back to a plain compare so the
		// ordering is at least total and stable.
		const int cmp = a.naturalnocasecmp_to(b);
		if (cmp != 0) {
			return cmp < 0 ? -1 : 1;
		}
	}
	return 0;
}

MarketIndex market_parse_index(const String &p_text) {
	MarketIndex index;
	JSON json;
	if (json.parse(p_text) != OK) {
		index.error = "the index is not JSON: " + json.get_error_message() + " at line " + itos(json.get_error_line());
		return index;
	}
	const Variant root = json.get_data();
	if (root.get_type() != Variant::DICTIONARY) {
		index.error = "the index root is not an object";
		return index;
	}
	const Dictionary dict = root;
	index.name = String(dict.get("name", "")).strip_edges();
	const Variant raw = dict.get("packages", Array());
	if (raw.get_type() != Variant::ARRAY) {
		index.error = "`packages` is not an array";
		return index;
	}
	const Array rows = raw;
	for (int i = 0; i < rows.size(); i++) {
		if (rows[i].get_type() != Variant::DICTIONARY) {
			index.error = "package " + itos(i) + " is not an object";
			return index;
		}
		const Dictionary row = rows[i];
		const String context = "package " + itos(i);
		MarketEntry entry;
		if (!_read_str(row, "id", entry.id, true, context, index.error) ||
				!_read_str(row, "version", entry.version, true, context, index.error) ||
				!_read_str(row, "url", entry.url, true, context, index.error) ||
				!_read_str(row, "sha256", entry.sha256, true, context, index.error)) {
			return index;
		}
		if (!entry.url.begins_with("http://") && !entry.url.begins_with("https://")) {
			index.error = context + " has a url that is not http(s): " + entry.url;
			return index;
		}
		if (!_sha256_looks_real(entry.sha256)) {
			index.error = context + " has a sha256 that is not 64 hex characters";
			return index;
		}
		entry.sha256 = entry.sha256.to_lower();
		entry.description = String(row.get("description", "")).strip_edges();
		entry.kind = String(row.get("kind", "")).strip_edges();
		if (row.has("size")) {
			entry.size = int64_t(row.get("size", -1));
		}
		index.packages.push_back(entry);
	}
	index.ok = true;
	return index;
}

Vector<MarketEntry> market_versions(const MarketIndex &p_index, const String &p_id) {
	Vector<MarketEntry> out;
	for (int i = 0; i < p_index.packages.size(); i++) {
		if (p_index.packages[i].id != p_id) {
			continue;
		}
		// Newest first, insertion sorted: an index has tens of rows, not thousands.
		int at = out.size();
		while (at > 0 && market_compare_versions(out[at - 1].version, p_index.packages[i].version) < 0) {
			at--;
		}
		out.insert(at, p_index.packages[i]);
	}
	return out;
}

bool market_latest(const MarketIndex &p_index, const String &p_id, MarketEntry &r_entry) {
	if (p_id.is_empty()) {
		return false;
	}
	const Vector<MarketEntry> versions = market_versions(p_index, p_id);
	if (versions.is_empty()) {
		return false;
	}
	r_entry = versions[0];
	return true;
}

Vector<MarketEntry> market_search(const MarketIndex &p_index, const String &p_query, int p_limit) {
	Vector<MarketEntry> out;
	const String needle = p_query.strip_edges().to_lower();
	const int limit = p_limit <= 0 ? 20 : p_limit;
	// One row per id: a search result is a choice of package, and its versions
	// are an install-time detail.
	Vector<String> seen;
	for (int i = 0; i < p_index.packages.size(); i++) {
		const MarketEntry &entry = p_index.packages[i];
		if (!needle.is_empty()) {
			const bool hit = entry.id.to_lower().contains(needle) ||
					entry.description.to_lower().contains(needle) ||
					entry.kind.to_lower().contains(needle);
			if (!hit) {
				continue;
			}
		}
		if (seen.has(entry.id)) {
			continue;
		}
		seen.push_back(entry.id);
		MarketEntry latest;
		if (market_latest(p_index, entry.id, latest)) {
			out.push_back(latest);
		}
		if (out.size() >= limit) {
			break;
		}
	}
	return out;
}

} // namespace agent