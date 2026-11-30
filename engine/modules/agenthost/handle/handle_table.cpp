#include "handle_table.h"

#include "core/object/object.h"
// 只为 Object::cast_to<Node> 与 Node::is_inside_tree()：句柄失效有两种形态，
// 一种是对象被释放了（下面那条路），另一种是对象还活着但已经不在树上（
// scene.node.delete 用的是 remove_child，节点只是被摘下树，对象仍然存在）。
#include "scene/main/node.h"

namespace agenthost {

HandleTable::HandleTable(int p_max_leases) {
	// 配额为 0 或负数视为"配置写错"，退回默认值而不是把所有 acquire 都拒掉：
	// 一个错配置不该让 agent 完全不能用，这一点和 specs 的容错口味一致。
	max_leases_ = p_max_leases > 0 ? p_max_leases : 4096;
}

HandleTable::~HandleTable() {
	// owned_refs_ 里的 Ref 随成员销毁自行 unref；plain Object 没有引用计数，
	// 必须手动 memdelete，否则进程退出时还活着的游离对象就泄漏了。
	for (const KeyValue<int, Object *> &kv : owned_plain_) {
		memdelete(kv.value);
	}
}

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

int HandleTable::acquire_owned(Object *p_object, int p_peer_id) {
	if (p_object == nullptr) {
		return 0;
	}

	// "已在表里"要在 acquire **之前**查：acquire 对已有对象走 by_object_ 命中返回旧号，
	// 但那个对象的生命周期归原主（树 / 撤销栈），接管它会在回收时双重释放。
	const bool already_tracked = by_object_.has((uint64_t)p_object->get_instance_id());

	const int handle = acquire(p_object, p_peer_id);
	if (handle == 0 || already_tracked) {
		return handle;
	}

	RefCounted *rc = Object::cast_to<RefCounted>(p_object);
	if (rc != nullptr) {
		// Ref 构造走 init_ref()：消费 instantiate 留下的初始引用，引用计数落定在 1。
		// 从此这个 Ref 就是对象的唯一所有者。
		owned_refs_.insert(handle, Ref<RefCounted>(rc));
	} else {
		owned_plain_.insert(handle, p_object);
	}
	return handle;
}

int HandleTable::adopt_ref(const Ref<RefCounted> &p_ref, int p_peer_id) {
	if (p_ref.is_null()) {
		return 0;
	}

	const bool already_tracked = by_object_.has((uint64_t)p_ref->get_instance_id());
	const int handle = acquire(p_ref.ptr(), p_peer_id);
	if (handle == 0 || already_tracked) {
		return handle;
	}

	// 拷贝一份 Ref：表与调用方的局部 Ref 各持一份，调用方析构后对象仍活着。
	owned_refs_.insert(handle, p_ref);
	return handle;
}

Object *HandleTable::resolve(int p_handle, int p_peer_id, HandleStatus &r_status) {
	HashMap<int, uint64_t>::Iterator it = entries_.find(p_handle);
	if (!it) {
		// 号码已经回收过，但它曾经是有效的：墓碑还在就继续报 STALE。
		r_status = dead_handles_.has(p_handle) ? HandleStatus::STALE : HandleStatus::UNKNOWN;
		return nullptr;
	}

	if (p_peer_id >= 0 && !leases_.has(_lease_key(p_peer_id, p_handle))) {
		// 号是真的，但不是发给这个会话的。对调用方等同于"编的号"，
		// 同时**不动**这条记录：它可能正被别的会话合法持有。
		r_status = HandleStatus::UNKNOWN;
		return nullptr;
	}

	const uint64_t oid_raw = it->value;
	const ObjectID oid(oid_raw);
	Object *obj = ObjectDB::get_instance(oid);
	if (obj == nullptr) {
		// 对象已经死了。彻底回收：句柄号不会被复用，
		// 所以这里的"忘掉"不会让任何合法句柄变得可解析。
		// 但号码要进墓碑，否则第二次 resolve 会从 STALE 变成 UNKNOWN。
		HashSet<uint64_t> dead;
		_erase_handle(p_handle, oid_raw, dead);
		_remember_dead(p_handle);
		r_status = HandleStatus::STALE;
		return nullptr;
	}

	// 对象还活着，但可能已经不在全树上了。这是**另一种**失效形态，而且比"对象被
	// 释放"常见得多：scene.node.delete 的 do 侧只有一条 parent->remove_child(node)，
	// 节点只是被摘下树，对象本身由撤销栈的 undo reference 保活。于是
	// ObjectDB::get_instance() 照样返回有效指针，如果只看存活性，这里会判 OK，
	// 调用方（scene.node.set / scene.node.get）就对着一个游离节点干活：属性写进去
	// 了、没有任何报错，但场景里根本没有这个节点 —— agent 会以为改成功了。
	// 契约（specs/tools/scene.toml 全局约定第 4 条）写的正是"发过，但对象已经不在
	// 树上了"，所以这里必须报 STALE。
	//
	// 三条实现上的取舍：
	//  1. **不回收、不记墓碑**。与上面对象已死那条路刻意不同：删除是可以撤销的
	//     （undo 侧是 add_child），撤销之后同一个号码必须重新可用。一旦在这里
	//     _erase_handle + _remember_dead，agent 撤完再拿旧句柄干活就会得到
	//     stale_handle，而它明明刚刚把节点撤回来 —— 那才是真正没法自纠的坑。
	//     所以这里只是"本次解析失败"，表里的记录原样留着。
	//  2. 只对 Node 生效。acquire 点（scene.tree.get / scene.node.create /
	//     editor.selection.get）拿到的都是树上的节点；engine.classdb.create 的
	//     acquire_owned 让 Resource / RefCounted 这类非 Node 对象也进了表，它们没有
	//     "在不在树上"这个概念，保持旧行为（活着就 OK）。注意 classdb.create 也能
	//     实例化 Node 子类：那种游离节点按本条判 STALE，建节点请用 scene.node.create。
	//  3. 判据用 is_inside_tree() 而不是"在不在当前编辑场景里"。后者更严格，但会把
	//     "用户把节点挪到别的场景"也判成 STALE，而那个局面下节点其实还是活的、
	//     句柄仍指向同一个对象；契约里说的是"不在树上"，就按字面做。
	Node *node = Object::cast_to<Node>(obj);
	if (node != nullptr && !node->is_inside_tree()) {
		r_status = HandleStatus::STALE;
		return nullptr;
	}

	r_status = HandleStatus::OK;
	return obj;
}

bool HandleTable::is_leased_by(int p_handle, int p_peer_id) const {
	return leases_.has(_lease_key(p_peer_id, p_handle));
}

void HandleTable::_remember_dead(int p_handle) {
	if (dead_handles_.has(p_handle)) {
		return;
	}

	dead_handles_.insert(p_handle);
	dead_order_.push_back(p_handle);

	if (int(dead_order_.size()) > kDeadHandleMemory) {
		// 淘汰最老的一条。remove_at(0) 是 O(n)，但只在超过 8192 条时每新增
		// 一条发生一次，而且 n 就是上限本身——比开一条无界泄漏划算得多。
		const int oldest = dead_order_[0];
		dead_handles_.erase(oldest);
		dead_order_.remove_at(0);
	}
}

bool HandleTable::release_lease(int p_handle, int p_peer_id) {
	const uint64_t key = _lease_key(p_peer_id, p_handle);
	if (!leases_.has(key)) {
		return false;
	}

	leases_.erase(key);
	lease_count_--;

	// 还有别的会话在看：保留条目与所有权，只减这一份租约。
	if (_any_lease(p_handle)) {
		return true;
	}

	// 最后一份租约没了。树上节点不回收（撤销可能还要把同一个号挂回来）；
	// 由表接管的游离对象必须回收，否则“显式释放”只是少了一个租约、内存还在。
	if (!owned_refs_.has(p_handle) && !owned_plain_.has(p_handle)) {
		return true;
	}
	HashMap<int, uint64_t>::Iterator it = entries_.find(p_handle);
	if (it) {
		const uint64_t oid_raw = it->value;
		HashSet<uint64_t> dead_leases;
		_erase_handle(p_handle, oid_raw, dead_leases);
		_remember_dead(p_handle);
	}
	return true;
}

int HandleTable::release_peer(int p_peer_id) {	if (leases_.is_empty()) {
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
	//
	// 但游离对象（acquire_owned）是例外：节点没了租约还能等重连，因为树/撤销栈
	// 替它保活；游离对象的保活者就是本表，最后一份租约没了还不回收就是泄漏。
	// 回收走与对象死亡相同的路径：entry + 墓碑，旧号此后稳定报 STALE。
	LocalVector<int> owned_doomed;
	for (const KeyValue<int, Ref<RefCounted>> &kv : owned_refs_) {
		if (!_any_lease(kv.key)) {
			owned_doomed.push_back(kv.key);
		}
	}
	for (const KeyValue<int, Object *> &kv : owned_plain_) {
		if (!_any_lease(kv.key)) {
			owned_doomed.push_back(kv.key);
		}
	}
	HashSet<uint64_t> dead_leases;
	for (const int handle : owned_doomed) {
		HashMap<int, uint64_t>::Iterator it = entries_.find(handle);
		if (!it) {
			continue;
		}
		const uint64_t oid_raw = it->value;
		_erase_handle(handle, oid_raw, dead_leases);
		_remember_dead(handle);
	}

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
	// 只清"对象已经没了"的条目，**不清"对象还活着但不在树上"的**：后者可以被
	// 撤销恢复（见 resolve 里的注释），把它一起清掉会让撤销之后的旧句柄永久失效。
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
		// 主动清理也必须留墓碑：否则同一件事（对象已死）会因为"有没有跑过
		// prune"而分别回 not_found 和 stale_handle，agent 无法据此判断是该
		// 重新读场景（stale）还是该怀疑自己编了号（not_found）。
		_remember_dead(handle);
	}

	return int(doomed.size());
}

void HandleTable::_erase_handle(int p_handle, uint64_t p_object_id, HashSet<uint64_t> &r_dead_leases) {
	entries_.erase(p_handle);
	by_object_.erase(p_object_id);
	_drop_owned(p_handle, p_object_id);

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

void HandleTable::_drop_owned(int p_handle, uint64_t p_object_id) {
	// Ref 擦除即 unref，到 0 时 Ref 的析构自动释放对象。
	owned_refs_.erase(p_handle);

	HashMap<int, Object *>::Iterator it = owned_plain_.find(p_handle);
	if (it) {
		Object *obj = it->value;
		owned_plain_.erase(p_handle);
		// "对象已死"的回收路径（resolve / prune_dead）不能再次 memdelete。
		// 理论上 owned 对象的唯一所有者是本表，不可能外死；这一查是防御兜底。
		if (ObjectDB::get_instance(ObjectID(p_object_id)) != nullptr) {
			memdelete(obj);
		}
	}
}

bool HandleTable::_any_lease(int p_handle) const {
	for (const uint64_t &key : leases_) {
		if (int(uint32_t(key)) == p_handle) {
			return true;
		}
	}
	return false;
}

} // namespace agenthost