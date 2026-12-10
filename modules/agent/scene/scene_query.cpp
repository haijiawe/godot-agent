#include "scene/scene_query.h"

#include "agent_host.h"
#include "scene/scene_node_store.h"
#include "core/config/engine.h"
#include "core/io/file_access.h"
#include "core/io/resource.h"
#include "core/io/resource_loader.h"
#include "core/os/time.h"
#include "core/templates/hash_map.h"
#include "scene/main/node.h"
#include "scene/resources/packed_scene.h"

#ifdef TOOLS_ENABLED
#include "editor/editor_interface.h"
#endif

namespace agent {

namespace {
Ref<PackedScene> cached_scene;
String cached_scene_path;
uint64_t cached_scene_mtime = 0;
int64_t cached_scene_size = -1;
uint64_t cached_scene_checked_msec = 0;
Vector<String> cached_node_paths;
Vector<String> cached_node_names;
Vector<String> cached_node_types;
Vector<Vector<StringName>> cached_node_groups;
Vector<String> cached_node_instances;
Vector<int> cached_child_counts;
} // namespace

void invalidate_scene_cache(const String &p_path) {
	if (p_path.is_empty() || cached_scene_path == p_path) {
		cached_scene = Ref<PackedScene>();
		cached_scene_path = String();
		cached_scene_mtime = 0;
		cached_scene_size = -1;
		cached_scene_checked_msec = 0;
		cached_node_paths.clear();
		cached_node_names.clear();
		cached_node_types.clear();
		cached_node_groups.clear();
		cached_node_instances.clear();
		cached_child_counts.clear();
	}
}

void clear_scene_cache() {
	invalidate_scene_cache();
}

static String relative_node_path(const NodePath &p_path) {
	String path = String(p_path);
	while (path.begins_with("./")) {
		path = path.substr(2);
	}
	while (path.begins_with("/")) {
		path = path.substr(1);
	}
	if (path.is_empty() || path == ".") {
		return String();
	}
	if (!path.contains("/")) {
		return path;
	}
	Vector<String> parts;
	for (const String &part : path.split("/", false)) {
		if (part.is_empty() || part == ".") {
			continue;
		}
		parts.push_back(part);
	}
	return String("/").join(parts);
}

static Variant sanitize_value(const Variant &p_value, Array &r_warnings, int p_depth = 0) {
	if (p_depth > 4) {
		r_warnings.push_back("value nesting exceeded 4 levels");
		return Variant();
	}
	switch (p_value.get_type()) {
		case Variant::NIL:
		case Variant::BOOL:
		case Variant::INT:
		case Variant::FLOAT:
		case Variant::STRING:
		case Variant::STRING_NAME:
			return p_value;
		case Variant::VECTOR2: {
			const Vector2 v = p_value;
			Array out;
			out.push_back(v.x);
			out.push_back(v.y);
			return out;
		}
		case Variant::VECTOR2I: {
			const Vector2i v = p_value;
			Array out;
			out.push_back(v.x);
			out.push_back(v.y);
			return out;
		}
		case Variant::VECTOR3: {
			const Vector3 v = p_value;
			Array out;
			out.push_back(v.x);
			out.push_back(v.y);
			out.push_back(v.z);
			return out;
		}
		case Variant::VECTOR3I: {
			const Vector3i v = p_value;
			Array out;
			out.push_back(v.x);
			out.push_back(v.y);
			out.push_back(v.z);
			return out;
		}
		case Variant::VECTOR4: {
			const Vector4 v = p_value;
			Array out;
			out.push_back(v.x);
			out.push_back(v.y);
			out.push_back(v.z);
			out.push_back(v.w);
			return out;
		}
		case Variant::COLOR: {
			const Color c = p_value;
			Array out;
			out.push_back(c.r);
			out.push_back(c.g);
			out.push_back(c.b);
			out.push_back(c.a);
			return out;
		}
		case Variant::RECT2: {
			const Rect2 r = p_value;
			Array out;
			out.push_back(r.position.x);
			out.push_back(r.position.y);
			out.push_back(r.size.x);
			out.push_back(r.size.y);
			return out;
		}
		case Variant::NODE_PATH:
			return String(p_value);
		case Variant::OBJECT: {
			Object *obj = p_value;
			if (obj == nullptr) {
				return Variant();
			}
			Dictionary d;
			d["type"] = obj->get_class();
			Resource *res = Object::cast_to<Resource>(obj);
			if (res != nullptr && !res->get_path().is_empty()) {
				d["path"] = res->get_path();
			}
			return d;
		}
		case Variant::ARRAY: {
			const Array a = p_value;
			Array out;
			for (int i = 0; i < a.size(); i++) {
				out.push_back(sanitize_value(a[i], r_warnings, p_depth + 1));
			}
			return out;
		}
		case Variant::DICTIONARY: {
			const Dictionary d = p_value;
			Dictionary out;
			const Array keys = d.keys();
			for (int i = 0; i < keys.size(); i++) {
				out[keys[i]] = sanitize_value(d[keys[i]], r_warnings, p_depth + 1);
			}
			return out;
		}
		default:
			r_warnings.push_back(vformat("property value of type %s was represented as text", Variant::get_type_name(p_value.get_type())));
			return String(p_value);
	}
}

static Dictionary node_dictionary(const String &p_path, const String &p_name, const String &p_type, int p_children, const Dictionary &p_properties = Dictionary(), int p_handle = 0, const Array &p_groups = Array(), const String &p_scene_file_path = String()) {
	Dictionary d;
	d.reserve(8);
	d["path"] = p_path;
	d["name"] = p_name;
	d["type"] = p_type;
	d["children_count"] = p_children;
	if (!p_properties.is_empty()) {
		d["properties"] = p_properties;
	}
	if (p_handle > 0) {
		d["handle"] = p_handle;
	}
	if (!p_groups.is_empty()) {
		d["groups"] = p_groups;
	}
	if (!p_scene_file_path.is_empty()) {
		d["scene_file_path"] = p_scene_file_path;
	}
	return d;
}

static String packed_connection_path(const NodePath &p_path, const String &p_base) {
	const String text = String(p_path);
	if (text.is_empty() || text == ".") {
		return p_base;
	}
	if (text.begins_with("/")) {
		return text;
	}
	return p_base + "/" + text;
}

static Array packed_connections(const Ref<SceneState> &p_state, const String &p_base) {
	Array connections;
	if (p_state.is_null()) {
		return connections;
	}
	const int count = p_state->get_connection_count();
	for (int i = 0; i < count; i++) {
		Dictionary item;
		item["from"] = packed_connection_path(p_state->get_connection_source(i), p_base);
		item["signal"] = String(p_state->get_connection_signal(i));
		item["to"] = packed_connection_path(p_state->get_connection_target(i), p_base);
		item["method"] = String(p_state->get_connection_method(i));
		item["flags"] = p_state->get_connection_flags(i);
		item["unbinds"] = p_state->get_connection_unbinds(i);
		item["binds"] = p_state->get_connection_binds(i);
		connections.push_back(item);
	}
	return connections;
}

#ifdef TOOLS_ENABLED
static String live_connection_path(Node *p_scene_root, Node *p_node) {
	if (p_node == nullptr) {
		return String();
	}
	const String base = "/root/" + String(p_scene_root->get_name());
	if (p_node == p_scene_root) {
		return base;
	}
	return base + "/" + String(p_scene_root->get_path_to(p_node));
}

static void collect_connections(Node *p_node, Node *p_scene_root, int p_depth, int p_max_depth, Array &r_connections) {
	if (p_node == nullptr || p_depth > p_max_depth) {
		return;
	}
	List<MethodInfo> signals;
	p_node->get_signal_list(&signals);
	for (const MethodInfo &signal : signals) {
		List<Object::Connection> connections;
		p_node->get_signal_connection_list(signal.name, &connections);
		for (const Object::Connection &connection : connections) {
			if ((connection.flags & Object::CONNECT_PERSIST) == 0) {
				continue;
			}
			Dictionary item;
			item["from"] = live_connection_path(p_scene_root, p_node);
			item["signal"] = String(signal.name);
			Callable callable = connection.callable;
			Object *target = callable.get_object();
			Node *target_node = Object::cast_to<Node>(target);
			item["to"] = target_node != nullptr ? live_connection_path(p_scene_root, target_node) : String();
			item["method"] = String(callable.get_method());
			item["flags"] = int(connection.flags);
			item["binds"] = callable.get_bound_arguments();
			r_connections.push_back(item);
		}
	}
	if (p_depth >= p_max_depth) {
		return;
	}
	for (int i = 0; i < p_node->get_child_count(); i++) {
		collect_connections(p_node->get_child(i), p_scene_root, p_depth + 1, p_max_depth, r_connections);
	}
}
#endif

static ToolResult query_packed_scene(ToolContext &p_ctx, const String &p_scene_path, const String &p_root, int p_depth, bool p_include_properties, bool p_include_connections) {
	const PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(p_scene_path);
	if (!resolved.ok) {
		return ToolResult::failure(resolved.error_code, resolved.error_message);
	}
	const uint64_t now_ms = Time::get_singleton()->get_ticks_msec();
	const bool cache_fresh = cached_scene.is_valid() && cached_scene_path == resolved.logical && cached_scene_checked_msec != 0 && now_ms >= cached_scene_checked_msec && now_ms - cached_scene_checked_msec <= 500;
	Ref<PackedScene> packed;
	if (cache_fresh) {
		packed = cached_scene;
	} else {
		const uint64_t mtime = FileAccess::get_modified_time(resolved.absolute);
		const int64_t file_size = FileAccess::get_size(resolved.absolute);
		if (cached_scene.is_valid() && cached_scene_path == resolved.logical && cached_scene_mtime == mtime && cached_scene_size == file_size) {
			packed = cached_scene;
			cached_scene_checked_msec = now_ms;
		} else {
			const Ref<Resource> loaded = ResourceLoader::load(resolved.logical, "", ResourceLoader::CACHE_MODE_IGNORE);
			packed = loaded;
			if (packed.is_valid()) {
				cached_scene = packed;
				cached_scene_path = resolved.logical;
				cached_scene_mtime = mtime;
				cached_scene_size = file_size;
				cached_scene_checked_msec = now_ms;
				cached_node_paths.clear();
				cached_node_names.clear();
				cached_node_types.clear();
				cached_node_groups.clear();
				cached_node_instances.clear();
				cached_child_counts.clear();
			}
		}
	}
	if (packed.is_null()) {
		return ToolResult::failure("not_found", "cannot load PackedScene", Dictionary());
	}
	Ref<SceneState> state = packed->get_state();
	if (state.is_null()) {
		return ToolResult::failure("parse_failed", "PackedScene has no scene state");
	}
	const int node_count = state->get_node_count();
	if (node_count > 2000) {
		Dictionary d;
		d["node_count"] = node_count;
		d["limit"] = 2000;
		return ToolResult::failure("too_large", "scene contains more than 2000 nodes", d);
	}
	int root_index = -1;
	for (int i = 0; i < node_count; i++) {
		if (state->get_node_path(i, true).is_empty()) {
			root_index = i;
			break;
		}
	}
	if (root_index < 0) {
		return ToolResult::failure("parse_failed", "scene has no root node");
	}
	const String root_name = String(state->get_node_name(root_index));
	const String base_path = "/root/" + root_name;

	if (cached_node_paths.size() != node_count) {
		cached_node_paths.resize(node_count);
		cached_node_names.resize(node_count);
		cached_node_types.resize(node_count);
		cached_node_groups.resize(node_count);
		cached_node_instances.resize(node_count);
		cached_child_counts.resize(node_count);
		HashMap<String, int> path_index;
		path_index.reserve(node_count);
		for (int i = 0; i < node_count; i++) {
			const String rel = relative_node_path(state->get_node_path(i));
			const String path = rel.is_empty() ? base_path : base_path + "/" + rel;
			cached_node_paths.write[i] = path;
			cached_node_names.write[i] = String(state->get_node_name(i));
			cached_node_types.write[i] = String(state->get_node_type(i));
			cached_node_groups.write[i] = state->get_node_groups(i);
			const Ref<PackedScene> instance = state->get_node_instance(i);
			cached_node_instances.write[i] = instance.is_valid() ? instance->get_path() : String();
			cached_child_counts.write[i] = 0;
			path_index.insert(path, i);
		}
		for (int i = 0; i < node_count; i++) {
			if (i == root_index) {
				continue;
			}
			const String parent_rel = relative_node_path(state->get_node_path(i, true));
			const String parent_path = parent_rel.is_empty() ? base_path : (parent_rel == root_name ? base_path : base_path + "/" + parent_rel);
			const int *parent_index = path_index.getptr(parent_path);
			if (parent_index != nullptr) {
				cached_child_counts.write[*parent_index]++;
			}
		}
	}
	const Vector<String> &paths = cached_node_paths;
	const Vector<int> &child_counts = cached_child_counts;
	Dictionary path_to_index;
	if (!p_root.is_empty()) {
		for (int i = 0; i < node_count; i++) {
			path_to_index[paths[i]] = i;
		}
	}

	String target_path = base_path;
	if (!p_root.is_empty()) {
		String wanted = p_root;
		if (wanted == root_name) {
			wanted = base_path;
		} else if (!wanted.begins_with("/")) {
			wanted = base_path + "/" + wanted;
		}
		if (!path_to_index.has(wanted)) {
			Dictionary d;
			d["root"] = p_root;
			return ToolResult::failure("not_found", "root node was not found in the scene", d);
		}
		target_path = wanted;
	}

	Array nodes;
	nodes.reserve(node_count);
	Array warnings;
	const String target_prefix = target_path + "/";
	for (int i = 0; i < node_count; i++) {
		if (!(paths[i] == target_path || paths[i].begins_with(target_prefix))) {
			continue;
		}
		int depth = 0;
		if (paths[i] != target_path) {
			for (int c = target_path.length(); c < paths[i].length(); c++) {
				if (paths[i][c] == '/') {
					depth++;
				}
			}
		}
		if (depth > p_depth) {
			continue;
		}
		const int children = child_counts[i];
		Dictionary properties;
		if (p_include_properties) {
			const int prop_count = state->get_node_property_count(i);
			for (int j = 0; j < prop_count && j < 128; j++) {
				const StringName prop_name = state->get_node_property_name(i, j);
				properties[String(prop_name)] = sanitize_value(state->get_node_property_value(i, j), warnings);
			}
			if (prop_count > 128) {
				warnings.push_back(vformat("properties truncated for %s", paths[i]));
			}
		}
		Array groups;
		const Vector<StringName> &node_groups = cached_node_groups[i];
		for (int j = 0; j < node_groups.size(); j++) {
			groups.push_back(String(node_groups[j]));
		}
		const String &instance_path = cached_node_instances[i];
		nodes.push_back(node_dictionary(paths[i], cached_node_names[i], cached_node_types[i], children, properties, 0, groups, instance_path));
	}

	Dictionary data;
	data["scene_path"] = resolved.logical;
	data["source"] = "packed_scene";
	data["nodes"] = nodes;
	if (p_include_connections) {
		const Array connections = packed_connections(state, base_path);
		data["connections"] = connections;
		data["connection_count"] = connections.size();
	}
	data["truncated"] = false;
	data["next_cursor"] = Variant();
	return ToolResult::success(data, warnings);
}

#ifdef TOOLS_ENABLED
static void collect_current_nodes(Node *p_node, const String &p_path, int p_depth, int p_max_depth, bool p_include_properties, Array &r_nodes, Array &r_warnings, int &r_count, bool &r_too_large) {	if (p_node == nullptr || r_too_large) {
		return;
	}
	if (r_count >= 2000) {
		r_too_large = true;
		return;
	}
	Dictionary properties;
	if (p_include_properties) {
		List<PropertyInfo> props;
		p_node->get_property_list(&props);
		int written = 0;
		for (const PropertyInfo &pi : props) {
			if (written >= 128) {
				r_warnings.push_back(vformat("properties truncated for %s", p_path));
				break;
			}
			if (!(pi.usage & PROPERTY_USAGE_STORAGE) || (pi.usage & PROPERTY_USAGE_CATEGORY) || (pi.usage & PROPERTY_USAGE_GROUP)) {
				continue;
			}
			properties[String(pi.name)] = sanitize_value(p_node->get(pi.name), r_warnings);
			written++;
		}
	}
	Array groups;
	List<Node::GroupInfo> group_list;
	p_node->get_groups(&group_list);
	for (const Node::GroupInfo &info : group_list) {
		groups.push_back(String(info.name));
	}
	r_nodes.push_back(node_dictionary(p_path, p_node->get_name(), p_node->get_class(), p_node->get_child_count(), properties, 0, groups, p_node->get_scene_file_path()));
	r_count++;
	if (p_depth >= p_max_depth) {
		return;
	}
	for (int i = 0; i < p_node->get_child_count(); i++) {
		Node *child = p_node->get_child(i);
		collect_current_nodes(child, p_path + "/" + child->get_name(), p_depth + 1, p_max_depth, p_include_properties, r_nodes, r_warnings, r_count, r_too_large);
	}
}

static Node *resolve_logical_query_node(Node *p_root, const String &p_path) {
	if (p_root == nullptr) {
		return nullptr;
	}
	String path = p_path.strip_edges();
	const String root_logical = "/root/" + String(p_root->get_name());
	if (path.is_empty() || path == "." || path == root_logical || path == String(p_root->get_name())) {
		return p_root;
	}
	const String root_abs = String(p_root->get_path());
	if (path.begins_with(root_abs + "/")) {
		path = path.substr(root_abs.length() + 1);
	} else if (path.begins_with(root_logical + "/")) {
		path = path.substr(root_logical.length() + 1);
	} else if (path.begins_with("/")) {
		return nullptr;
	}
	while (path.begins_with("/")) {
		path = path.substr(1);
	}
	if (path.is_empty() || path == ".") {
		return p_root;
	}
	return p_root->get_node_or_null(path);
}
#endif

ToolResult tool_scene_query(ToolContext &p_ctx) {
	const String scene_path = p_ctx.args.has("scene_path") ? String(p_ctx.args["scene_path"]) : String();
	const String root = p_ctx.args.has("root") ? String(p_ctx.args["root"]) : String();
	const int depth = p_ctx.args.has("depth") ? int(p_ctx.args["depth"]) : 2;
	const bool include_properties = p_ctx.args.has("include_properties") ? bool(p_ctx.args["include_properties"]) : false;
	const bool include_handles = p_ctx.args.has("include_handles") ? bool(p_ctx.args["include_handles"]) : false;
	const bool include_connections = p_ctx.args.has("include_connections") ? bool(p_ctx.args["include_connections"]) : false;

	if (!scene_path.is_empty()) {
		if (include_handles) {
			Dictionary data;
			data["scene_path"] = scene_path;
			data["fix"] = "omit scene_path and query the edited scene; handles point into a live editor tree";
			return ToolResult::failure("invalid_params", "include_handles requires the edited scene, not scene_path", data);
		}
		return query_packed_scene(p_ctx, scene_path, root, depth, include_properties, include_connections);
	}

#ifdef TOOLS_ENABLED
	if (!Engine::get_singleton()->is_editor_hint()) {
		return ToolResult::failure("unsupported", "the current scene is only available in the editor; pass scene_path");
	}
	EditorInterface *ei = EditorInterface::get_singleton();
	Node *scene_root = ei != nullptr ? ei->get_edited_scene_root() : nullptr;
	if (scene_root == nullptr) {
		Dictionary data;
		data["fix"] = "open a scene or pass scene_path";
		return ToolResult::failure("precondition_failed", "there is no edited scene and scene_path was not provided", data);
	}
	Node *start = scene_root;
	if (!root.is_empty()) {
		String relative = root;
		const String root_prefix = String(scene_root->get_path());
		if (relative == root_prefix) {
			relative = String();
		} else if (relative.begins_with(root_prefix + "/")) {
			relative = relative.substr(root_prefix.length() + 1);
		} else if (relative.begins_with("/root/")) {
			const String root_name = scene_root->get_name();
			const String expected = "/root/" + root_name;
			if (relative == expected) {
				relative = String();
			} else if (relative.begins_with(expected + "/")) {
				relative = relative.substr(expected.length() + 1);
			}
		}
		if (!relative.is_empty() && relative != scene_root->get_name()) {
			start = scene_root->get_node_or_null(relative);
			if (start == nullptr) {
				return ToolResult::failure("not_found", "root node was not found in the edited scene");
			}
		}
	}
	Array nodes;
	Array warnings;
	int count = 0;
	bool too_large = false;
	String base_path = String(scene_root->get_path());
	if (base_path.contains("@")) {
		base_path = "/root/" + scene_root->get_name();
	}
	if (start != scene_root) {
		base_path = base_path + "/" + String(scene_root->get_path_to(start));
	}
	collect_current_nodes(start, base_path, 0, depth, include_properties, nodes, warnings, count, too_large);
	if (too_large) {
		Dictionary d;
		d["node_count"] = count;
		d["limit"] = 2000;
		return ToolResult::failure("too_large", "scene contains more than 2000 nodes", d);
	}
	if (include_handles) {
		SceneNodeStore &store = p_ctx.host->get_scene_node_store();
		for (int i = 0; i < nodes.size(); i++) {
			Dictionary node = nodes[i];
			const String path = String(node.get("path", ""));
			Node *node_ptr = resolve_logical_query_node(scene_root, path);
			if (node_ptr == nullptr) {
				Dictionary d;
				d["path"] = path;
				d["fix"] = "the edited scene changed during the query; run scene.query again";
				return ToolResult::failure("precondition_failed", "a queried node is no longer in the edited scene", d);
			}
			String code;
			String message;
			const int handle = store.acquire(node_ptr, p_ctx.session_id, scene_root, code, message);
			if (handle == 0) {
				Dictionary d;
				d["path"] = path;
				d["reason"] = message;
				if (code == "too_large") {
					d["limit"] = store.handle_limit();
				}
				d["fix"] = "close the session or query without include_handles";
				return ToolResult::failure(code.is_empty() ? "internal" : code, "could not lease a node handle", d);
			}
			node["handle"] = handle;
			nodes[i] = node;
		}
	}
	Dictionary data;
	data["scene_path"] = scene_root->get_scene_file_path();
	data["source"] = "edited_scene";
	data["scene_version"] = int64_t(p_ctx.host->get_scene_version(scene_root));
	data["nodes"] = nodes;
	if (include_connections) {
		Array connections;
		collect_connections(start, scene_root, 0, depth, connections);
		data["connections"] = connections;
		data["connection_count"] = connections.size();
	}
	data["truncated"] = false;
	data["next_cursor"] = Variant();
	if (include_handles) {
		data["handles"] = true;
	}
	return ToolResult::success(data, warnings);
#else
	return ToolResult::failure("unsupported", "the current scene is only available in the editor");
#endif
}

} // namespace agent
