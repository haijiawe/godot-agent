#pragma once

#include "core/string/ustring.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"

namespace agent {

// One installable package in an index. `sha256` is required rather than
// optional: an installer that cannot tell what it downloaded is a copy of a
// shell script with extra steps.
struct MarketEntry {
	String id;
	String version;
	String url;
	String sha256;
	String description;
	String kind; // "addon" | "asset" | "template" | anything the index says
	// Bytes, when the index knows them; -1 when it does not.
	int64_t size = -1;
};

struct MarketIndex {
	bool ok = false;
	String error;
	String name;
	Vector<MarketEntry> packages;
};

// Parses an index document:
//   {"schema":1,"name":"...","packages":[{"id","version","url","sha256",
//    "description","kind","size"}]}
// A malformed entry fails the whole document: half an index reads as "this
// package does not exist", which is worse than an error.
MarketIndex market_parse_index(const String &p_text);

// Newest version of `p_id`, comparing the version parts numerically so 1.10.0
// beats 1.9.0. Empty id returns false.
bool market_latest(const MarketIndex &p_index, const String &p_id, MarketEntry &r_entry);

// Every version of `p_id`, newest first.
Vector<MarketEntry> market_versions(const MarketIndex &p_index, const String &p_id);

// Substring match over id, description and kind. Empty query matches all.
Vector<MarketEntry> market_search(const MarketIndex &p_index, const String &p_query, int p_limit);

// -1 / 0 / 1, comparing dot-separated numeric parts and falling back to a plain
// string compare for non-numeric parts ("1.2.0-rc1").
int market_compare_versions(const String &p_left, const String &p_right);

} // namespace agent