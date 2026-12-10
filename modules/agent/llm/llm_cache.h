#pragma once

// Exact-request response cache for completed, tool-free LLM answers.
//
// The key is the SHA-256 of endpoint + API-key hash + the full HTTP body, so
// model, messages, tools and generation parameters all participate. Only
// final answers with no tool calls and no vision images are stored; the caller
// enforces those policy rules. Entries are process-local and never written to
// disk. This class is main-thread only, like the LLM loop that owns it.

#include "core/string/ustring.h"
#include "core/templates/hash_map.h"
#include "core/templates/vector.h"
#include "core/variant/dictionary.h"
#include "core/variant/variant.h"

namespace agent {

class LlmResponseCache {
public:
	struct Entry {
		String text;
		String finish_reason;
		int prompt_tokens = 0;
		int completion_tokens = 0;
		uint64_t created_ms = 0;
	};

	// Returns true on a live hit. ttl_sec == 0 means entries never expire.
	bool get(const String &p_key, uint64_t p_now_ms, int p_ttl_sec, Entry &r_entry);
	void put(const String &p_key, const Entry &p_entry, int p_max_entries);
	void trim(int p_max_entries);
	void clear();
	Dictionary stats() const;

private:
	void _erase_order_entry(const String &p_key);

	struct Slot {
		Entry entry;
	};

	HashMap<String, Slot> entries;
	Vector<String> order;
	uint64_t hits = 0;
	uint64_t misses = 0;
	uint64_t stores = 0;
	uint64_t evictions = 0;
	uint64_t expired = 0;
};

} // namespace agent
