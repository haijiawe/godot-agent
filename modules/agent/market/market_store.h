#pragma once

#include "core/string/ustring.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"

namespace agent {

// What was installed, where it came from, and which files belong to it. The file
// list is the point: uninstall deletes exactly those paths and nothing it has to
// guess about.
struct MarketInstalled {
	String id;
	String version;
	String sha256;
	String source;
	String kind;
	// The directory this package owns, e.g. `res://addons/gd_tool`.
	String target;
	// Logical paths of the written files, each under `target`.
	Array files;
	int64_t installed_at = 0;
	int64_t bytes = 0;

	Dictionary to_dict() const;
	static bool from_dict(const Dictionary &p_dict, MarketInstalled &r_out, String &r_error);
};

// `user://agent_market.json`: one JSON file, replaced by rename so a reader never
// sees half a list. Same discipline as the schedule registry, for the same
// reason — this file is the only record that a directory belongs to a package.
class MarketStore {
public:
	explicit MarketStore(const String &p_path = String());

	String get_path() const { return path; }

	bool load(Vector<MarketInstalled> &r_rows, String &r_error) const;
	bool save(const Vector<MarketInstalled> &p_rows, String &r_error) const;
	bool get(const String &p_id, MarketInstalled &r_row, bool &r_found, String &r_error) const;
	// Replaces a row with the same id, or appends it.
	bool record(const MarketInstalled &p_row, String &r_error) const;
	bool forget(const String &p_id, String &r_error) const;

private:
	String path;
};

} // namespace agent