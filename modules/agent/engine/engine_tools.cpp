#include "engine/engine_tools.h"

#include "agent_host.h"
#include "sandbox/sandbox.h"
#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/json.h"
#include "core/io/resource_loader.h"
#include "core/math/expression.h"
#include "core/object/class_db.h"
#include "core/object/method_bind.h"
#include "core/object/method_info.h"
#include "core/object/object.h"
#include "core/object/property_info.h"
#include "core/object/ref_counted.h"
#include "core/object/script_language.h"
#include "core/os/os.h"
#include "core/os/time.h"
#include "core/templates/vector.h"
#include "core/variant/callable.h"
#include "main/performance.h"
#include "resource/resource_value.h"
#include "scene/main/node.h"
#include "scene/main/scene_tree.h"
#include "scene/main/viewport.h"
#include "scene/main/window.h"
#include "servers/audio/audio_server.h"
#include "servers/display/display_server.h"
#include "servers/rendering/rendering_server.h"

#ifdef TOOLS_ENABLED
#include "editor/editor_interface.h"
#include "editor/settings/editor_settings.h"
#endif

namespace agent {

namespace {

constexpr int MAX_CLASSES = 1000;
constexpr int MAX_METHODS = 512;
constexpr int MAX_PROPERTIES = 512;
constexpr int MAX_SIGNALS = 256;
constexpr int MAX_CONSTANTS = 512;
constexpr int MAX_SAFE_ITEMS = 256;
constexpr int MAX_SAFE_DEPTH = 8;
constexpr int MAX_AUTO_HANDLES = 64;

Array _args_array(const Vector<PropertyInfo> &p_args) {
	Array out;
	for (const PropertyInfo &pi : p_args) {
		Dictionary arg;
		arg["name"] = String(pi.name);
		arg["type"] = Variant::get_type_name(pi.type);
		out.push_back(arg);
	}
	return out;
}

Dictionary _method_dict(const MethodInfo &p_info) {
	Dictionary method;
	method["name"] = String(p_info.name);
	method["return_type"] = Variant::get_type_name(p_info.return_val.type);
	method["args"] = _args_array(p_info.arguments);
	method["default_args"] = p_info.default_arguments;
	method["flags"] = int64_t(p_info.flags);
	return method;
}

Variant _safe_value(const Variant &p_value, int p_depth) {
	if (p_depth > MAX_SAFE_DEPTH) {
		Dictionary out;
		out["type"] = "truncated";
		out["reason"] = "max depth";
		return out;
	}

	switch (p_value.get_type()) {
		case Variant::OBJECT: {
			Object *object = static_cast<Object *>(p_value);
			if (object == nullptr) {
				return Variant();
			}
			Dictionary out;
			out["type"] = "Object";
			out["class"] = object->get_class();
			out["instance_id"] = int64_t(object->get_instance_id());
			return out;
		}
		case Variant::ARRAY: {
			const Array source = p_value;
			Array out;
			const int count = MIN(source.size(), MAX_SAFE_ITEMS);
			for (int i = 0; i < count; i++) {
				out.push_back(_safe_value(source[i], p_depth + 1));
			}
			if (source.size() > count) {
				Dictionary tail;
				tail["type"] = "truncated";
				tail["dropped"] = source.size() - count;
				out.push_back(tail);
			}
			return out;
		}
		case Variant::DICTIONARY: {
			const Dictionary source = p_value;
			Dictionary out;
			int count = 0;
			for (const KeyValue<Variant, Variant> &kv : source) {
				if (count++ >= MAX_SAFE_ITEMS) {
					out["__truncated__"] = source.size() - MAX_SAFE_ITEMS;
					break;
				}
				out[String(kv.key)] = _safe_value(kv.value, p_depth + 1);
			}
			return out;
		}
		case Variant::CALLABLE:
		case Variant::SIGNAL:
		case Variant::RID: {
			Dictionary out;
			out["type"] = Variant::get_type_name(p_value.get_type());
			out["value"] = String(p_value);
			return out;
		}
		default:
			return p_value;
	}
}

Dictionary _object_return_value(ToolContext &p_ctx, Object *p_object, int &r_handles) {
	Dictionary out;
	out["type"] = "Object";
	out["class"] = p_object->get_class();
	out["instance_id"] = int64_t(p_object->get_instance_id());
	out["is_resource"] = Object::cast_to<Resource>(p_object) != nullptr;
	out["is_refcounted"] = Object::cast_to<RefCounted>(p_object) != nullptr;
	out["is_node"] = Object::cast_to<Node>(p_object) != nullptr;
	const int existing = p_ctx.host->get_engine_object_store().handle_for(p_object, p_ctx.session_id);
	if (existing == 0 && r_handles >= MAX_AUTO_HANDLES) {
		out["handle"] = 0;
		out["handle_omitted"] = true;
		return out;
	}
	String code;
	String message;
	const int handle = p_ctx.host->get_engine_object_store().attach(p_object, p_ctx.session_id, "return",
			p_object->get_class(), code, message);
	if (handle > 0) {
		if (existing == 0) {
			r_handles++;
		}
		out["handle"] = handle;
		out["attached"] = true;
	} else {
		out["handle"] = 0;
		out["attach_error"] = code;
		out["attach_message"] = message;
	}
	return out;
}

Variant _safe_value_with_handles(ToolContext &p_ctx, const Variant &p_value, int p_depth, bool p_handle_objects,
		int &r_handles, bool &r_truncated) {
	if (p_depth > MAX_SAFE_DEPTH) {
		Dictionary out;
		out["type"] = "truncated";
		out["reason"] = "max depth";
		return out;
	}

	switch (p_value.get_type()) {
		case Variant::OBJECT: {
			Object *object = static_cast<Object *>(p_value);
			if (object == nullptr) {
				return Variant();
			}
			if (!p_handle_objects) {
				return _safe_value(p_value, p_depth);
			}
			return _object_return_value(p_ctx, object, r_handles);
		}
		case Variant::ARRAY: {
			const Array source = p_value;
			Array out;
			const int count = MIN(source.size(), MAX_SAFE_ITEMS);
			for (int i = 0; i < count; i++) {
				out.push_back(_safe_value_with_handles(p_ctx, source[i], p_depth + 1, p_handle_objects, r_handles, r_truncated));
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
		case Variant::DICTIONARY: {
			const Dictionary source = p_value;
			Dictionary out;
			int count = 0;
			for (const KeyValue<Variant, Variant> &kv : source) {
				if (count++ >= MAX_SAFE_ITEMS) {
					out["__truncated__"] = source.size() - MAX_SAFE_ITEMS;
					r_truncated = true;
					break;
				}
				out[String(kv.key)] = _safe_value_with_handles(p_ctx, kv.value, p_depth + 1, p_handle_objects, r_handles, r_truncated);
			}
			return out;
		}
		case Variant::CALLABLE:
		case Variant::SIGNAL:
		case Variant::RID: {
			Dictionary out;
			out["type"] = Variant::get_type_name(p_value.get_type());
			out["value"] = String(p_value);
			return out;
		}
		default:
			return p_value;
	}
}

ToolResult _classdb_failure(const String &p_code, const String &p_message, const Dictionary &p_data) {
	return ToolResult::failure(p_code, p_message, p_data);
}

constexpr int MAX_OBJECT_PROPERTIES = 256;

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

bool _find_class_property(const StringName &p_class, const String &p_name, PropertyInfo &r_info) {
	List<PropertyInfo> properties;
	ClassDB::get_property_list(p_class, &properties, false);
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

bool _class_is_blocked(const StringName &p_class, bool p_full_access, bool p_unbounded_writes) {
	// Classes that reach the filesystem through their own path arguments. Even
	// with --agent-full they stay blocked unless the sandbox itself is unbounded,
	// otherwise a fenced workspace could be written around through engine.call.
	static const char *filesystem_classes[] = {
		"FileAccess", "DirAccess", "ConfigFile", "Image", "AudioStreamWAV", "VideoStream",
		"PCKPacker", "ZIPReader", "ZIPPacker", "ResourceSaver", "ResourceLoader", "OS",
		"ProjectSettings", "ResourceFormatLoader", "ResourceFormatSaver"
	};
	for (const char *name : filesystem_classes) {
		if (p_class == StringName(name)) {
			return !p_unbounded_writes;
		}
	}
	if (p_full_access) {
		return false;
	}
	static const char *blocked[] = {
		"SceneTree", "MainLoop", "Engine", "ClassDB", "EditorInterface", "DisplayServer",
		"RenderingServer", "AudioServer", "PhysicsServer2D", "PhysicsServer3D",
		"NavigationServer2D", "NavigationServer3D", "WorkerThreadPool", "Thread", "Mutex", "Semaphore"
	};
	for (const char *name : blocked) {
		if (p_class == StringName(name)) {
			return true;
		}
	}
	return false;
}

bool _singleton_is_attachable(const StringName &p_name, bool p_full_access) {
	if (p_full_access) {
		Engine *engine = Engine::get_singleton();
		return engine != nullptr && engine->has_singleton(p_name);
	}
	Engine *engine = Engine::get_singleton();
	if (engine != nullptr && engine->is_singleton_editor_only(p_name)) {
		return true;
	}
	static const char *servers[] = {
		"PhysicsServer2D", "PhysicsServer3D", "RenderingServer", "AudioServer",
		"NavigationServer2D", "NavigationServer3D"
	};
	for (const char *name : servers) {
		if (p_name == StringName(name)) {
			return true;
		}
	}
	return false;
}

bool _method_is_blocked(const String &p_method, bool p_full_access) {
	if (p_full_access) {
		return false;
	}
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

bool _method_is_read_only(const String &p_method) {
	if (p_method == "get_class" || p_method == "get_instance_id" || p_method == "get_path" ||
			p_method == "get_name" || p_method == "get_scene_file_path" || p_method == "is_inside_tree" ||
			p_method == "is_node_ready" || p_method == "has_method" || p_method == "has_signal") {
		return true;
	}
	return p_method.begins_with("get_") || p_method.begins_with("is_") ||
			p_method.begins_with("has_") || p_method.begins_with("can_") ||
			p_method.begins_with("find_") || p_method.begins_with("to_") ||
			p_method.begins_with("validate_");
}

bool _object_matches_property(const Object *p_object, const PropertyInfo &p_info) {
	if (p_object == nullptr) {
		return false;
	}
	if (!p_info.class_name.is_empty() && !ClassDB::is_parent_class(p_object->get_class(), p_info.class_name)) {
		return false;
	}
	if (p_info.hint == PROPERTY_HINT_RESOURCE_TYPE && !p_info.hint_string.is_empty()) {
		const Vector<String> parts = p_info.hint_string.split(",");
		bool matched = false;
		for (const String &part : parts) {
			const String name = part.strip_edges();
			if (!name.is_empty() && ClassDB::is_parent_class(p_object->get_class(), StringName(name))) {
				matched = true;
				break;
			}
		}
		if (!matched) {
			return false;
		}
	}
	return true;
}

bool _coerce_object_value(ToolContext &p_ctx, const PropertyInfo &p_info, const Variant &p_value, Variant &r_out,
		Dictionary &r_data, String &r_code, String &r_message) {
	if (p_value.get_type() == Variant::NIL) {
		r_out = Variant();
		return true;
	}

	// {"object": N} addresses an engine.object handle. A bare integer and
	// {"handle": N} keep the resource-handle meaning used by resource.* tools.
	if (p_value.get_type() == Variant::DICTIONARY) {
		const Dictionary dict = p_value;
		if (dict.has("object")) {
			if (dict["object"].get_type() != Variant::INT) {
				r_code = "invalid_params";
				r_message = "object handle must be an integer";
				return false;
			}
			const int handle = int(int64_t(dict["object"]));
			EngineObjectHandleStatus status = EngineObjectHandleStatus::UNKNOWN;
			Object *object = p_ctx.host->get_engine_object_store().resolve(handle, p_ctx.session_id, status);
			if (status != EngineObjectHandleStatus::OK || object == nullptr) {
				r_code = status == EngineObjectHandleStatus::STALE ? "stale_handle" : "not_found";
				r_data["handle"] = handle;
				r_data["status"] = status == EngineObjectHandleStatus::STALE ? "stale" : "unknown";
				r_message = "engine object handle is not live";
				return false;
			}
			if (!_object_matches_property(object, p_info)) {
				r_code = "invalid_params";
				r_data["expected"] = p_info.class_name.is_empty() ? p_info.hint_string : String(p_info.class_name);
				r_data["got"] = object->get_class();
				r_message = "engine object type does not match the property";
				return false;
			}
			r_out = Variant(object);
			return true;
		}
	}

	if (p_value.get_type() == Variant::OBJECT) {
		Object *object = p_value;
		if (!_object_matches_property(object, p_info)) {
			r_code = "invalid_params";
			r_data["expected"] = p_info.class_name.is_empty() ? p_info.hint_string : String(p_info.class_name);
			r_data["got"] = object != nullptr ? object->get_class() : "null";
			r_message = "object type does not match the property";
			return false;
		}
		r_out = p_value;
		return true;
	}

	String expected;
	String got;
	if (!resource_value::coerce(p_value, p_info, p_ctx.host->get_resource_store(), p_ctx.session_id, r_out,
				expected, got, r_code)) {
		r_data["expected"] = expected;
		r_data["got"] = got;
		r_message = "value does not match the property type";
		return false;
	}
	return true;
}

bool _coerce_property(ToolContext &p_ctx, const PropertyInfo &p_info, const Variant &p_value, Variant &r_out,
		Dictionary &r_data, String &r_code, String &r_message) {
	if (p_info.type == Variant::OBJECT) {
		return _coerce_object_value(p_ctx, p_info, p_value, r_out, r_data, r_code, r_message);
	}
	String expected;
	String got;
	if (!resource_value::coerce(p_value, p_info, p_ctx.host->get_resource_store(), p_ctx.session_id, r_out,
				expected, got, r_code)) {
		r_data["expected"] = expected;
		r_data["got"] = got;
		r_message = "value does not match the property type";
		return false;
	}
	return true;
}

Object *_resolve_engine_object(ToolContext &p_ctx, int p_handle, ToolResult &r_failure) {
	EngineObjectHandleStatus status = EngineObjectHandleStatus::UNKNOWN;
	Object *object = p_ctx.host->get_engine_object_store().resolve(p_handle, p_ctx.session_id, status);
	if (status == EngineObjectHandleStatus::OK && object != nullptr) {
		return object;
	}
	Dictionary data;
	data["handle"] = p_handle;
	data["status"] = status == EngineObjectHandleStatus::STALE ? "stale" : "unknown";
	r_failure = _classdb_failure(status == EngineObjectHandleStatus::STALE ? "stale_handle" : "not_found",
			status == EngineObjectHandleStatus::STALE ? "engine object handle is stale" : "engine object handle is unknown",
			data);
	return nullptr;
}

ToolResult _engine_object_attach(ToolContext &p_ctx) {
	String kind = String(p_ctx.args.get("kind", "auto")).strip_edges().to_lower();
	const String path = String(p_ctx.args.get("path", "")).strip_edges();
	const String singleton_name = String(p_ctx.args.get("name", "")).strip_edges();

	if (kind == "auto") {
		if (path.begins_with("res://")) {
			kind = "resource";
		} else if (!singleton_name.is_empty() && path.is_empty()) {
			kind = "singleton";
		} else {
			kind = "node";
		}
	}
	if (kind == "editor") {
		kind = "singleton";
	}
	if (kind != "node" && kind != "resource" && kind != "singleton") {
		Dictionary data;
		data["kind"] = kind;
		Array allowed;
		allowed.push_back("node");
		allowed.push_back("resource");
		allowed.push_back("singleton");
		allowed.push_back("auto");
		data["allowed"] = allowed;
		return _classdb_failure("invalid_params", "unknown engine.object attach kind", data);
	}

	Object *object = nullptr;
	String origin = kind;
	String label = path;
	Ref<Resource> attached_resource;
	Dictionary data;
	data["kind"] = kind;

	if (kind == "node") {
#ifdef TOOLS_ENABLED
		if (path.is_empty()) {
			data["param"] = "path";
			return _classdb_failure("invalid_params", "node attach needs a path", data);
		}
		EditorInterface *editor = EditorInterface::get_singleton();
		Node *root = editor != nullptr ? editor->get_edited_scene_root() : nullptr;
		if (root == nullptr) {
			return _classdb_failure("precondition_failed", "there is no edited scene to attach a node from", data);
		}
		const String root_path = "/root/" + String(root->get_name());
		String relative = path;
		if (path == root_path || path == String(root->get_name())) {
			relative = ".";
		} else if (path.begins_with(root_path + "/")) {
			relative = path.substr(root_path.length() + 1);
		} else if (path.begins_with("/root/")) {
			data["path"] = path;
			data["edited_root"] = root_path;
			return _classdb_failure("invalid_params", "node path is outside the edited scene", data);
		}
		Node *node = root->get_node_or_null(NodePath(relative));
		if (node == nullptr) {
			data["path"] = path;
			data["edited_root"] = root_path;
			return _classdb_failure("not_found", "node does not exist in the edited scene", data);
		}
		if (node != root && !root->is_ancestor_of(node)) {
			data["path"] = path;
			data["edited_root"] = root_path;
			return _classdb_failure("invalid_params", "node is not part of the edited scene", data);
		}
		object = node;
		label = node == root ? root_path : root_path + "/" + String(root->get_path_to(node));
#else
		return _classdb_failure("precondition_failed", "node attach is only available in the editor", data);
#endif
	} else if (kind == "resource") {
		if (path.is_empty()) {
			data["param"] = "path";
			return _classdb_failure("invalid_params", "resource attach needs a path", data);
		}
		const PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(path);
		if (!resolved.ok || !resolved.logical.begins_with("res://")) {
			data["path"] = path;
			data["reason"] = resolved.ok ? "path is not res://" : resolved.error_message;
			return _classdb_failure("invalid_params", "resource path must be inside res://", data);
		}
		if (!ResourceLoader::exists(resolved.logical)) {
			data["path"] = resolved.logical;
			return _classdb_failure("not_found", "resource does not exist", data);
		}
		if (p_ctx.dry_run) {
			data["path"] = resolved.logical;
			data["would_attach"] = true;
			data["dry_run"] = true;
			return ToolResult::success(data);
		}
		Error load_error = OK;
		attached_resource = ResourceLoader::load(resolved.logical, "", ResourceLoader::CACHE_MODE_REUSE, &load_error);
		if (attached_resource.is_null()) {
			data["path"] = resolved.logical;
			data["error"] = int(load_error);
			return _classdb_failure("precondition_failed", "resource could not be loaded", data);
		}
		object = attached_resource.ptr();
		label = resolved.logical;
	} else {
		if (singleton_name.is_empty()) {
			data["param"] = "name";
			return _classdb_failure("invalid_params", "singleton attach needs a name", data);
		}
		Engine *engine = Engine::get_singleton();
		if (engine == nullptr || !engine->has_singleton(StringName(singleton_name))) {
			data["name"] = singleton_name;
			return _classdb_failure("not_found", "engine singleton does not exist", data);
		}
		if (!_singleton_is_attachable(StringName(singleton_name), p_ctx.host != nullptr && p_ctx.host->is_full_access())) {
			data["name"] = singleton_name;
			data["reason"] = "only editor-only or engine server singletons are attachable";
			return _classdb_failure("precondition_failed", "engine singleton is not attachable", data);
		}
		object = engine->get_singleton_object(StringName(singleton_name));
		label = singleton_name;
	}

	if (object == nullptr) {
		data["label"] = label;
		return _classdb_failure("precondition_failed", "object is not available", data);
	}

	if (p_ctx.dry_run) {
		data["path"] = label;
		data["class"] = object->get_class();
		data["would_attach"] = true;
		data["dry_run"] = true;
		return ToolResult::success(data);
	}

	EngineObjectStore &store = p_ctx.host->get_engine_object_store();
	const int existing = store.handle_for(object, p_ctx.session_id);
	String code;
	String message;
	const int handle = store.attach(object, p_ctx.session_id, origin, label, code, message);
	if (handle == 0) {
		data["label"] = label;
		data["limit"] = store.handle_limit();
		data["leases"] = store.lease_count();
		return _classdb_failure(code, message, data);
	}

	data["handle"] = handle;
	data["class"] = object->get_class();
	data["origin"] = origin;
	data["label"] = label;
	data["attached"] = true;
	data["existing"] = existing == handle;
	data["instance_id"] = int64_t(object->get_instance_id());
	data["is_node"] = Object::cast_to<Node>(object) != nullptr;
	data["is_resource"] = Object::cast_to<Resource>(object) != nullptr;
	data["is_refcounted"] = Object::cast_to<RefCounted>(object) != nullptr;
	return ToolResult::success(data);
}

ToolResult _engine_object_inspect(ToolContext &p_ctx, Object *p_object, int p_handle) {
	const Array requested = p_ctx.args.get("names", Array());
	Vector<String> filters;
	if (requested.size() > MAX_OBJECT_PROPERTIES) {
		Dictionary data;
		data["limit"] = MAX_OBJECT_PROPERTIES;
		data["got"] = requested.size();
		return _classdb_failure("invalid_params", "too many names", data);
	}
	for (int i = 0; i < requested.size(); i++) {
		if (requested[i].get_type() != Variant::STRING && requested[i].get_type() != Variant::STRING_NAME) {
			Dictionary data;
			data["index"] = i;
			return _classdb_failure("invalid_params", "names must contain strings", data);
		}
		filters.push_back(String(requested[i]));
	}

	const int limit = int(p_ctx.args.get("limit", 100));
	if (limit < 1 || limit > MAX_OBJECT_PROPERTIES) {
		Dictionary data;
		data["param"] = "limit";
		data["min"] = 1;
		data["max"] = MAX_OBJECT_PROPERTIES;
		data["got"] = limit;
		return _classdb_failure("invalid_params", "inspect limit is out of range", data);
	}

	auto matches = [&filters](const String &p_name) {
		if (filters.is_empty()) {
			return true;
		}
		for (const String &filter : filters) {
			if (filter == p_name) {
				return true;
			}
		}
		return false;
	};

	List<PropertyInfo> property_list;
	p_object->get_property_list(&property_list);
	Array properties;
	bool properties_truncated = false;
	for (const PropertyInfo &pi : property_list) {
		if (pi.usage & (PROPERTY_USAGE_INTERNAL | PROPERTY_USAGE_GROUP | PROPERTY_USAGE_CATEGORY | PROPERTY_USAGE_SUBGROUP)) {
			continue;
		}
		if (!matches(String(pi.name))) {
			continue;
		}
		if (properties.size() >= limit) {
			properties_truncated = true;
			break;
		}
		Dictionary item;
		item["name"] = String(pi.name);
		item["type"] = Variant::get_type_name(pi.type);
		item["class_name"] = String(pi.class_name);
		item["hint"] = int(pi.hint);
		item["hint_string"] = pi.hint_string;
		item["usage"] = int64_t(pi.usage);
		properties.push_back(item);
	}

	List<MethodInfo> method_list;
	p_object->get_method_list(&method_list);
	Array methods;
	bool methods_truncated = false;
	for (const MethodInfo &mi : method_list) {
		if (!matches(String(mi.name))) {
			continue;
		}
		if (methods.size() >= limit) {
			methods_truncated = true;
			break;
		}
		methods.push_back(_method_dict(mi));
	}

	List<MethodInfo> signal_list;
	p_object->get_signal_list(&signal_list);
	Array signals;
	bool signals_truncated = false;
	for (const MethodInfo &mi : signal_list) {
		if (!matches(String(mi.name))) {
			continue;
		}
		if (signals.size() >= limit) {
			signals_truncated = true;
			break;
		}
		Dictionary item;
		item["name"] = String(mi.name);
		item["args"] = _args_array(mi.arguments);
		signals.push_back(item);
	}

	Array missing;
	for (const String &filter : filters) {
		bool found = false;
		for (const PropertyInfo &pi : property_list) {
			if (String(pi.name) == filter) {
				found = true;
				break;
			}
		}
		if (!found) {
			for (const MethodInfo &mi : method_list) {
				if (String(mi.name) == filter) {
					found = true;
					break;
				}
			}
		}
		if (!found) {
			missing.push_back(filter);
		}
	}

	Dictionary data;
	data["handle"] = p_handle;
	data["class"] = p_object->get_class();
	data["inherits"] = String(ClassDB::get_parent_class(p_object->get_class()));
	data["instance_id"] = int64_t(p_object->get_instance_id());
	data["is_node"] = Object::cast_to<Node>(p_object) != nullptr;
	data["is_resource"] = Object::cast_to<Resource>(p_object) != nullptr;
	data["is_refcounted"] = Object::cast_to<RefCounted>(p_object) != nullptr;
	data["attached"] = p_ctx.host->get_engine_object_store().is_attached(p_handle, p_ctx.session_id);
	data["origin"] = p_ctx.host->get_engine_object_store().origin_of(p_handle, p_ctx.session_id);
	data["label"] = p_ctx.host->get_engine_object_store().label_of(p_handle, p_ctx.session_id);
	Ref<Script> script = p_object->get_script();
	if (script.is_valid()) {
		data["script"] = script->get_path();
	}
	data["properties"] = properties;
	data["methods"] = methods;
	data["signals"] = signals;
	data["counts"] = Dictionary();
	Dictionary counts;
	counts["properties"] = properties.size();
	counts["methods"] = methods.size();
	counts["signals"] = signals.size();
	data["counts"] = counts;
	Dictionary truncated;
	truncated["properties"] = properties_truncated;
	truncated["methods"] = methods_truncated;
	truncated["signals"] = signals_truncated;
	data["truncated"] = truncated;
	if (!missing.is_empty()) {
		data["missing"] = missing;
	}
	return ToolResult::success(data);
}

ToolResult _engine_object_create(ToolContext &p_ctx) {
	const String class_name = String(p_ctx.args.get("class", "")).strip_edges();
	if (class_name.is_empty()) {
		Dictionary data;
		data["param"] = "class";
		return _classdb_failure("invalid_params", "create needs a class", data);
	}
	const StringName cls(class_name);
	const bool unbounded_writes = sandbox_policy_from_settings().mode == SANDBOX_MODE_DANGER_FULL_ACCESS;
	if (_class_is_blocked(cls, p_ctx.host != nullptr && p_ctx.host->is_full_access(), unbounded_writes)) {
		Dictionary data;
		data["class"] = class_name;
		data["reason"] = "class is a global singleton or process-wide class";
		data["fix"] = "use workspace.* / resource.* / project.* tools, which carry the mode fence";
		return _classdb_failure("precondition_failed", "class is not allowed for engine.object", data);
	}
	if (!ClassDB::class_exists(cls)) {
		Dictionary data;
		data["class"] = class_name;
		return _classdb_failure("not_found", "class does not exist", data);
	}
	if (!ClassDB::can_instantiate(cls)) {
		Dictionary data;
		data["class"] = class_name;
		return _classdb_failure("precondition_failed", "class cannot be instantiated", data);
	}

	Dictionary properties = p_ctx.args.get("properties", Dictionary());
	if (properties.size() > MAX_OBJECT_PROPERTIES) {
		Dictionary data;
		data["limit"] = MAX_OBJECT_PROPERTIES;
		data["got"] = properties.size();
		return _classdb_failure("invalid_params", "too many properties", data);
	}

	Vector<String> names;
	Vector<Variant> values;
	for (const KeyValue<Variant, Variant> &kv : properties) {
		const String name = String(kv.key);
		PropertyInfo info;
		if (!_find_class_property(cls, name, info)) {
			Dictionary data;
			data["class"] = class_name;
			data["property"] = name;
			return _classdb_failure("invalid_params", "property does not exist", data);
		}
		Variant converted;
		String code;
		String message;
		Dictionary detail;
		if (!_coerce_property(p_ctx, info, kv.value, converted, detail, code, message)) {
			detail["class"] = class_name;
			detail["property"] = name;
			return _classdb_failure(code, message, detail);
		}
		names.push_back(name);
		values.push_back(converted);
	}

	const String parent = String(ClassDB::get_parent_class(cls));
	if (p_ctx.dry_run) {
		Array property_names;
		for (const String &name : names) {
			property_names.push_back(name);
		}
		Dictionary data;
		data["class"] = class_name;
		data["inherits"] = parent;
		data["would_create"] = true;
		data["dry_run"] = true;
		data["properties"] = property_names;
		return ToolResult::success(data);
	}

	String code;
	String message;
	const int handle = p_ctx.host->get_engine_object_store().create(class_name, p_ctx.session_id, code, message);
	if (handle == 0) {
		Dictionary data;
		data["class"] = class_name;
		data["limit"] = p_ctx.host->get_engine_object_store().handle_limit();
		data["leases"] = p_ctx.host->get_engine_object_store().lease_count();
		return _classdb_failure(code, message, data);
	}

	EngineObjectHandleStatus status = EngineObjectHandleStatus::UNKNOWN;
	Object *object = p_ctx.host->get_engine_object_store().resolve(handle, p_ctx.session_id, status);
	if (object == nullptr) {
		p_ctx.host->get_engine_object_store().release(handle, p_ctx.session_id);
		Dictionary data;
		data["class"] = class_name;
		data["handle"] = handle;
		return _classdb_failure("precondition_failed", "created object could not be resolved", data);
	}

	for (int i = 0; i < names.size(); i++) {
		object->set(names[i], values[i]);
	}

	Array applied;
	for (const String &name : names) {
		applied.push_back(name);
	}
	Dictionary data;
	data["handle"] = handle;
	data["class"] = class_name;
	data["inherits"] = parent;
	data["is_resource"] = Object::cast_to<Resource>(object) != nullptr;
	data["is_refcounted"] = Object::cast_to<RefCounted>(object) != nullptr;
	data["properties_applied"] = applied;
	return ToolResult::success(data);
}

ToolResult _engine_object_get(ToolContext &p_ctx, Object *p_object, int p_handle) {
	const Array requested = p_ctx.args.get("names", Array());
	Vector<String> names;
	bool truncated = false;
	if (requested.is_empty()) {
		List<PropertyInfo> properties;
		p_object->get_property_list(&properties);
		for (const PropertyInfo &pi : properties) {
			if (pi.usage & (PROPERTY_USAGE_INTERNAL | PROPERTY_USAGE_GROUP | PROPERTY_USAGE_CATEGORY | PROPERTY_USAGE_SUBGROUP)) {
				continue;
			}
			if (names.size() >= MAX_OBJECT_PROPERTIES) {
				truncated = true;
				break;
			}
			names.push_back(String(pi.name));
		}
	} else {
		if (requested.size() > MAX_OBJECT_PROPERTIES) {
			Dictionary data;
			data["limit"] = MAX_OBJECT_PROPERTIES;
			data["got"] = requested.size();
			return _classdb_failure("invalid_params", "too many property names", data);
		}
		for (int i = 0; i < requested.size(); i++) {
			if (requested[i].get_type() != Variant::STRING && requested[i].get_type() != Variant::STRING_NAME) {
				Dictionary data;
				data["index"] = i;
				return _classdb_failure("invalid_params", "names must contain strings", data);
			}
			names.push_back(String(requested[i]));
		}
	}

	Dictionary values;
	Array missing;
	const bool handle_objects = bool(p_ctx.args.get("handle_objects", true));
	int handles_created = 0;
	bool values_truncated = false;
	for (const String &name : names) {
		PropertyInfo info;
		if (!_find_property(p_object, name, info)) {
			missing.push_back(name);
			continue;
		}
		values[name] = _safe_value_with_handles(p_ctx, p_object->get(name), 0, handle_objects, handles_created, values_truncated);
	}
	if (!missing.is_empty()) {
		Dictionary data;
		data["handle"] = p_handle;
		data["missing"] = missing;
		return _classdb_failure("invalid_params", "property does not exist", data);
	}

	Dictionary data;
	data["handle"] = p_handle;
	data["class"] = p_object->get_class();
	data["is_resource"] = Object::cast_to<Resource>(p_object) != nullptr;
	data["is_refcounted"] = Object::cast_to<RefCounted>(p_object) != nullptr;
	data["attached"] = p_ctx.host->get_engine_object_store().is_attached(p_handle, p_ctx.session_id);
	data["origin"] = p_ctx.host->get_engine_object_store().origin_of(p_handle, p_ctx.session_id);
	data["label"] = p_ctx.host->get_engine_object_store().label_of(p_handle, p_ctx.session_id);
	data["properties"] = values;
	data["count"] = values.size();
	data["truncated"] = requested.is_empty() && truncated;
	data["handles_created"] = handles_created;
	if (values_truncated) {
		data["values_truncated"] = true;
	}
	return ToolResult::success(data);
}

ToolResult _engine_object_set(ToolContext &p_ctx, Object *p_object, int p_handle) {
	const Dictionary properties = p_ctx.args.get("properties", Dictionary());
	if (properties.is_empty()) {
		Dictionary data;
		data["param"] = "properties";
		return _classdb_failure("invalid_params", "set needs at least one property", data);
	}
	if (properties.size() > MAX_OBJECT_PROPERTIES) {
		Dictionary data;
		data["limit"] = MAX_OBJECT_PROPERTIES;
		data["got"] = properties.size();
		return _classdb_failure("invalid_params", "too many properties", data);
	}

	struct Pending {
		String name;
		Variant old_value;
		Variant new_value;
	};
	Vector<Pending> pending;
	Dictionary old_values;
	Dictionary new_values;
	Array changed;

	for (const KeyValue<Variant, Variant> &kv : properties) {
		const String name = String(kv.key);
		PropertyInfo info;
		if (!_find_property(p_object, name, info)) {
			Dictionary data;
			data["handle"] = p_handle;
			data["property"] = name;
			return _classdb_failure("invalid_params", "property does not exist", data);
		}
		Variant converted;
		String code;
		String message;
		Dictionary detail;
		if (!_coerce_property(p_ctx, info, kv.value, converted, detail, code, message)) {
			detail["handle"] = p_handle;
			detail["property"] = name;
			return _classdb_failure(code, message, detail);
		}
		Pending item;
		item.name = name;
		item.old_value = p_object->get(name);
		item.new_value = converted;
		pending.push_back(item);
		old_values[name] = _safe_value(item.old_value, 0);
		new_values[name] = _safe_value(item.new_value, 0);
		changed.push_back(name);
	}

	if (p_ctx.dry_run) {
		Dictionary data;
		data["handle"] = p_handle;
		data["class"] = p_object->get_class();
		data["would_set"] = changed;
		data["dry_run"] = true;
		data["old_values"] = old_values;
		data["new_values"] = new_values;
		return ToolResult::success(data);
	}

	EngineObjectStore &store = p_ctx.host->get_engine_object_store();
	const bool attached = store.is_attached(p_handle, p_ctx.session_id);
	if (attached && !p_ctx.confirmed) {
		Dictionary data;
		data["handle"] = p_handle;
		data["class"] = p_object->get_class();
		data["origin"] = store.origin_of(p_handle, p_ctx.session_id);
		data["label"] = store.label_of(p_handle, p_ctx.session_id);
		data["raw"] = true;
		data["undo_recorded"] = false;
		data["confirm_request"] = vformat("raw set on attached %s handle %d", p_object->get_class(), p_handle);
		return _classdb_failure("confirmation_required", "changing an attached engine object needs confirmation", data);
	}

	for (int i = 0; i < pending.size(); i++) {
		p_object->set(pending[i].name, pending[i].new_value);
	}

	Dictionary readback;
	for (const Pending &item : pending) {
		readback[item.name] = _safe_value(p_object->get(item.name), 0);
	}
	Dictionary data;
	data["handle"] = p_handle;
	data["class"] = p_object->get_class();
	data["changed"] = changed;
	data["old_values"] = old_values;
	data["new_values"] = readback;
	data["attached"] = attached;
	data["origin"] = store.origin_of(p_handle, p_ctx.session_id);
	data["label"] = store.label_of(p_handle, p_ctx.session_id);
	data["raw"] = attached;
	data["undo_recorded"] = false;
	return ToolResult::success(data);
}

ToolResult _engine_object_call(ToolContext &p_ctx, Object *p_object, int p_handle) {
	const String method = String(p_ctx.args.get("method", "")).strip_edges();
	if (method.is_empty()) {
		Dictionary data;
		data["param"] = "method";
		return _classdb_failure("invalid_params", "call needs a method", data);
	}
	if (_method_is_blocked(method, p_ctx.host != nullptr && p_ctx.host->is_full_access())) {
		Dictionary data;
		data["method"] = method;
		data["reason"] = "destructive or scene-tree lifecycle methods are not allowed";
		return _classdb_failure("invalid_params", "method is not allowed", data);
	}
	if (!p_object->has_method(method)) {
		Dictionary data;
		data["handle"] = p_handle;
		data["method"] = method;
		data["class"] = p_object->get_class();
		return _classdb_failure("not_found", "method does not exist", data);
	}

	const Array input = p_ctx.args.get("args", Array());
	MethodInfo method_info;
	bool has_info = false;
	List<MethodInfo> methods;
	p_object->get_method_list(&methods);
	for (const MethodInfo &mi : methods) {
		if (String(mi.name) == method) {
			method_info = mi;
			has_info = true;
			break;
		}
	}

	const MethodBind *bind = ClassDB::get_method(p_object->get_class(), StringName(method));
	if (bind != nullptr && !bind->is_vararg()) {
		const int expected = bind->get_argument_count();
		const int min_args = expected - bind->get_default_argument_count();
		if (input.size() < min_args || input.size() > expected) {
			Dictionary data;
			data["handle"] = p_handle;
			data["method"] = method;
			data["min_args"] = min_args;
			data["max_args"] = expected;
			data["got"] = input.size();
			return _classdb_failure("invalid_params", "wrong argument count", data);
		}
	} else if (bind == nullptr && has_info && !(method_info.flags & METHOD_FLAG_VARARG)) {
		const int expected = method_info.arguments.size();
		const int min_args = expected - method_info.default_arguments.size();
		if (input.size() < min_args || input.size() > expected) {
			Dictionary data;
			data["handle"] = p_handle;
			data["method"] = method;
			data["min_args"] = min_args;
			data["max_args"] = expected;
			data["got"] = input.size();
			return _classdb_failure("invalid_params", "wrong argument count", data);
		}
	}

	Vector<Variant> values;
	for (int i = 0; i < input.size(); i++) {
		Variant converted = input[i];
		if (has_info && i < method_info.arguments.size()) {
			String code;
			String message;
			Dictionary detail;
			if (!_coerce_property(p_ctx, method_info.arguments[i], input[i], converted, detail, code, message)) {
				detail["handle"] = p_handle;
				detail["method"] = method;
				detail["argument"] = i;
				return _classdb_failure(code, message, detail);
			}
		}
		values.push_back(converted);
	}

	if (p_ctx.dry_run) {
		Array types;
		for (int i = 0; i < values.size(); i++) {
			types.push_back(Variant::get_type_name(values[i].get_type()));
		}
		Dictionary data;
		data["handle"] = p_handle;
		data["class"] = p_object->get_class();
		data["method"] = method;
		data["argc"] = values.size();
		data["arg_types"] = types;
		data["would_call"] = true;
		data["dry_run"] = true;
		return ToolResult::success(data);
	}

	EngineObjectStore &store = p_ctx.host->get_engine_object_store();
	const bool attached = store.is_attached(p_handle, p_ctx.session_id);
	const bool read_only_method = _method_is_read_only(method);
	if (attached && !read_only_method && !p_ctx.confirmed) {
		Dictionary data;
		data["handle"] = p_handle;
		data["class"] = p_object->get_class();
		data["method"] = method;
		data["origin"] = store.origin_of(p_handle, p_ctx.session_id);
		data["label"] = store.label_of(p_handle, p_ctx.session_id);
		data["raw"] = true;
		data["undo_recorded"] = false;
		data["confirm_request"] = vformat("raw call %s on attached %s handle %d", method, p_object->get_class(), p_handle);
		return _classdb_failure("confirmation_required", "calling a mutating method on an attached engine object needs confirmation", data);
	}

	Vector<const Variant *> pointers;
	for (int i = 0; i < values.size(); i++) {
		pointers.push_back(&values[i]);
	}
	const Variant **argv = pointers.is_empty() ? nullptr : const_cast<const Variant **>(pointers.ptr());
	Callable::CallError call_error;
	const Variant result = p_object->callp(StringName(method), argv, pointers.size(), call_error);
	if (call_error.error != Callable::CallError::CALL_OK) {
		Dictionary data;
		data["handle"] = p_handle;
		data["class"] = p_object->get_class();
		data["method"] = method;
		data["call_error"] = int(call_error.error);
		data["argument"] = call_error.argument;
		Array arg_types;
		for (int i = 0; i < values.size(); i++) {
			arg_types.push_back(Variant::get_type_name(values[i].get_type()));
		}
		data["arg_types"] = arg_types;
		Array expected_types;
		for (int i = 0; i < method_info.arguments.size(); i++) {
			expected_types.push_back(Variant::get_type_name(method_info.arguments[i].type));
		}
		data["expected_types"] = expected_types;
		if (p_object->get_script_instance() == nullptr) {
			Ref<Script> script = p_object->get_script();
			if (script.is_valid()) {
				data["script_instance"] = false;
				data["reason"] = "script methods in the editor need an instantiated @tool script; use @tool or call them in game mode";
			}
		}
		return _classdb_failure("invalid_params", "method call failed", data);
	}

	Dictionary data;
	data["handle"] = p_handle;
	data["class"] = p_object->get_class();
	data["method"] = method;
	data["argc"] = values.size();
	data["return_type"] = Variant::get_type_name(result.get_type());
	const bool handle_objects = bool(p_ctx.args.get("handle_objects", true));
	int handles_created = 0;
	bool result_truncated = false;
	data["result"] = _safe_value_with_handles(p_ctx, result, 0, handle_objects, handles_created, result_truncated);
	data["handles_created"] = handles_created;
	if (result_truncated) {
		data["result_truncated"] = true;
	}
	data["attached"] = attached;
	data["origin"] = store.origin_of(p_handle, p_ctx.session_id);
	data["label"] = store.label_of(p_handle, p_ctx.session_id);
	data["raw"] = attached;
	data["undo_recorded"] = false;
	return ToolResult::success(data);
}

ToolResult _engine_object_release(ToolContext &p_ctx, Object *p_object, int p_handle) {
	const String class_name = p_object->get_class();
	EngineObjectStore &store = p_ctx.host->get_engine_object_store();
	const bool attached = store.is_attached(p_handle, p_ctx.session_id);
	const String origin = store.origin_of(p_handle, p_ctx.session_id);
	const String label = store.label_of(p_handle, p_ctx.session_id);
	if (p_ctx.dry_run) {
		Dictionary data;
		data["handle"] = p_handle;
		data["class"] = class_name;
		data["attached"] = attached;
		data["origin"] = origin;
		data["label"] = label;
		data["would_release"] = true;
		data["dry_run"] = true;
		return ToolResult::success(data);
	}
	if (!store.release(p_handle, p_ctx.session_id)) {
		Dictionary data;
		data["handle"] = p_handle;
		return _classdb_failure("not_found", "engine object handle is unknown", data);
	}
	Dictionary data;
	data["handle"] = p_handle;
	data["class"] = class_name;
	data["attached"] = attached;
	data["origin"] = origin;
	data["label"] = label;
	data["released"] = true;
	data["object_preserved"] = attached;
	return ToolResult::success(data);
}

ToolResult _engine_object_list(ToolContext &p_ctx) {
	const int limit = int(p_ctx.args.get("limit", 100));
	if (limit < 1 || limit > MAX_OBJECT_PROPERTIES) {
		Dictionary data;
		data["limit"] = limit;
		data["min"] = 1;
		data["max"] = MAX_OBJECT_PROPERTIES;
		return _classdb_failure("invalid_params", "limit is out of range", data);
	}
	const Array handles = p_ctx.host->get_engine_object_store().snapshot(p_ctx.session_id, limit);
	Dictionary data;
	data["handles"] = handles;
	data["count"] = handles.size();
	data["limit"] = limit;
	data["truncated"] = p_ctx.host->get_engine_object_store().session_count(p_ctx.session_id) > handles.size();
	return ToolResult::success(data);
}

// ---------------------------------------------------------------------------
// engine.build: a controlled build/test runner for engine development.
//
// The editor process cannot safely rebuild the binary it is running from on
// Windows. This runner therefore launches the command from .agent/engine.json
// as a detached child, redirects its output to a log, and exposes status/log/
// cancel as separate tool calls. It is deliberately not a general terminal:
// only configured commands and a small executable allowlist are accepted.
// ---------------------------------------------------------------------------

struct EngineBuildJob {
	int id = 0;
	ProcessID pid = 0;
	String pipeline;
	String cwd;
	String command;
	String log_path;
	String exit_path;
	String script_path;
	uint64_t started_ms = 0;
	bool cancelled = false;
};

typedef HashMap<int, EngineBuildJob> EngineBuildJobMap;
static EngineBuildJobMap *g_engine_build_jobs = nullptr;
static int g_engine_build_next_id = 1;

static EngineBuildJobMap &_engine_build_jobs() {
	if (g_engine_build_jobs == nullptr) {
		g_engine_build_jobs = memnew(EngineBuildJobMap);
	}
	return *g_engine_build_jobs;
}

static bool _engine_is_windows() {
	return OS::get_singleton() != nullptr && OS::get_singleton()->get_name() == "Windows";
}

static String _engine_project_root() {
	String root = ProjectSettings::get_singleton() != nullptr
			? ProjectSettings::get_singleton()->globalize_path("res://")
			: String();
	root = root.simplify_path();
	while (root.length() > 1 && (root.ends_with("/") || root.ends_with("\\"))) {
		root = root.substr(0, root.length() - 1);
	}
	return root;
}

static String _engine_absolute_path(const String &p_path, const String &p_root) {
	if (p_path.begins_with("res://") || p_path.begins_with("user://")) {
		return ProjectSettings::get_singleton()->globalize_path(p_path).simplify_path();
	}
	if (p_path.is_absolute_path()) {
		return p_path.simplify_path();
	}
	return p_root.path_join(p_path).simplify_path();
}

static void _engine_collect_files(const String &p_root, const String &p_suffix, int p_depth, int p_max, Vector<String> &r_out) {
	if (p_depth < 0 || r_out.size() >= p_max) {
		return;
	}
	Ref<DirAccess> dir = DirAccess::open(p_root);
	if (dir.is_null()) {
		return;
	}
	dir->list_dir_begin();
	String name = dir->get_next();
	while (!name.is_empty() && r_out.size() < p_max) {
		const String path = p_root.path_join(name);
		if (dir->current_is_dir()) {
			const String lower = name.to_lower();
			if (!lower.begins_with(".") && lower != "bin" && lower != "obj" && lower != "node_modules" && lower != "build") {
				_engine_collect_files(path, p_suffix, p_depth - 1, p_max, r_out);
			}
		} else if (name.to_lower().ends_with(p_suffix)) {
			r_out.push_back(path);
		}
		name = dir->get_next();
	}
	dir->list_dir_end();
}

static String _engine_find_executable(const Vector<String> &p_names) {
	const String path_env = OS::get_singleton()->get_environment("PATH");
	const String separator = _engine_is_windows() ? String(";") : String(":");
	const Vector<String> dirs = path_env.split(separator, false);
	for (int i = 0; i < dirs.size(); i++) {
		for (int j = 0; j < p_names.size(); j++) {
			const String candidate = dirs[i].path_join(p_names[j]);
			if (FileAccess::exists(candidate)) {
				return candidate;
			}
		}
	}
	return String();
}

static Dictionary _engine_toolchain_info(const String &p_path, const String &p_version_arg) {
	Dictionary info;
	info["found"] = !p_path.is_empty();
	info["path"] = p_path;
	if (p_path.is_empty()) {
		return info;
	}
	List<String> args;
	args.push_back(p_version_arg);
	String output;
	int exit_code = -1;
	const Error err = OS::get_singleton()->execute(p_path, args, &output, &exit_code, true);
	info["exit_code"] = exit_code;
	info["error"] = int(err);
	const Vector<String> lines = output.strip_edges().split("\n");
	info["version"] = lines.is_empty() ? String() : lines[0].strip_edges();
	return info;
}

static Array _engine_detect_csharp(const String &p_root) {
	Vector<String> files;
	_engine_collect_files(p_root, ".csproj", 3, 16, files);
	Array projects;
	for (int i = 0; i < files.size(); i++) {
		const String text = FileAccess::get_file_as_string(files[i]);
		Dictionary item;
		item["path"] = files[i];
		item["name"] = files[i].get_file().get_basename();
		item["godot_sdk"] = text.find("Godot.NET.Sdk") >= 0;
		String framework;
		const int start = text.find("<TargetFramework>");
		if (start >= 0) {
			const int end = text.find("</TargetFramework>", start);
			if (end > start) {
				framework = text.substr(start + 17, end - start - 17).strip_edges();
			}
		}
		item["target_framework"] = framework;
		projects.push_back(item);
	}
	return projects;
}

static Dictionary _engine_parse_gdextension(const String &p_path, const String &p_root) {
	Dictionary out;
	out["path"] = p_path;
	const String text = FileAccess::get_file_as_string(p_path);
	Array libraries;
	String entry_symbol;
	String section;
	const Vector<String> lines = text.split("\n");
	for (int i = 0; i < lines.size(); i++) {
		String line = lines[i].strip_edges();
		if (line.is_empty() || line.begins_with(";") || line.begins_with("#")) {
			continue;
		}
		if (line.begins_with("[") && line.ends_with("]")) {
			section = line.substr(1, line.length() - 2).strip_edges().to_lower();
			continue;
		}
		const int equals = line.find("=");
		if (equals < 0) {
			continue;
		}
		const String key = line.substr(0, equals).strip_edges();
		String value = line.substr(equals + 1).strip_edges();
		if (value.length() >= 2 && value.begins_with("\"") && value.ends_with("\"")) {
			value = value.substr(1, value.length() - 2);
		}
		if (section == "configuration" && key == "entry_symbol") {
			entry_symbol = value;
		} else if (section == "libraries" && !value.is_empty()) {
			const String absolute = _engine_absolute_path(value, p_root);
			Dictionary library;
			library["key"] = key;
			library["path"] = value;
			library["absolute_path"] = absolute;
			library["exists"] = FileAccess::exists(absolute);
			int64_t bytes = 0;
			if (bool(library["exists"])) {
				Ref<FileAccess> file = FileAccess::open(absolute, FileAccess::READ);
				if (file.is_valid()) {
					bytes = int64_t(file->get_length());
				}
			}
			library["bytes"] = bytes;
			libraries.push_back(library);
		}
	}
	out["entry_symbol"] = entry_symbol;
	out["libraries"] = libraries;
	String build_dir = p_path.get_base_dir();
	String sconstruct;
	for (int depth = 0; depth < 4; depth++) {
		const String candidate = build_dir.path_join("SConstruct");
		if (FileAccess::exists(candidate)) {
			sconstruct = candidate;
			break;
		}
		const String parent = build_dir.get_base_dir();
		if (parent == build_dir || parent.is_empty()) {
			break;
		}
		build_dir = parent;
	}
	out["build_dir"] = build_dir;
	out["sconstruct"] = sconstruct;
	return out;
}

static Array _engine_detect_gdextension(const String &p_root) {
	Vector<String> files;
	_engine_collect_files(p_root, ".gdextension", 3, 16, files);
	Array entries;
	for (int i = 0; i < files.size(); i++) {
		entries.push_back(_engine_parse_gdextension(files[i], p_root));
	}
	return entries;
}

static String _engine_select_csharp(const String &p_root) {
	const Array projects = _engine_detect_csharp(p_root);
	if (projects.is_empty()) {
		return String();
	}
	for (int i = 0; i < projects.size(); i++) {
		const Dictionary project = projects[i];
		if (bool(project.get("godot_sdk", false))) {
			return String(project.get("path", ""));
		}
	}
	return String(Dictionary(projects[0]).get("path", ""));
}

static bool _engine_auto_pipeline(const String &p_pipeline, String &r_cwd, Vector<String> &r_command,
		HashMap<String, String> &r_env, String &r_config_path, String &r_error) {
	r_command.clear();
	r_env.clear();
	const String root = _engine_project_root();
	if (p_pipeline == "dotnet") {
		const String dotnet = _engine_find_executable({ "dotnet.exe", "dotnet" });
		if (dotnet.is_empty()) {
			r_error = "dotnet executable was not found on PATH";
			return false;
		}
		const String project_path = _engine_select_csharp(root);
		if (project_path.is_empty()) {
			r_error = "no .csproj was found in the project";
			return false;
		}
		r_cwd = root;
		r_command.push_back(dotnet);
		r_command.push_back("build");
		r_command.push_back(project_path);
		r_command.push_back("-c");
		r_command.push_back("Debug");
		r_command.push_back("--nologo");
		r_config_path = "<auto:dotnet>";
		return true;
	}
	if (p_pipeline == "gdextension") {
		const String scons = _engine_find_executable({ "scons.exe", "scons.bat", "scons" });
		if (scons.is_empty()) {
			r_error = "scons executable was not found on PATH";
			return false;
		}
		const Array entries = _engine_detect_gdextension(root);
		if (entries.is_empty()) {
			r_error = "no .gdextension was found in the project";
			return false;
		}
		Dictionary selected = entries[0];
		for (int i = 0; i < entries.size(); i++) {
			if (!String(Dictionary(entries[i]).get("sconstruct", "")).is_empty()) {
				selected = entries[i];
				break;
			}
		}
		const String build_dir = String(selected["build_dir"]);
		if (String(selected["sconstruct"]).is_empty()) {
			r_error = "no SConstruct was found next to the .gdextension";
			return false;
		}
		r_cwd = build_dir;
		r_command.push_back(scons);
		r_command.push_back("platform=windows");
		r_command.push_back("target=editor");
		r_command.push_back("-j6");
		r_config_path = "<auto:gdextension>";
		return true;
	}
	r_error = "unknown automatic pipeline: " + p_pipeline;
	return false;
}

static bool _engine_load_pipeline(const String &p_pipeline, String &r_cwd, Vector<String> &r_command,
		HashMap<String, String> &r_env, String &r_config_path, String &r_error);

static bool _engine_resolve_pipeline(const String &p_pipeline, String &r_cwd, Vector<String> &r_command,
		HashMap<String, String> &r_env, String &r_config_path, String &r_error) {
	if (p_pipeline == "dotnet" || p_pipeline == "gdextension") {
		return _engine_auto_pipeline(p_pipeline, r_cwd, r_command, r_env, r_config_path, r_error);
	}
	return _engine_load_pipeline(p_pipeline, r_cwd, r_command, r_env, r_config_path, r_error);
}

static bool _engine_executable_allowed(const String &p_executable) {
	String base = p_executable.replace("\\", "/").get_file().to_lower();
	static const char *allowed[] = {
		"python", "python3", "python.exe", "py", "py.exe",
		"scons", "scons.py", "scons.bat", "scons.exe",
		"cmd", "cmd.exe", "sh", "bash", "powershell", "pwsh",
		"ninja", "make", "cmake", "cl", "cl.exe", "link", "msbuild", "msbuild.exe",
		"dotnet", "dotnet.exe"
	};
	for (const char *candidate : allowed) {
		if (base == candidate) {
			return true;
		}
	}
	return false;
}

static String _engine_quote_arg(const String &p_arg, bool p_windows) {
	if (p_windows) {
		// The caller rejects embedded double quotes; percent signs still need
		// batch escaping even inside a quoted argument.
		return "\"" + p_arg.replace("%", "%%") + "\"";
	}
	return "'" + p_arg.replace("'", "'\\''") + "'";
}

static String _engine_command_preview(const Vector<String> &p_command, const HashMap<String, String> &p_env) {
	String preview;
	for (int i = 0; i < p_command.size(); i++) {
		if (i > 0) {
			preview += " ";
		}
		preview += p_command[i];
	}
	preview = preview.substr(0, MIN(preview.length(), 1024));
	if (!p_env.is_empty()) {
		preview += "  env=[";
		bool first = true;
		for (const KeyValue<String, String> &E : p_env) {
			if (!first) {
				preview += ",";
			}
			preview += E.key;
			first = false;
		}
		preview += "]";
	}
	return preview;
}

static bool _engine_load_pipeline(const String &p_pipeline, String &r_cwd, Vector<String> &r_command,
		HashMap<String, String> &r_env, String &r_config_path, String &r_error) {
	r_command.clear();
	r_env.clear();
	const String root = _engine_project_root();
	r_config_path = root.path_join(".agent").path_join("engine.json");
	if (!FileAccess::exists(r_config_path)) {
		r_error = "engine config not found: " + r_config_path;
		return false;
	}
	const String text = FileAccess::get_file_as_string(r_config_path);
	if (text.strip_edges().is_empty()) {
		r_error = "engine config is empty";
		return false;
	}
	JSON json;
	if (json.parse(text) != OK) {
		r_error = "engine config JSON error: " + json.get_error_message();
		return false;
	}
	const Variant root_value = json.get_data();
	if (root_value.get_type() != Variant::DICTIONARY) {
		r_error = "engine config root must be an object";
		return false;
	}
	const Dictionary root_dict = root_value;
	const Variant version = root_dict.get("version", 1);
	if (version.get_type() != Variant::INT && version.get_type() != Variant::FLOAT) {
		r_error = "engine config version must be a number";
		return false;
	}
	if (int(version) != 1) {
		r_error = vformat("unsupported engine config version %d", int(version));
		return false;
	}
	const Variant pipeline_value = root_dict.get(p_pipeline, Variant());
	if (pipeline_value.get_type() != Variant::DICTIONARY) {
		r_error = "engine config is missing an object named '" + p_pipeline + "'";
		return false;
	}
	const Dictionary pipeline = pipeline_value;

	const Variant command_value = pipeline.get("command", Variant());
	if (command_value.get_type() != Variant::ARRAY) {
		r_error = "engine config " + p_pipeline + ".command must be an array";
		return false;
	}
	const Array command = command_value;
	if (command.is_empty() || command.size() > 64) {
		r_error = "engine config " + p_pipeline + ".command must have 1..64 entries";
		return false;
	}
	for (int i = 0; i < command.size(); i++) {
		if (command[i].get_type() != Variant::STRING) {
			r_error = "engine config command entries must be strings";
			return false;
		}
		const String arg = String(command[i]);
		if (arg.length() > 4096 || arg.find("\"") >= 0 || arg.find("\n") >= 0 || arg.find("\r") >= 0) {
			r_error = "engine config command entries must be <=4096 chars and must not contain quotes or newlines";
			return false;
		}
		r_command.push_back(arg);
	}
	if (!_engine_executable_allowed(r_command[0])) {
		r_error = "engine config executable is not allowlisted: " + r_command[0];
		return false;
	}

	const String cwd_value = String(pipeline.get("cwd", ".")).strip_edges();
	r_cwd = _engine_absolute_path(cwd_value.is_empty() ? String(".") : cwd_value, root);
	if (!DirAccess::dir_exists_absolute(r_cwd)) {
		r_error = "engine config cwd does not exist: " + r_cwd;
		return false;
	}

	const Variant env_value = pipeline.get("env", Variant());
	if (env_value.get_type() == Variant::DICTIONARY) {
		const Dictionary env = env_value;
		if (env.size() > 32) {
			r_error = "engine config env must have at most 32 entries";
			return false;
		}
		for (const KeyValue<Variant, Variant> &E : env) {
			const String key = String(E.key);
			if (key.is_empty() || E.value.get_type() != Variant::STRING) {
				r_error = "engine config env entries must be string values";
				return false;
			}
			bool valid_key = (key[0] >= 'A' && key[0] <= 'Z') || (key[0] >= 'a' && key[0] <= 'z') || key[0] == '_';
			for (int i = 1; valid_key && i < key.length(); i++) {
				const char32_t c = key[i];
				valid_key = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
			}
			if (!valid_key) {
				r_error = "engine config env key is invalid: " + key;
				return false;
			}
			const String value = String(E.value);
			if (value.length() > 4096 || value.find("\"") >= 0 || value.find("\n") >= 0 || value.find("\r") >= 0) {
				r_error = "engine config env value is invalid for " + key;
				return false;
			}
			r_env[key] = value;
		}
	} else if (env_value.get_type() != Variant::NIL) {
		r_error = "engine config env must be an object";
		return false;
	}
	return true;
}

static String _engine_tail(const String &p_path, int p_max_lines, int &r_line_count, bool &r_truncated) {
	r_line_count = 0;
	r_truncated = false;
	if (p_path.is_empty() || !FileAccess::exists(p_path)) {
		return String();
	}
	String text;
	// The child closes stdout on exit, but Windows can report the exit file
	// before the redirected log is visible to a second handle. It can also keep
	// the log locked for a few milliseconds after exit. Retry both the open and
	// the read; returning empty on the first failed open made "status=ok but log
	// empty" a real flake (G155).
	for (int attempt = 0; attempt < 10; attempt++) {
		Ref<FileAccess> file = FileAccess::open(p_path, FileAccess::READ);
		if (file.is_valid()) {
			const int64_t length = file->get_length();
			if (length > 0) {
				const PackedByteArray bytes = file->get_buffer(length);
				if (!bytes.is_empty()) {
					text = String::utf8(reinterpret_cast<const char *>(bytes.ptr()), bytes.size());
				}
			}
			file->close();
		}
		if (!text.is_empty()) {
			break;
		}
		OS::get_singleton()->delay_usec(20000);
	}
	const int max_bytes = 262144;
	if (text.length() > max_bytes) {
		text = text.substr(text.length() - max_bytes);
		r_truncated = true;
	}
	const Vector<String> lines = text.split("\n");
	r_line_count = lines.size();
	const int start = MAX(0, lines.size() - p_max_lines);
	String out;
	for (int i = start; i < lines.size(); i++) {
		if (!out.is_empty()) {
			out += "\n";
		}
		out += lines[i];
	}
	return out;
}

static EngineBuildJob *_engine_find_job(int p_job_id) {
	HashMap<int, EngineBuildJob> &jobs = _engine_build_jobs();
	if (p_job_id > 0) {
		return jobs.getptr(p_job_id);
	}
	EngineBuildJob *latest = nullptr;
	for (const KeyValue<int, EngineBuildJob> &E : jobs) {
		if (latest == nullptr || E.value.id > latest->id) {
			latest = const_cast<EngineBuildJob *>(&E.value);
		}
	}
	return latest;
}

static Array _engine_build_artifacts(const String &p_pipeline, int64_t p_started_ms = 0) {
	Array artifacts;
	const String root = _engine_project_root();
	const int64_t fresh_after = p_started_ms > 0 ? p_started_ms - 2000 : 0;
	if (p_pipeline == "gdextension") {
		const Array entries = _engine_detect_gdextension(root);
		for (int i = 0; i < entries.size(); i++) {
			const Dictionary entry = entries[i];
			const Array libraries = entry.get("libraries", Array());
			for (int j = 0; j < libraries.size(); j++) {
				const Dictionary library = libraries[j];
				Dictionary artifact;
				const String path = String(library.get("absolute_path", ""));
				const bool exists = bool(library.get("exists", false));
				artifact["path"] = path;
				artifact["exists"] = exists;
				artifact["bytes"] = library.get("bytes", 0);
				artifact["fresh"] = exists && (fresh_after == 0 || int64_t(FileAccess::get_modified_time(path)) * 1000 >= fresh_after);
				artifacts.push_back(artifact);
			}
		}
		return artifacts;
	}
	if (p_pipeline == "dotnet") {
		const String project_path = _engine_select_csharp(root);
		if (!project_path.is_empty()) {
			Vector<String> files;
			_engine_collect_files(project_path.get_base_dir().path_join("bin"), ".dll", 4, 32, files);
			for (int i = 0; i < files.size(); i++) {
				Dictionary artifact;
				artifact["path"] = files[i];
				const bool exists = FileAccess::exists(files[i]);
				artifact["exists"] = exists;
				int64_t bytes = 0;
				Ref<FileAccess> file = FileAccess::open(files[i], FileAccess::READ);
				if (file.is_valid()) {
					bytes = int64_t(file->get_length());
				}
				artifact["bytes"] = bytes;
				artifact["fresh"] = exists && (fresh_after == 0 || int64_t(FileAccess::get_modified_time(files[i])) * 1000 >= fresh_after);
				artifacts.push_back(artifact);
			}
		}
	}
	return artifacts;
}

static Dictionary _engine_job_status(EngineBuildJob &p_job) {
	Dictionary out;
	out["job_id"] = p_job.id;
	out["pipeline"] = p_job.pipeline;
	out["pid"] = int64_t(p_job.pid);
	out["cwd"] = p_job.cwd;
	out["command"] = p_job.command;
	out["log_path"] = p_job.log_path;
	out["started_ms"] = int64_t(p_job.started_ms);
	out["elapsed_ms"] = int64_t(OS::get_singleton()->get_ticks_msec() - p_job.started_ms);
	bool has_exit = false;
	int exit_code = 0;
	Ref<FileAccess> exit_file = FileAccess::open(p_job.exit_path, FileAccess::READ);
	if (exit_file.is_valid()) {
		const String text = exit_file->get_as_text().strip_edges();
		exit_file->close();
		if (!text.is_empty()) {
			has_exit = true;
			exit_code = text.to_int();
		}
	}
	const bool running = p_job.pid != 0 && OS::get_singleton()->is_process_running(p_job.pid);
	String status;
	if (p_job.cancelled) {
		status = "cancelled";
	} else if (has_exit) {
		status = exit_code == 0 ? "ok" : "failed";
	} else if (running) {
		status = "running";
	} else {
		status = "exited";
	}
	out["status"] = status;
	out["running"] = running;
	if (has_exit) {
		out["exit_code"] = exit_code;
	}
	int line_count = 0;
	bool truncated = false;
	out["log_tail"] = _engine_tail(p_job.log_path, 40, line_count, truncated);
	out["log_lines"] = line_count;
	out["log_truncated"] = truncated;
	if (p_job.pipeline == "dotnet" || p_job.pipeline == "gdextension") {
		const Array artifacts = _engine_build_artifacts(p_job.pipeline, p_job.started_ms);
		bool any_artifact = false;
		for (int i = 0; i < artifacts.size(); i++) {
			if (bool(Dictionary(artifacts[i]).get("fresh", false))) {
				any_artifact = true;
				break;
			}
		}
		out["artifacts"] = artifacts;
		out["artifacts_ok"] = any_artifact;
	}
	return out;
}

} // namespace

// The job table is process-local. Free it while the engine is still alive so
// the static String members are destroyed before engine teardown (AGENTS 7.72);
// jobs themselves are intentionally not persisted across editor restarts.
void engine_build_cleanup() {
	if (g_engine_build_jobs != nullptr) {
		memdelete(g_engine_build_jobs);
		g_engine_build_jobs = nullptr;
	}
	g_engine_build_next_id = 1;
}

static String _engine_monitor_type_name(Performance::MonitorType p_type) {
	switch (p_type) {
		case Performance::MONITOR_TYPE_MEMORY:
			return "memory";
		case Performance::MONITOR_TYPE_TIME:
			return "time";
		case Performance::MONITOR_TYPE_PERCENTAGE:
			return "percentage";
		case Performance::MONITOR_TYPE_QUANTITY:
		default:
			return "quantity";
	}
}

ToolResult tool_engine_info(ToolContext &p_ctx) {
	const String section = String(p_ctx.args.get("section", "all")).strip_edges().to_lower();
	static const char *allowed_sections[] = { "all", "engine", "system", "display", "audio", "render", "time" };
	bool section_ok = false;
	for (const char *allowed : allowed_sections) {
		if (section == allowed) {
			section_ok = true;
			break;
		}
	}
	if (!section_ok) {
		Dictionary data;
		data["param"] = "section";
		data["got"] = section;
		Array allowed;
		for (const char *item : allowed_sections) {
			allowed.push_back(item);
		}
		data["allowed"] = allowed;
		return _classdb_failure("invalid_params", "engine.info section is unknown", data);
	}

	Dictionary engine_info;
	Engine *engine = Engine::get_singleton();
	if (engine != nullptr) {
		engine_info["available"] = true;
		engine_info["version"] = engine->get_version_info();
		engine_info["editor_hint"] = engine->is_editor_hint();
		engine_info["frames_drawn"] = int64_t(engine->get_frames_drawn());
		engine_info["fps"] = engine->get_frames_per_second();
		engine_info["time_scale"] = engine->get_time_scale();
		engine_info["physics_ticks_per_second"] = engine->get_physics_ticks_per_second();
		engine_info["max_fps"] = engine->get_max_fps();
	} else {
		engine_info["available"] = false;
	}

	Dictionary system_info;
	OS *os = OS::get_singleton();
	if (os != nullptr) {
		system_info["available"] = true;
		system_info["name"] = os->get_name();
		system_info["version"] = os->get_version();
		system_info["processor_count"] = os->get_processor_count();
		system_info["processor_name"] = os->get_processor_name();
		system_info["locale"] = os->get_locale();
		system_info["locale_language"] = os->get_locale_language();
		system_info["memory"] = os->get_memory_info();
		system_info["static_memory"] = int64_t(os->get_static_memory_usage());
		system_info["static_memory_peak"] = int64_t(os->get_static_memory_peak_usage());
	} else {
		system_info["available"] = false;
	}

	Dictionary display_info;
	DisplayServer *display = DisplayServer::get_singleton();
	if (display != nullptr) {
		display_info["available"] = true;
		display_info["name"] = display->get_name();
		display_info["screen_count"] = display->get_screen_count();
		display_info["primary_screen"] = display->get_primary_screen();
		const int primary_screen = display->get_primary_screen();
		const Size2i screen_size = display->screen_get_size(primary_screen);
		display_info["screen_width"] = screen_size.width;
		display_info["screen_height"] = screen_size.height;
		const Size2i window_size = display->window_get_size();
		display_info["window_width"] = window_size.width;
		display_info["window_height"] = window_size.height;
	} else {
		display_info["available"] = false;
	}

	Dictionary audio_info;
	AudioServer *audio = AudioServer::get_singleton();
	if (audio != nullptr) {
		audio_info["available"] = true;
		audio_info["driver"] = audio->get_driver_name();
		audio_info["mix_rate"] = audio->get_mix_rate();
		audio_info["input_mix_rate"] = audio->get_input_mix_rate();
		audio_info["output_latency"] = audio->get_output_latency();
		audio_info["bus_count"] = audio->get_bus_count();
		audio_info["speaker_mode"] = int64_t(audio->get_speaker_mode());
	} else {
		audio_info["available"] = false;
	}

	Dictionary render_info;
	RenderingServer *rendering = RenderingServer::get_singleton();
	if (rendering != nullptr) {
		render_info["available"] = true;
		render_info["adapter_name"] = rendering->get_video_adapter_name();
		render_info["adapter_vendor"] = rendering->get_video_adapter_vendor();
		render_info["adapter_api_version"] = rendering->get_video_adapter_api_version();
		render_info["adapter_type"] = int64_t(rendering->get_video_adapter_type());
		render_info["driver"] = rendering->get_current_rendering_driver_name();
		render_info["method"] = rendering->get_current_rendering_method();
	} else {
		render_info["available"] = false;
	}

	Dictionary time_info;
	Time *time = Time::get_singleton();
	if (time != nullptr) {
		time_info["available"] = true;
		time_info["unix_time"] = time->get_unix_time_from_system();
		time_info["datetime"] = time->get_datetime_dict_from_system();
		time_info["datetime_utc"] = time->get_datetime_dict_from_system(true);
		time_info["timezone"] = time->get_time_zone_from_system();
		time_info["ticks_msec"] = int64_t(time->get_ticks_msec());
		time_info["ticks_usec"] = int64_t(time->get_ticks_usec());
	} else {
		time_info["available"] = false;
	}

	Dictionary data;
	data["section"] = section;
	if (section == "all" || section == "engine") {
		data["engine"] = engine_info;
	}
	if (section == "all" || section == "system") {
		data["system"] = system_info;
	}
	if (section == "all" || section == "display") {
		data["display"] = display_info;
	}
	if (section == "all" || section == "audio") {
		data["audio"] = audio_info;
	}
	if (section == "all" || section == "render") {
		data["render"] = render_info;
	}
	if (section == "all" || section == "time") {
		data["time"] = time_info;
	}
	return ToolResult::success(data);
}

ToolResult tool_engine_monitor(ToolContext &p_ctx) {
	const String action = String(p_ctx.args.get("action", "get")).strip_edges().to_lower();
	Performance *performance = Performance::get_singleton();
	if (performance == nullptr) {
		return _classdb_failure("unavailable", "Performance singleton is not available", Dictionary());
	}

	if (action == "list") {
		Array monitors;
		for (int i = 0; i < Performance::MONITOR_MAX; i++) {
			const Performance::Monitor monitor = Performance::Monitor(i);
			const String name = performance->get_monitor_name(monitor);
			if (name.is_empty()) {
				continue;
			}
			Dictionary item;
			item["name"] = name;
			item["type"] = _engine_monitor_type_name(performance->get_monitor_type(monitor));
			monitors.push_back(item);
		}
		Dictionary data;
		data["action"] = "list";
		data["monitors"] = monitors;
		data["count"] = monitors.size();
		return ToolResult::success(data);
	}

	if (action != "get") {
		Dictionary data;
		data["param"] = "action";
		data["got"] = action;
		Array allowed;
		allowed.push_back("list");
		allowed.push_back("get");
		data["allowed"] = allowed;
		return _classdb_failure("invalid_params", "engine.monitor action must be list or get", data);
	}

	const int limit = int(p_ctx.args.get("limit", 64));
	if (limit < 1 || limit > 128) {
		Dictionary data;
		data["param"] = "limit";
		data["expected"] = "1..128";
		data["got"] = limit;
		return _classdb_failure("invalid_params", "engine.monitor limit must be between 1 and 128", data);
	}

	Array requested = p_ctx.args.get("names", Array());
	if (requested.is_empty()) {
		for (int i = 0; i < Performance::MONITOR_MAX; i++) {
			const String name = performance->get_monitor_name(Performance::Monitor(i));
			if (!name.is_empty()) {
				requested.push_back(name);
			}
		}
	}

	Array values;
	const int count = MIN(requested.size(), limit);
	for (int i = 0; i < count; i++) {
		if (requested[i].get_type() != Variant::STRING) {
			Dictionary data;
			data["param"] = "names";
			data["index"] = i;
			return _classdb_failure("invalid_params", "engine.monitor names must be strings", data);
		}
		const String requested_name = String(requested[i]).strip_edges().to_lower();
		int found = -1;
		for (int monitor_index = 0; monitor_index < Performance::MONITOR_MAX; monitor_index++) {
			const Performance::Monitor monitor = Performance::Monitor(monitor_index);
			const String monitor_name = performance->get_monitor_name(monitor);
			if (monitor_name.to_lower() == requested_name) {
				found = monitor_index;
				break;
			}
		}
		if (found < 0) {
			Dictionary data;
			data["param"] = "names";
			data["name"] = requested_name;
			data["fix"] = "call action=list to read the exact monitor names";
			return _classdb_failure("not_found", "unknown performance monitor", data);
		}
		const Performance::Monitor monitor = Performance::Monitor(found);
		Dictionary item;
		item["name"] = performance->get_monitor_name(monitor);
		item["type"] = _engine_monitor_type_name(performance->get_monitor_type(monitor));
		item["value"] = performance->get_monitor(monitor);
		values.push_back(item);
	}

	Dictionary data;
	data["action"] = "get";
	data["monitors"] = values;
	data["requested"] = requested.size();
	data["returned"] = values.size();
	data["truncated"] = requested.size() > values.size();
	return ToolResult::success(data);
}

ToolResult tool_engine_classdb(ToolContext &p_ctx) {
	const String action = String(p_ctx.args.get("action", "list")).strip_edges().to_lower();
	const int limit = int(p_ctx.args.get("limit", 200));
	if (limit < 1 || limit > MAX_CLASSES) {
		Dictionary data;
		data["param"] = "limit";
		data["expected"] = "1..1000";
		data["got"] = limit;
		return _classdb_failure("invalid_params", "engine.classdb limit must be between 1 and 1000", data);
	}

	if (action == "list") {
		const String query = String(p_ctx.args.get("query", "")).strip_edges().to_lower();
		const bool instantiable_only = bool(p_ctx.args.get("instantiable_only", false));

		LocalVector<StringName> class_list;
		ClassDB::get_class_list(class_list);
		Vector<String> names;
		for (const StringName &name : class_list) {
			const String text = String(name);
			if (!query.is_empty() && !text.to_lower().contains(query)) {
				continue;
			}
			if (instantiable_only && !ClassDB::can_instantiate(name)) {
				continue;
			}
			names.push_back(text);
		}
		names.sort();

		const int matched = names.size();
		const int count = MIN(matched, limit);
		Array classes;
		for (int i = 0; i < count; i++) {
			const StringName name(names[i]);
			Dictionary item;
			item["name"] = names[i];
			item["inherits"] = String(ClassDB::get_parent_class(name));
			item["instantiable"] = ClassDB::can_instantiate(name);
			classes.push_back(item);
		}

		Dictionary data;
		data["action"] = "list";
		data["classes"] = classes;
		data["matched"] = matched;
		data["returned"] = classes.size();
		data["truncated"] = matched > classes.size();
		data["total_classes"] = class_list.size();
		return ToolResult::success(data);
	}

	if (action != "describe") {
		Array allowed;
		allowed.push_back("list");
		allowed.push_back("describe");
		Dictionary data;
		data["param"] = "action";
		data["allowed"] = allowed;
		data["got"] = action;
		return _classdb_failure("invalid_params", "engine.classdb action must be list or describe", data);
	}

	const String class_name = String(p_ctx.args.get("class", "")).strip_edges();
	if (class_name.is_empty()) {
		Dictionary data;
		data["param"] = "class";
		return _classdb_failure("invalid_params", "engine.classdb describe needs a class", data);
	}
	const StringName cls(class_name);
	if (!ClassDB::class_exists(cls)) {
		Dictionary data;
		data["class"] = class_name;
		data["fix"] = "use action=list with a substring to find the exact class name";
		return _classdb_failure("not_found", "class does not exist", data);
	}

	const bool include_inherited = bool(p_ctx.args.get("include_inherited", true));
	const bool include_methods = bool(p_ctx.args.get("include_methods", true));
	const bool include_properties = bool(p_ctx.args.get("include_properties", true));
	const bool include_signals = bool(p_ctx.args.get("include_signals", true));
	const bool include_constants = bool(p_ctx.args.get("include_constants", true));
	const String parent = String(ClassDB::get_parent_class(cls));

	Array methods;
	if (include_methods) {
		List<MethodInfo> list;
		ClassDB::get_method_list(cls, &list, !include_inherited);
		for (const MethodInfo &mi : list) {
			if (mi.flags & METHOD_FLAG_VIRTUAL) {
				continue;
			}
			if (methods.size() >= MAX_METHODS) {
				break;
			}
			methods.push_back(_method_dict(mi));
		}
	}

	Array properties;
	if (include_properties) {
		List<PropertyInfo> list;
		ClassDB::get_property_list(cls, &list, !include_inherited);
		for (const PropertyInfo &pi : list) {
			if (pi.usage & (PROPERTY_USAGE_INTERNAL | PROPERTY_USAGE_GROUP | PROPERTY_USAGE_CATEGORY | PROPERTY_USAGE_SUBGROUP)) {
				continue;
			}
			if (properties.size() >= MAX_PROPERTIES) {
				break;
			}
			Dictionary item;
			item["name"] = String(pi.name);
			item["type"] = Variant::get_type_name(pi.type);
			item["usage"] = int64_t(pi.usage);
			item["hint"] = int64_t(pi.hint);
			item["hint_string"] = pi.hint_string;
			properties.push_back(item);
		}
	}

	Array signals;
	if (include_signals) {
		List<MethodInfo> list;
		ClassDB::get_signal_list(cls, &list, !include_inherited);
		for (const MethodInfo &mi : list) {
			if (signals.size() >= MAX_SIGNALS) {
				break;
			}
			Dictionary item;
			item["name"] = String(mi.name);
			item["args"] = _args_array(mi.arguments);
			signals.push_back(item);
		}
	}

	Array constants;
	if (include_constants) {
		List<String> list;
		ClassDB::get_integer_constant_list(cls, &list, !include_inherited);
		for (const String &name : list) {
			if (constants.size() >= MAX_CONSTANTS) {
				break;
			}
			bool valid = false;
			const int64_t value = ClassDB::get_integer_constant(cls, StringName(name), &valid);
			if (!valid) {
				continue;
			}
			Dictionary item;
			item["name"] = name;
			item["value"] = value;
			constants.push_back(item);
		}
	}

	Dictionary data;
	data["action"] = "describe";
	data["class"] = class_name;
	data["inherits"] = parent;
	data["instantiable"] = ClassDB::can_instantiate(cls);
	data["methods"] = methods;
	data["properties"] = properties;
	data["signals"] = signals;
	data["constants"] = constants;
	data["truncated"] = methods.size() >= MAX_METHODS || properties.size() >= MAX_PROPERTIES ||
			signals.size() >= MAX_SIGNALS || constants.size() >= MAX_CONSTANTS;
	return ToolResult::success(data);
}

static bool _expression_identifier_char(char32_t p_char) {
	return (p_char >= 'a' && p_char <= 'z') || (p_char >= 'A' && p_char <= 'Z') ||
			(p_char >= '0' && p_char <= '9') || p_char == '_';
}

static bool _expression_has_identifier(const String &p_expression, const String &p_identifier) {
	int from = 0;
	while (true) {
		const int at = p_expression.find(p_identifier, from);
		if (at < 0) {
			return false;
		}
		const bool left_ok = at == 0 || !_expression_identifier_char(p_expression[at - 1]);
		const int end = at + p_identifier.length();
		const bool right_ok = end >= p_expression.length() || !_expression_identifier_char(p_expression[end]);
		if (left_ok && right_ok) {
			return true;
		}
		from = at + 1;
	}
}

// Expression is a general escape hatch, so it must not become a second,
// ungated filesystem or process API. These identifiers stay blocked even in
// full access; the dedicated workspace/resource tools carry the fence instead.
static bool _expression_is_blocked(const String &p_expression, String &r_reason) {
	static const char *blocked[] = {
		"FileAccess", "DirAccess", "ConfigFile", "Image", "AudioStreamWAV", "VideoStream",
		"PCKPacker", "ZIPReader", "ZIPPacker", "ResourceSaver", "ResourceLoader",
		"OS", "ProjectSettings", "ResourceFormatLoader", "ResourceFormatSaver",
		"ClassDB", "EditorInterface", "DisplayServer", "RenderingServer", "AudioServer",
		"PhysicsServer2D", "PhysicsServer3D", "NavigationServer2D", "NavigationServer3D",
		"WorkerThreadPool", "Thread", "Mutex", "Semaphore", "SceneTree", "MainLoop", "Engine",
		"load", "preload", "instance_from_id", "free", "queue_free"
	};
	for (const char *name : blocked) {
		if (_expression_has_identifier(p_expression, String(name))) {
			r_reason = String(name);
			return true;
		}
	}
	return false;
}

static bool _materialize_expression_input(ToolContext &p_ctx, const Variant &p_value, Variant &r_out,
		Dictionary &r_error, int p_depth = 0) {
	if (p_depth > MAX_SAFE_DEPTH) {
		r_error["code"] = "invalid_params";
		r_error["message"] = "input nesting is too deep";
		return false;
	}
	if (p_value.get_type() == Variant::ARRAY) {
		const Array source = p_value;
		Array out;
		for (int i = 0; i < source.size(); i++) {
			Variant item;
			if (!_materialize_expression_input(p_ctx, source[i], item, r_error, p_depth + 1)) {
				r_error["index"] = i;
				return false;
			}
			out.push_back(item);
		}
		r_out = out;
		return true;
	}
	if (p_value.get_type() == Variant::DICTIONARY) {
		const Dictionary source = p_value;
		if (source.has("object")) {
			if (source["object"].get_type() != Variant::INT) {
				r_error["code"] = "invalid_params";
				r_error["message"] = "input object handle must be an integer";
				return false;
			}
			const int handle = int(int64_t(source["object"]));
			EngineObjectHandleStatus status = EngineObjectHandleStatus::UNKNOWN;
			Object *object = p_ctx.host->get_engine_object_store().resolve(handle, p_ctx.session_id, status);
			if (status != EngineObjectHandleStatus::OK || object == nullptr) {
				r_error["code"] = status == EngineObjectHandleStatus::STALE ? "stale_handle" : "not_found";
				r_error["message"] = "input object handle is not live";
				r_error["handle"] = handle;
				return false;
			}
			r_out = Variant(object);
			return true;
		}
		Dictionary out;
		for (const KeyValue<Variant, Variant> &kv : source) {
			Variant item;
			if (!_materialize_expression_input(p_ctx, kv.value, item, r_error, p_depth + 1)) {
				r_error["key"] = String(kv.key);
				return false;
			}
			out[kv.key] = item;
		}
		r_out = out;
		return true;
	}
	r_out = p_value;
	return true;
}

ToolResult tool_engine_expression(ToolContext &p_ctx) {
	const String source = String(p_ctx.args.get("expression", "")).strip_edges();
	Dictionary inputs = p_ctx.args.get("inputs", Dictionary());
	const int base_handle = int(p_ctx.args.get("base_handle", 0));
	const String base_name = String(p_ctx.args.get("base_name", "")).strip_edges();
	const bool full_access = p_ctx.host != nullptr && p_ctx.host->is_full_access();
	const bool unbounded_writes = sandbox_policy_from_settings().mode == SANDBOX_MODE_DANGER_FULL_ACCESS;

	if (source.is_empty()) {
		Dictionary data;
		data["param"] = "expression";
		return _classdb_failure("invalid_params", "engine.expression needs an expression", data);
	}
	if (source.length() > 4096) {
		Dictionary data;
		data["length"] = source.length();
		return _classdb_failure("invalid_params", "expression is too long", data);
	}
	String blocked;
	if (_expression_is_blocked(source, blocked)) {
		Dictionary data;
		data["blocked"] = blocked;
		data["fix"] = "use workspace.*, resource.* or script.run for this capability";
		return _classdb_failure("precondition_failed", "expression reaches a gated capability", data);
	}
	if (inputs.size() > 32) {
		Dictionary data;
		data["count"] = inputs.size();
		return _classdb_failure("invalid_params", "too many expression inputs", data);
	}

	Vector<String> input_names;
	Array input_values;
	for (const KeyValue<Variant, Variant> &kv : inputs) {
		const String name = String(kv.key).strip_edges();
		if (name.is_empty() || !name.is_valid_identifier()) {
			Dictionary data;
			data["input"] = name;
			return _classdb_failure("invalid_params", "input names must be identifiers", data);
		}
		Variant value;
		Dictionary input_error;
		if (!_materialize_expression_input(p_ctx, kv.value, value, input_error)) {
			input_error["input"] = name;
			return _classdb_failure(String(input_error.get("code", "invalid_params")),
					String(input_error.get("message", "expression input could not be resolved")), input_error);
		}
		input_names.push_back(name);
		input_values.push_back(value);
	}

	Object *base = nullptr;
	int resolved_base_handle = 0;
	if (!base_name.is_empty()) {
		if (_class_is_blocked(StringName(base_name), full_access, unbounded_writes)) {
			Dictionary data;
			data["base_name"] = base_name;
			data["reason"] = "singleton reaches the filesystem or global process state";
			data["fix"] = "use workspace.*, resource.* or script.run for this capability";
			return _classdb_failure("precondition_failed", "base singleton is not allowed", data);
		}
		Engine *engine = Engine::get_singleton();
		if (engine == nullptr || !engine->has_singleton(StringName(base_name))) {
			Dictionary data;
			data["base_name"] = base_name;
			return _classdb_failure("not_found", "engine singleton does not exist", data);
		}
		base = engine->get_singleton_object(StringName(base_name));
		if (base == nullptr) {
			Dictionary data;
			data["base_name"] = base_name;
			return _classdb_failure("precondition_failed", "engine singleton is not available", data);
		}
	} else if (base_handle > 0) {
		ToolResult failure;
		base = _resolve_engine_object(p_ctx, base_handle, failure);
		if (base == nullptr) {
			return failure;
		}
		resolved_base_handle = base_handle;
	}

	Expression expression;
	const Error parse_error = expression.parse(source, input_names);
	if (parse_error != OK) {
		Dictionary data;
		data["expression"] = source;
		data["parse_error"] = expression.get_error_text();
		return _classdb_failure("invalid_params", "expression could not be parsed", data);
	}

	if (p_ctx.dry_run) {
		Dictionary data;
		data["expression"] = source;
		data["inputs"] = input_names;
		data["base"] = base != nullptr ? base->get_class() : String();
		data["base_handle"] = resolved_base_handle;
		data["dry_run"] = true;
		return ToolResult::success(data);
	}
	if (base != nullptr && !p_ctx.confirmed) {
		Dictionary data;
		data["expression"] = source;
		data["base"] = base->get_class();
		data["base_name"] = base_name;
		data["base_handle"] = resolved_base_handle;
		data["confirm_request"] = vformat("evaluate an expression against %s", base->get_class());
		return _classdb_failure("confirmation_required", "evaluating against an attached object needs confirmation", data);
	}

	const Variant result = expression.execute(input_values, base, false);
	if (expression.has_execute_failed()) {
		Dictionary data;
		data["expression"] = source;
		data["error"] = expression.get_error_text();
		data["base"] = base != nullptr ? base->get_class() : String();
		return _classdb_failure("invalid_params", "expression failed", data);
	}

	Dictionary data;
	data["expression"] = source;
	data["inputs"] = input_names;
	data["base"] = base != nullptr ? base->get_class() : String();
	data["base_handle"] = resolved_base_handle;
	data["return_type"] = Variant::get_type_name(result.get_type());
	const bool handle_objects = bool(p_ctx.args.get("handle_objects", true));
	int handles_created = 0;
	bool result_truncated = false;
	data["result"] = _safe_value_with_handles(p_ctx, result, 0, handle_objects, handles_created, result_truncated);
	data["handles_created"] = handles_created;
	if (result_truncated) {
		data["result_truncated"] = true;
	}
	return ToolResult::success(data);
}

ToolResult tool_engine_static(ToolContext &p_ctx) {
	const String class_name = String(p_ctx.args.get("class", "")).strip_edges();
	const String method = String(p_ctx.args.get("method", "")).strip_edges();
	const Array input = p_ctx.args.get("args", Array());
	const bool full_access = p_ctx.host != nullptr && p_ctx.host->is_full_access();
	const bool unbounded_writes = sandbox_policy_from_settings().mode == SANDBOX_MODE_DANGER_FULL_ACCESS;

	if (class_name.is_empty()) {
		Dictionary data;
		data["param"] = "class";
		return _classdb_failure("invalid_params", "engine.static needs a class", data);
	}
	if (method.is_empty()) {
		Dictionary data;
		data["param"] = "method";
		return _classdb_failure("invalid_params", "engine.static needs a method", data);
	}
	const StringName cls(class_name);
	if (!ClassDB::class_exists(cls)) {
		Dictionary data;
		data["class"] = class_name;
		return _classdb_failure("not_found", "class does not exist", data);
	}
	if (_class_is_blocked(cls, full_access, unbounded_writes)) {
		Dictionary data;
		data["class"] = class_name;
		data["method"] = method;
		data["reason"] = "class reaches the filesystem or global process state";
		data["fix"] = "use the workspace.* or resource.* tools, which carry the mode fence";
		return _classdb_failure("precondition_failed", "class is not allowed for engine.static", data);
	}
	if (_method_is_blocked(method, full_access)) {
		Dictionary data;
		data["class"] = class_name;
		data["method"] = method;
		data["reason"] = "destructive or scene-tree lifecycle methods are not allowed";
		return _classdb_failure("invalid_params", "method is not allowed", data);
	}

	const MethodBind *bind = ClassDB::get_method(cls, StringName(method));
	if (bind == nullptr) {
		Dictionary data;
		data["class"] = class_name;
		data["method"] = method;
		return _classdb_failure("not_found", "static method does not exist", data);
	}
	if (!bind->is_static()) {
		Dictionary data;
		data["class"] = class_name;
		data["method"] = method;
		data["fix"] = "use engine.call for a new instance or engine.object for an attached object";
		return _classdb_failure("invalid_params", "method is not static", data);
	}
	if (bind->is_vararg()) {
		Dictionary data;
		data["class"] = class_name;
		data["method"] = method;
		return _classdb_failure("invalid_params", "vararg static methods are not supported", data);
	}

	const int expected = bind->get_argument_count();
	const int min_args = expected - bind->get_default_argument_count();
	if (input.size() < min_args || input.size() > expected) {
		Dictionary data;
		data["class"] = class_name;
		data["method"] = method;
		data["min_args"] = min_args;
		data["max_args"] = expected;
		data["got"] = input.size();
		return _classdb_failure("invalid_params", "wrong argument count", data);
	}

	Vector<Variant> values;
	for (int i = 0; i < input.size(); i++) {
		const PropertyInfo info = bind->get_argument_info(i);
		Variant converted = input[i];
		String code;
		String message;
		Dictionary detail;
		if (!_coerce_property(p_ctx, info, input[i], converted, detail, code, message)) {
			detail["class"] = class_name;
			detail["method"] = method;
			detail["argument"] = i;
			return _classdb_failure(code, message, detail);
		}
		values.push_back(converted);
	}

	if (p_ctx.dry_run) {
		Dictionary data;
		data["class"] = class_name;
		data["method"] = method;
		data["argc"] = values.size();
		data["would_call"] = true;
		data["dry_run"] = true;
		return ToolResult::success(data);
	}
	if (!bind->is_const() && !_method_is_read_only(method) && !p_ctx.confirmed) {
		Dictionary data;
		data["class"] = class_name;
		data["method"] = method;
		data["argc"] = values.size();
		data["confirm_request"] = vformat("call static %s.%s", class_name, method);
		return _classdb_failure("confirmation_required", "calling a mutating static method needs confirmation", data);
	}

	Vector<const Variant *> pointers;
	for (int i = 0; i < values.size(); i++) {
		pointers.push_back(&values[i]);
	}
	Callable::CallError call_error;
	const Variant result = bind->call(nullptr, pointers.is_empty() ? nullptr : const_cast<const Variant **>(pointers.ptr()),
			pointers.size(), call_error);
	if (call_error.error != Callable::CallError::CALL_OK) {
		Dictionary data;
		data["class"] = class_name;
		data["method"] = method;
		data["call_error"] = int(call_error.error);
		data["argument"] = call_error.argument;
		return _classdb_failure("invalid_params", "static call failed", data);
	}

	Dictionary data;
	data["class"] = class_name;
	data["method"] = method;
	data["argc"] = values.size();
	data["return_type"] = Variant::get_type_name(result.get_type());
	const bool handle_objects = bool(p_ctx.args.get("handle_objects", true));
	int handles_created = 0;
	bool result_truncated = false;
	data["result"] = _safe_value_with_handles(p_ctx, result, 0, handle_objects, handles_created, result_truncated);
	data["handles_created"] = handles_created;
	if (result_truncated) {
		data["result_truncated"] = true;
	}
	return ToolResult::success(data);
}

ToolResult tool_engine_call(ToolContext &p_ctx) {
	const String class_name = String(p_ctx.args.get("class", "")).strip_edges();
	const String method = String(p_ctx.args.get("method", "")).strip_edges();
	const Array input_args = p_ctx.args.get("args", Array());
	const Dictionary properties = p_ctx.args.get("properties", Dictionary());
	const bool full_access = p_ctx.host != nullptr && p_ctx.host->is_full_access();

	if (class_name.is_empty()) {
		Dictionary data;
		data["param"] = "class";
		return _classdb_failure("invalid_params", "engine.call needs a class", data);
	}
	if (method.is_empty()) {
		Dictionary data;
		data["param"] = "method";
		return _classdb_failure("invalid_params", "engine.call needs a method", data);
	}
	const String method_lower = method.to_lower();
	if (!full_access && (method_lower == "free" || method_lower == "queue_free")) {
		Dictionary data;
		data["method"] = method;
		data["reason"] = "destructive lifecycle methods are not allowed";
		return _classdb_failure("invalid_params", "engine.call refuses free/queue_free", data);
	}

	const StringName cls(class_name);
	if (!ClassDB::class_exists(cls)) {
		Dictionary data;
		data["class"] = class_name;
		return _classdb_failure("not_found", "class does not exist", data);
	}
	if (!ClassDB::can_instantiate(cls)) {
		Dictionary data;
		data["class"] = class_name;
		data["fix"] = "engine.classdb describe reports instantiable=false; use a concrete subclass";
		return _classdb_failure("precondition_failed", "class cannot be instantiated", data);
	}
	// engine.call instantiates a class and calls one method on it. Without this
	// gate a single call could open a FileAccess on any path and write around
	// the mode fence that workspace.write respects.
	if (_class_is_blocked(cls, full_access, sandbox_policy_from_settings().mode == SANDBOX_MODE_DANGER_FULL_ACCESS)) {
		Dictionary data;
		data["class"] = class_name;
		data["method"] = method;
		data["reason"] = "class reaches the filesystem or global process state";
		data["fix"] = "use the workspace.* or resource.* tools, which carry the mode fence";
		return _classdb_failure("precondition_failed", "class is not allowed for engine.call", data);
	}

	if (p_ctx.dry_run) {
		Array property_names;
		for (const KeyValue<Variant, Variant> &kv : properties) {
			property_names.push_back(String(kv.key));
		}
		Dictionary data;
		data["class"] = class_name;
		data["method"] = method;
		data["dry_run"] = true;
		data["would_set"] = property_names;
		return ToolResult::success(data);
	}

	const int64_t start_ms = int64_t(OS::get_singleton()->get_ticks_usec() / 1000);
	Object *object = ClassDB::instantiate(cls);
	if (object == nullptr) {
		Dictionary data;
		data["class"] = class_name;
		data["phase"] = "instantiate";
		return _classdb_failure("precondition_failed", "ClassDB::instantiate returned null", data);
	}
	Ref<RefCounted> ref_counted(Object::cast_to<RefCounted>(object));

	for (const KeyValue<Variant, Variant> &kv : properties) {
		const String property = String(kv.key);
		if (!ClassDB::has_property(cls, StringName(property))) {
			const int64_t ms = int64_t(OS::get_singleton()->get_ticks_usec() / 1000) - start_ms;
			Dictionary data;
			data["class"] = class_name;
			data["phase"] = "set";
			data["property"] = property;
			data["ms"] = ms;
			if (ref_counted.is_null()) {
				memdelete(object);
			}
			return _classdb_failure("precondition_failed", "property does not exist", data);
		}
		object->set(property, kv.value);
	}

	if (!object->has_method(StringName(method))) {
		const int64_t ms = int64_t(OS::get_singleton()->get_ticks_usec() / 1000) - start_ms;
		Dictionary data;
		data["class"] = class_name;
		data["phase"] = "call";
		data["method"] = method;
		data["ms"] = ms;
		if (ref_counted.is_null()) {
			memdelete(object);
		}
		return _classdb_failure("precondition_failed", "class does not implement the requested method", data);
	}

	Vector<Variant> argv;
	for (int i = 0; i < input_args.size(); i++) {
		argv.push_back(input_args[i]);
	}
	Vector<const Variant *> argv_ptrs;
	for (int i = 0; i < argv.size(); i++) {
		argv_ptrs.push_back(&argv[i]);
	}
	Callable::CallError call_error;
	const Variant **arg_ptrs = argv_ptrs.is_empty() ? nullptr : const_cast<const Variant **>(argv_ptrs.ptr());
	const Variant result = object->callp(StringName(method), arg_ptrs, argv_ptrs.size(), call_error);

	Dictionary readback;
	for (const KeyValue<Variant, Variant> &kv : properties) {
		const String property = String(kv.key);
		readback[property] = _safe_value(object->get(property), 0);
	}

	const int64_t ms = int64_t(OS::get_singleton()->get_ticks_usec() / 1000) - start_ms;
	const Variant safe_result = _safe_value(result, 0);

	if (ref_counted.is_null()) {
		memdelete(object);
	}

	if (call_error.error != Callable::CallError::CALL_OK) {
		Dictionary data;
		data["class"] = class_name;
		data["phase"] = "call";
		data["method"] = method;
		data["error"] = int(call_error.error);
		data["ms"] = ms;
		return _classdb_failure("precondition_failed", "method call failed", data);
	}

	Dictionary data;
	data["class"] = class_name;
	data["method"] = method;
	data["ok"] = true;
	data["result"] = safe_result;
	data["properties"] = readback;
	data["ms"] = ms;
	return ToolResult::success(data);
}

ToolResult tool_engine_object(ToolContext &p_ctx) {
	const String action = String(p_ctx.args.get("action", "call")).strip_edges().to_lower();
	if (action == "create") {
		return _engine_object_create(p_ctx);
	}
	if (action == "attach") {
		return _engine_object_attach(p_ctx);
	}
	if (action == "list") {
		return _engine_object_list(p_ctx);
	}
	if (action != "get" && action != "set" && action != "call" && action != "release" && action != "inspect") {
		Dictionary data;
		data["action"] = action;
		Array allowed;
		allowed.push_back("create");
		allowed.push_back("attach");
		allowed.push_back("inspect");
		allowed.push_back("get");
		allowed.push_back("set");
		allowed.push_back("call");
		allowed.push_back("release");
		allowed.push_back("list");
		data["allowed"] = allowed;
		return _classdb_failure("invalid_params", "unknown engine.object action", data);
	}

	int handle = int(p_ctx.args.get("handle", 0));
	if (handle <= 0) {
		// The schema advertises kind/name/path, so a model that reads it will
		// send `{action:"inspect", kind:"singleton", name:"RenderingServer"}`
		// and never learn that only a handle worked. Resolve the selector by
		// running the same attach path first, then continue with its handle.
		const String selector_name = String(p_ctx.args.get("name", "")).strip_edges();
		const String selector_path = String(p_ctx.args.get("path", "")).strip_edges();
		if (selector_name.is_empty() && selector_path.is_empty()) {
			Dictionary data;
			data["param"] = "handle";
			data["action"] = action;
			data["accepted"] = Array{ "handle", "name (engine singleton)", "path (scene node or res:// resource)" };
			data["fix"] = TTR("Call engine.object action=attach to get a handle first, or pass name/path and let the tool resolve it");
			return _classdb_failure("invalid_params",
					"this action needs a handle, a singleton name or a node/resource path", data);
		}
		ToolResult attached = _engine_object_attach(p_ctx);
		if (!attached.ok) {
			return attached;
		}
		if (p_ctx.dry_run) {
			return attached;
		}
		handle = int(attached.data.get("handle", 0));
		if (handle <= 0) {
			Dictionary data = attached.data;
			data["action"] = action;
			data["fix"] = TTR("This resolution returned no handle; call action=attach explicitly and retry");
			return _classdb_failure("precondition_failed", "the selector did not resolve to an engine object handle", data);
		}
	}
	ToolResult failure;
	Object *object = _resolve_engine_object(p_ctx, handle, failure);
	if (object == nullptr) {
		return failure;
	}

	if (action == "inspect") {
		return _engine_object_inspect(p_ctx, object, handle);
	}
	if (action == "get") {
		return _engine_object_get(p_ctx, object, handle);
	}
	if (action == "set") {
		return _engine_object_set(p_ctx, object, handle);
	}
	if (action == "call") {
		return _engine_object_call(p_ctx, object, handle);
	}
	return _engine_object_release(p_ctx, object, handle);
}

ToolResult tool_engine_quit(ToolContext &p_ctx) {
	const int exit_code = int(p_ctx.args.get("exit_code", 0));
	if (exit_code < 0 || exit_code > 255) {
		Dictionary data;
		data["param"] = "exit_code";
		data["expected"] = "int in [0, 255]";
		data["got"] = exit_code;
		return _classdb_failure("invalid_params", "exit_code is out of range", data);
	}

	Dictionary data;
	data["exit_code"] = exit_code;
	data["pid"] = OS::get_singleton() != nullptr ? OS::get_singleton()->get_process_id() : 0;
	if (p_ctx.dry_run) {
		data["would_quit"] = true;
		return ToolResult::success(data);
	}

	SceneTree *tree = SceneTree::get_singleton();
	if (tree == nullptr) {
		return _classdb_failure("precondition_failed", "SceneTree is not available; cannot quit", data);
	}

	// quit() only schedules the exit; this reply is normally written in the same
	// main-loop iteration, but clients must not depend on receiving it.
	tree->quit(exit_code);
	data["quitting"] = true;
	return ToolResult::success(data);
}

bool _parse_setting_value(const String &p_text, const String &p_type, Variant &r_value, Dictionary &r_error) {
	const String type = p_type.strip_edges().to_lower();
	if (type == "string") {
		r_value = p_text;
		return true;
	}
	if (type == "int") {
		r_value = p_text.to_int();
		return true;
	}
	if (type == "float") {
		r_value = p_text.to_float();
		return true;
	}
	if (type == "bool") {
		const String lowered = p_text.strip_edges().to_lower();
		if (lowered != "true" && lowered != "false") {
			r_error["value_type"] = type;
			r_error["value"] = p_text;
			r_error["fix"] = "bool values must be true or false";
			return false;
		}
		r_value = lowered == "true";
		return true;
	}
	if (type == "json") {
		JSON json;
		const Error err = json.parse(p_text);
		if (err != OK) {
			r_error["value_type"] = type;
			r_error["value"] = p_text;
			r_error["error_line"] = json.get_error_line();
			r_error["error_message"] = json.get_error_message();
			return false;
		}
		r_value = json.get_data();
		return true;
	}
	r_error["value_type"] = p_type;
	r_error["fix"] = "value_type must be string, int, float, bool or json";
	return false;
}

ToolResult tool_engine_settings(ToolContext &p_ctx) {
	const String scope = String(p_ctx.args.get("scope", "project")).strip_edges().to_lower();
	if (scope != "project" && scope != "editor") {
		Dictionary data;
		data["scope"] = scope;
		Array supported;
		supported.push_back("project");
		supported.push_back("editor");
		data["supported"] = supported;
		return _classdb_failure("invalid_params", "engine.settings scope must be project or editor", data);
	}
	const bool editor_scope = scope == "editor";
	ProjectSettings *settings = nullptr;
#ifdef TOOLS_ENABLED
	EditorSettings *editor_settings = nullptr;
#endif
	if (editor_scope) {
#ifdef TOOLS_ENABLED
		if (!p_ctx.host->is_editor()) {
			return _classdb_failure("unsupported", "engine.settings scope=editor is only available in the editor process", Dictionary());
		}
		editor_settings = EditorSettings::get_singleton();
		if (editor_settings == nullptr) {
			return _classdb_failure("precondition_failed", "EditorSettings is not available", Dictionary());
		}
#else
		return _classdb_failure("unsupported", "engine.settings scope=editor needs an editor build", Dictionary());
#endif
	} else {
		settings = ProjectSettings::get_singleton();
		if (settings == nullptr) {
			return _classdb_failure("precondition_failed", "ProjectSettings is not available", Dictionary());
		}
	}

	const String action = String(p_ctx.args.get("action", "get")).strip_edges().to_lower();
	if (action == "list") {
		const String prefix = String(p_ctx.args.get("prefix", ""));
		const int limit = int(p_ctx.args.get("limit", 100));
		const bool include_values = bool(p_ctx.args.get("include_values", true));
		Array keys;
		Array items;
		int matched = 0;
		List<PropertyInfo> properties;
#ifdef TOOLS_ENABLED
		if (editor_scope) {
			editor_settings->get_property_list(&properties);
		} else
#endif
		{
			settings->get_property_list(&properties);
		}
		for (const PropertyInfo &pi : properties) {
			const String key = String(pi.name);
			if (key.is_empty() || !key.begins_with(prefix)) {
				continue;
			}
			if (pi.usage & (PROPERTY_USAGE_GROUP | PROPERTY_USAGE_SUBGROUP | PROPERTY_USAGE_CATEGORY)) {
				continue;
			}
			if (!(pi.usage & (PROPERTY_USAGE_EDITOR | PROPERTY_USAGE_STORAGE))) {
				continue;
			}
			matched++;
			if (int(keys.size()) >= limit) {
				continue;
			}
			keys.push_back(key);
			if (include_values) {
				Dictionary item;
				item["key"] = key;
				item["type"] = Variant::get_type_name(pi.type);
#ifdef TOOLS_ENABLED
				item["value"] = _safe_value(editor_scope ? editor_settings->get_setting(key) : settings->get_setting(key), 0);
#else
				item["value"] = _safe_value(settings->get_setting(key), 0);
#endif
				items.push_back(item);
			}
		}
		Dictionary data;
		data["scope"] = scope;
		data["prefix"] = prefix;
		data["keys"] = keys;
		data["total"] = matched;
		data["returned"] = keys.size();
		data["truncated"] = matched > keys.size();
		if (include_values) {
			data["settings"] = items;
		}
		return ToolResult::success(data);
	}

	const String key = String(p_ctx.args.get("key", "")).strip_edges();
	if (key.is_empty()) {
		Dictionary data;
		data["param"] = "key";
		data["expected"] = "a non-empty settings key";
		return _classdb_failure("invalid_params", "engine.settings needs a key", data);
	}

	if (action == "get") {
		bool exists = false;
		Variant value;
#ifdef TOOLS_ENABLED
		if (editor_scope) {
			exists = editor_settings->has_setting(key);
			if (exists) {
				value = editor_settings->get_setting(key);
			}
		} else
#endif
		{
			exists = settings->has_setting(key);
			if (exists) {
				value = settings->get_setting(key);
			}
		}
		Dictionary data;
		data["scope"] = scope;
		data["key"] = key;
		data["exists"] = exists;
		if (exists) {
			data["type"] = Variant::get_type_name(value.get_type());
			data["value"] = _safe_value(value, 0);
		}
		return ToolResult::success(data);
	}

	if (action != "set") {
		Dictionary data;
		data["action"] = action;
		Array supported;
		supported.push_back("get");
		supported.push_back("list");
		supported.push_back("set");
		data["supported"] = supported;
		return _classdb_failure("invalid_params", "unknown engine.settings action", data);
	}

	Variant value;
	Dictionary parse_error;
	const String value_type = String(p_ctx.args.get("value_type", "json"));
	if (!_parse_setting_value(String(p_ctx.args.get("value", "")), value_type, value, parse_error)) {
		parse_error["param"] = "value";
		return _classdb_failure("invalid_params", "value does not match value_type", parse_error);
	}
	const bool save = bool(p_ctx.args.get("save", true));
	bool had_value = false;
	Variant old_value;
#ifdef TOOLS_ENABLED
	if (editor_scope) {
		had_value = editor_settings->has_setting(key);
		if (had_value) {
			old_value = editor_settings->get_setting(key);
		}
	} else
#endif
	{
		had_value = settings->has_setting(key);
		if (had_value) {
			old_value = settings->get_setting(key);
		}
	}

	Dictionary data;
	data["scope"] = scope;
	data["key"] = key;
	data["had_value"] = had_value;
	data["old_value"] = _safe_value(old_value, 0);
	data["new_value"] = _safe_value(value, 0);
	data["save"] = save;
	data["requires_restart"] = !editor_scope;

	if (p_ctx.dry_run) {
		data["would_set"] = true;
		data["would_save"] = save;
		return ToolResult::success(data);
	}
	if (!p_ctx.confirmed) {
		data["confirm_request"] = vformat("engine.settings set %s %s", scope, key);
		return _classdb_failure("confirmation_required", vformat("changing %s settings needs confirmation", scope), data);
	}

#ifdef TOOLS_ENABLED
	if (editor_scope) {
		editor_settings->set_setting(key, value);
		data["set"] = true;
		data["readback"] = _safe_value(editor_settings->get_setting(key), 0);
		if (save) {
			EditorSettings::save();
			data["saved"] = true;
		} else {
			data["saved"] = false;
		}
		return ToolResult::success(data);
	}
#endif
	settings->set_setting(key, value);
	data["set"] = true;
	data["readback"] = _safe_value(settings->get_setting(key), 0);
	if (save) {
		const Error save_error = settings->save();
		data["saved"] = save_error == OK;
		data["save_error"] = int(save_error);
	} else {
		data["saved"] = false;
	}
	return ToolResult::success(data);
}

ToolResult tool_engine_render(ToolContext &p_ctx) {
	Viewport *viewport = nullptr;
	const String target = String(p_ctx.args.get("viewport", "root")).strip_edges().to_lower();
	if (target == "root") {
		SceneTree *tree = SceneTree::get_singleton();
		viewport = tree != nullptr ? tree->get_root() : nullptr;
	} else if (target == "editor_3d") {
#ifdef TOOLS_ENABLED
		EditorInterface *editor = EditorInterface::get_singleton();
		viewport = editor != nullptr ? editor->get_editor_viewport_3d(0) : nullptr;
#endif
	} else {
		Dictionary data;
		data["param"] = "viewport";
		data["got"] = target;
		Array supported;
		supported.push_back("root");
		supported.push_back("editor_3d");
		data["supported"] = supported;
		return _classdb_failure("invalid_params", "unknown render viewport", data);
	}
	if (viewport == nullptr) {
		Dictionary data;
		data["viewport"] = target;
		data["fix"] = "run in the editor for editor_3d, or wait until the root viewport exists";
		return _classdb_failure("precondition_failed", "the requested viewport is not available", data);
	}

	auto state = [&]() {
		Dictionary out;
		out["msaa_2d"] = int(viewport->get_msaa_2d());
		out["msaa_3d"] = int(viewport->get_msaa_3d());
		out["screen_space_aa"] = int(viewport->get_screen_space_aa());
		out["use_taa"] = viewport->is_using_taa();
		out["use_debanding"] = viewport->is_using_debanding();
		out["scaling_3d_mode"] = int(viewport->get_scaling_3d_mode());
		out["scaling_3d_scale"] = viewport->get_scaling_3d_scale();
		out["mesh_lod_threshold"] = viewport->get_mesh_lod_threshold();
		out["debug_draw"] = int(viewport->get_debug_draw());
		return out;
	};

	const String action = String(p_ctx.args.get("action", "get")).strip_edges().to_lower();
	if (action == "get" || action == "list") {
		Dictionary data;
		data["viewport"] = target;
		data["settings"] = state();
		return ToolResult::success(data);
	}
	if (action != "set") {
		Dictionary data;
		data["action"] = action;
		Array supported;
		supported.push_back("get");
		supported.push_back("set");
		data["supported"] = supported;
		return _classdb_failure("invalid_params", "unknown engine.render action", data);
	}

	const Dictionary before = state();
	const bool apply = !p_ctx.dry_run;
	Dictionary changes;
	if (p_ctx.args.has("msaa_2d") && int(p_ctx.args["msaa_2d"]) >= 0) {
		const int value = int(p_ctx.args["msaa_2d"]);
		if (value < 0 || value > 3) {
			Dictionary data;
			data["param"] = "msaa_2d";
			data["expected"] = "0..3";
			return _classdb_failure("invalid_params", "msaa_2d is out of range", data);
		}
		if (apply) {
			viewport->set_msaa_2d(Viewport::MSAA(value));
		}
		changes["msaa_2d"] = value;
	}
	if (p_ctx.args.has("msaa_3d") && int(p_ctx.args["msaa_3d"]) >= 0) {
		const int value = int(p_ctx.args["msaa_3d"]);
		if (value < 0 || value > 3) {
			Dictionary data;
			data["param"] = "msaa_3d";
			data["expected"] = "0..3";
			return _classdb_failure("invalid_params", "msaa_3d is out of range", data);
		}
		if (apply) {
			viewport->set_msaa_3d(Viewport::MSAA(value));
		}
		changes["msaa_3d"] = value;
	}
	if (p_ctx.args.has("screen_space_aa") && int(p_ctx.args["screen_space_aa"]) >= 0) {
		const int value = int(p_ctx.args["screen_space_aa"]);
		if (value < 0 || value > 2) {
			Dictionary data;
			data["param"] = "screen_space_aa";
			data["expected"] = "0..2";
			return _classdb_failure("invalid_params", "screen_space_aa is out of range", data);
		}
		if (apply) {
			viewport->set_screen_space_aa(Viewport::ScreenSpaceAA(value));
		}
		changes["screen_space_aa"] = value;
	}
	if (p_ctx.args.has("use_taa")) {
		const bool value = bool(p_ctx.args["use_taa"]);
		if (apply) {
			viewport->set_use_taa(value);
		}
		changes["use_taa"] = value;
	}
	if (p_ctx.args.has("use_debanding")) {
		const bool value = bool(p_ctx.args["use_debanding"]);
		if (apply) {
			viewport->set_use_debanding(value);
		}
		changes["use_debanding"] = value;
	}
	if (p_ctx.args.has("scaling_3d_mode") && int(p_ctx.args["scaling_3d_mode"]) >= 0) {
		const int value = int(p_ctx.args["scaling_3d_mode"]);
		if (value < 0 || value > 2) {
			Dictionary data;
			data["param"] = "scaling_3d_mode";
			data["expected"] = "0..2";
			return _classdb_failure("invalid_params", "scaling_3d_mode is out of range", data);
		}
		if (apply) {
			viewport->set_scaling_3d_mode(Viewport::Scaling3DMode(value));
		}
		changes["scaling_3d_mode"] = value;
	}
	if (p_ctx.args.has("scaling_3d_scale") && double(p_ctx.args["scaling_3d_scale"]) >= 0.0) {
		const double value = double(p_ctx.args["scaling_3d_scale"]);
		if (value < 0.25 || value > 2.0) {
			Dictionary data;
			data["param"] = "scaling_3d_scale";
			data["expected"] = "0.25..2.0";
			return _classdb_failure("invalid_params", "scaling_3d_scale is out of range", data);
		}
		if (apply) {
			viewport->set_scaling_3d_scale(float(value));
		}
		changes["scaling_3d_scale"] = value;
	}
	if (p_ctx.args.has("mesh_lod_threshold") && double(p_ctx.args["mesh_lod_threshold"]) >= 0.0) {
		const double value = double(p_ctx.args["mesh_lod_threshold"]);
		if (value < 0.0 || value > 1.0) {
			Dictionary data;
			data["param"] = "mesh_lod_threshold";
			data["expected"] = "0..1";
			return _classdb_failure("invalid_params", "mesh_lod_threshold is out of range", data);
		}
		if (apply) {
			viewport->set_mesh_lod_threshold(float(value));
		}
		changes["mesh_lod_threshold"] = value;
	}
	if (changes.is_empty()) {
		Dictionary data;
		data["fix"] = "pass at least one render setting to change";
		return _classdb_failure("invalid_params", "engine.render set needs a setting", data);
	}

	Dictionary data;
	data["viewport"] = target;
	data["before"] = before;
	data["changes"] = changes;
	data["settings"] = state();
	data["applied"] = !p_ctx.dry_run;
	data["dry_run"] = p_ctx.dry_run;
	return ToolResult::success(data);
}

ToolResult tool_engine_build(ToolContext &p_ctx) {
	const String action = String(p_ctx.args.get("action", "status")).strip_edges().to_lower();
	const String pipeline = String(p_ctx.args.get("pipeline", "build")).strip_edges().to_lower();
	const int job_id = int(p_ctx.args.get("job_id", 0));
	const int max_lines = int(p_ctx.args.get("max_lines", 80));
	if (action != "start" && action != "status" && action != "log" && action != "cancel" && action != "config" && action != "detect") {
		Dictionary data;
		data["action"] = action;
		data["expected"] = "start|status|log|cancel|config|detect";
		return _classdb_failure("invalid_params", "unknown engine.build action", data);
	}
	if (pipeline != "build" && pipeline != "test" && pipeline != "dotnet" && pipeline != "gdextension") {
		Dictionary data;
		data["pipeline"] = pipeline;
		data["expected"] = "build|test|dotnet|gdextension";
		return _classdb_failure("invalid_params", "unknown engine.build pipeline", data);
	}
	if (max_lines < 1 || max_lines > 300) {
		Dictionary data;
		data["max_lines"] = max_lines;
		data["min"] = 1;
		data["max"] = 300;
		return _classdb_failure("invalid_params", "max_lines must be between 1 and 300", data);
	}

	if (action == "detect") {
		Dictionary out;
		const String root = _engine_project_root();
		out["project_root"] = root;
		const Array csharp = _engine_detect_csharp(root);
		const Array gdextension = _engine_detect_gdextension(root);
		out["csharp"] = csharp;
		out["gdextension"] = gdextension;
		Dictionary toolchains;
		const String dotnet = _engine_find_executable({ "dotnet.exe", "dotnet" });
		const String scons = _engine_find_executable({ "scons.exe", "scons.bat", "scons" });
		toolchains["dotnet"] = _engine_toolchain_info(dotnet, "--version");
		toolchains["scons"] = _engine_toolchain_info(scons, "--version");
		out["toolchains"] = toolchains;
		Dictionary profiles;
		for (const String &name : { String("dotnet"), String("gdextension") }) {
			String cwd;
			Vector<String> command;
			HashMap<String, String> env;
			String config_path;
			String error;
			const bool ok = _engine_auto_pipeline(name, cwd, command, env, config_path, error);
			Dictionary item;
			item["ok"] = ok;
			item["config_path"] = config_path;
			item["cwd"] = cwd;
			if (ok) {
				item["command"] = _engine_command_preview(command, env);
				item["executable"] = command[0];
			} else {
				item["error"] = error;
			}
			profiles[name] = item;
		}
		out["profiles"] = profiles;
		return ToolResult::success(out);
	}

	if (action == "config") {
		Dictionary out;
		Dictionary pipelines;
		for (const String &name : { String("build"), String("test"), String("dotnet"), String("gdextension") }) {
			String cwd;
			Vector<String> command;
			HashMap<String, String> env;
			String config_path;
			String error;
			const bool ok = _engine_resolve_pipeline(name, cwd, command, env, config_path, error);
			Dictionary item;
			item["ok"] = ok;
			item["config_path"] = config_path;
			if (ok) {
				Array command_array;
				for (int i = 0; i < command.size(); i++) {
					command_array.push_back(command[i]);
				}
				Array env_keys;
				for (const KeyValue<String, String> &E : env) {
					env_keys.push_back(E.key);
				}
				item["cwd"] = cwd;
				item["command"] = command_array;
				item["command_preview"] = _engine_command_preview(command, env);
				item["env_keys"] = env_keys;
				item["executable"] = command[0];
			} else {
				item["error"] = error;
			}
			pipelines[name] = item;
		}
		out["pipelines"] = pipelines;
		out["runner"] = "detached child process; output is written to user://agent_builds";
		out["example"] = String::utf8("{\"version\":1,\"build\":{\"cwd\":\"D:/godot\",\"command\":[\"python\",\"-c\",\"import sys; from SCons.Script import main; sys.exit(main())\",\"platform=windows\",\"target=editor\",\"-j6\"]}}");
		return ToolResult::success(out);
	}

	if (action == "start") {
		String cwd;
		Vector<String> command;
		HashMap<String, String> env;
		String config_path;
		String error;
		if (!_engine_resolve_pipeline(pipeline, cwd, command, env, config_path, error)) {
			Dictionary data;
			data["pipeline"] = pipeline;
			data["config_path"] = config_path;
			data["error"] = error;
			data["example"] = String::utf8("{\"version\":1,\"build\":{\"cwd\":\"D:/godot\",\"command\":[\"python\",\"-c\",\"...\"]}}");
			return _classdb_failure("precondition_failed", "engine build pipeline could not be resolved", data);
		}
		const String preview = _engine_command_preview(command, env);
		if (p_ctx.dry_run) {
			Dictionary out;
			out["would_start"] = true;
			out["pipeline"] = pipeline;
			out["cwd"] = cwd;
			out["command"] = preview;
			out["config_path"] = config_path;
			out["dry_run"] = true;
			return ToolResult::success(out);
		}
		if (p_ctx.is_cancelled()) {
			return _classdb_failure("cancelled", "engine.build was cancelled before start", Dictionary());
		}

		const int id = g_engine_build_next_id++;
		const String user_root = ProjectSettings::get_singleton()->globalize_path("user://agent_builds").simplify_path();
		const String job_dir = user_root.path_join("job-" + itos(id));
		const Error made = DirAccess::make_dir_recursive_absolute(job_dir);
		if (made != OK) {
			Dictionary data;
			data["job_dir"] = job_dir;
			data["error"] = int(made);
			return _classdb_failure("io_error", "could not create the engine build job directory", data);
		}
		const String log_path = job_dir.path_join("build.log");
		const String exit_path = job_dir.path_join("exit.txt");
		// Job ids restart at 1 in every editor process, while the user:// job
		// directory is persistent. A stale exit.txt from an earlier run would
		// otherwise make the fresh job look finished before it starts.
		if (FileAccess::exists(exit_path)) {
			DirAccess::remove_absolute(exit_path);
		}
		if (FileAccess::exists(log_path)) {
			DirAccess::remove_absolute(log_path);
		}
		const bool windows = _engine_is_windows();
		const String script_path = job_dir.path_join(windows ? "run.cmd" : "run.sh");
		String script;
		if (windows) {
			script += "@echo off\r\n";
			script += "setlocal\r\n";
			script += "cd /d " + _engine_quote_arg(cwd, true) + "\r\n";
			for (const KeyValue<String, String> &E : env) {
				script += "set \"" + E.key + "=" + E.value.replace("%", "%%") + "\"\r\n";
			}
			String line;
			for (int i = 0; i < command.size(); i++) {
				if (i > 0) {
					line += " ";
				}
				line += _engine_quote_arg(command[i], true);
			}
			script += line + " > " + _engine_quote_arg(log_path, true) + " 2>&1\r\n";
			script += "set \"AGENT_BUILD_RC=%ERRORLEVEL%\"\r\n";
			script += "> " + _engine_quote_arg(exit_path, true) + " echo %AGENT_BUILD_RC%\r\n";
			script += "exit /b %AGENT_BUILD_RC%\r\n";
		} else {
			script += "#!/bin/sh\n";
			script += "cd " + _engine_quote_arg(cwd, false) + "\n";
			for (const KeyValue<String, String> &E : env) {
				script += "export " + E.key + "=" + _engine_quote_arg(E.value, false) + "\n";
			}
			String line;
			for (int i = 0; i < command.size(); i++) {
				if (i > 0) {
					line += " ";
				}
				line += _engine_quote_arg(command[i], false);
			}
			script += line + " > " + _engine_quote_arg(log_path, false) + " 2>&1\n";
			script += "AGENT_BUILD_RC=$?\n";
			script += "printf '%s\\n' \"$AGENT_BUILD_RC\" > " + _engine_quote_arg(exit_path, false) + "\n";
			script += "exit \"$AGENT_BUILD_RC\"\n";
		}
		Ref<FileAccess> script_file = FileAccess::open(script_path, FileAccess::WRITE);
		if (script_file.is_null()) {
			Dictionary data;
			data["script_path"] = script_path;
			return _classdb_failure("io_error", "could not write the engine build runner script", data);
		}
		script_file->store_string(script);
		script_file->flush();
		script_file->close();

		List<String> launch_args;
		ProcessID pid = 0;
		Error started = ERR_CANT_CREATE;
		if (windows) {
			launch_args.push_back("/d");
			launch_args.push_back("/c");
			launch_args.push_back(script_path);
			started = OS::get_singleton()->create_process("cmd.exe", launch_args, &pid, false);
		} else {
			launch_args.push_back(script_path);
			started = OS::get_singleton()->create_process("/bin/sh", launch_args, &pid, false);
		}
		if (started != OK) {
			Dictionary data;
			data["script_path"] = script_path;
			data["error"] = int(started);
			return _classdb_failure("io_error", "could not start the engine build process", data);
		}

		EngineBuildJob job;
		job.id = id;
		job.pid = pid;
		job.pipeline = pipeline;
		job.cwd = cwd;
		job.command = preview;
		job.log_path = log_path;
		job.exit_path = exit_path;
		job.script_path = script_path;
		job.started_ms = OS::get_singleton()->get_ticks_msec();
		_engine_build_jobs()[id] = job;

		Dictionary out = _engine_job_status(_engine_build_jobs()[id]);
		out["config_path"] = config_path;
		out["script_path"] = script_path;
		out["message"] = "engine build/test started; poll action=status with this job_id";
		return ToolResult::success(out);
	}

	EngineBuildJob *job = _engine_find_job(job_id);
	if (job == nullptr) {
		Dictionary data;
		data["job_id"] = job_id;
		return _classdb_failure("not_found", "engine build job was not found; jobs live only in this editor process", data);
	}
	if (action == "cancel") {
		if (job->pid != 0 && OS::get_singleton()->is_process_running(job->pid)) {
			const bool was_windows = _engine_is_windows();
			if (was_windows) {
				List<String> kill_args;
				kill_args.push_back("/PID");
				kill_args.push_back(itos(int64_t(job->pid)));
				kill_args.push_back("/T");
				kill_args.push_back("/F");
				int exit_code = -1;
				OS::get_singleton()->execute("taskkill", kill_args, nullptr, &exit_code);
			} else {
				OS::get_singleton()->kill(job->pid);
			}
			job->cancelled = true;
		}
		Dictionary out = _engine_job_status(*job);
		out["cancelled"] = job->cancelled;
		return ToolResult::success(out);
	}
	if (action == "log") {
		int line_count = 0;
		bool truncated = false;
		const String tail = _engine_tail(job->log_path, max_lines, line_count, truncated);
		Dictionary out;
		out["job_id"] = job->id;
		out["pipeline"] = job->pipeline;
		out["log"] = tail;
		out["line_count"] = line_count;
		out["truncated"] = truncated;
		out["log_path"] = job->log_path;
		out["status"] = _engine_job_status(*job).get("status", "unknown");
		return ToolResult::success(out);
	}
	return ToolResult::success(_engine_job_status(*job));
}

ToolResult tool_engine_relaunch(ToolContext &p_ctx) {
	Vector<String> args;
	if (p_ctx.args.has("args")) {
		if (p_ctx.args["args"].get_type() != Variant::ARRAY) {
			Dictionary data;
			data["param"] = "args";
			data["expected"] = "array of strings";
			return _classdb_failure("invalid_params", "relaunch args must be an array", data);
		}
		const Array raw = p_ctx.args["args"];
		if (raw.size() > 64) {
			Dictionary data;
			data["param"] = "args";
			data["max"] = 64;
			data["got"] = raw.size();
			return _classdb_failure("invalid_params", "too many relaunch args", data);
		}
		for (int i = 0; i < raw.size(); i++) {
			if (raw[i].get_type() != Variant::STRING) {
				Dictionary data;
				data["param"] = "args";
				data["index"] = i;
				data["expected"] = "string";
				return _classdb_failure("invalid_params", "relaunch args entries must be strings", data);
			}
			const String value = String(raw[i]);
			if (value.length() > 512) {
				Dictionary data;
				data["param"] = "args";
				data["index"] = i;
				data["max"] = 512;
				return _classdb_failure("invalid_params", "a relaunch arg is too long", data);
			}
			args.push_back(value);
		}
	}
	const String project_path = String(p_ctx.args.get("project_path", String())).strip_edges();
	const bool quit_current = bool(p_ctx.args.get("quit_current", false));
	const bool open_console = bool(p_ctx.args.get("open_console", false));

	List<String> launch_args;
	launch_args.push_back("--editor");
	if (!project_path.is_empty()) {
		launch_args.push_back("--path");
		launch_args.push_back(project_path);
	}
	for (int i = 0; i < args.size(); i++) {
		launch_args.push_back(args[i]);
	}

	Dictionary data;
	data["executable"] = OS::get_singleton()->get_executable_path();
	data["args"] = args;
	data["project_path"] = project_path;
	data["quit_current"] = quit_current;
	data["open_console"] = open_console;
	data["startup_settings_note"] = "Godot startup arguments are immutable; this starts a new process with the requested arguments";
	if (p_ctx.dry_run) {
		Array preview;
		for (const String &arg : launch_args) {
			preview.push_back(arg);
		}
		data["would_launch"] = preview;
		data["dry_run"] = true;
		return ToolResult::success(data);
	}
	if (!p_ctx.confirmed) {
		data["confirm_request"] = quit_current
				? "relaunch Godot with new arguments and quit this process"
				: "launch a second Godot editor process with new arguments";
		return _classdb_failure("confirmation_required", "starting a new Godot process needs confirmation", data);
	}

	ProcessID pid = 0;
	const Error error = OS::get_singleton()->create_process(
			OS::get_singleton()->get_executable_path(), launch_args, &pid, open_console);
	if (error != OK) {
		data["error"] = int(error);
		data["fix"] = "check the executable path and project_path";
		return _classdb_failure("io_error", "could not start the new Godot process", data);
	}
	data["launched"] = true;
	data["pid"] = int64_t(pid);
	data["startup_settings_note"] = "Godot startup arguments are immutable; this starts a new process with the requested arguments";
	if (quit_current) {
		data["quitting"] = true;
		SceneTree::get_singleton()->quit(0);
	}
	return ToolResult::success(data);
}

} // namespace agent
