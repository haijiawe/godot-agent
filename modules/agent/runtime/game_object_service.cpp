#include "runtime/game_object_service.h"

#include "agent_host.h"
#include "resource/resource_value.h"

#include "core/io/resource_loader.h"
#include "core/object/class_db.h"
#include "core/object/method_bind.h"
#include "core/object/method_info.h"
#include "core/object/property_info.h"
#include "core/object/script_language.h"
#include "core/templates/hash_set.h"
#include "core/templates/local_vector.h"
#include "core/variant/callable.h"
#include "scene/main/node.h"
#include "scene/main/scene_tree.h"
#include "scene/main/window.h"

namespace agent {

namespace {

constexpr int MAX_LIST = 256;
constexpr int MAX_TREE = 2000;
constexpr int MAX_AUTO_HANDLES = 64;

bool _find_property(Object *p_object, const String &p_name, PropertyInfo &r_info) {
	List<PropertyInfo> properties;
	p_object->get_property_list(&properties);
	for (const PropertyInfo &pi : properties) {
		if (pi.usage & (PROPERTY_USAGE_GROUP | PROPERTY_USAGE_CATEGORY | PROPERTY_USAGE_SUBGROUP)) {
			continue;
		}
		if (String(pi.name) == p_name) {
			r_info = pi;
			return true;
		}
	}
	return false;
}

bool _object_matches_property(const Object *p_object, const PropertyInfo &p_info) {
	if (p_object == nullptr) {
		return false;
	}
	if (!p_info.class_name.is_empty() && !p_object->is_class(p_info.class_name)) {
		return false;
	}
	if (p_info.hint == PROPERTY_HINT_RESOURCE_TYPE && !p_info.hint_string.is_empty()) {
		const Vector<String> parts = p_info.hint_string.split(",");
		for (const String &part : parts) {
			const String name = part.strip_edges();
			if (!name.is_empty() && p_object->is_class(name)) {
				return true;
			}
		}
		return false;
	}
	return true;
}

bool _method_is_blocked(const String &p_method) {
	static const char *blocked[] = {
		"free", "queue_free", "call_deferred", "set_deferred", "add_child", "add_sibling",
		"remove_child", "reparent", "set_owner", "set_scene_file_path", "change_scene_to_file",
		"change_scene_to_packed", "quit"
	};
	for (const char *name : blocked) {
		if (p_method == name) {
			return true;
		}
	}
	return false;
}

Array _arg_list(const Vector<PropertyInfo> &p_args) {
	Array out;
	for (const PropertyInfo &pi : p_args) {
		Dictionary arg;
		arg["name"] = String(pi.name);
		arg["type"] = Variant::get_type_name(pi.type);
		out.push_back(arg);
	}
	return out;
}

bool _node_type_is_blocked(const String &p_type) {
	static const char *blocked[] = {
		"SceneTree", "MainLoop", "Window", "Viewport", "SubViewport"
	};
	for (const char *name : blocked) {
		if (ClassDB::is_parent_class(p_type, name)) {
			return true;
		}
	}
	return false;
}

Node *_find_scene_node(Node *p_root, const String &p_path) {
	if (p_root == nullptr || p_path.is_empty()) {
		return nullptr;
	}
	String path = p_path.strip_edges();
	if (path == "/root" || path == "root") {
		return p_root;
	}
	Node *node = p_root->get_node_or_null(NodePath(path));
	if (node == nullptr && !path.begins_with("/")) {
		node = p_root->get_node_or_null(NodePath(path));
	}
	return node;
}

} // namespace

GameObjectService::GameObjectService(AgentHost *p_host) :
		host(p_host) {
}

GameObjectService::~GameObjectService() {
	clear();
}

void GameObjectService::clear() {
	store.clear();
}

Object *GameObjectService::_resolve(int p_handle, Dictionary &r_data, String &r_code, String &r_message) {
	EngineObjectHandleStatus status = EngineObjectHandleStatus::UNKNOWN;
	Object *object = store.resolve(p_handle, _session(), status);
	if (status == EngineObjectHandleStatus::OK && object != nullptr) {
		return object;
	}
	r_data["handle"] = p_handle;
	r_data["status"] = status == EngineObjectHandleStatus::STALE ? "stale" : "unknown";
	r_code = status == EngineObjectHandleStatus::STALE ? "stale_handle" : "not_found";
	r_message = status == EngineObjectHandleStatus::STALE ? "game object handle is stale" : "game object handle is unknown";
	return nullptr;
}

Dictionary GameObjectService::_object_value(Object *p_object, int &r_handles) {
	Dictionary out;
	out["type"] = "Object";
	out["class"] = p_object->get_class();
	out["instance_id"] = int64_t(p_object->get_instance_id());
	out["is_node"] = Object::cast_to<Node>(p_object) != nullptr;
	out["is_resource"] = Object::cast_to<Resource>(p_object) != nullptr;
	out["is_refcounted"] = Object::cast_to<RefCounted>(p_object) != nullptr;
	const int existing = store.handle_for(p_object, _session());
	if (existing == 0 && r_handles >= MAX_AUTO_HANDLES) {
		out["handle"] = 0;
		out["handle_omitted"] = true;
		return out;
	}
	String code;
	String message;
	const int handle = store.attach(p_object, _session(), "return", p_object->get_class(), code, message);
	if (handle > 0) {
		if (existing == 0) {
			r_handles++;
		}
		out["handle"] = handle;
		out["attached"] = true;
		out["origin"] = "return";
		out["label"] = p_object->get_class();
	} else {
		out["handle"] = 0;
		out["attach_error"] = code;
		out["attach_message"] = message;
	}
	return out;
}

Variant GameObjectService::_value(const Variant &p_value, bool p_handle_objects, int p_depth, int &r_handles,
		bool &r_truncated) {
	if (p_depth > 8) {
		Dictionary out;
		out["type"] = "truncated";
		out["reason"] = "max depth";
		return out;
	}
	if (p_value.get_type() == Variant::OBJECT) {
		Object *object = p_value;
		if (object == nullptr) {
			return Variant();
		}
		if (!p_handle_objects) {
			Dictionary out;
			out["type"] = "Object";
			out["class"] = object->get_class();
			out["instance_id"] = int64_t(object->get_instance_id());
			return out;
		}
		return _object_value(object, r_handles);
	}
	if (p_value.get_type() == Variant::ARRAY) {
		const Array source = p_value;
		Array out;
		const int count = MIN(source.size(), 256);
		for (int i = 0; i < count; i++) {
			out.push_back(_value(source[i], p_handle_objects, p_depth + 1, r_handles, r_truncated));
		}
		if (source.size() > count) {
			Dictionary tail;
			tail["type"] = "truncated";
			tail["dropped"] = source.size() - count;
			out.push_back(tail);
			r_truncated = true;
		}
		return out;
	}
	if (p_value.get_type() == Variant::DICTIONARY) {
		const Dictionary source = p_value;
		Dictionary out;
		int count = 0;
		for (const KeyValue<Variant, Variant> &kv : source) {
			if (count++ >= 256) {
				out["__truncated__"] = source.size() - 256;
				r_truncated = true;
				break;
			}
			out[String(kv.key)] = _value(kv.value, p_handle_objects, p_depth + 1, r_handles, r_truncated);
		}
		return out;
	}
	Array warnings;
	return resource_value::sanitize(p_value, host->get_resource_store(), _session(), warnings, p_depth);
}

bool GameObjectService::_coerce_value(const PropertyInfo &p_info, const Variant &p_value, Variant &r_out,
		Dictionary &r_data, String &r_code, String &r_message) {
	if (p_info.type == Variant::OBJECT) {
		if (p_value.get_type() == Variant::NIL) {
			r_out = Variant();
			return true;
		}
		if (p_value.get_type() == Variant::OBJECT) {
			Object *object = p_value;
			if (!_object_matches_property(object, p_info)) {
				r_data["expected"] = p_info.class_name.is_empty() ? p_info.hint_string : String(p_info.class_name);
				r_data["got"] = object != nullptr ? object->get_class() : "null";
				r_code = "invalid_params";
				r_message = "object type does not match";
				return false;
			}
			r_out = p_value;
			return true;
		}
		if (p_value.get_type() != Variant::DICTIONARY) {
			r_data["expected"] = "{\"object\": <game handle>} or null";
			r_data["got"] = Variant::get_type_name(p_value.get_type());
			r_code = "invalid_params";
			r_message = "object value must use a game object handle";
			return false;
		}
		const Dictionary dict = p_value;
		int handle = 0;
		if (dict.has("object") && dict["object"].get_type() == Variant::INT) {
			handle = int(int64_t(dict["object"]));
		} else if (dict.has("handle") && dict["handle"].get_type() == Variant::INT) {
			handle = int(int64_t(dict["handle"]));
		}
		if (handle <= 0) {
			r_data["expected"] = "{\"object\": <game handle>} or null";
			r_data["got"] = "missing handle";
			r_code = "invalid_params";
			r_message = "object value is missing a handle";
			return false;
		}
		Dictionary detail;
		String code;
		String message;
		Object *object = _resolve(handle, detail, code, message);
		if (object == nullptr) {
			r_data = detail;
			r_code = code;
			r_message = message;
			return false;
		}
		if (!_object_matches_property(object, p_info)) {
			r_data["handle"] = handle;
			r_data["expected"] = p_info.class_name.is_empty() ? p_info.hint_string : String(p_info.class_name);
			r_data["got"] = object->get_class();
			r_code = "invalid_params";
			r_message = "object type does not match";
			return false;
		}
		r_out = Variant(object);
		return true;
	}
	String expected;
	String got;
	if (!resource_value::coerce(p_value, p_info, host->get_resource_store(), _session(), r_out, expected, got,
				r_code)) {
		r_data["expected"] = expected;
		r_data["got"] = got;
		r_message = "value does not match the property type";
		return false;
	}
	return true;
}

Dictionary GameObjectService::_describe(Object *p_object, int p_handle, const Array &p_names, int p_limit) {
	Dictionary out;
	out["handle"] = p_handle;
	out["class"] = p_object->get_class();
	Array inherits;
	StringName parent = ClassDB::get_parent_class(p_object->get_class());
	while (parent != StringName()) {
		inherits.push_back(String(parent));
		parent = ClassDB::get_parent_class(parent);
	}
	out["inherits"] = inherits;
	out["instance_id"] = int64_t(p_object->get_instance_id());
	out["is_node"] = Object::cast_to<Node>(p_object) != nullptr;
	out["is_resource"] = Object::cast_to<Resource>(p_object) != nullptr;
	out["is_refcounted"] = Object::cast_to<RefCounted>(p_object) != nullptr;
	out["attached"] = store.is_attached(p_handle, _session());
	out["origin"] = store.origin_of(p_handle, _session());
	out["label"] = store.label_of(p_handle, _session());
	Ref<Script> script = p_object->get_script();
	if (script.is_valid()) {
		out["script"] = script->get_path();
	}

	HashSet<String> wanted;
	HashSet<String> found;
	for (int i = 0; i < p_names.size(); i++) {
		wanted.insert(String(p_names[i]));
	}

	Array properties;
	List<PropertyInfo> property_list;
	p_object->get_property_list(&property_list);
	int property_total = 0;
	for (const PropertyInfo &pi : property_list) {
		if (pi.usage & (PROPERTY_USAGE_GROUP | PROPERTY_USAGE_CATEGORY | PROPERTY_USAGE_SUBGROUP)) {
			continue;
		}
		const String name = String(pi.name);
		if (!wanted.is_empty() && !wanted.has(name)) {
			continue;
		}
		if (wanted.has(name)) {
			found.insert(name);
		}
		property_total++;
		if (properties.size() >= p_limit) {
			continue;
		}
		Dictionary item;
		item["name"] = name;
		item["type"] = Variant::get_type_name(pi.type);
		item["class_name"] = String(pi.class_name);
		item["hint"] = int64_t(pi.hint);
		item["hint_string"] = pi.hint_string;
		item["usage"] = int64_t(pi.usage);
		properties.push_back(item);
	}

	Array methods;
	List<MethodInfo> method_list;
	p_object->get_method_list(&method_list);
	int method_total = 0;
	for (const MethodInfo &mi : method_list) {
		const String name = String(mi.name);
		if (!wanted.is_empty() && !wanted.has(name)) {
			continue;
		}
		if (wanted.has(name)) {
			found.insert(name);
		}
		method_total++;
		if (methods.size() >= p_limit) {
			continue;
		}
		Dictionary item;
		item["name"] = name;
		item["return_type"] = Variant::get_type_name(mi.return_val.type);
		item["args"] = _arg_list(mi.arguments);
		item["default_args"] = mi.default_arguments;
		item["flags"] = int64_t(mi.flags);
		methods.push_back(item);
	}

	Array signals;
	List<MethodInfo> signal_list;
	p_object->get_signal_list(&signal_list);
	int signal_total = 0;
	for (const MethodInfo &si : signal_list) {
		const String name = String(si.name);
		if (!wanted.is_empty() && !wanted.has(name)) {
			continue;
		}
		if (wanted.has(name)) {
			found.insert(name);
		}
		signal_total++;
		if (signals.size() >= p_limit) {
			continue;
		}
		Dictionary item;
		item["name"] = name;
		item["args"] = _arg_list(si.arguments);
		signals.push_back(item);
	}

	Dictionary counts;
	counts["properties"] = property_total;
	counts["methods"] = method_total;
	counts["signals"] = signal_total;
	out["properties"] = properties;
	out["methods"] = methods;
	out["signals"] = signals;
	out["counts"] = counts;
	out["truncated"] = property_total > properties.size() || method_total > methods.size() || signal_total > signals.size();
	Array missing;
	for (int i = 0; i < p_names.size(); i++) {
		const String name = String(p_names[i]);
		if (!found.has(name)) {
			missing.push_back(name);
		}
	}
	out["missing"] = missing;
	return out;
}

bool GameObjectService::_attach(const Dictionary &p_args, bool p_dry_run, Dictionary &r_data, String &r_code,
		String &r_message) {
	String kind = String(p_args.get("kind", "auto")).strip_edges().to_lower();
	String path = String(p_args.get("path", "")).strip_edges();
	if (kind == "auto") {
		kind = path.begins_with("res://") ? "resource" : "node";
	}
	if (kind != "node" && kind != "resource") {
		Array allowed;
		allowed.push_back("node");
		allowed.push_back("resource");
		allowed.push_back("auto");
		r_data["kind"] = kind;
		r_data["allowed"] = allowed;
		r_code = "invalid_params";
		r_message = "unknown runtime.object attach kind";
		return false;
	}
	r_data["kind"] = kind;
	Object *object = nullptr;
	Ref<Resource> attached_resource;
	String label = path;
	if (kind == "node") {
		SceneTree *tree = SceneTree::get_singleton();
		Node *root = tree != nullptr ? tree->get_root() : nullptr;
		if (root == nullptr) {
			r_code = "precondition_failed";
			r_message = "game SceneTree is not available";
			return false;
		}
		if (path.is_empty()) {
			path = "/root";
		}
		Node *node = path == "/root" ? root : root->get_node_or_null(NodePath(path));
		if (node == nullptr && !path.begins_with("/")) {
			node = root->get_node_or_null(NodePath(path));
		}
		if (node == nullptr) {
			r_data["path"] = path;
			Array children;
			for (int i = 0; i < root->get_child_count(); i++) {
				children.push_back(String(root->get_child(i)->get_path()));
			}
			r_data["available"] = children;
			r_code = "not_found";
			r_message = "game node does not exist";
			return false;
		}
		object = node;
		label = String(node->get_path());
	} else {
		if (!path.begins_with("res://")) {
			r_data["path"] = path;
			r_data["reason"] = "path is not res://";
			r_code = "invalid_params";
			r_message = "resource path must be inside res://";
			return false;
		}
		if (!ResourceLoader::exists(path)) {
			r_data["path"] = path;
			r_code = "not_found";
			r_message = "resource does not exist";
			return false;
		}
		const Ref<Resource> resource = ResourceLoader::load(path, "", ResourceLoader::CACHE_MODE_REUSE);
		if (resource.is_null()) {
			r_data["path"] = path;
			r_code = "precondition_failed";
			r_message = "resource could not be loaded";
			return false;
		}
		attached_resource = resource;
		object = attached_resource.ptr();
		label = path;
	}
	const int existing = store.handle_for(object, _session());
	if (p_dry_run) {
		r_data["path"] = path;
		r_data["label"] = label;
		r_data["class"] = object->get_class();
		r_data["existing"] = existing > 0;
		r_data["would_attach"] = true;
		r_data["dry_run"] = true;
		return true;
	}
	String code;
	String message;
	const int handle = store.attach(object, _session(), kind, label, code, message);
	if (handle <= 0) {
		r_data["path"] = path;
		r_code = code;
		r_message = message;
		return false;
	}
	r_data["handle"] = handle;
	r_data["path"] = path;
	r_data["label"] = label;
	r_data["class"] = object->get_class();
	r_data["existing"] = existing == handle;
	r_data["attached"] = true;
	r_data["origin"] = kind;
	return true;
}

bool GameObjectService::_tree(const Dictionary &p_args, Dictionary &r_data, String &r_code, String &r_message) {
	SceneTree *tree = SceneTree::get_singleton();
	Node *root = tree != nullptr ? tree->get_root() : nullptr;
	if (root == nullptr) {
		r_code = "precondition_failed";
		r_message = "game SceneTree is not available";
		return false;
	}
	String path = String(p_args.get("path", "/root")).strip_edges();
	if (path.is_empty()) {
		path = "/root";
	}
	Node *start = path == "/root" ? root : root->get_node_or_null(NodePath(path));
	if (start == nullptr && !path.begins_with("/")) {
		start = root->get_node_or_null(NodePath(path));
	}
	if (start == nullptr) {
		r_data["path"] = path;
		r_code = "not_found";
		r_message = "game node does not exist";
		return false;
	}
	const int depth = CLAMP(int(p_args.get("depth", 2)), 0, 16);
	const int limit = CLAMP(int(p_args.get("limit", 200)), 1, MAX_TREE);
	struct Item {
		Node *node = nullptr;
		int depth = 0;
	};
	Vector<Item> queue;
	Item first;
	first.node = start;
	first.depth = 0;
	queue.push_back(first);
	Array nodes;
	int cursor = 0;
	bool truncated = false;
	while (cursor < queue.size()) {
		const Item item = queue[cursor++];
		if (nodes.size() >= limit) {
			truncated = true;
			break;
		}
		Node *node = item.node;
		Dictionary entry;
		entry["path"] = String(node->get_path());
		entry["name"] = String(node->get_name());
		entry["class"] = node->get_class();
		entry["depth"] = item.depth;
		entry["children"] = node->get_child_count();
		const String scene_path = node->get_scene_file_path();
		if (!scene_path.is_empty()) {
			entry["scene_file_path"] = scene_path;
		}
		Ref<Script> script = node->get_script();
		if (script.is_valid()) {
			entry["script"] = script->get_path();
		}
		nodes.push_back(entry);
		if (item.depth < depth) {
			for (int i = 0; i < node->get_child_count(); i++) {
				Item child;
				child.node = node->get_child(i);
				child.depth = item.depth + 1;
				queue.push_back(child);
			}
		}
	}
	r_data["root"] = String(start->get_path());
	r_data["nodes"] = nodes;
	r_data["count"] = nodes.size();
	r_data["truncated"] = truncated;
	return true;
}

bool GameObjectService::_inspect(const Dictionary &p_args, Dictionary &r_data, String &r_code, String &r_message) {
	const int handle = int(p_args.get("handle", 0));
	Dictionary detail;
	Object *object = _resolve(handle, detail, r_code, r_message);
	if (object == nullptr) {
		r_data = detail;
		return false;
	}
	Array names;
	if (p_args.has("names") && p_args["names"].get_type() == Variant::ARRAY) {
		names = p_args["names"];
	}
	const int limit = CLAMP(int(p_args.get("limit", 100)), 1, MAX_LIST);
	r_data = _describe(object, handle, names, limit);
	return true;
}

bool GameObjectService::_get(const Dictionary &p_args, bool p_dry_run, Dictionary &r_data, String &r_code,
		String &r_message) {
	const int handle = int(p_args.get("handle", 0));
	Dictionary detail;
	Object *object = _resolve(handle, detail, r_code, r_message);
	if (object == nullptr) {
		r_data = detail;
		return false;
	}
	Array names;
	if (p_args.has("names") && p_args["names"].get_type() == Variant::ARRAY) {
		names = p_args["names"];
	}
	const int limit = CLAMP(int(p_args.get("limit", 100)), 1, MAX_LIST);
	const bool handle_objects = bool(p_args.get("handle_objects", true));
	Dictionary values;
	int handles_created = 0;
	bool values_truncated = false;
	if (!names.is_empty()) {
		for (int i = 0; i < names.size(); i++) {
			const String name = String(names[i]).strip_edges();
			PropertyInfo info;
			if (name.is_empty() || !_find_property(object, name, info)) {
				r_data["handle"] = handle;
				r_data["property"] = name;
				r_code = "not_found";
				r_message = "property does not exist";
				return false;
			}
			values[name] = _value(object->get(name), handle_objects, 0, handles_created, values_truncated);
			if (values.size() >= limit) {
				values_truncated = i + 1 < names.size();
				break;
			}
		}
	} else {
		List<PropertyInfo> properties;
		object->get_property_list(&properties);
		for (const PropertyInfo &pi : properties) {
			if (pi.usage & (PROPERTY_USAGE_GROUP | PROPERTY_USAGE_CATEGORY | PROPERTY_USAGE_SUBGROUP)) {
				continue;
			}
			if (values.size() >= limit) {
				values_truncated = true;
				break;
			}
			const String name = String(pi.name);
			values[name] = _value(object->get(name), handle_objects, 0, handles_created, values_truncated);
		}
	}
	r_data["handle"] = handle;
	r_data["class"] = object->get_class();
	r_data["properties"] = values;
	r_data["count"] = values.size();
	r_data["truncated"] = values_truncated;
	r_data["handles_created"] = handles_created;
	r_data["attached"] = store.is_attached(handle, _session());
	r_data["origin"] = store.origin_of(handle, _session());
	r_data["label"] = store.label_of(handle, _session());
	if (p_dry_run) {
		r_data["dry_run"] = true;
	}
	return true;
}

bool GameObjectService::_set(const Dictionary &p_args, bool p_dry_run, Dictionary &r_data, String &r_code,
		String &r_message) {
	const int handle = int(p_args.get("handle", 0));
	Dictionary detail;
	Object *object = _resolve(handle, detail, r_code, r_message);
	if (object == nullptr) {
		r_data = detail;
		return false;
	}
	const Dictionary properties = p_args.get("properties", Dictionary());
	if (properties.is_empty()) {
		r_data["param"] = "properties";
		r_code = "invalid_params";
		r_message = "set needs at least one property";
		return false;
	}
	if (properties.size() > MAX_LIST) {
		r_data["limit"] = MAX_LIST;
		r_data["got"] = properties.size();
		r_code = "invalid_params";
		r_message = "too many properties";
		return false;
	}
	struct Pending {
		String name;
		Variant value;
	};
	Vector<Pending> pending;
	Dictionary old_values;
	Dictionary new_values;
	Array changed;
	for (const KeyValue<Variant, Variant> &kv : properties) {
		const String name = String(kv.key);
		PropertyInfo info;
		if (!_find_property(object, name, info)) {
			r_data["handle"] = handle;
			r_data["property"] = name;
			r_code = "invalid_params";
			r_message = "property does not exist";
			return false;
		}
		Variant converted;
		Dictionary value_detail;
		if (!_coerce_value(info, kv.value, converted, value_detail, r_code, r_message)) {
			value_detail["handle"] = handle;
			value_detail["property"] = name;
			r_data = value_detail;
			return false;
		}
		Pending item;
		item.name = name;
		item.value = converted;
		pending.push_back(item);
		int old_handles = 0;
		bool old_truncated = false;
		old_values[name] = _value(object->get(name), false, 0, old_handles, old_truncated);
		int new_handles = 0;
		bool new_truncated = false;
		new_values[name] = _value(converted, true, 0, new_handles, new_truncated);
		changed.push_back(name);
	}
	if (p_dry_run) {
		r_data["handle"] = handle;
		r_data["class"] = object->get_class();
		r_data["would_set"] = changed;
		r_data["old_values"] = old_values;
		r_data["new_values"] = new_values;
		r_data["dry_run"] = true;
		return true;
	}
	for (int i = 0; i < pending.size(); i++) {
		object->set(pending[i].name, pending[i].value);
	}
	Dictionary readback;
	int handles_created = 0;
	bool readback_truncated = false;
	for (const Pending &item : pending) {
		readback[item.name] = _value(object->get(item.name), true, 0, handles_created, readback_truncated);
	}
	r_data["handle"] = handle;
	r_data["class"] = object->get_class();
	r_data["changed"] = changed;
	r_data["old_values"] = old_values;
	r_data["new_values"] = readback;
	r_data["attached"] = store.is_attached(handle, _session());
	r_data["origin"] = store.origin_of(handle, _session());
	r_data["label"] = store.label_of(handle, _session());
	r_data["raw"] = true;
	r_data["undo_recorded"] = false;
	r_data["handles_created"] = handles_created;
	return true;
}

bool GameObjectService::_call(const Dictionary &p_args, bool p_dry_run, Dictionary &r_data, String &r_code,
		String &r_message) {
	const int handle = int(p_args.get("handle", 0));
	Dictionary detail;
	Object *object = _resolve(handle, detail, r_code, r_message);
	if (object == nullptr) {
		r_data = detail;
		return false;
	}
	const String method = String(p_args.get("method", "")).strip_edges();
	if (method.is_empty()) {
		r_data["param"] = "method";
		r_code = "invalid_params";
		r_message = "call needs a method";
		return false;
	}
	if (_method_is_blocked(method)) {
		r_data["method"] = method;
		r_data["reason"] = "destructive or scene-tree lifecycle methods are not allowed";
		r_code = "invalid_params";
		r_message = "method is not allowed";
		return false;
	}
	if (!object->has_method(method)) {
		r_data["handle"] = handle;
		r_data["method"] = method;
		r_data["class"] = object->get_class();
		r_code = "not_found";
		r_message = "method does not exist";
		return false;
	}
	const Array input = p_args.get("args", Array());
	MethodInfo method_info;
	bool has_info = false;
	List<MethodInfo> methods;
	object->get_method_list(&methods);
	for (const MethodInfo &mi : methods) {
		if (String(mi.name) == method) {
			method_info = mi;
			has_info = true;
			break;
		}
	}
	const MethodBind *bind = ClassDB::get_method(object->get_class(), StringName(method));
	if (bind != nullptr && !bind->is_vararg()) {
		const int expected = bind->get_argument_count();
		const int min_args = expected - bind->get_default_argument_count();
		if (input.size() < min_args || input.size() > expected) {
			r_data["handle"] = handle;
			r_data["method"] = method;
			r_data["min_args"] = min_args;
			r_data["max_args"] = expected;
			r_data["got"] = input.size();
			r_code = "invalid_params";
			r_message = "wrong argument count";
			return false;
		}
	} else if (bind == nullptr && has_info && !(method_info.flags & METHOD_FLAG_VARARG)) {
		const int expected = method_info.arguments.size();
		const int min_args = expected - method_info.default_arguments.size();
		if (input.size() < min_args || input.size() > expected) {
			r_data["handle"] = handle;
			r_data["method"] = method;
			r_data["min_args"] = min_args;
			r_data["max_args"] = expected;
			r_data["got"] = input.size();
			r_code = "invalid_params";
			r_message = "wrong argument count";
			return false;
		}
	}
	Vector<Variant> values;
	for (int i = 0; i < input.size(); i++) {
		Variant converted = input[i];
		if (has_info && i < method_info.arguments.size()) {
			Dictionary arg_detail;
			if (!_coerce_value(method_info.arguments[i], input[i], converted, arg_detail, r_code, r_message)) {
				arg_detail["handle"] = handle;
				arg_detail["method"] = method;
				arg_detail["argument"] = i;
				r_data = arg_detail;
				return false;
			}
		}
		values.push_back(converted);
	}
	if (p_dry_run) {
		Array types;
		for (int i = 0; i < values.size(); i++) {
			types.push_back(Variant::get_type_name(values[i].get_type()));
		}
		r_data["handle"] = handle;
		r_data["class"] = object->get_class();
		r_data["method"] = method;
		r_data["argc"] = values.size();
		r_data["arg_types"] = types;
		r_data["would_call"] = true;
		r_data["dry_run"] = true;
		return true;
	}
	Vector<const Variant *> pointers;
	for (int i = 0; i < values.size(); i++) {
		pointers.push_back(&values[i]);
	}
	const Variant **argv = pointers.is_empty() ? nullptr : const_cast<const Variant **>(pointers.ptr());
	Callable::CallError call_error;
	const Variant result = object->callp(StringName(method), argv, pointers.size(), call_error);
	if (call_error.error != Callable::CallError::CALL_OK) {
		r_data["handle"] = handle;
		r_data["class"] = object->get_class();
		r_data["method"] = method;
		r_data["call_error"] = int(call_error.error);
		r_data["argument"] = call_error.argument;
		Array arg_types;
		for (int i = 0; i < values.size(); i++) {
			arg_types.push_back(Variant::get_type_name(values[i].get_type()));
		}
		r_data["arg_types"] = arg_types;
		Array expected_types;
		for (int i = 0; i < method_info.arguments.size(); i++) {
			expected_types.push_back(Variant::get_type_name(method_info.arguments[i].type));
		}
		r_data["expected_types"] = expected_types;
		if (object->get_script_instance() == nullptr) {
			Ref<Script> script = object->get_script();
			if (script.is_valid()) {
				r_data["script_instance"] = false;
				r_data["reason"] = "script has no instance in this process";
			}
		}
		r_code = "invalid_params";
		r_message = "method call failed";
		return false;
	}
	const bool handle_objects = bool(p_args.get("handle_objects", true));
	int handles_created = 0;
	bool result_truncated = false;
	r_data["handle"] = handle;
	r_data["class"] = object->get_class();
	r_data["method"] = method;
	r_data["argc"] = values.size();
	r_data["result"] = _value(result, handle_objects, 0, handles_created, result_truncated);
	r_data["result_type"] = Variant::get_type_name(result.get_type());
	r_data["handles_created"] = handles_created;
	r_data["result_truncated"] = result_truncated;
	r_data["attached"] = store.is_attached(handle, _session());
	r_data["origin"] = store.origin_of(handle, _session());
	r_data["label"] = store.label_of(handle, _session());
	r_data["raw"] = true;
	r_data["undo_recorded"] = false;
	return true;
}

bool GameObjectService::_add(const Dictionary &p_args, bool p_dry_run, Dictionary &r_data, String &r_code,
		String &r_message) {
	SceneTree *tree = SceneTree::get_singleton();
	Node *root = tree != nullptr ? tree->get_root() : nullptr;
	if (root == nullptr) {
		r_code = "precondition_failed";
		r_message = "game SceneTree is not available";
		return false;
	}
	String parent_path = p_args.has("parent") ? String(p_args["parent"]).strip_edges() : String();
	if (parent_path.is_empty()) {
		parent_path = "/root";
	}
	Node *parent = _find_scene_node(root, parent_path);
	if (parent == nullptr) {
		r_data["parent"] = parent_path;
		r_code = "not_found";
		r_message = "parent node does not exist";
		return false;
	}
	if (!parent->is_inside_tree()) {
		r_data["parent"] = String(parent->get_path());
		r_code = "precondition_failed";
		r_message = "parent node is not inside the running scene tree";
		return false;
	}
	const String type = p_args.has("type") ? String(p_args["type"]).strip_edges() : String();
	if (type.is_empty()) {
		r_data["param"] = "type";
		r_code = "invalid_params";
		r_message = "add needs a Node class name";
		return false;
	}
	if (!ClassDB::class_exists(type) || !ClassDB::can_instantiate(type) ||
			!ClassDB::is_parent_class(type, "Node")) {
		r_data["type"] = type;
		r_code = "invalid_params";
		r_message = "type must be an instantiable Node subclass";
		return false;
	}
	if (_node_type_is_blocked(type)) {
		r_data["type"] = type;
		r_data["reason"] = "root/window/viewport lifecycle classes are not addable";
		r_code = "invalid_params";
		r_message = "node type is not allowed";
		return false;
	}

	struct PendingProperty {
		String name;
		Variant value;
	};
	Vector<PendingProperty> pending;
	const Dictionary properties = p_args.has("properties") && p_args["properties"].get_type() == Variant::DICTIONARY
			? Dictionary(p_args["properties"])
			: Dictionary();
	if (properties.size() > MAX_LIST) {
		r_data["limit"] = MAX_LIST;
		r_data["got"] = properties.size();
		r_code = "invalid_params";
		r_message = "too many properties";
		return false;
	}
	// Validate against the class before creating a live node. The temporary
	// instance is only used for property lookup/coercion and is deleted on exit
	// when the request is a dry run.
	Object *probe = ClassDB::instantiate(type);
	Node *probe_node = Object::cast_to<Node>(probe);
	if (probe_node == nullptr) {
		if (probe != nullptr) {
			memdelete(probe);
		}
		r_data["type"] = type;
		r_code = "precondition_failed";
		r_message = "ClassDB could not instantiate the node type";
		return false;
	}
	if (p_dry_run) {
		for (const KeyValue<Variant, Variant> &kv : properties) {
			PropertyInfo info;
			const String name = String(kv.key);
			if (!_find_property(probe_node, name, info)) {
				memdelete(probe_node);
				r_data["property"] = name;
				r_code = "invalid_params";
				r_message = "property does not exist";
				return false;
			}
			Variant converted;
			Dictionary detail;
			if (!_coerce_value(info, kv.value, converted, detail, r_code, r_message)) {
				memdelete(probe_node);
				detail["property"] = name;
				r_data = detail;
				return false;
			}
			PendingProperty item;
			item.name = name;
			item.value = converted;
			pending.push_back(item);
		}
		memdelete(probe_node);
		r_data["would_add"] = true;
		r_data["type"] = type;
		r_data["parent"] = String(parent->get_path());
		r_data["name"] = p_args.has("name") ? String(p_args["name"]) : String();
		r_data["properties"] = pending.size();
		r_data["dry_run"] = true;
		return true;
	}

	for (const KeyValue<Variant, Variant> &kv : properties) {
		PropertyInfo info;
		const String name = String(kv.key);
		if (!_find_property(probe_node, name, info)) {
			memdelete(probe_node);
			r_data["property"] = name;
			r_code = "invalid_params";
			r_message = "property does not exist";
			return false;
		}
		Variant converted;
		Dictionary detail;
		if (!_coerce_value(info, kv.value, converted, detail, r_code, r_message)) {
			memdelete(probe_node);
			detail["property"] = name;
			r_data = detail;
			return false;
		}
		PendingProperty item;
		item.name = name;
		item.value = converted;
		pending.push_back(item);
	}
	const String requested_name = p_args.has("name") ? String(p_args["name"]).strip_edges() : String();
	if (!requested_name.is_empty()) {
		probe_node->set_name(requested_name);
	}
	for (const PendingProperty &item : pending) {
		probe_node->set(item.name, item.value);
	}
	parent->add_child(probe_node);
	const String actual_path = String(probe_node->get_path());
	String code;
	String message;
	const int handle = store.attach(probe_node, _session(), "runtime.object", actual_path.is_empty() ? type : actual_path, code, message);
	r_data["added"] = true;
	r_data["type"] = type;
	r_data["parent"] = String(parent->get_path());
	r_data["path"] = actual_path;
	r_data["name"] = String(probe_node->get_name());
	r_data["properties"] = pending.size();
	r_data["handle"] = handle;
	if (handle <= 0) {
		r_data["attach_error"] = code;
		r_data["attach_message"] = message;
	}
	return true;
}

bool GameObjectService::_remove(const Dictionary &p_args, bool p_dry_run, Dictionary &r_data, String &r_code,
		String &r_message) {
	SceneTree *tree = SceneTree::get_singleton();
	Node *root = tree != nullptr ? tree->get_root() : nullptr;
	if (root == nullptr) {
		r_code = "precondition_failed";
		r_message = "game SceneTree is not available";
		return false;
	}
	const int handle = int(p_args.get("handle", 0));
	Node *node = nullptr;
	if (handle > 0) {
		Dictionary detail;
		Object *object = _resolve(handle, detail, r_code, r_message);
		if (object == nullptr) {
			r_data = detail;
			return false;
		}
		node = Object::cast_to<Node>(object);
		if (node == nullptr) {
			r_data["handle"] = handle;
			r_data["class"] = object->get_class();
			r_code = "invalid_params";
			r_message = "remove needs a Node handle";
			return false;
		}
	} else {
		const String path = p_args.has("path") ? String(p_args["path"]).strip_edges() : String();
		node = _find_scene_node(root, path);
		if (node == nullptr) {
			r_data["path"] = path;
			r_code = "not_found";
			r_message = "game node does not exist";
			return false;
		}
	}
	if (node == root) {
		r_data["path"] = String(node->get_path());
		r_code = "invalid_params";
		r_message = "the SceneTree root cannot be removed";
		return false;
	}
	if (tree->get_current_scene() == node) {
		r_data["path"] = String(node->get_path());
		r_data["fix"] = "use runtime.scene change or reload for the current scene";
		r_code = "invalid_params";
		r_message = "the current scene root cannot be removed";
		return false;
	}
	const String path = String(node->get_path());
	if (p_dry_run) {
		r_data["would_remove"] = true;
		r_data["path"] = path;
		r_data["class"] = node->get_class();
		r_data["dry_run"] = true;
		return true;
	}
	const int existing = store.handle_for(node, _session());
	node->queue_free();
	if (existing > 0) {
		store.release(existing, _session());
	}
	r_data["removed"] = true;
	r_data["queued_free"] = true;
	r_data["path"] = path;
	r_data["class"] = node->get_class();
	r_data["handle"] = existing;
	r_data["handle_released"] = existing > 0;
	return true;
}

bool GameObjectService::_reparent(const Dictionary &p_args, bool p_dry_run, Dictionary &r_data, String &r_code,
		String &r_message) {
	SceneTree *tree = SceneTree::get_singleton();
	Node *root = tree != nullptr ? tree->get_root() : nullptr;
	if (root == nullptr) {
		r_code = "precondition_failed";
		r_message = "game SceneTree is not available";
		return false;
	}
	const int handle = int(p_args.get("handle", 0));
	Node *node = nullptr;
	if (handle > 0) {
		Dictionary detail;
		Object *object = _resolve(handle, detail, r_code, r_message);
		if (object == nullptr) {
			r_data = detail;
			return false;
		}
		node = Object::cast_to<Node>(object);
		if (node == nullptr) {
			r_data["handle"] = handle;
			r_code = "invalid_params";
			r_message = "reparent needs a Node handle";
			return false;
		}
	} else {
		const String path = p_args.has("path") ? String(p_args["path"]).strip_edges() : String();
		node = _find_scene_node(root, path);
		if (node == nullptr) {
			r_data["path"] = path;
			r_code = "not_found";
			r_message = "game node does not exist";
			return false;
		}
	}
	if (node == root || tree->get_current_scene() == node) {
		r_data["path"] = String(node->get_path());
		r_code = "invalid_params";
		r_message = "the SceneTree root or current scene root cannot be reparented";
		return false;
	}
	const String parent_path = p_args.has("parent") ? String(p_args["parent"]).strip_edges() : String();
	if (parent_path.is_empty()) {
		r_data["param"] = "parent";
		r_code = "invalid_params";
		r_message = "reparent needs a parent path";
		return false;
	}
	Node *parent = _find_scene_node(root, parent_path);
	if (parent == nullptr) {
		r_data["parent"] = parent_path;
		r_code = "not_found";
		r_message = "new parent node does not exist";
		return false;
	}
	if (!parent->is_inside_tree()) {
		r_data["parent"] = String(parent->get_path());
		r_code = "precondition_failed";
		r_message = "new parent node is not inside the running scene tree";
		return false;
	}
	if (parent == node || node->is_ancestor_of(parent)) {
		r_data["path"] = String(node->get_path());
		r_data["parent"] = String(parent->get_path());
		r_code = "invalid_params";
		r_message = "a node cannot be reparented under itself or its descendant";
		return false;
	}
	const String before = String(node->get_path());
	if (p_dry_run) {
		r_data["would_reparent"] = true;
		r_data["path"] = before;
		r_data["parent"] = String(parent->get_path());
		r_data["keep_global_transform"] = bool(p_args.get("keep_global_transform", true));
		r_data["dry_run"] = true;
		return true;
	}
	node->reparent(parent, bool(p_args.get("keep_global_transform", true)));
	r_data["reparented"] = true;
	r_data["path"] = before;
	r_data["new_path"] = String(node->get_path());
	r_data["parent"] = String(parent->get_path());
	return true;
}

bool GameObjectService::_release(const Dictionary &p_args, Dictionary &r_data, String &r_code, String &r_message) {
	const int handle = int(p_args.get("handle", 0));
	Dictionary detail;
	Object *object = _resolve(handle, detail, r_code, r_message);
	if (object == nullptr) {
		r_data = detail;
		return false;
	}
	const bool attached = store.is_attached(handle, _session());
	const String origin = store.origin_of(handle, _session());
	const String label = store.label_of(handle, _session());
	if (!store.release(handle, _session())) {
		r_data["handle"] = handle;
		r_code = "not_found";
		r_message = "game object handle could not be released";
		return false;
	}
	r_data["handle"] = handle;
	r_data["released"] = true;
	r_data["attached"] = attached;
	r_data["origin"] = origin;
	r_data["label"] = label;
	r_data["object_preserved"] = true;
	return true;
}

bool GameObjectService::_list(const Dictionary &p_args, Dictionary &r_data, String &r_code, String &r_message) {
	const int limit = CLAMP(int(p_args.get("limit", 100)), 1, MAX_LIST);
	r_data["handles"] = store.snapshot(_session(), limit);
	r_data["count"] = store.session_count(_session());
	r_data["limit"] = limit;
	r_data["handle_limit"] = store.handle_limit();
	return true;
}

bool GameObjectService::handle(const Dictionary &p_args, Dictionary &r_data, String &r_code, String &r_message) {
	const String action = String(p_args.get("action", "")).strip_edges().to_lower();
	const bool dry_run = bool(p_args.get("dry_run", false));

	// inspect/get/set/call/release take a handle, but the model naturally
	// addresses what it can see: a node path. Resolve the path into a handle
	// first (the same route action=attach takes) instead of answering
	// "handle is unknown" to a path we can actually resolve.
	Dictionary args = p_args;
	const bool needs_handle = action == "inspect" || action == "get" || action == "set" || action == "call" ||
			action == "release";
	const int given_handle = p_args.has("handle") ? int(p_args["handle"]) : 0;
	const String given_path = p_args.has("path") ? String(p_args["path"]).strip_edges() : String();
	if (needs_handle && given_handle <= 0) {
		if (given_path.is_empty()) {
			r_data["action"] = action;
			r_data["param"] = "handle";
			r_data["accepted"] = Array{ "handle", "path" };
			r_data["fix"] = TTR("Call runtime.object action=attach path=/root/Node to get a handle first, or pass path directly");
			r_code = "invalid_params";
			r_message = "this action needs a handle or a path";
			return false;
		}
		Dictionary attach_args = p_args;
		attach_args.erase("names");
		Dictionary attach_data;
		String code;
		String message;
		// Attaching is bookkeeping on the handle table, not a scene change, so it
		// is safe during dry_run and even required to describe the target.
		if (!_attach(attach_args, false, attach_data, code, message)) {
			r_data = attach_data;
			r_code = code;
			r_message = message;
			return false;
		}
		const int resolved = int(attach_data.get("handle", 0));
		if (resolved <= 0) {
			r_data = attach_data;
			r_data["fix"] = TTR("Call action=attach explicitly to see the detailed reason");
			r_code = "precondition_failed";
			r_message = "the path did not resolve to a game object handle";
			return false;
		}
		args["handle"] = resolved;
	}

	if (action == "attach") {
		return _attach(args, dry_run, r_data, r_code, r_message);
	}
	if (action == "tree") {
		return _tree(args, r_data, r_code, r_message);
	}
	if (action == "inspect") {
		return _inspect(args, r_data, r_code, r_message);
	}
	if (action == "get") {
		return _get(args, dry_run, r_data, r_code, r_message);
	}
	if (action == "set") {
		return _set(args, dry_run, r_data, r_code, r_message);
	}
	if (action == "call") {
		return _call(args, dry_run, r_data, r_code, r_message);
	}
	if (action == "add") {
		return _add(args, dry_run, r_data, r_code, r_message);
	}
	if (action == "remove") {
		return _remove(args, dry_run, r_data, r_code, r_message);
	}
	if (action == "reparent") {
		return _reparent(args, dry_run, r_data, r_code, r_message);
	}
	if (action == "release") {
		return _release(args, r_data, r_code, r_message);
	}
	if (action == "list") {
		return _list(args, r_data, r_code, r_message);
	}
	Array allowed;
	allowed.push_back("tree");
	allowed.push_back("attach");
	allowed.push_back("inspect");
	allowed.push_back("get");
	allowed.push_back("set");
	allowed.push_back("call");
	allowed.push_back("add");
	allowed.push_back("remove");
	allowed.push_back("reparent");
	allowed.push_back("release");
	allowed.push_back("list");
	r_data["action"] = action;
	r_data["allowed"] = allowed;
	r_code = "invalid_params";
	r_message = "unknown runtime.object action";
	return false;
}

} // namespace agent
