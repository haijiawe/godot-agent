#pragma once

#include "core/string/ustring.h"
#include "core/variant/variant.h"
#include "core/variant/array.h"
#include "market/market_index.h"
#include "market/market_store.h"

namespace agent {

// Reads an index from an http(s) URL or from a res:// / user:// path. One entry
// point because the probe, the tool and the CLI all want "an index, from
// wherever it says it is".
bool market_load_index(const String &p_source, MarketIndex &r_index, String &r_error);

// The directory a package may own. Empty means `res://addons/<id>`. Anything
// outside `res://addons/` and `user://agent/market/` is refused: an installer
// that can write anywhere is a remote-write primitive, not a package manager.
bool market_resolve_target(const String &p_target, const String &p_id, String &r_target, String &r_error);

struct MarketInstallOutcome {
	bool ok = false;
	String code;
	String message;
	String id;
	String version;
	String target;
	String sha256;
	int files = 0;
	int64_t bytes = 0;
	Array written;
};

// Downloads, verifies the sha256 over the exact bytes received, then extracts
// into the target. `p_strip_root` drops a single shared top-level folder, which
// is what every "zip from a release page" contains.
MarketInstallOutcome market_install(const MarketEntry &p_entry, const String &p_target, bool p_strip_root, int p_timeout_sec);

// Deletes the files the record lists (and only those), prunes the directories
// they leave empty, then removes the directory the package owned.
bool market_uninstall(const MarketInstalled &p_record, int &r_removed, String &r_error);

// Visible for the probe: hex sha256 of a byte array.
String market_sha256_hex(const PackedByteArray &p_bytes);

} // namespace agent