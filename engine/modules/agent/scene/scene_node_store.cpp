#include "scene/scene_node_store.h"

#include "core/object/object.h"
#include "scene/main/node.h"

namespace agent {

SceneNodeStore::~SceneNodeStore() {
	clear();
}

bool SceneNodeStore::_object_alive(const Entry *p_entry) const {
	if (p_entry == nullptr || p_entry->object_id == 0) {
		return false;
	}
	Object *object = ObjectDB::get_instance(ObjectID(p_entry->object_id));
	Node *node = Object::cast_to<Node>(object);
	return node != nullptr && node->is_inside_tree();
}

Node *SceneNodeStore::_live_node(const Entry *p_entry, Node *p_scene_root) const {
	if (p_entry == nullptr || p_scene_root == nullptr) {
		return nullptr;
	}
	if (p_entry->scene_root_id != uint64_t(p_scene_root->get_instance_id())) {
		return nullptr;
	}
	Object *object = ObjectDB::get_instance(ObjectID(p_entry->object_id));
	Node *node = Object::cast_to<Node>(object);
	if (node == nullptr || !node->is_inside_tree()) {
		return nullptr;
	}
	if (node != p_scene_root && !p_scene_root->is_ancestor_of(node)) {
		return nullptr;
	}
	return node;
}

int SceneNodeStore::acquire(Node *p_node, const String &p_session, Node *p_scene_root,
		String &r_code, String &r_message) {
	if (p_node == nullptr || p_scene_root == nullptr) {
		r_code = "invalid_params";
		r_message = "node and edited scene root must not be null";
		return 0;
	}
	if (!p_node->is_inside_tree() || (p_node != p_scene_root && !p_scene_root->is_ancestor_of(p_node))) {
		r_code = "precondition_failed";
		r_message = "node is not inside the edited scene";
		return 0;
	}

	const uint64_t object_id = uint64_t(p_node->get_instance_id());
	const uint64_t root_id = uint64_t(p_scene_root->get_instance_id());
	HashMap<uint64_t, uint64_t>::Iterator existing = by_object.find(object_id);
	if (existing) {
		Entry *entry = entries[existing->value];
		if (entry != nullptr && entry->scene_root_id == root_id && _live_node(entry, p_scene_root) == p_node) {
			entry->sessions.insert(p_session);
			entry->path = String(p_node->get_path());
			return int(entry->handle);
		}
		// The node moved to another scene or was recreated under the same id
		// (the latter should not happen with ObjectID validators, but be safe).
		if (entry != nullptr) {
			_erase_entry(entry->handle);
		}
	}

	if (int(entries.size()) >= max_handles) {
		_prune_dead();
	}
	if (int(entries.size()) >= max_handles) {
		r_code = "too_large";
		r_message = vformat("scene node handle limit reached (%d); close the session or query without include_handles", max_handles);
		return 0;
	}

	Entry *entry = memnew(Entry);
	entry->handle = next_handle++;
	entry->object_id = object_id;
	entry->scene_root_id = root_id;
	entry->path = String(p_node->get_path());
	entry->sessions.insert(p_session);
	entries[entry->handle] = entry;
	by_object[object_id] = entry->handle;
	return int(entry->handle);
}

Node *SceneNodeStore::resolve(int p_handle, const String &p_session, Node *p_scene_root,
		SceneNodeHandleStatus &r_status) {
	if (p_handle <= 0) {
		r_status = SceneNodeHandleStatus::UNKNOWN;
		return nullptr;
	}
	HashMap<uint64_t, Entry *>::Iterator it = entries.find(uint64_t(p_handle));
	if (!it) {
		r_status = dead_handles.has(uint64_t(p_handle)) ? SceneNodeHandleStatus::STALE : SceneNodeHandleStatus::UNKNOWN;
		return nullptr;
	}
	Entry *entry = it->value;
	if (entry == nullptr || !entry->sessions.has(p_session)) {
		r_status = SceneNodeHandleStatus::UNKNOWN;
		return nullptr;
	}
	Node *node = _live_node(entry, p_scene_root);
	if (node == nullptr) {
		_erase_entry(uint64_t(p_handle));
		r_status = SceneNodeHandleStatus::STALE;
		return nullptr;
	}
	entry->path = String(node->get_path());
	r_status = SceneNodeHandleStatus::OK;
	return node;
}

bool SceneNodeStore::release(int p_handle, const String &p_session) {
	HashMap<uint64_t, Entry *>::Iterator it = entries.find(uint64_t(p_handle));
	if (!it || it->value == nullptr || !it->value->sessions.has(p_session)) {
		return false;
	}
	Entry *entry = it->value;
	entry->sessions.erase(p_session);
	if (entry->sessions.is_empty()) {
		_erase_entry(uint64_t(p_handle));
	}
	return true;
}

int SceneNodeStore::release_session(const String &p_session) {
	Vector<uint64_t> doomed;
	for (const KeyValue<uint64_t, Entry *> &kv : entries) {
		Entry *entry = kv.value;
		if (entry != nullptr && entry->sessions.has(p_session)) {
			entry->sessions.erase(p_session);
			if (entry->sessions.is_empty()) {
				doomed.push_back(kv.key);
			}
		}
	}
	for (const uint64_t handle : doomed) {
		_erase_entry(handle);
	}
	return int(doomed.size());
}

void SceneNodeStore::clear() {
	for (const KeyValue<uint64_t, Entry *> &kv : entries) {
		memdelete(kv.value);
	}
	entries.clear();
	by_object.clear();
	dead_handles.clear();
	next_handle = 1;
}

int SceneNodeStore::lease_count() const {
	int count = 0;
	for (const KeyValue<uint64_t, Entry *> &kv : entries) {
		if (kv.value != nullptr) {
			count += kv.value->sessions.size();
		}
	}
	return count;
}

void SceneNodeStore::_erase_entry(uint64_t p_handle) {
	HashMap<uint64_t, Entry *>::Iterator it = entries.find(p_handle);
	if (!it) {
		return;
	}
	Entry *entry = it->value;
	if (entry != nullptr) {
		HashMap<uint64_t, uint64_t>::Iterator object_it = by_object.find(entry->object_id);
		if (object_it && object_it->value == p_handle) {
			by_object.erase(entry->object_id);
		}
		memdelete(entry);
	}
	entries.erase(p_handle);
	dead_handles.insert(p_handle);
}

void SceneNodeStore::_prune_dead() {
	Vector<uint64_t> doomed;
	for (const KeyValue<uint64_t, Entry *> &kv : entries) {
		if (kv.value != nullptr && !_object_alive(kv.value)) {
			doomed.push_back(kv.key);
		}
	}
	for (const uint64_t handle : doomed) {
		_erase_entry(handle);
	}
}

} // namespace agent
