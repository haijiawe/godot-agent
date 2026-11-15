#include "handle_table.h"

#include "core/object/object.h"

namespace agenthost {

HandleTable::HandleTable(int p_max_leases) {
	// 配额为 0 或负数视为"配置写错"，退回默认值而不是把所有 acquire 都拒掉：
	// 一个错配置不该让 agent 完全不能用，这一点和 specs 的容错口味一致。
	max_leases_ = p_max_leases > 0 ? p_max_leases : 4096;
}

HandleTable::~HandleTable() = default;

int HandleTable::acquire(const Object *p_object, int p_peer_id) {
	if (p_object == nullptr) {
		return 0;
	}

	const ObjectID oid = p_object->get_instance_id();
	if (!oid.is_valid()) {
		return 0;
	}
	const uint64_t oid_raw = (uint64_t)oid;

	int handle = 0;
	HashMap<uint64_t, int>::Iterator it = by_object_.find(oid_raw);
	if (it) {
		handle = it->value;
	} else {
		// 句柄号永不复用。next_handle_ 用满 int32 后回到 1 只会发生在
		// 40 亿次 acquire 之后；那时老句柄早已被租约回收，理论上的重号
		// 也不会被任何活连接持有，所以这里只做一次防御性跳过 0。
		if (next_handle_ <= 0) {
			next_handle_ = 1;
		}
		handle = next_handle_++;
		entries_.insert(handle, oid_raw);
		by_object_.insert(oid_raw, handle);
	}

	const uint64_t lease = _lease_key(p_peer_id, handle);
	if (!leases_.has(lease)) {
		if (lease_count_ >= max_leases_) {
			// 配额满：不动 entries_（句柄本身还可能被别人用），只拒绝这一次租约。
			return 0;
		}
		leases_.insert(lease);
		lease_count_++;
	}

	return handle;
}

Object *HandleTable::resolve(int p_handle, HandleStatus &r_status) {
	HashMap<int, uint64_t>::Iterator it = entries_.find(p_handle);
	if (!it) {
		r_status = HandleStatus::UNKNOWN;
		return nullptr;
	}

	const uint64_t oid_raw = it->value;
	const ObjectID oid(oid_raw);
	Object *obj = ObjectDB::get_instance(oid);
	if (obj == nullptr) {
		// 对象已经死了。顺手彻底回收：句柄号不会被复用，
		// 所以这里的"忘掉"不会让任何合法句柄变得可解析。
		HashSet<uint64_t> dead;
		_erase_handle(p_handle, oid_raw, dead);
		r_status = HandleStatus::STALE;
		return nullptr;
	}

	r_status = HandleStatus::OK;
	return obj;
}

int HandleTable::release_peer(int p_peer_id) {
	if (leases_.is_empty()) {
		return 0;
	}

	// 先收集再删除：HashSet 迭代期间 erase 会让迭代器失效。
	LocalVector<uint64_t> doomed;
	for (const uint64_t &key : leases_) {
		if (_lease_peer(key) == p_peer_id) {
			doomed.push_back(key);
		}
	}

	for (const uint64_t &key : doomed) {
		leases_.erase(key);
	}
	lease_count_ -= int(doomed.size());

	// 没有租约的句柄不必立刻删：agent 可能马上重连并重新读同一个场景，
	// 保留 entry 能让它拿回同一个号（by_object_ 命中），少一次表操作。
	return int(doomed.size());
}

int HandleTable::peer_count() const {
	HashSet<int> peers;
	for (const uint64_t &key : leases_) {
		peers.insert(_lease_peer(key));
	}
	return peers.size();
}

int HandleTable::prune_dead() {
	LocalVector<int> doomed;
	HashSet<uint64_t> dead_leases;
	for (const KeyValue<int, uint64_t> &kv : entries_) {
		if (ObjectDB::get_instance(ObjectID(kv.value)) == nullptr) {
			doomed.push_back(kv.key);
		}
	}

	for (const int handle : doomed) {
		HashMap<int, uint64_t>::Iterator it = entries_.find(handle);
		if (!it) {
			continue;
		}
		const uint64_t oid_raw = it->value;
		_erase_handle(handle, oid_raw, dead_leases);
	}

	return int(doomed.size());
}

void HandleTable::_erase_handle(int p_handle, uint64_t p_object_id, HashSet<uint64_t> &r_dead_leases) {
	entries_.erase(p_handle);
	by_object_.erase(p_object_id);

	r_dead_leases.clear();
	for (const uint64_t &key : leases_) {
		if (int(uint32_t(key)) == p_handle) {
			r_dead_leases.insert(key);
		}
	}
	for (const uint64_t &key : r_dead_leases) {
		leases_.erase(key);
	}
	lease_count_ -= int(r_dead_leases.size());
}

} // namespace agenthost