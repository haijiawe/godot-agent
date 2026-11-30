#pragma once

#include "core/object/object.h"
#include "core/object/object_id.h"
#include "core/object/ref_counted.h"
#include "core/templates/hash_map.h"
#include "core/templates/hash_set.h"
#include "core/templates/local_vector.h"

#include <cstdint>

namespace agenthost {

// 句柄解析的三种结果。调用方必须区分 STALE 与 UNKNOWN：
// 前者让 agent 重新读一次场景就能恢复，后者说明它手上的号根本不是我们发的
// （例如来自上一个引擎进程），重试没有意义。
//
// STALE 有**两种**成因，实现上要区别对待（见 handle_table.cpp 的 resolve）：
//  - 对象被释放了：回收记录 + 记墓碑，此后这个号永远 STALE；
//  - 对象还活着但已不在树上（scene.node.delete 只是 remove_child，节点由撤销栈
//    保活）：**不回收**，因为 undo 把节点挂回去之后同一个号必须重新可用。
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

	// 同 acquire，但额外**接管对象的生命周期**。给 engine.classdb.create 凭空造出来的
	// "游离对象"用：它既不在树上（树保活）、也不在撤销栈里（undo reference 保活），
	// 表不接管的话，RefCounted 带着初始引用永远泄漏，plain Object 更是创建即泄漏。
	// 所有权 tied 到句柄条目：条目被回收（对象已死、或断连时最后一份租约释放）时
	// 对象一并释放。
	//
	// 返回 0（配额满/空对象）时**不接管**，调用方自行释放。对象若已在表里有号
	// （例如树上的节点），只补租约、不接管所有权：它的生命周期归原主，接管会双重释放。
	int acquire_owned(Object *p_object, int p_peer_id);

	// 接管一个已经由 Ref 持有的对象（典型是 ResourceLoader::load 的返回值）。
	// 与 acquire_owned 的区别：后者的对象必须是"初始引用=1"的新对象，Ref 构造时
	// init_ref() 会消费它；已持有 Ref 的对象引用计数至少为 1，再 init_ref() 会失败，
	// 所以这里直接保存一份 Ref 副本，让表成为共同所有者。对象若已在表里有号，
	// 只补租约、不重复接管。
	int adopt_ref(const Ref<RefCounted> &p_ref, int p_peer_id);

	// 解析句柄。r_status 必填：调用方必须区分 STALE 与 UNKNOWN 才能选对错误码。
	//
	// p_peer_id >= 0 时额外校验"这个号是不是发给该会话的"：句柄存在但没发给他，
	// 对他而言就是"编的号"（UNKNOWN）—— 不能让他借别人手里的号读到别人的节点。
	// 传 -1 表示不做会话校验，只给不区分会话的内部调用用。
	//
	// 对象被释放时会回收这条记录（含全部租约），但**把号码记进墓碑**：同一个
	// 死号在重复调用时仍然稳定地报 STALE。否则第一次 STALE、第二次 UNKNOWN，
	// agent 会把"世界变了（该重读场景）"误判成"你在编句柄（该回头看 tools.list）"，
	// 这两个自纠动作完全不同。
	//
	// 注意"对象还活着但不在树上"是另一种 STALE：那时**不回收记录**，只让本次
	// 解析失败，因为撤销可以把节点挂回树上，同一个号要能继续用。
	Object *resolve(int p_handle, int p_peer_id, HandleStatus &r_status);
	// 兼容重载：editor_ui/ 下的 _resolve_node 仍按两参形式调用（它们不校验租约，
	// 与改动前行为一致）。给默认值不行 —— r_status 是引用，只能是第三参，
	// 所以保留一个两参重载，而不是改别人的文件。
	Object *resolve(int p_handle, HandleStatus &r_status) { return resolve(p_handle, -1, r_status); }

	// 该会话有没有这个句柄的租约（agent.stats 诊断、跨会话越权的自检用）。
	bool is_leased_by(int p_handle, int p_peer_id) const;

	// 连接断开：释放它持有的全部租约。返回实际释放的租约条数。
	int release_peer(int p_peer_id);

	// 释放**一个**会话句柄的一份租约（resource.release 用）。
	// 返回 false 表示该会话本来就没有这个句柄的租约（已释放/不是发给它的）。
	// 若这是该句柄的最后一份租约且对象由表接管（acquire_owned / adopt_ref），
	// 条目与对象一起回收并留墓碑；树上节点不回收（撤销可能还要用同一个号）。
	bool release_lease(int p_handle, int p_peer_id);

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

	// 释放 acquire_owned 接管的游离对象（若有）。条目回收时调用。
	// p_object_id 用来判断 plain Object 是否还活着："对象已死"的回收路径不能再次 memdelete。
	void _drop_owned(int p_handle, uint64_t p_object_id);

	// 这个句柄是否还有任意会话的租约。
	bool _any_lease(int p_handle) const;

	// 把死句柄记进墓碑（有上限，见下）。
	void _remember_dead(int p_handle);

	// 死句柄墓碑：集合负责 O(1) 判定，有序表负责淘汰顺序。
	//
	// 有上限是刻意的：agent 反复建删节点会持续产生死号，无界集合就是慢性内存
	// 泄漏。超过上限后最老的死号退回 UNKNOWN —— 实际场景里"同一个号被连续误用"
	// 发生在刚死的那一刻，那时它一定还在墓碑里。
	static constexpr int kDeadHandleMemory = 8192;

	HashMap<int, uint64_t> entries_; // handle -> ObjectID 的原始 uint64
	HashMap<uint64_t, int> by_object_; // ObjectID -> handle（同一对象不重复发号）

	// 游离对象保活（acquire_owned）。RefCounted（含 Resource）用 Ref 持有：Ref 构造走
	// init_ref()，消费掉 ClassDB::instantiate 留下的"初始引用"，引用计数落定在 1；
	// Ref 销毁时 unref 到 0 自动释放对象。非 RefCounted 没有引用计数，存裸指针、
	// 回收时 memdelete。
	//
	// 不变量：owned 对象的唯一所有者就是本表——没有任何工具把它的引用交出去，
	// 所以条目存在期间对象不可能外死（resolve 的死对象路径对 owned 条目只是防御兜底）。
	HashMap<int, Ref<RefCounted>> owned_refs_;
	HashMap<int, Object *> owned_plain_;
	HashSet<uint64_t> leases_; // (peer, handle) 集合；用集合而不是计数，天然去重
	HashSet<int> dead_handles_; // 已回收、但还要稳定报 STALE 的句柄号
	LocalVector<int> dead_order_; // 墓碑的插入顺序（淘汰用）

	int max_leases_ = 4096;
	int lease_count_ = 0;
	int next_handle_ = 1;
};

} // namespace agenthost