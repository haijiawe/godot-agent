/**************************************************************************/
/*  engine_tools_internal.h                                               */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#pragma once

#include "agent_host.h"
#include "engine/engine_tools.h"
#include "resource/resource_value.h"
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
#include "core/object_inspect_util.h"
#include "core/os/os.h"
#include "core/os/time.h"
#include "core/templates/vector.h"
#include "core/variant/callable.h"
#include "main/performance.h"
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

Dictionary _object_return_value(ToolContext &p_ctx, Object *p_object, int &r_handles);

Variant _safe_value_impl(ToolContext *p_ctx, const Variant &p_value, int p_depth, bool p_handle_objects,
		int *r_handles, bool *r_truncated) {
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
			if (!p_handle_objects || p_ctx == nullptr) {
				Dictionary out;
				out["type"] = "Object";
				out["class"] = object->get_class();
				out["instance_id"] = int64_t(object->get_instance_id());
				return out;
			}
			return _object_return_value(*p_ctx, object, *r_handles);
		}
		case Variant::ARRAY: {
			const Array source = p_value;
			Array out;
			const int count = MIN(source.size(), MAX_SAFE_ITEMS);
			for (int i = 0; i < count; i++) {
				out.push_back(_safe_value_impl(p_ctx, source[i], p_depth + 1, p_handle_objects, r_handles, r_truncated));
			}
			if (source.size() > count) {
				Dictionary tail;
				tail["type"] = "truncated";
				tail["dropped"] = source.size() - count;
				out.push_back(tail);
				if (r_truncated != nullptr) {
					*r_truncated = true;
				}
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
					if (r_truncated != nullptr) {
						*r_truncated = true;
					}
					break;
				}
				out[String(kv.key)] = _safe_value_impl(p_ctx, kv.value, p_depth + 1, p_handle_objects, r_handles, r_truncated);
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

Variant _safe_value(const Variant &p_value, int p_depth) {
	return _safe_value_impl(nullptr, p_value, p_depth, false, nullptr, nullptr);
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
	return _safe_value_impl(&p_ctx, p_value, p_depth, p_handle_objects, &r_handles, &r_truncated);
}

ToolResult _classdb_failure(const String &p_code, const String &p_message, const Dictionary &p_data) {
	return ToolResult::failure(p_code, p_message, p_data);
}

constexpr int MAX_OBJECT_PROPERTIES = 256;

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
			if (!object_matches_property(object, p_info)) {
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
		if (!object_matches_property(object, p_info)) {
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
		methods.push_back(method_info_dict(mi));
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
		item["args"] = property_args_array(mi.arguments);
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
		if (!find_class_property(cls, name, info)) {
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
		if (!find_object_property(p_object, name, info)) {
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
		if (!find_object_property(p_object, name, info)) {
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
	if (method_name_is_blocked(method, p_ctx.host != nullptr && p_ctx.host->is_full_access())) {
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
	const bool read_only_method = method_is_read_only(method);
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

} // namespace agent
