#pragma once

#include "core/object/object.h"
#include "core/object/object_id.h"
#include "core/templates/hash_map.h"
#include "core/templates/hash_set.h"

#include <cstdint>

namespace agenthost {

// 句柄解析的三种结果。调用方必须区分 STALE 与 UNKNOWN：
// 前者让 agent 重新读一次场景就能恢复，后者说明它手上的号根本不是我们发的
// （例如来自上一个引擎进程），重试没有意义。
enum class HandleStatus {
	OK,
	STALE,
	UNKNOWN,
};

// ObjectID ↔ 小整数句柄 + 按连接的租约。
//
// 设计要点（详见 README.md）：
// - 不新建代际表，直接复用 ObjectID 的 validator 语义；
// - 句柄号单调递增、永不复用，从结构上排除"旧号命中新对象"；
// - 租约按 (peer_id, handle) 去重计数，连接断开时整批回收。
class HandleTable {
public:
	// p_max_leases 对应 specs/capabilities.toml 的 max_resource_leases。
	explicit HandleTable(int p_max_leases = 4096);
	~HandleTable();

	HandleTable(const HandleTable &) = delete;
	HandleTable &operator=(const HandleTable &) = delete;

	// 为对象取一个句柄，并给 p_peer_id 记一份租约。
	// 返回 0 表示配额已满（调用方转成 quota_exceeded）；输入为空对象也返回 0。
	int acquire(const Object *p_object, int p_peer_id);

	// 解析句柄。r_status 必填：调用方必须区分 STALE 与 UNKNOWN 才能选对错误码。
	// 对象已释放时会顺手把这一条（含所有租约）回收掉，所以断开前的惰性清理够了。
	Object *resolve(int p_handle, HandleStatus &r_status);

	// 连接断开：释放它持有的全部租约。返回实际释放的租约条数。
	int release_peer(int p_peer_id);

	// 句柄数（不是租约数）。
	int handle_count() const { return entries_.size(); }

	int lease_count() const { return lease_count_; }

	int max_leases() const { return max_leases_; }

	// 有几个连接还持有租约。agent.stats 用它回答"现在有没有人在看场景"。
	int peer_count() const;

	// 全表扫一遍，丢掉对象已死的条目。正常情况下 resolve() 的惰性回收已经够用，
	// 这个只在长时间只读会话（没人 resolve 但租约一直占着）时由 stats 路径调。
	int prune_dead();

private:
	// 租约键：把 (peer, handle) 打进一个 u64。高位 peer、低位 handle。
	static uint64_t _lease_key(int p_peer, int p_handle) {
		return (uint64_t(uint32_t(p_peer)) << 32) | uint64_t(uint32_t(p_handle));
	}

	static int _lease_peer(uint64_t p_key) { return int(uint32_t(p_key >> 32)); }

	void _erase_handle(int p_handle, uint64_t p_object_id, HashSet<uint64_t> &r_dead_leases);

	HashMap<int, uint64_t> entries_; // handle -> ObjectID 的原始 uint64
	HashMap<uint64_t, int> by_object_; // ObjectID -> handle（同一对象不重复发号）
	HashSet<uint64_t> leases_; // (peer, handle) 集合；用集合而不是计数，天然去重

	int max_leases_ = 4096;
	int lease_count_ = 0;
	int next_handle_ = 1;
};

} // namespace agenthost