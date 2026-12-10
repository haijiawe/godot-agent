#include "engine/engine_object_store.h"

#include "core/io/resource.h"
#include "core/object/class_db.h"
#include "core/os/memory.h"
#include "core/templates/vector.h"

namespace agent {

EngineObjectStore::~EngineObjectStore() {
	clear();
}

void EngineObjectStore::_free_entry(Entry *p_entry) {
	if (p_entry == nullptr) {
		return;
	}
	if (p_entry->ref.is_valid()) {
		// The strong reference is the only owner of a RefCounted object.
		p_entry->ref = Ref<RefCounted>();
	} else if (p_entry->owned && p_entry->object != nullptr) {
		memdelete(p_entry->object);
	}
	memdelete(p_entry);
}

void EngineObjectStore::_erase_entry(uint64_t p_handle) {
	Entry *entry = nullptr;
	HashMap<uint64_t, Entry *>::Iterator it = entries.find(p_handle);
	if (it) {
		entry = it->value;
		entries.erase(p_handle);
	}
	dead_handles.insert(p_handle);
	if (entry != nullptr) {
		uint64_t *mapped = by_object.getptr(uint64_t(entry->object_id));
		if (mapped != nullptr && *mapped == p_handle) {
			by_object.erase(uint64_t(entry->object_id));
		}
		_free_entry(entry);
	}
}

int EngineObjectStore::create(const String &p_class, const String &p_session, String &r_code, String &r_message) {
	const StringName cls(p_class);
	if (!ClassDB::class_exists(cls)) {
		r_code = "not_found";
		r_message = vformat("class '%s' does not exist", p_class);
		return 0;
	}
	if (!ClassDB::can_instantiate(cls)) {
		r_code = "precondition_failed";
		r_message = vformat("class '%s' cannot be instantiated", p_class);
		return 0;
	}
	if (int(entries.size()) >= max_handles) {
		r_code = "too_large";
		r_message = vformat("engine object handle limit reached (%d); release unused handles", max_handles);
		return 0;
	}

	Object *object = ClassDB::instantiate(cls);
	if (object == nullptr) {
		r_code = "precondition_failed";
		r_message = vformat("ClassDB::instantiate('%s') returned null", p_class);
		return 0;
	}

	Entry *entry = memnew(Entry);
	entry->handle = next_handle++;
	entry->object = object;
	entry->object_id = object->get_instance_id();
	entry->class_name = object->get_class();
	entry->session = p_session;
	entry->owned = true;
	entry->attached = false;
	entry->origin = "detached";

	RefCounted *ref_counted = Object::cast_to<RefCounted>(object);
	if (ref_counted != nullptr) {
		// ClassDB::instantiate() leaves one initial reference. Ref(T*) consumes
		// it, so the store owns the only strong reference until release.
		entry->ref = Ref<RefCounted>(ref_counted);
		entry->ref_counted = true;
	}

	entries[entry->handle] = entry;
	by_object[uint64_t(entry->object_id)] = entry->handle;
	return int(entry->handle);
}

int EngineObjectStore::attach(Object *p_object, const String &p_session, const String &p_origin, const String &p_label,
		String &r_code, String &r_message) {
	if (p_object == nullptr) {
		r_code = "precondition_failed";
		r_message = "cannot attach a null object";
		return 0;
	}
	const int existing = handle_for(p_object, p_session);
	if (existing > 0) {
		return existing;
	}
	if (int(entries.size()) >= max_handles) {
		r_code = "too_large";
		r_message = vformat("engine object handle limit reached (%d); release unused handles", max_handles);
		return 0;
	}

	Entry *entry = memnew(Entry);
	entry->handle = next_handle++;
	entry->object = p_object;
	entry->object_id = p_object->get_instance_id();
	entry->class_name = p_object->get_class();
	entry->session = p_session;
	entry->owned = false;
	entry->attached = true;
	entry->origin = p_origin;
	entry->label = p_label;

	RefCounted *ref_counted = Object::cast_to<RefCounted>(p_object);
	if (ref_counted != nullptr) {
		// Borrowed resources must stay alive even if the caller drops its Ref.
		entry->ref = Ref<RefCounted>(ref_counted);
		entry->ref_counted = true;
	}

	entries[entry->handle] = entry;
	by_object[uint64_t(entry->object_id)] = entry->handle;
	return int(entry->handle);
}

Object *EngineObjectStore::resolve(int p_handle, const String &p_session, EngineObjectHandleStatus &r_status) {
	if (p_handle <= 0) {
		r_status = EngineObjectHandleStatus::UNKNOWN;
		return nullptr;
	}
	HashMap<uint64_t, Entry *>::Iterator it = entries.find(uint64_t(p_handle));
	if (!it) {
		r_status = dead_handles.has(uint64_t(p_handle)) ? EngineObjectHandleStatus::STALE : EngineObjectHandleStatus::UNKNOWN;
		return nullptr;
	}
	Entry *entry = it->value;
	if (entry == nullptr || entry->session != p_session) {
		r_status = EngineObjectHandleStatus::UNKNOWN;
		return nullptr;
	}
	if (entry->ref_counted) {
		if (entry->ref.is_null() || entry->ref.ptr() == nullptr) {
			_erase_entry(uint64_t(p_handle));
			r_status = EngineObjectHandleStatus::STALE;
			return nullptr;
		}
		r_status = EngineObjectHandleStatus::OK;
		return entry->ref.ptr();
	}
	Object *live = ObjectDB::get_instance(entry->object_id);
	if (live == nullptr || live != entry->object) {
		_erase_entry(uint64_t(p_handle));
		r_status = EngineObjectHandleStatus::STALE;
		return nullptr;
	}
	r_status = EngineObjectHandleStatus::OK;
	return entry->object;
}

bool EngineObjectStore::release(int p_handle, const String &p_session) {
	HashMap<uint64_t, Entry *>::Iterator it = entries.find(uint64_t(p_handle));
	if (!it || it->value == nullptr || it->value->session != p_session) {
		return false;
	}
	_erase_entry(uint64_t(p_handle));
	return true;
}

int EngineObjectStore::release_session(const String &p_session) {
	Vector<uint64_t> handles;
	for (const KeyValue<uint64_t, Entry *> &kv : entries) {
		if (kv.value != nullptr && kv.value->session == p_session) {
			handles.push_back(kv.key);
		}
	}
	for (int i = 0; i < handles.size(); i++) {
		_erase_entry(handles[i]);
	}
	return handles.size();
}

void EngineObjectStore::clear() {
	Vector<uint64_t> handles;
	for (const KeyValue<uint64_t, Entry *> &kv : entries) {
		handles.push_back(kv.key);
	}
	for (int i = 0; i < handles.size(); i++) {
		_erase_entry(handles[i]);
	}
	entries.clear();
	by_object.clear();
	dead_handles.clear();
	next_handle = 1;
}

int EngineObjectStore::handle_for(const Object *p_object, const String &p_session) const {
	if (p_object == nullptr) {
		return 0;
	}
	HashMap<uint64_t, uint64_t>::ConstIterator it = by_object.find(uint64_t(p_object->get_instance_id()));
	if (it) {
		HashMap<uint64_t, Entry *>::ConstIterator entry_it = entries.find(it->value);
		if (entry_it && entry_it->value != nullptr && entry_it->value->session == p_session) {
			return int(it->value);
		}
	}
	// by_object holds one handle per instance id; a second session may still own
	// another handle. Fall back to a linear lookup so attach() stays idempotent.
	for (const KeyValue<uint64_t, Entry *> &kv : entries) {
		if (kv.value != nullptr && kv.value->session == p_session &&
				kv.value->object_id == p_object->get_instance_id()) {
			return int(kv.key);
		}
	}
	return 0;
}

bool EngineObjectStore::is_attached(int p_handle, const String &p_session) const {
	HashMap<uint64_t, Entry *>::ConstIterator it = entries.find(uint64_t(p_handle));
	return it && it->value != nullptr && it->value->session == p_session && it->value->attached;
}

String EngineObjectStore::origin_of(int p_handle, const String &p_session) const {
	HashMap<uint64_t, Entry *>::ConstIterator it = entries.find(uint64_t(p_handle));
	if (!it || it->value == nullptr || it->value->session != p_session) {
		return String();
	}
	return it->value->origin;
}

String EngineObjectStore::label_of(int p_handle, const String &p_session) const {
	HashMap<uint64_t, Entry *>::ConstIterator it = entries.find(uint64_t(p_handle));
	if (!it || it->value == nullptr || it->value->session != p_session) {
		return String();
	}
	return it->value->label;
}

int EngineObjectStore::session_count(const String &p_session) const {
	int count = 0;
	for (const KeyValue<uint64_t, Entry *> &kv : entries) {
		if (kv.value != nullptr && kv.value->session == p_session) {
			count++;
		}
	}
	return count;
}

Array EngineObjectStore::snapshot(const String &p_session, int p_limit) const {
	Array out;
	for (const KeyValue<uint64_t, Entry *> &kv : entries) {
		if (kv.value == nullptr || kv.value->session != p_session) {
			continue;
		}
		if (out.size() >= p_limit) {
			break;
		}
		Dictionary item;
		item["handle"] = int(kv.value->handle);
		item["class"] = kv.value->class_name;
		item["is_resource"] = Object::cast_to<Resource>(kv.value->object) != nullptr;
		item["is_refcounted"] = kv.value->ref_counted;
		item["attached"] = kv.value->attached;
		item["origin"] = kv.value->origin;
		item["label"] = kv.value->label;
		out.push_back(item);
	}
	return out;
}

int EngineObjectStore::lease_count() const {
	return entries.size();
}

} // namespace agent
