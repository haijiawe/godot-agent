#include "llm/llm_cache.h"

namespace agent {

void LlmResponseCache::_erase_order_entry(const String &p_key) {
	for (int i = 0; i < order.size(); i++) {
		if (order[i] == p_key) {
			order.remove_at(i);
			return;
		}
	}
}

bool LlmResponseCache::get(const String &p_key, uint64_t p_now_ms, int p_ttl_sec, Entry &r_entry) {
	Slot *slot = entries.getptr(p_key);
	if (slot == nullptr) {
		misses++;
		return false;
	}
	if (p_ttl_sec > 0) {
		const uint64_t ttl_ms = uint64_t(p_ttl_sec) * 1000;
		if (p_now_ms >= slot->entry.created_ms && p_now_ms - slot->entry.created_ms >= ttl_ms) {
			entries.erase(p_key);
			_erase_order_entry(p_key);
			expired++;
			misses++;
			return false;
		}
	}
	hits++;
	// Refresh recency: order is oldest-first, so a hit moves to the back.
	_erase_order_entry(p_key);
	order.push_back(p_key);
	r_entry = slot->entry;
	return true;
}

void LlmResponseCache::put(const String &p_key, const Entry &p_entry, int p_max_entries) {
	if (p_max_entries <= 0) {
		return;
	}
	Slot *existing = entries.getptr(p_key);
	if (existing != nullptr) {
		existing->entry = p_entry;
		_erase_order_entry(p_key);
		order.push_back(p_key);
		return;
	}
	while (int(entries.size()) >= p_max_entries && !order.is_empty()) {
		const String oldest = order[0];
		order.remove_at(0);
		if (entries.erase(oldest)) {
			evictions++;
		}
	}
	Slot slot;
	slot.entry = p_entry;
	entries.insert(p_key, slot);
	order.push_back(p_key);
	stores++;
}

void LlmResponseCache::trim(int p_max_entries) {
	const int target = p_max_entries > 0 ? p_max_entries : 0;
	while (int(entries.size()) > target && !order.is_empty()) {
		const String oldest = order[0];
		order.remove_at(0);
		if (entries.erase(oldest)) {
			evictions++;
		}
	}
}

void LlmResponseCache::clear() {
	entries.clear();
	order.clear();
	hits = 0;
	misses = 0;
	stores = 0;
	evictions = 0;
	expired = 0;
}

Dictionary LlmResponseCache::stats() const {
	Dictionary out;
	out["entries"] = entries.size();
	out["hits"] = int64_t(hits);
	out["misses"] = int64_t(misses);
	out["stores"] = int64_t(stores);
	out["evictions"] = int64_t(evictions);
	out["expired"] = int64_t(expired);
	return out;
}

} // namespace agent
