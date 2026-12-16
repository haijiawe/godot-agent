#pragma once

#include "core/templates/hash_map.h"
#include "core/templates/vector.h"

namespace agent {

// Removes a session from every handle entry that still references it and
// returns the handles whose entries became empty. Stores erase those handles
// afterwards so mutation does not happen while iterating the map.
template <typename Entry>
Vector<uint64_t> detach_session_entries(HashMap<uint64_t, Entry *> &r_entries, const String &p_session) {
	Vector<uint64_t> doomed;
	for (const KeyValue<uint64_t, Entry *> &kv : r_entries) {
		Entry *entry = kv.value;
		if (entry != nullptr && entry->sessions.has(p_session)) {
			entry->sessions.erase(p_session);
			if (entry->sessions.is_empty()) {
				doomed.push_back(kv.key);
			}
		}
	}
	return doomed;
}

} // namespace agent