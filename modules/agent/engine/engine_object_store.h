#pragma once

#include "core/object/object.h"
#include "core/object/object_id.h"
#include "core/object/ref_counted.h"
#include "core/string/ustring.h"
#include "core/templates/hash_map.h"
#include "core/templates/hash_set.h"
#include "core/variant/array.h"

namespace agent {

// Session-scoped leases over engine objects. create() adopts a detached object;
// attach() borrows an existing scene node, resource or editor singleton. Borrowed
// entries never delete their object on release. RefCounted objects are kept alive
// by a strong Ref; nodes and singletons rely on ObjectID stale checks.
enum class EngineObjectHandleStatus {
	OK,
	STALE,
	UNKNOWN,
};

class EngineObjectStore {
	struct Entry {
		uint64_t handle = 0;
		Object *object = nullptr;
		ObjectID object_id;
		Ref<RefCounted> ref;
		bool owned = false;
		bool ref_counted = false;
		bool attached = false;
		String class_name;
		String session;
		String origin;
		String label;
	};

	HashMap<uint64_t, Entry *> entries;
	HashMap<uint64_t, uint64_t> by_object;
	HashSet<uint64_t> dead_handles;
	uint64_t next_handle = 1;
	int max_handles = 256;

	void _erase_entry(uint64_t p_handle);
	void _free_entry(Entry *p_entry);

public:
	~EngineObjectStore();

	// Instantiate a ClassDB class and adopt it. Returns 0 on failure and fills
	// r_code/r_message. The caller must not memdelete the returned object.
	int create(const String &p_class, const String &p_session, String &r_code, String &r_message);
	int attach(Object *p_object, const String &p_session, const String &p_origin, const String &p_label,
			String &r_code, String &r_message);

	Object *resolve(int p_handle, const String &p_session, EngineObjectHandleStatus &r_status);
	bool release(int p_handle, const String &p_session);
	int release_session(const String &p_session);
	void clear();

	int handle_for(const Object *p_object, const String &p_session) const;
	bool is_attached(int p_handle, const String &p_session) const;
	String origin_of(int p_handle, const String &p_session) const;
	String label_of(int p_handle, const String &p_session) const;
	int session_count(const String &p_session) const;
	Array snapshot(const String &p_session, int p_limit) const;

	int handle_count() const { return entries.size(); }
	int handle_limit() const { return max_handles; }
	int lease_count() const;
};

} // namespace agent
