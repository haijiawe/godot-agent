#pragma once

#include "core/io/resource.h"
#include "core/templates/hash_map.h"
#include "core/templates/hash_set.h"
#include "core/string/ustring.h"

namespace agent {

// Three outcomes matter to callers. UNKNOWN means the number was never issued
// (or came from another engine process); STALE means it was issued but its
// lease is gone. Agents must react differently, so never collapse them.
enum class ResourceHandleStatus {
	OK,
	STALE,
	UNKNOWN,
};

// Session-scoped leases over strong Resource references.
//
// ResourceLoader's cache is weak: a resource can disappear between two loads
// even when the path is identical. The store owns a Ref while any session has
// a lease, which gives the lifecycle its "same path, same instance" guarantee.
// A handle is never reused; leases belong to one session and are removed when
// that session closes.
class ResourceStore {
	struct Entry {
		uint64_t handle = 0;
		Ref<Resource> resource;
		String path;
		String type;
		uint64_t revision = 0;
		HashSet<String> sessions;
	};

	HashMap<uint64_t, Entry *> entries;
	HashMap<String, uint64_t> by_path;
	HashSet<uint64_t> dead_handles;
	uint64_t next_handle = 1;
	uint64_t revision_counter = 0;
	int max_handles = 256;

	void _erase_entry(uint64_t p_handle);
	String _canonical_path(const String &p_path) const;

public:
	~ResourceStore();

	// Adopt a resource already held by the caller (ResourceLoader::load).
	int acquire(const Ref<Resource> &p_resource, const String &p_path, const String &p_session,
			String &r_code, String &r_message);
	// Instantiate a Resource subclass and take ownership of its initial Ref.
	int create(const String &p_type, const String &p_session, String &r_code, String &r_message);

	Resource *resolve(int p_handle, const String &p_session, ResourceHandleStatus &r_status) const;
	int handle_for(const Resource *p_resource, const String &p_session) const;
	bool release(int p_handle, const String &p_session);
	int release_session(const String &p_session);
	void clear();

	// A successful save may move a resource to a new path. Keep the path index
	// and the entry in sync so a second load reuses the same instance.
	bool assign_path(int p_handle, const String &p_path);
	void bump_revision(int p_handle);

	String path_of(int p_handle) const;
	bool has_path(const String &p_path) const;
	int handle_at_path(const String &p_path) const;
	// Replace the instance behind an existing path/handle. Used when a create
	// overwrites a file that is already leased by another session.
	bool replace_resource(int p_handle, const Ref<Resource> &p_resource);
	uint64_t revision_of(int p_handle) const;
	int handle_count() const { return entries.size(); }
	int lease_count() const;
};

} // namespace agent
