#include "resource/resource_store.h"

#include "core/object/class_db.h"
#include "core/object/object.h"

namespace agent {

namespace {
constexpr int RESOURCE_MAX_HANDLES = 256;
}

ResourceStore::~ResourceStore() {
	clear();
}

String ResourceStore::_canonical_path(const String &p_path) const {
	return p_path.replace("\\", "/").simplify_path();
}

int ResourceStore::acquire(const Ref<Resource> &p_resource, const String &p_path, const String &p_session,
		String &r_code, String &r_message) {
	if (p_resource.is_null()) {
		r_code = "invalid_params";
		r_message = "resource must not be null";
		return 0;
	}
	const String path = _canonical_path(p_path);
	if (!path.is_empty()) {
		HashMap<String, uint64_t>::Iterator existing = by_path.find(path);
		if (existing) {
			Entry *entry = entries[existing->value];
			if (entry != nullptr) {
				entry->sessions.insert(p_session);
				return int(entry->handle);
			}
			by_path.erase(path);
		}
	}

	if (int(entries.size()) >= max_handles) {
		r_code = "too_large";
		r_message = vformat("resource handle limit reached (%d); release unused handles", max_handles);
		return 0;
	}

	Entry *entry = memnew(Entry);
	entry->handle = next_handle++;
	entry->resource = p_resource;
	entry->path = path;
	entry->type = p_resource->get_class();
	entry->revision = ++revision_counter;
	entry->sessions.insert(p_session);
	entries[entry->handle] = entry;
	if (!path.is_empty()) {
		by_path[path] = entry->handle;
	}
	return int(entry->handle);
}

int ResourceStore::create(const String &p_type, const String &p_session, String &r_code, String &r_message) {
	if (!ClassDB::class_exists(p_type) || !ClassDB::can_instantiate(p_type)) {
		r_code = "invalid_params";
		r_message = vformat("resource type '%s' is unknown or cannot be instantiated", p_type);
		return 0;
	}
	Object *object = ClassDB::instantiate(p_type);
	Resource *resource = Object::cast_to<Resource>(object);
	if (resource == nullptr) {
		if (object != nullptr) {
			memdelete(object);
		}
		r_code = "invalid_params";
		r_message = vformat("type '%s' is not a Resource", p_type);
		return 0;
	}

	// ClassDB::instantiate() leaves one initial reference. Ref(T*) calls
	// init_ref(), which consumes it; the store then owns the only strong ref.
	Ref<Resource> ref(resource);
	return acquire(ref, String(), p_session, r_code, r_message);
}

Resource *ResourceStore::resolve(int p_handle, const String &p_session, ResourceHandleStatus &r_status) const {
	if (p_handle <= 0) {
		r_status = ResourceHandleStatus::UNKNOWN;
		return nullptr;
	}
	HashMap<uint64_t, Entry *>::ConstIterator it = entries.find(uint64_t(p_handle));
	if (!it) {
		r_status = dead_handles.has(uint64_t(p_handle)) ? ResourceHandleStatus::STALE : ResourceHandleStatus::UNKNOWN;
		return nullptr;
	}
	Entry *entry = it->value;
	if (entry == nullptr || !entry->sessions.has(p_session)) {
		r_status = ResourceHandleStatus::UNKNOWN;
		return nullptr;
	}
	r_status = ResourceHandleStatus::OK;
	return entry->resource.ptr();
}

int ResourceStore::handle_for(const Resource *p_resource, const String &p_session) const {
	if (p_resource == nullptr) {
		return 0;
	}
	for (const KeyValue<uint64_t, Entry *> &kv : entries) {
		const Entry *entry = kv.value;
		if (entry != nullptr && entry->resource.ptr() == p_resource && entry->sessions.has(p_session)) {
			return int(entry->handle);
		}
	}
	return 0;
}

bool ResourceStore::release(int p_handle, const String &p_session) {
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

int ResourceStore::release_session(const String &p_session) {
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

void ResourceStore::clear() {
	for (const KeyValue<uint64_t, Entry *> &kv : entries) {
		memdelete(kv.value);
	}
	entries.clear();
	by_path.clear();
	dead_handles.clear();
	next_handle = 1;
	revision_counter = 0;
}

bool ResourceStore::assign_path(int p_handle, const String &p_path) {
	HashMap<uint64_t, Entry *>::Iterator it = entries.find(uint64_t(p_handle));
	if (!it || it->value == nullptr) {
		return false;
	}
	Entry *entry = it->value;
	const String path = _canonical_path(p_path);
	if (!entry->path.is_empty()) {
		HashMap<String, uint64_t>::Iterator old = by_path.find(entry->path);
		if (old && old->value == uint64_t(p_handle)) {
			by_path.erase(entry->path);
		}
	}
	entry->path = path;
	if (!path.is_empty()) {
		by_path[path] = uint64_t(p_handle);
	}
	entry->resource->set_path(path, true);
	entry->type = entry->resource->get_class();
	return true;
}

void ResourceStore::bump_revision(int p_handle) {
	HashMap<uint64_t, Entry *>::Iterator it = entries.find(uint64_t(p_handle));
	if (it && it->value != nullptr) {
		it->value->revision = ++revision_counter;
	}
}

String ResourceStore::path_of(int p_handle) const {
	HashMap<uint64_t, Entry *>::ConstIterator it = entries.find(uint64_t(p_handle));
	return it && it->value != nullptr ? it->value->path : String();
}

bool ResourceStore::has_path(const String &p_path) const {
	return by_path.has(_canonical_path(p_path));
}

int ResourceStore::handle_at_path(const String &p_path) const {
	HashMap<String, uint64_t>::ConstIterator it = by_path.find(_canonical_path(p_path));
	return it ? int(it->value) : 0;
}

bool ResourceStore::replace_resource(int p_handle, const Ref<Resource> &p_resource) {
	if (p_resource.is_null()) {
		return false;
	}
	HashMap<uint64_t, Entry *>::Iterator it = entries.find(uint64_t(p_handle));
	if (!it || it->value == nullptr) {
		return false;
	}
	Entry *entry = it->value;
	entry->resource = p_resource;
	entry->type = p_resource->get_class();
	entry->revision = ++revision_counter;
	return true;
}

uint64_t ResourceStore::revision_of(int p_handle) const {
	HashMap<uint64_t, Entry *>::ConstIterator it = entries.find(uint64_t(p_handle));
	return it && it->value != nullptr ? it->value->revision : 0;
}

int ResourceStore::lease_count() const {
	int count = 0;
	for (const KeyValue<uint64_t, Entry *> &kv : entries) {
		if (kv.value != nullptr) {
			count += kv.value->sessions.size();
		}
	}
	return count;
}

void ResourceStore::_erase_entry(uint64_t p_handle) {
	HashMap<uint64_t, Entry *>::Iterator it = entries.find(p_handle);
	if (!it) {
		return;
	}
	Entry *entry = it->value;
	if (entry != nullptr) {
		if (!entry->path.is_empty()) {
			HashMap<String, uint64_t>::Iterator path_it = by_path.find(entry->path);
			if (path_it && path_it->value == p_handle) {
				by_path.erase(entry->path);
			}
		}
		memdelete(entry);
	}
	entries.erase(p_handle);
	dead_handles.insert(p_handle);
}

} // namespace agent
