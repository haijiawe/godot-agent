#pragma once

#include "core/object/object_id.h"
#include "core/string/ustring.h"
#include "core/templates/hash_map.h"
#include "core/templates/hash_set.h"

class Node;

namespace agent {

// A node handle is a session-scoped lease over an ObjectID, not a strong Node
// reference. The scene tree owns the node; the store only records identity and
// validates that the node still belongs to the edited scene when used.
//
// A lease can become invalid because the node was deleted, a parent subtree was
// removed, the scene was closed/reloaded, or the session closed. STALE means it
// was issued before; UNKNOWN means this session never held it.
enum class SceneNodeHandleStatus {
	OK,
	STALE,
	UNKNOWN,
};

class SceneNodeStore {
	struct Entry {
		uint64_t handle = 0;
		uint64_t object_id = 0;
		uint64_t scene_root_id = 0;
		String path;
		HashSet<String> sessions;
	};

	HashMap<uint64_t, Entry *> entries;
	HashMap<uint64_t, uint64_t> by_object;
	HashSet<uint64_t> dead_handles;
	uint64_t next_handle = 1;
	int max_handles = 4096;

	Node *_live_node(const Entry *p_entry, Node *p_scene_root) const;
	bool _object_alive(const Entry *p_entry) const;
	void _erase_entry(uint64_t p_handle);
	void _prune_dead();

public:
	~SceneNodeStore();

	// Issue or reuse a handle for a node in the current edited scene. The same
	// node in the same scene reuses its handle for this session.
	int acquire(Node *p_node, const String &p_session, Node *p_scene_root,
			String &r_code, String &r_message);
	Node *resolve(int p_handle, const String &p_session, Node *p_scene_root,
			SceneNodeHandleStatus &r_status);
	bool release(int p_handle, const String &p_session);
	int release_session(const String &p_session);
	void clear();

	int handle_count() const { return entries.size(); }
	int handle_limit() const { return max_handles; }
	int lease_count() const;
};

} // namespace agent
