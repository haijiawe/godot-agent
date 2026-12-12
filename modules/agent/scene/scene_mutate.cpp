#include "scene/scene_mutate.h"

#include <climits>

#include "agent_host.h"
#include "scene/scene_batch_tools.h"
#include "core/config/engine.h"
#include "core/errors.h"
#include "core/io/resource_loader.h"
#include "core/math/color.h"
#include "core/math/math_funcs.h"
#include "core/object/class_db.h"
#include "core/object/object.h"
#include "resource/resource_value.h"
#include "scene/main/node.h"
#include "scene/resources/packed_scene.h"
#include "scene/scene_node_store.h"

#ifdef TOOLS_ENABLED
#include "editor/editor_interface.h"
#include "editor/editor_undo_redo_manager.h"
#endif

namespace agent {

namespace {

constexpr int SCENE_MUTATE_MAX_OPERATIONS = 256;
constexpr int SCENE_BULK_DELETE_NODE_THRESHOLD = 10;
constexpr int SCENE_BULK_DELETE_OPERATION_THRESHOLD = 2;

struct CreateStep {
	Node *node = nullptr;
	Node *parent = nullptr;
	String parent_path;
	String requested_name;
	String name;
	String scene_path;
	Dictionary properties;
	Vector<String> groups;
};

struct GroupEntry {
	String name;
	bool persistent = true;
};

struct GroupStep {
	Node *node = nullptr;
	String node_path;
	Vector<String> add;
	Vector<GroupEntry> remove;
	int operation_index = 0;
};

struct SetStep {
	Node *node = nullptr;
	String node_path;
	Dictionary values;
	Dictionary old_values;
};

struct DeleteStep {
	Node *node = nullptr;
	String node_path;
	Node *parent = nullptr;
	int index = 0;
	int removed_subtree = 0;
};

struct ReparentStep {
	Node *node = nullptr;
	String node_path;
	Node *old_parent = nullptr;
	Node *new_parent = nullptr;
	Node *owner = nullptr;
	String new_parent_path;
	int old_index = 0;
	int new_index = 0;
};

struct ConnectStep {
	Node *source = nullptr;
	Node *target = nullptr;
	String source_path;
	String target_path;
	String signal;
	String method;
	bool persistent = true;
	int operation_index = 0;
};

struct MutationPlan {
	Vector<Node *> owned;
	bool keep = false;

	~MutationPlan() {
		if (keep) {
			return;
		}
		for (int i = 0; i < owned.size(); i++) {
			memdelete(owned[i]);
		}
	}
};

static bool has_child_named(Node *p_parent, const String &p_name) {
	if (p_parent == nullptr) {
		return false;
	}
	for (int i = 0; i < p_parent->get_child_count(); i++) {
		if (String(p_parent->get_child(i)->get_name()) == p_name) {
			return true;
		}
	}
	return false;
}

static bool has_planned_name(const Vector<CreateStep> &p_created, Node *p_parent, const String &p_name) {
	for (int i = 0; i < p_created.size(); i++) {
		if (p_created[i].parent == p_parent && p_created[i].name == p_name) {
			return true;
		}
	}
	return false;
}

static String unique_name(const Vector<CreateStep> &p_created, Node *p_parent, const String &p_requested, Array &r_warnings) {
	String name = p_requested;
	int suffix = 2;
	while (has_child_named(p_parent, name) || has_planned_name(p_created, p_parent, name)) {
		name = p_requested + itos(suffix);
		suffix++;
	}
	if (name != p_requested) {
		Dictionary warning;
		warning["kind"] = "name_conflict";
		warning["requested"] = p_requested;
		warning["name"] = name;
		r_warnings.push_back(warning);
	}
	return name;
}

// Compact create batches keep the external wire payload small:
//   {op:"create", type:"MeshInstance3D", parent:"/root/Main",
//    count:100, name_prefix:"G11Node_"}
// expands to ordinary create operations before validation, so UndoRedo,
// property coercion and confirmation behavior stay on the existing path.
static bool expand_compact_operations(const Array &p_operations, Array &r_expanded, ToolResult &r_failure) {
	for (int i = 0; i < p_operations.size(); i++) {
		if (p_operations[i].get_type() != Variant::DICTIONARY) {
			r_expanded.push_back(p_operations[i]);
			continue;
		}
		const Dictionary op = p_operations[i];
		const bool has_count = op.has("count");
		const bool has_prefix = op.has("name_prefix");
		if (!has_count && !has_prefix) {
			r_expanded.push_back(op);
			continue;
		}
		const String op_name = String(op.get("op", ""));
		if (op_name != "create") {
			Dictionary data;
			data["operation_index"] = i;
			data["param"] = has_count ? "count" : "name_prefix";
			r_failure = ToolResult::failure("invalid_params", "count/name_prefix are only valid for create", data);
			return false;
		}
		if (!has_count) {
			Dictionary data;
			data["operation_index"] = i;
			data["param"] = "name_prefix";
			r_failure = ToolResult::failure("invalid_params", "name_prefix requires count", data);
			return false;
		}
		if (op["count"].get_type() != Variant::INT) {
			Dictionary data;
			data["operation_index"] = i;
			data["param"] = "count";
			data["expected"] = "integer";
			data["got"] = Variant::get_type_name(op["count"].get_type());
			r_failure = ToolResult::failure("invalid_params", "count must be an integer", data);
			return false;
		}
		const int64_t count = int64_t(op["count"]);
		if (count < 1 || count > SCENE_MUTATE_MAX_OPERATIONS) {
			Dictionary data;
			data["operation_index"] = i;
			data["param"] = "count";
			data["min"] = 1;
			data["max"] = SCENE_MUTATE_MAX_OPERATIONS;
			data["got"] = count;
			r_failure = ToolResult::failure("invalid_params", "count is out of range", data);
			return false;
		}
		if (op.has("name")) {
			Dictionary data;
			data["operation_index"] = i;
			data["param"] = "name";
			r_failure = ToolResult::failure("invalid_params", "create with count must use name_prefix, not name", data);
			return false;
		}
		if (has_prefix && op["name_prefix"].get_type() != Variant::STRING) {
			Dictionary data;
			data["operation_index"] = i;
			data["param"] = "name_prefix";
			data["expected"] = "string";
			data["got"] = Variant::get_type_name(op["name_prefix"].get_type());
			r_failure = ToolResult::failure("invalid_params", "name_prefix must be a string", data);
			return false;
		}
		const String prefix = has_prefix ? String(op["name_prefix"]) : String();
		if (prefix.is_empty()) {
			Dictionary data;
			data["operation_index"] = i;
			data["param"] = "name_prefix";
			r_failure = ToolResult::failure("invalid_params", "create with count requires a non-empty name_prefix", data);
			return false;
		}
		const String first_name = prefix + "1";
		if (first_name.validate_node_name() != first_name) {
			Dictionary data;
			data["operation_index"] = i;
			data["param"] = "name_prefix";
			data["sample"] = first_name;
			r_failure = ToolResult::failure("invalid_params", "name_prefix produces an invalid node name", data);
			return false;
		}
		Dictionary base = op.duplicate();
		base.erase("count");
		base.erase("name_prefix");
		for (int64_t n = 1; n <= count; n++) {
			if (r_expanded.size() >= SCENE_MUTATE_MAX_OPERATIONS) {
				Dictionary data;
				data["limit"] = SCENE_MUTATE_MAX_OPERATIONS;
				data["count"] = r_expanded.size() + int(count - n) + 1;
				r_failure = ToolResult::failure("too_large", "expanded operation batch is too large", data);
				return false;
			}
			// Dictionary is copy-on-write: duplicate before writing name, or
			// every expansion would share one backing map and all children
			// would end up with the last generated name.
			Dictionary child = base.duplicate();
			child["name"] = prefix + itos(n);
			r_expanded.push_back(child);
		}
	}
	return true;
}

static String node_path(Node *p_root, Node *p_node) {
	if (p_root == nullptr || p_node == nullptr || p_root == p_node) {
		return String();
	}
	return String(p_root->get_path_to(p_node));
}

static String logical_path(Node *p_root, Node *p_node) {
	if (p_root == nullptr) {
		return String();
	}
	const String relative = node_path(p_root, p_node);
	if (relative.is_empty()) {
		return "/root/" + String(p_root->get_name());
	}
	return "/root/" + String(p_root->get_name()) + "/" + relative;
}

static Node *resolve_node(Node *p_root, const String &p_path) {
	if (p_root == nullptr) {
		return nullptr;
	}
	String path = p_path.strip_edges();
	if (path.is_empty() || path == ".") {
		return p_root;
	}
	const String root_name = String(p_root->get_name());
	const String root_abs = String(p_root->get_path());
	if (path == root_abs || path == "/root/" + root_name) {
		return p_root;
	}
	if (path.begins_with(root_abs + "/")) {
		path = path.substr(root_abs.length() + 1);
	} else if (path.begins_with("/root/" + root_name + "/")) {
		path = path.substr(("/root/" + root_name + "/").length());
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

static bool is_ancestor_path(const String &p_parent, const String &p_child) {
	if (p_parent == p_child) {
		return true;
	}
	if (p_parent.is_empty()) {
		return !p_child.is_empty();
	}
	return p_child.begins_with(p_parent + "/");
}

static int count_subtree(Node *p_node) {
	int count = 0;
	for (int i = 0; i < p_node->get_child_count(); i++) {
		count += 1 + count_subtree(p_node->get_child(i));
	}
	return count;
}

static bool to_double(const Variant &p_value, double &r_out) {
	if (p_value.get_type() == Variant::INT) {
		r_out = double(int64_t(p_value));
		return true;
	}
	if (p_value.get_type() == Variant::FLOAT) {
		r_out = double(p_value);
		return Math::is_finite(r_out);
	}
	return false;
}

static bool to_int(const Variant &p_value, int &r_out) {
	double d = 0.0;
	if (!to_double(p_value, d) || d != Math::floor(d) || d < -2147483648.0 || d > 2147483647.0) {
		return false;
	}
	r_out = int(d);
	return true;
}

static bool array_numbers(const Variant &p_value, int p_count, double *r_values) {
	if (p_value.get_type() != Variant::ARRAY) {
		return false;
	}
	const Array values = p_value;
	if (values.size() != p_count) {
		return false;
	}
	for (int i = 0; i < p_count; i++) {
		if (!to_double(values[i], r_values[i])) {
			return false;
		}
	}
	return true;
}

static bool coerce_scene_value(const Variant &p_value, const PropertyInfo &p_info, ResourceStore &p_store,
		const String &p_session, Variant &r_out, String &r_expected) {
	r_expected = Variant::get_type_name(p_info.type);
	if (p_value.get_type() == Variant::NIL) {
		if (p_info.type == Variant::OBJECT || p_info.type == Variant::ARRAY || p_info.type == Variant::DICTIONARY) {
			r_out = Variant();
			return true;
		}
		return false;
	}
	switch (p_info.type) {
		case Variant::NIL:
			r_out = p_value;
			return true;
		case Variant::BOOL:
			if (p_value.get_type() == Variant::BOOL) {
				r_out = p_value;
				return true;
			}
			return false;
		case Variant::INT: {
			double d = 0.0;
			if (!to_double(p_value, d) || d != Math::floor(d) || d < -9223372036854775808.0 || d > 9223372036854775807.0) {
				return false;
			}
			r_out = int64_t(d);
			return true;
		}
		case Variant::FLOAT: {
			double d = 0.0;
			if (!to_double(p_value, d)) {
				return false;
			}
			r_out = d;
			return true;
		}
		case Variant::STRING:
			if (p_value.get_type() == Variant::STRING) {
				r_out = p_value;
				return true;
			}
			return false;
		case Variant::STRING_NAME:
			if (p_value.get_type() == Variant::STRING || p_value.get_type() == Variant::STRING_NAME) {
				r_out = StringName(String(p_value));
				return true;
			}
			return false;
		case Variant::NODE_PATH:
			if (p_value.get_type() == Variant::STRING || p_value.get_type() == Variant::NODE_PATH) {
				r_out = NodePath(String(p_value));
				return true;
			}
			return false;
		case Variant::VECTOR2: {
			double v[2];
			if (!array_numbers(p_value, 2, v)) {
				return false;
			}
			r_out = Vector2((float)v[0], (float)v[1]);
			return true;
		}
		case Variant::VECTOR2I: {
			double v[2];
			if (!array_numbers(p_value, 2, v) || v[0] != Math::floor(v[0]) || v[1] != Math::floor(v[1])) {
				return false;
			}
			r_out = Vector2i((int)v[0], (int)v[1]);
			return true;
		}
		case Variant::VECTOR3: {
			double v[3];
			if (!array_numbers(p_value, 3, v)) {
				return false;
			}
			r_out = Vector3((float)v[0], (float)v[1], (float)v[2]);
			return true;
		}
		case Variant::VECTOR3I: {
			double v[3];
			if (!array_numbers(p_value, 3, v) || v[0] != Math::floor(v[0]) || v[1] != Math::floor(v[1]) || v[2] != Math::floor(v[2])) {
				return false;
			}
			r_out = Vector3i((int)v[0], (int)v[1], (int)v[2]);
			return true;
		}
		case Variant::COLOR: {
			if (p_value.get_type() == Variant::STRING) {
				const String text = p_value;
				if (!Color::html_is_valid(text)) {
					return false;
				}
				r_out = Color::html(text);
				return true;
			}
			double v[4] = { 1.0, 1.0, 1.0, 1.0 };
			if (p_value.get_type() != Variant::ARRAY) {
				return false;
			}
			const Array values = p_value;
			if (values.size() != 3 && values.size() != 4) {
				return false;
			}
			for (int i = 0; i < values.size(); i++) {
				if (!to_double(values[i], v[i])) {
					return false;
				}
			}
			r_out = Color((float)v[0], (float)v[1], (float)v[2], (float)v[3]);
			return true;
		}
		case Variant::ARRAY:
			if (p_value.get_type() == Variant::ARRAY) {
				r_out = p_value;
				return true;
			}
			return false;
		case Variant::DICTIONARY:
			if (p_value.get_type() == Variant::DICTIONARY) {
				r_out = p_value;
				return true;
			}
			return false;
		case Variant::OBJECT: {
			if (p_info.hint == PROPERTY_HINT_RESOURCE_TYPE && !p_info.hint_string.is_empty()) {
				r_expected = p_info.hint_string;
			} else {
				r_expected = "object reference";
			}
			if (p_value.get_type() == Variant::OBJECT) {
				Object *object = p_value;
				Resource *resource = Object::cast_to<Resource>(object);
				if (resource == nullptr) {
					return false;
				}
				if (p_info.hint == PROPERTY_HINT_RESOURCE_TYPE && !p_info.hint_string.is_empty()) {
					const PackedStringArray types = p_info.hint_string.split(",", false);
					bool matches = types.is_empty();
					for (int i = 0; i < types.size(); i++) {
						if (resource->is_class(types[i].strip_edges())) {
							matches = true;
							break;
						}
					}
					if (!matches) {
						r_expected = p_info.hint_string;
						return false;
					}
				}
				r_out = Variant(object);
				return true;
			}
			if (p_value.get_type() == Variant::STRING) {
				// "把脚本挂到这个节点" is the most common scene edit there is, and every
				// model writes a res:// path for it. Resolve the path the way the
				// editor's own attach-script action does instead of forcing a
				// resource.query handle round-trip the model has no reason to know.
				const String path = String(p_value).strip_edges();
				if (!path.begins_with("res://")) {
					r_expected = "res:// path, {\"handle\": <resource handle>} or null";
					return false;
				}
				if (!ResourceLoader::exists(path)) {
					r_expected = vformat(TTR("%s is not on disk yet (write it with workspace.write, then changes.keep)"), path);
					return false;
				}
				// Fresh load: a script written one step ago must not come back from
				// the legacy cache with the previous bytes (AGENTS §7.65).
				const Ref<Resource> loaded = ResourceLoader::load(path, String(), ResourceLoader::CACHE_MODE_IGNORE);
				if (loaded.is_null()) {
					r_expected = vformat(TTR("%s could not be loaded"), path);
					return false;
				}
				if (p_info.hint == PROPERTY_HINT_RESOURCE_TYPE && !p_info.hint_string.is_empty()) {
					const PackedStringArray types = p_info.hint_string.split(",", false);
					bool matches = types.is_empty();
					for (int i = 0; i < types.size(); i++) {
						if (loaded->is_class(types[i].strip_edges())) {
							matches = true;
							break;
						}
					}
					if (!matches) {
						r_expected = vformat(TTR("%s is of type %s, but this property expects %s"), path, loaded->get_class(), p_info.hint_string);
						return false;
					}
				}
				r_out = Variant(loaded);
				return true;
			}
			int handle = 0;
			if (p_value.get_type() == Variant::INT) {
				handle = int(int64_t(p_value));
			} else if (p_value.get_type() == Variant::DICTIONARY) {
				const Dictionary value = p_value;
				if (value.has("handle") && value["handle"].get_type() == Variant::INT) {
					handle = int(int64_t(value["handle"]));
				}
			}
			if (handle <= 0) {
				r_expected = "{\"handle\": <resource handle>} or null";
				return false;
			}
			ResourceHandleStatus status = ResourceHandleStatus::UNKNOWN;
			Resource *resource = p_store.resolve(handle, p_session, status);
			if (status != ResourceHandleStatus::OK || resource == nullptr) {
				r_expected = status == ResourceHandleStatus::STALE ? "live resource handle (stale)" : "live resource handle (unknown)";
				return false;
			}
			if (p_info.hint == PROPERTY_HINT_RESOURCE_TYPE && !p_info.hint_string.is_empty()) {
				const PackedStringArray types = p_info.hint_string.split(",", false);
				bool matches = types.is_empty();
				for (int i = 0; i < types.size(); i++) {
					if (resource->is_class(types[i].strip_edges())) {
						matches = true;
						break;
					}
				}
				if (!matches) {
					r_expected = p_info.hint_string;
					return false;
				}
			}
			r_out = Variant(resource);
			return true;
		}
		default:
			if (p_value.get_type() == p_info.type) {
				r_out = p_value;
				return true;
			}
			return false;
	}
}

static bool find_property(Node *p_node, const String &p_name, PropertyInfo &r_info) {
	List<PropertyInfo> properties;
	p_node->get_property_list(&properties);
	for (const PropertyInfo &pi : properties) {
		if ((pi.usage & PROPERTY_USAGE_CATEGORY) || (pi.usage & PROPERTY_USAGE_GROUP)) {
			continue;
		}
		if (String(pi.name) == p_name) {
			r_info = pi;
			return true;
		}
	}
	return false;
}

static bool validate_properties(Node *p_node, const Dictionary &p_properties, Dictionary &r_values, Dictionary &r_old, bool p_apply,
		ResourceStore &p_store, const String &p_session,
		String &r_property, String &r_expected, String &r_got) {
	const Array keys = p_properties.keys();
	for (int i = 0; i < keys.size(); i++) {
		const String name = keys[i];
		PropertyInfo info;
		if (!find_property(p_node, name, info)) {
			r_property = name;
			r_expected = "known property";
			r_got = name;
			return false;
		}
		if (info.usage & PROPERTY_USAGE_READ_ONLY) {
			r_property = name;
			r_expected = "writable property";
			r_got = "read-only";
			return false;
		}
		Variant value;
		String expected;
		if (!coerce_scene_value(p_properties[name], info, p_store, p_session, value, expected)) {
			r_property = name;
			r_expected = expected;
			r_got = Variant::get_type_name(p_properties[name].get_type());
			return false;
		}
		if (p_apply) {
			bool valid = false;
			p_node->set(name, value, &valid);
			if (!valid) {
				r_property = name;
				r_expected = "assignable property";
				r_got = "set rejected the value";
				return false;
			}
		}
		r_values[name] = value;
		r_old[name] = p_node->get(name);
	}
	return true;
}

static ToolResult invalid_op(const String &p_message, int p_index, const String &p_param, const String &p_expected, const String &p_got) {
	Dictionary data;
	data["operation_index"] = p_index;
	data["param"] = p_param;
	data["expected"] = p_expected;
	data["got"] = p_got;
	data["aliases"] = "op|operation|action; parent|parent_path; scene_path|scene|source_scene; name|node_name; node|node_path; properties|props|values";
	return ToolResult::failure("invalid_params", p_message, data);
}

// The model naturally writes human words (operation, parent_path, scene, node_name)
// while the canonical operation schema is terse (op, parent, scene_path, name).
// Normalize the common aliases once here so every operation type benefits.
static Dictionary normalize_operation_aliases(const Dictionary &p_op) {
	Dictionary op = p_op.duplicate();
	if (!op.has("op")) {
		if (op.has("operation")) {
			op["op"] = op["operation"];
		} else if (op.has("action")) {
			op["op"] = op["action"];
		}
	}
	if (op.has("op") && op["op"].get_type() == Variant::STRING) {
		const String verb = String(op["op"]).to_lower();
		if (verb == "instance" || verb == "instantiate" || verb == "add" || verb == "add_child") {
			op["op"] = "create";
		} else if (verb == "set_property" || verb == "update") {
			op["op"] = "set";
		} else if (verb == "remove") {
			op["op"] = "delete";
		} else if (verb == "move") {
			op["op"] = "reparent";
		} else if (verb == "connect_signal") {
			op["op"] = "connect";
		}
	}
	if (!op.has("parent") && op.has("parent_path")) {
		op["parent"] = op["parent_path"];
	}
	if (!op.has("scene_path")) {
		if (op.has("scene")) {
			op["scene_path"] = op["scene"];
		} else if (op.has("source_scene")) {
			op["scene_path"] = op["source_scene"];
		}
	}
	if (!op.has("name") && op.has("node_name")) {
		op["name"] = op["node_name"];
	}
	if (!op.has("node") && op.has("node_path")) {
		op["node"] = op["node_path"];
	}
	if (!op.has("properties")) {
		if (op.has("props")) {
			op["properties"] = op["props"];
		} else if (op.has("values")) {
			op["properties"] = op["values"];
		} else if (op.has("property") && op.has("value")) {
			Dictionary properties;
			properties[op["property"]] = op["value"];
			op["properties"] = properties;
		}
	}
	return op;
}


static ToolResult conflict_op(int p_index, const String &p_path) {
	Dictionary data;
	data["operation_index"] = p_index;
	data["node"] = p_path;
	return ToolResult::failure("invalid_params",
			"operations overlap on the same node or its subtree; split them into separate scene.mutate calls (for example: create the child first, then set the parent property)",
			data);
}

static bool get_operation_string(const Dictionary &p_op, const String &p_key, String &r_out) {
	if (!p_op.has(p_key) || p_op[p_key].get_type() != Variant::STRING) {
		return false;
	}
	r_out = p_op[p_key];
	return true;
}

static bool get_group_names(const Dictionary &p_op, const String &p_key, Vector<String> &r_out, String &r_error) {
	r_out.clear();
	if (!p_op.has(p_key)) {
		return true;
	}
	if (p_op[p_key].get_type() != Variant::ARRAY) {
		r_error = p_key + " must be an array of non-empty strings";
		return false;
	}
	const Array names = p_op[p_key];
	for (int i = 0; i < names.size(); i++) {
		if (names[i].get_type() != Variant::STRING) {
			r_error = p_key + " must contain only strings";
			return false;
		}
		const String name = String(names[i]).strip_edges();
		if (name.is_empty()) {
			r_error = p_key + " cannot contain an empty group name";
			return false;
		}
		if (r_out.has(name)) {
			r_error = p_key + " contains duplicate group '" + name + "'";
			return false;
		}
		r_out.push_back(name);
	}
	return true;
}

static bool group_info(Node *p_node, const StringName &p_group, Node::GroupInfo &r_info) {
	List<Node::GroupInfo> groups;
	p_node->get_groups(&groups);
	for (const Node::GroupInfo &info : groups) {
		if (info.name == p_group) {
			r_info = info;
			return true;
		}
	}
	return false;
}

static bool find_method_info(const List<MethodInfo> &p_list, const StringName &p_name, MethodInfo &r_info) {
	bool found = false;
	// Class methods are listed before script methods; the later entry is the
	// most derived override, which is also what Object::call() resolves.
	for (const MethodInfo &info : p_list) {
		if (info.name == p_name) {
			r_info = info;
			found = true;
		}
	}
	return found;
}

static bool signal_accepts_method(const MethodInfo &p_signal, const MethodInfo &p_method, String &r_reason) {
	const int signal_argc = int(p_signal.arguments.size());
	const int min_argc = int(p_method.arguments.size()) - int(p_method.default_arguments.size());
	const int max_argc = (p_method.flags & METHOD_FLAG_VARARG) ? INT_MAX : int(p_method.arguments.size());
	if (signal_argc < min_argc || signal_argc > max_argc) {
		r_reason = vformat("signal passes %d argument(s), method accepts %d..%d", signal_argc, min_argc, max_argc);
		return false;
	}
	for (int i = 0; i < signal_argc && i < int(p_method.arguments.size()); i++) {
		const Variant::Type signal_type = p_signal.arguments[i].type;
		const Variant::Type method_type = p_method.arguments[i].type;
		if (signal_type != Variant::NIL && method_type != Variant::NIL && signal_type != method_type) {
			r_reason = vformat("argument %d is %s in the signal but %s in the method", i,
					Variant::get_type_name(signal_type), Variant::get_type_name(method_type));
			return false;
		}
		if (signal_type == Variant::OBJECT && method_type == Variant::OBJECT) {
			const StringName signal_class = p_signal.arguments[i].class_name;
			const StringName method_class = p_method.arguments[i].class_name;
			if (!signal_class.is_empty() && !method_class.is_empty() && !ClassDB::is_parent_class(signal_class, method_class)) {
				r_reason = vformat("argument %d is %s in the signal but %s in the method", i, signal_class, method_class);
				return false;
			}
		}
	}
	return true;
}

static ToolResult stale_handle_result(int p_handle, int p_index) {
	Dictionary data;
	data["operation_index"] = p_index;
	data["handle"] = p_handle;
	data["reason"] = "stale_handle";
	data["fix"] = "the node was deleted, its scene was closed/reloaded, or the session ended; run scene.query with include_handles=true again";
	return ToolResult::failure(err::STALE_HANDLE, "node handle is stale", data);
}

static ToolResult unknown_handle_result(int p_handle, int p_index) {
	Dictionary data;
	data["operation_index"] = p_index;
	data["handle"] = p_handle;
	data["reason"] = "unknown_handle";
	data["fix"] = "use a handle returned by scene.query with include_handles=true in this session";
	return ToolResult::failure("not_found", "node handle does not exist in this session", data);
}

// Resolve either a logical node path or a session node handle. Exactly one of
// path_key / handle_key must be present; a handle that was issued before but
// can no longer be validated returns the independent stale_handle code.
static bool resolve_node_argument(ToolContext &p_ctx, Node *p_scene_root, const Dictionary &p_op,
		const String &p_path_key, const String &p_handle_key, const String &p_label, int p_index,
		Node *&r_node, ToolResult &r_failure) {
	const bool has_path = p_op.has(p_path_key);
	const bool has_handle = p_op.has(p_handle_key);
	if (has_path && has_handle) {
		r_failure = invalid_op(p_label + " must use either " + p_path_key + " or " + p_handle_key + ", not both",
				p_index, p_label, "exactly one of path or handle", "both");
		return false;
	}
	if (!has_path && !has_handle) {
		r_failure = invalid_op(p_label + " needs " + p_path_key + " or " + p_handle_key,
				p_index, p_label, "node path or handle", "missing");
		return false;
	}
	if (has_handle) {
		if (p_op[p_handle_key].get_type() != Variant::INT) {
			r_failure = invalid_op(p_label + " handle must be an integer", p_index, p_handle_key,
					"int", Variant::get_type_name(p_op[p_handle_key].get_type()));
			return false;
		}
		const int handle = int(int64_t(p_op[p_handle_key]));
		if (handle <= 0) {
			r_failure = invalid_op(p_label + " handle must be positive", p_index, p_handle_key, "int > 0", itos(handle));
			return false;
		}
		SceneNodeHandleStatus status = SceneNodeHandleStatus::UNKNOWN;
		SceneNodeStore &store = p_ctx.host->get_scene_node_store();
		Node *node = store.resolve(handle, p_ctx.session_id, p_scene_root, status);
		if (status == SceneNodeHandleStatus::STALE) {
			r_failure = stale_handle_result(handle, p_index);
			return false;
		}
		if (status != SceneNodeHandleStatus::OK || node == nullptr) {
			r_failure = unknown_handle_result(handle, p_index);
			return false;
		}
		r_node = node;
		return true;
	}

	String path;
	if (!get_operation_string(p_op, p_path_key, path)) {
		r_failure = invalid_op(p_label + " must be a string path", p_index, p_path_key,
				"string", Variant::get_type_name(p_op[p_path_key].get_type()));
		return false;
	}
	if (path.strip_edges().is_empty()) {
		r_failure = invalid_op(p_label + " path must not be empty", p_index, p_path_key, "non-empty path", path);
		return false;
	}
	Node *node = resolve_node(p_scene_root, path);
	if (node == nullptr) {
		r_failure = invalid_op(p_label + " was not found", p_index, p_path_key, "existing node", path);
		return false;
	}
	r_node = node;
	return true;
}


static bool get_properties(const Dictionary &p_op, Dictionary &r_out) {
	r_out = Dictionary();
	if (!p_op.has("properties")) {
		return true;
	}
	if (p_op["properties"].get_type() != Variant::DICTIONARY) {
		return false;
	}
	r_out = p_op["properties"];
	return true;
}

} // namespace

ToolResult tool_scene_mutate(ToolContext &p_ctx) {
	if (!p_ctx.args.has("scene_path") && p_ctx.args.has("scene")) {
		p_ctx.args["scene_path"] = p_ctx.args["scene"];
	}
	if (p_ctx.args.has("scenes")) {
		return scene_batch_apply(p_ctx);
	}
	if (!p_ctx.args.has("operations") || p_ctx.args["operations"].get_type() != Variant::ARRAY) {
		return ToolResult::failure("invalid_params", "operations must be an array");
	}
	Array operations = p_ctx.args["operations"];
	if (operations.is_empty()) {
		return ToolResult::failure("invalid_params", "operations must not be empty");
	}
	if (operations.size() > SCENE_MUTATE_MAX_OPERATIONS) {
		Dictionary data;
		data["limit"] = SCENE_MUTATE_MAX_OPERATIONS;
		data["count"] = operations.size();
		return ToolResult::failure("too_large", "too many operations in one batch", data);
	}
	Array aliased_operations;
	for (int i = 0; i < operations.size(); i++) {
		if (operations[i].get_type() == Variant::DICTIONARY) {
			aliased_operations.push_back(normalize_operation_aliases(operations[i]));
		} else {
			aliased_operations.push_back(operations[i]);
		}
	}
	operations = aliased_operations;
	Array expanded;
	ToolResult expand_failure;
	if (!expand_compact_operations(operations, expanded, expand_failure)) {
		return expand_failure;
	}
	operations = expanded;
	if (operations.size() > SCENE_MUTATE_MAX_OPERATIONS) {
		Dictionary data;
		data["limit"] = SCENE_MUTATE_MAX_OPERATIONS;
		data["count"] = operations.size();
		return ToolResult::failure("too_large", "too many operations in one batch", data);
	}

#ifdef TOOLS_ENABLED
	if (!Engine::get_singleton()->is_editor_hint()) {
		return ToolResult::failure("unsupported", "scene.mutate is only available in the editor");
	}
	EditorInterface *editor = EditorInterface::get_singleton();
	EditorUndoRedoManager *undo_redo = editor != nullptr ? editor->get_editor_undo_redo() : nullptr;
	Node *scene_root = editor != nullptr ? editor->get_edited_scene_root() : nullptr;
	if (undo_redo == nullptr || scene_root == nullptr) {
		Dictionary data;
		data["fix"] = "open a scene in the editor before calling scene.mutate";
		return ToolResult::failure("precondition_failed", "there is no edited scene", data);
	}
	const String requested_scene = p_ctx.args.has("scene_path") ? String(p_ctx.args["scene_path"]) : String();
	if (!requested_scene.is_empty() && requested_scene != scene_root->get_scene_file_path()) {
		Dictionary data;
		data["expected"] = scene_root->get_scene_file_path();
		data["got"] = requested_scene;
		return ToolResult::failure("precondition_failed", "scene_path does not match the edited scene", data);
	}

	const uint64_t current_version = p_ctx.host->get_scene_version(scene_root);
	if (p_ctx.args.has("base_version")) {
		if (p_ctx.args["base_version"].get_type() != Variant::INT) {
			return ToolResult::failure("invalid_params", "base_version must be an integer");
		}
		const int64_t base_version = int64_t(p_ctx.args["base_version"]);
		if (base_version <= 0) {
			return ToolResult::failure("invalid_params", "base_version must be positive");
		}
		if (uint64_t(base_version) != current_version) {
			Dictionary data;
			data["reason"] = "scene_version_mismatch";
			data["base_version"] = base_version;
			data["current_version"] = int64_t(current_version);
			data["scene_path"] = scene_root->get_scene_file_path();
			data["fix"] = "run scene.query again and pass the returned scene_version as base_version";
			return ToolResult::failure("conflict", "scene changed since base_version was read", data);
		}
	}

	MutationPlan plan;
	Vector<CreateStep> creates;
	Vector<SetStep> sets;
	Vector<DeleteStep> deletes;
	Vector<ReparentStep> reparents;
	Vector<ConnectStep> connects;
	Vector<GroupStep> group_steps;
	Vector<String> target_paths;
	Array steps;
	Array warnings;

	for (int i = 0; i < operations.size(); i++) {
		if (operations[i].get_type() != Variant::DICTIONARY) {
			return invalid_op("operation must be an object", i, "operations", "object", Variant::get_type_name(operations[i].get_type()));
		}
		const Dictionary op = normalize_operation_aliases(operations[i]);
		String op_name;
		if (!get_operation_string(op, "op", op_name)) {
			return invalid_op("operation is missing op", i, "op", "string", "missing");
		}

		if (op_name == "create") {
			String type;
			String name;
			String scene_path;
			Node *parent = nullptr;
			ToolResult parent_failure;
			if (!resolve_node_argument(p_ctx, scene_root, op, "parent", "parent_handle", "create parent", i, parent, parent_failure)) {
				return parent_failure;
			}
			const bool has_type = op.has("type");
			const bool has_scene = op.has("scene_path");
			if (has_type == has_scene) {
				return invalid_op("create requires exactly one of type or scene_path", i, has_type ? "scene_path" : "type",
						"exactly one of type|scene_path", has_type ? "both" : "missing");
			}
			if (!get_operation_string(op, "name", name)) {
				return invalid_op("create is missing name", i, "name", "string", "missing");
			}
			if (name.is_empty() || name.validate_node_name() != name) {
				return invalid_op("create name is not a valid node name", i, "name", "valid node name", name);
			}
			Node *node = nullptr;
			if (has_type) {
				if (!get_operation_string(op, "type", type)) {
					return invalid_op("create type must be a string", i, "type", "string", "missing");
				}
				if (!ClassDB::class_exists(type) || !ClassDB::can_instantiate(type)) {
					return invalid_op("create type cannot be instantiated", i, "type", "instantiable Node class", type);
				}
				Object *object = ClassDB::instantiate(type);
				node = Object::cast_to<Node>(object);
				if (node == nullptr) {
					if (object != nullptr) {
						memdelete(object);
					}
					return invalid_op("create type is not a Node", i, "type", "Node subclass", type);
				}
			} else {
				if (!get_operation_string(op, "scene_path", scene_path) || scene_path.is_empty()) {
					return invalid_op("create scene_path must be a non-empty string", i, "scene_path", "res:// .tscn/.scn", "missing");
				}
				const PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(scene_path);
				if (!resolved.ok || !resolved.logical.begins_with("res://")) {
					Dictionary data;
					data["operation_index"] = i;
					data["param"] = "scene_path";
					data["path"] = scene_path;
					return ToolResult::failure(resolved.ok ? "invalid_params" : resolved.error_code,
							resolved.ok ? "scene_path must be a res:// path" : resolved.error_message, data);
				}
				const String extension = resolved.logical.get_extension().to_lower();
				if (extension != "tscn" && extension != "scn") {
					return invalid_op("create scene_path must point to a packed scene", i, "scene_path", "res:// .tscn/.scn", resolved.logical);
				}
				Error load_error = OK;
				const Ref<PackedScene> packed = ResourceLoader::load(resolved.logical, "PackedScene", ResourceLoader::CACHE_MODE_REUSE, &load_error);
				if (packed.is_null()) {
					Dictionary data;
					data["operation_index"] = i;
					data["param"] = "scene_path";
					data["path"] = resolved.logical;
					data["error"] = int(load_error);
					return ToolResult::failure("invalid_params", "create scene_path cannot be loaded as a PackedScene", data);
				}
				node = packed->instantiate(PackedScene::GEN_EDIT_STATE_INSTANCE);
				if (node == nullptr) {
					return invalid_op("create scene_path could not be instantiated", i, "scene_path", "instantiable PackedScene", resolved.logical);
				}
				type = node->get_class();
			}
			Dictionary properties;
			if (!get_properties(op, properties)) {
				memdelete(node);
				return invalid_op("create properties must be an object", i, "properties", "object", Variant::get_type_name(op["properties"].get_type()));
			}
			const String chosen_name = unique_name(creates, parent, name, warnings);
			node->set_name(chosen_name);
			Dictionary values;
			Dictionary old_values;
			String property;
			String expected;
			String got;
			if (!validate_properties(node, properties, values, old_values, true,
						p_ctx.host->get_resource_store(), p_ctx.session_id, property, expected, got)) {
				memdelete(node);
				return invalid_op("create property is invalid", i, property, expected, got);
			}
			Vector<String> groups;
			String group_error;
			if (!get_group_names(op, "groups", groups, group_error)) {
				memdelete(node);
				return invalid_op(group_error, i, "groups", "array of non-empty strings", group_error);
			}
			Vector<String> applied_groups;
			for (int j = 0; j < groups.size(); j++) {
				if (node->is_in_group(StringName(groups[j]))) {
					Dictionary warning;
					warning["kind"] = "group_exists";
					warning["node"] = name;
					warning["group"] = groups[j];
					warnings.push_back(warning);
				} else {
					applied_groups.push_back(groups[j]);
				}
			}
			plan.owned.push_back(node);
			CreateStep step;
			step.node = node;
			step.parent = parent;
			step.parent_path = logical_path(scene_root, parent);
			step.requested_name = name;
			step.name = chosen_name;
			step.scene_path = scene_path;
			step.properties = values;
			step.groups = applied_groups;
			creates.push_back(step);

			const String path = logical_path(scene_root, parent) + "/" + chosen_name;
			for (int j = 0; j < target_paths.size(); j++) {
				if (is_ancestor_path(target_paths[j], path) || is_ancestor_path(path, target_paths[j])) {
					return conflict_op(i, path);
				}
			}
			target_paths.push_back(path);
			Dictionary plan_step;
			plan_step["op"] = "create";
			plan_step["parent"] = step.parent_path;
			plan_step["type"] = type;
			if (!scene_path.is_empty()) {
				plan_step["scene_path"] = scene_path;
				plan_step["instance"] = true;
			}
			plan_step["name"] = chosen_name;
			plan_step["requested_name"] = name;
			plan_step["properties"] = values;
			if (!groups.is_empty()) {
				plan_step["groups"] = groups;
			}
			steps.push_back(plan_step);
		} else if (op_name == "duplicate") {
			Node *source = nullptr;
			ToolResult source_failure;
			if (!resolve_node_argument(p_ctx, scene_root, op, "node", "handle", "duplicate source", i, source, source_failure)) {
				return source_failure;
			}
			if (source == scene_root) {
				return invalid_op("duplicate cannot copy the scene root", i, "node", "non-root node", logical_path(scene_root, source));
			}
			Node *parent = source->get_parent();
			if (op.has("parent") || op.has("parent_handle")) {
				ToolResult parent_failure;
				if (!resolve_node_argument(p_ctx, scene_root, op, "parent", "parent_handle", "duplicate parent", i, parent, parent_failure)) {
					return parent_failure;
				}
			}
			if (parent == nullptr) {
				return invalid_op("duplicate source has no parent", i, "parent", "existing parent node", logical_path(scene_root, source));
			}
			String requested_name;
			if (op.has("name")) {
				if (!get_operation_string(op, "name", requested_name)) {
					return invalid_op("duplicate name must be a string", i, "name", "string", Variant::get_type_name(op["name"].get_type()));
				}
			} else {
				requested_name = String(source->get_name()) + "Copy";
			}
			if (requested_name.is_empty() || requested_name.validate_node_name() != requested_name) {
				return invalid_op("duplicate name is not a valid node name", i, "name", "valid node name", requested_name);
			}
			Dictionary properties;
			if (!get_properties(op, properties)) {
				return invalid_op("duplicate properties must be an object", i, "properties", "object", Variant::get_type_name(op["properties"].get_type()));
			}
			Node *node = source->duplicate();
			if (node == nullptr) {
				return invalid_op("duplicate could not copy the source subtree", i, "node", "duplicable node", logical_path(scene_root, source));
			}
			const String chosen_name = unique_name(creates, parent, requested_name, warnings);
			node->set_name(chosen_name);
			Dictionary values;
			Dictionary old_values;
			String property;
			String expected;
			String got;
			if (!validate_properties(node, properties, values, old_values, true,
						p_ctx.host->get_resource_store(), p_ctx.session_id, property, expected, got)) {
				memdelete(node);
				return invalid_op("duplicate property is invalid", i, property, expected, got);
			}
			plan.owned.push_back(node);
			CreateStep step;
			step.node = node;
			step.parent = parent;
			step.parent_path = logical_path(scene_root, parent);
			step.requested_name = requested_name;
			step.name = chosen_name;
			step.properties = values;
			creates.push_back(step);

			const String path = logical_path(scene_root, parent) + "/" + chosen_name;
			for (int j = 0; j < target_paths.size(); j++) {
				if (is_ancestor_path(target_paths[j], path) || is_ancestor_path(path, target_paths[j])) {
					return conflict_op(i, path);
				}
			}
			target_paths.push_back(path);
			Dictionary plan_step;
			plan_step["op"] = "duplicate";
			plan_step["source"] = logical_path(scene_root, source);
			plan_step["parent"] = step.parent_path;
			plan_step["name"] = chosen_name;
			plan_step["requested_name"] = requested_name;
			if (!values.is_empty()) {
				plan_step["properties"] = values;
			}
			steps.push_back(plan_step);
		} else if (op_name == "set") {
			Node *node = nullptr;
			ToolResult node_failure;
			if (!resolve_node_argument(p_ctx, scene_root, op, "node", "handle", "set node", i, node, node_failure)) {
				return node_failure;
			}
			Dictionary properties;
			if (!get_properties(op, properties) || properties.is_empty()) {
				return invalid_op("set properties must be a non-empty object", i, "properties", "non-empty object", "missing");
			}
			Dictionary values;
			Dictionary old_values;
			String property;
			String expected;
			String got;
			if (!validate_properties(node, properties, values, old_values, false,
						p_ctx.host->get_resource_store(), p_ctx.session_id, property, expected, got)) {
				return invalid_op("set property is invalid", i, property, expected, got);
			}
			SetStep step;
			step.node = node;
			step.node_path = logical_path(scene_root, node);
			step.values = values;
			step.old_values = old_values;
			sets.push_back(step);
			for (int j = 0; j < target_paths.size(); j++) {
				if (is_ancestor_path(target_paths[j], step.node_path) || is_ancestor_path(step.node_path, target_paths[j])) {
					return conflict_op(i, step.node_path);
				}
			}
			target_paths.push_back(step.node_path);
			Dictionary plan_step;
			plan_step["op"] = "set";
			plan_step["node"] = step.node_path;
			plan_step["properties"] = values;
			steps.push_back(plan_step);
		} else if (op_name == "delete") {
			Node *node = nullptr;
			ToolResult node_failure;
			if (!resolve_node_argument(p_ctx, scene_root, op, "node", "handle", "delete node", i, node, node_failure)) {
				return node_failure;
			}
			if (node == scene_root) {
				return invalid_op("delete cannot remove the scene root", i, "node", "non-root node", logical_path(scene_root, node));
			}
			Node *parent = node->get_parent();
			if (parent == nullptr) {
				return invalid_op("delete node has no parent", i, "node", "child of the edited scene", logical_path(scene_root, node));
			}
			DeleteStep step;
			step.node = node;
			step.node_path = logical_path(scene_root, node);
			step.parent = parent;
			step.index = node->get_index();
			step.removed_subtree = count_subtree(node) + 1;
			deletes.push_back(step);
			for (int j = 0; j < target_paths.size(); j++) {
				if (is_ancestor_path(target_paths[j], step.node_path) || is_ancestor_path(step.node_path, target_paths[j])) {
					return conflict_op(i, step.node_path);
				}
			}
			target_paths.push_back(step.node_path);
			Dictionary plan_step;
			plan_step["op"] = "delete";
			plan_step["node"] = step.node_path;
			plan_step["removed"] = 1;
			plan_step["removed_subtree"] = step.removed_subtree;
			steps.push_back(plan_step);
		} else if (op_name == "reparent") {
			Node *node = nullptr;
			Node *new_parent = nullptr;
			ToolResult node_failure;
			ToolResult parent_failure;
			if (!resolve_node_argument(p_ctx, scene_root, op, "node", "handle", "reparent node", i, node, node_failure)) {
				return node_failure;
			}
			if (!resolve_node_argument(p_ctx, scene_root, op, "parent", "parent_handle", "reparent parent", i, new_parent, parent_failure)) {
				return parent_failure;
			}
			if (node == scene_root) {
				return invalid_op("reparent cannot move the scene root", i, "node", "non-root node", logical_path(scene_root, node));
			}
			if (node == new_parent || node->is_ancestor_of(new_parent)) {
				return invalid_op("reparent would create a cycle", i, "parent", "node outside the moved subtree", logical_path(scene_root, new_parent));
			}
			Node *old_parent = node->get_parent();
			if (old_parent == nullptr) {
				return invalid_op("reparent node has no parent", i, "node", "child of the edited scene", logical_path(scene_root, node));
			}
			if (new_parent != old_parent && has_child_named(new_parent, String(node->get_name()))) {
				return invalid_op("reparent target already has a child with this name", i, "parent", "parent without a name conflict", logical_path(scene_root, new_parent));
			}
			int new_index = -1;
			if (op.has("index")) {
				if (!to_int(op["index"], new_index)) {
					return invalid_op("reparent index must be an integer", i, "index", "int", Variant::get_type_name(op["index"].get_type()));
				}
			}
			if (new_parent == old_parent) {
				if (new_index < -1 || new_index >= old_parent->get_child_count()) {
					return invalid_op("reparent index is outside the child list", i, "index", "int in [0, child_count-1] or -1", itos(new_index));
				}
			} else if (new_index < -1 || new_index > new_parent->get_child_count()) {
				return invalid_op("reparent index is outside the child list", i, "index", "int in [0, child_count] or -1", itos(new_index));
			}
			ReparentStep step;
			step.node = node;
			step.node_path = logical_path(scene_root, node);
			step.old_parent = old_parent;
			step.new_parent = new_parent;
			step.owner = node->get_owner();
			step.new_parent_path = logical_path(scene_root, new_parent);
			step.old_index = node->get_index();
			step.new_index = new_index;
			reparents.push_back(step);
			for (int j = 0; j < target_paths.size(); j++) {
				if (is_ancestor_path(target_paths[j], step.node_path) || is_ancestor_path(step.node_path, target_paths[j])) {
					return conflict_op(i, step.node_path);
				}
			}
			target_paths.push_back(step.node_path);
			Dictionary plan_step;
			plan_step["op"] = "reparent";
			plan_step["node"] = step.node_path;
			plan_step["parent"] = step.new_parent_path;
			plan_step["index"] = new_index;
			steps.push_back(plan_step);
		} else if (op_name == "group") {
			Node *node = nullptr;
			ToolResult node_failure;
			if (!resolve_node_argument(p_ctx, scene_root, op, "node", "handle", "group node", i, node, node_failure)) {
				return node_failure;
			}
			Vector<String> add;
			Vector<String> remove;
			String group_error;
			if (!get_group_names(op, "add", add, group_error) || !get_group_names(op, "remove", remove, group_error)) {
				return invalid_op(group_error, i, "groups", "array of non-empty strings", group_error);
			}
			if (add.is_empty() && remove.is_empty()) {
				return invalid_op("group requires add or remove", i, "add", "non-empty add or remove array", "missing");
			}
			for (int j = 0; j < add.size(); j++) {
				if (remove.has(add[j])) {
					return invalid_op("group cannot be added and removed in the same operation", i, "add", "group not also in remove", add[j]);
				}
			}
			GroupStep step;
			step.node = node;
			step.node_path = logical_path(scene_root, node);
			step.operation_index = i;
			for (int j = 0; j < add.size(); j++) {
				if (node->is_in_group(StringName(add[j]))) {
					Dictionary warning;
					warning["kind"] = "group_exists";
					warning["node"] = step.node_path;
					warning["group"] = add[j];
					warnings.push_back(warning);
				} else {
					step.add.push_back(add[j]);
				}
			}
			for (int j = 0; j < remove.size(); j++) {
				Node::GroupInfo info;
				if (!group_info(node, StringName(remove[j]), info)) {
					Dictionary warning;
					warning["kind"] = "group_missing";
					warning["node"] = step.node_path;
					warning["group"] = remove[j];
					warnings.push_back(warning);
				} else {
					GroupEntry entry;
					entry.name = remove[j];
					entry.persistent = info.persistent;
					step.remove.push_back(entry);
				}
			}
			group_steps.push_back(step);
			Dictionary plan_step;
			plan_step["op"] = "group";
			plan_step["node"] = step.node_path;
			Array added;
			for (int j = 0; j < step.add.size(); j++) {
				added.push_back(step.add[j]);
			}
			plan_step["added"] = added;
			Array removed;
			for (int j = 0; j < step.remove.size(); j++) {
				removed.push_back(step.remove[j].name);
			}
			plan_step["removed"] = removed;
			steps.push_back(plan_step);
		} else if (op_name == "connect") {
			Node *source = nullptr;
			Node *target = nullptr;
			ToolResult source_failure;
			ToolResult target_failure;
			if (!resolve_node_argument(p_ctx, scene_root, op, "node", "handle", "connect node", i, source, source_failure)) {
				return source_failure;
			}
			if (!resolve_node_argument(p_ctx, scene_root, op, "target", "target_handle", "connect target", i, target, target_failure)) {
				return target_failure;
			}
			String signal_name;
			String method_name;
			if (!get_operation_string(op, "signal", signal_name) || signal_name.is_empty() || !signal_name.is_valid_identifier()) {
				return invalid_op("connect signal must be an identifier", i, "signal", "non-empty identifier", op.has("signal") ? String(op["signal"]) : String("missing"));
			}
			if (!get_operation_string(op, "method", method_name) || method_name.is_empty() || !method_name.is_valid_identifier()) {
				return invalid_op("connect method must be an identifier", i, "method", "non-empty identifier", op.has("method") ? String(op["method"]) : String("missing"));
			}
			if (!source->has_signal(StringName(signal_name))) {
				return invalid_op("connect signal is not declared by the source node", i, "signal", "signal declared by the source node", signal_name);
			}
			if (!target->has_method(StringName(method_name))) {
				return invalid_op("connect method is not declared by the target node", i, "method", "method declared by the target node", method_name);
			}
			List<MethodInfo> signal_list;
			source->get_signal_list(&signal_list);
			MethodInfo signal_info;
			if (!find_method_info(signal_list, StringName(signal_name), signal_info)) {
				return invalid_op("connect signal signature is unavailable", i, "signal", "declared signal", signal_name);
			}
			List<MethodInfo> method_list;
			target->get_method_list(&method_list);
			MethodInfo method_info;
			if (!find_method_info(method_list, StringName(method_name), method_info)) {
				return invalid_op("connect method signature is unavailable", i, "method", "declared method", method_name);
			}
			String signature_error;
			if (!signal_accepts_method(signal_info, method_info, signature_error)) {
				return invalid_op("connect method is not compatible with the signal signature: " + signature_error, i, "method",
						"method accepting the signal arguments", method_name);
			}
			bool persistent = true;
			if (op.has("persistent")) {
				if (op["persistent"].get_type() != Variant::BOOL) {
					return invalid_op("connect persistent must be a bool", i, "persistent", "bool", Variant::get_type_name(op["persistent"].get_type()));
				}
				persistent = bool(op["persistent"]);
			}
			const String source_path = logical_path(scene_root, source);
			const String target_path = logical_path(scene_root, target);
			const Callable callable(target, StringName(method_name));
			if (source->is_connected(StringName(signal_name), callable)) {
				Dictionary data;
				data["operation_index"] = i;
				data["reason"] = "already_connected";
				data["node"] = source_path;
				data["signal"] = signal_name;
				data["target"] = target_path;
				data["method"] = method_name;
				return ToolResult::failure("conflict", "signal is already connected", data);
			}
			for (int j = 0; j < connects.size(); j++) {
				if (connects[j].source == source && connects[j].target == target && connects[j].signal == signal_name && connects[j].method == method_name) {
					Dictionary data;
					data["operation_index"] = i;
					data["reason"] = "already_connected";
					data["node"] = source_path;
					data["signal"] = signal_name;
					data["target"] = target_path;
					data["method"] = method_name;
					return ToolResult::failure("conflict", "signal is already connected in this batch", data);
				}
			}
			ConnectStep step;
			step.source = source;
			step.target = target;
			step.source_path = source_path;
			step.target_path = target_path;
			step.signal = signal_name;
			step.method = method_name;
			step.persistent = persistent;
			step.operation_index = i;
			connects.push_back(step);
			Dictionary plan_step;
			plan_step["op"] = "connect";
			plan_step["node"] = source_path;
			plan_step["signal"] = signal_name;
			plan_step["target"] = target_path;
			plan_step["method"] = method_name;
			plan_step["persistent"] = persistent;
			steps.push_back(plan_step);
		} else {
			return invalid_op("unknown scene operation", i, "op", "create|duplicate|set|delete|reparent|group|connect", op_name);
		}
	}

	for (int i = 0; i < connects.size(); i++) {
		const ConnectStep &step = connects[i];
		for (int j = 0; j < deletes.size(); j++) {
			const DeleteStep &deleted = deletes[j];
			if (is_ancestor_path(deleted.node_path, step.source_path) || is_ancestor_path(deleted.node_path, step.target_path)) {
				return invalid_op("connect cannot reference a node deleted in the same batch", step.operation_index, "node",
						"node outside the deleted subtree", step.source_path);
			}
		}
	}
	for (int i = 0; i < group_steps.size(); i++) {
		const GroupStep &step = group_steps[i];
		for (int j = 0; j < deletes.size(); j++) {
			const DeleteStep &deleted = deletes[j];
			if (is_ancestor_path(deleted.node_path, step.node_path)) {
				return invalid_op("group cannot reference a node deleted in the same batch", step.operation_index, "node",
						"node outside the deleted subtree", step.node_path);
			}
		}
	}

	Dictionary data;
	data["applied"] = !p_ctx.dry_run;
	data["dry_run"] = p_ctx.dry_run;
	data["operations"] = operations.size();
	data["steps"] = steps;
	data["warnings"] = warnings;
	int removed_total = 0;
	int removed_subtree_total = 0;
	for (int i = 0; i < deletes.size(); i++) {
		removed_total += 1;
		removed_subtree_total += deletes[i].removed_subtree;
	}
	data["removed"] = removed_total;
	data["removed_subtree"] = removed_subtree_total;
	const bool bulk_delete = deletes.size() >= SCENE_BULK_DELETE_OPERATION_THRESHOLD ||
			removed_subtree_total > SCENE_BULK_DELETE_NODE_THRESHOLD;
	if (bulk_delete && !p_ctx.dry_run && !p_ctx.confirmed) {
		data["reason"] = "bulk_delete";
		data["delete_operations"] = deletes.size();
		data["node_threshold"] = SCENE_BULK_DELETE_NODE_THRESHOLD;
		data["operation_threshold"] = SCENE_BULK_DELETE_OPERATION_THRESHOLD;
		data["confirm_request"] = vformat("delete %d node(s) across %d delete operation(s)", removed_subtree_total, deletes.size());
		data["fix"] = "call request_confirmation() or retry with the confirm_token returned by this response";
		return ToolResult::failure("confirmation_required", "bulk delete requires confirmation", data);
	}
	if (p_ctx.dry_run) {
		data["scene_version"] = int64_t(current_version);
		return ToolResult::success(data, warnings);
	}

	undo_redo->create_action("Agent: scene.mutate", UndoRedo::MERGE_DISABLE, scene_root);
	for (int i = 0; i < creates.size(); i++) {
		const CreateStep &step = creates[i];
		undo_redo->add_do_method(step.parent, "add_child", step.node);
		undo_redo->add_do_method(step.node, "set_owner", scene_root);
		for (int j = 0; j < step.groups.size(); j++) {
			undo_redo->add_do_method(step.node, "add_to_group", StringName(step.groups[j]), true);
			undo_redo->add_undo_method(step.node, "remove_from_group", StringName(step.groups[j]));
		}
		undo_redo->add_undo_method(step.parent, "remove_child", step.node);
		undo_redo->add_do_reference(step.node);
	}
	for (int i = 0; i < sets.size(); i++) {
		const SetStep &step = sets[i];
		const Array keys = step.values.keys();
		for (int j = 0; j < keys.size(); j++) {
			const String property = keys[j];
			undo_redo->add_do_property(step.node, property, step.values[property]);
			undo_redo->add_undo_property(step.node, property, step.old_values[property]);
		}
	}
	for (int i = 0; i < group_steps.size(); i++) {
		const GroupStep &step = group_steps[i];
		for (int j = 0; j < step.add.size(); j++) {
			undo_redo->add_do_method(step.node, "add_to_group", StringName(step.add[j]), true);
			undo_redo->add_undo_method(step.node, "remove_from_group", StringName(step.add[j]));
		}
		for (int j = 0; j < step.remove.size(); j++) {
			undo_redo->add_do_method(step.node, "remove_from_group", StringName(step.remove[j].name));
			undo_redo->add_undo_method(step.node, "add_to_group", StringName(step.remove[j].name), step.remove[j].persistent);
		}
	}
	for (int i = 0; i < deletes.size(); i++) {
		const DeleteStep &step = deletes[i];
		undo_redo->add_do_method(step.parent, "remove_child", step.node);
		undo_redo->add_undo_method(step.parent, "add_child", step.node, true);
		undo_redo->add_undo_method(step.parent, "move_child", step.node, step.index);
		undo_redo->add_undo_method(step.node, "set_owner", scene_root);
		undo_redo->add_undo_reference(step.node);
	}
	for (int i = 0; i < reparents.size(); i++) {
		const ReparentStep &step = reparents[i];
		if (step.old_parent == step.new_parent) {
			if (step.new_index >= 0 && step.new_index != step.old_index) {
				undo_redo->add_do_method(step.old_parent, "move_child", step.node, step.new_index);
				undo_redo->add_undo_method(step.old_parent, "move_child", step.node, step.old_index);
			}
		} else {
			undo_redo->add_do_method(step.old_parent, "remove_child", step.node);
			undo_redo->add_do_method(step.new_parent, "add_child", step.node);
			if (step.new_index >= 0) {
				undo_redo->add_do_method(step.new_parent, "move_child", step.node, step.new_index);
			}
			if (step.owner != nullptr) {
				undo_redo->add_do_method(step.node, "set_owner", step.owner);
			}
			undo_redo->add_undo_method(step.new_parent, "remove_child", step.node);
			undo_redo->add_undo_method(step.old_parent, "add_child", step.node);
			undo_redo->add_undo_method(step.old_parent, "move_child", step.node, step.old_index);
			if (step.owner != nullptr) {
				undo_redo->add_undo_method(step.node, "set_owner", step.owner);
			}
		}
	}
	for (int i = 0; i < connects.size(); i++) {
		const ConnectStep &step = connects[i];
		const Callable callable(step.target, StringName(step.method));
		const int flags = step.persistent ? Object::CONNECT_PERSIST : 0;
		undo_redo->add_do_method(step.source, "connect", StringName(step.signal), callable, flags);
		undo_redo->add_undo_method(step.source, "disconnect", StringName(step.signal), callable);
	}
	undo_redo->commit_action(true);
	plan.keep = true;

	// Make the mutation visible in the editor: selecting the node puts it in the
	// scene tree highlight and shows its properties in the inspector, so a user
	// watching the editor sees the change instead of only reading the agent log.
	Node *focus_node = nullptr;
	if (!creates.is_empty() && creates[0].node != nullptr) {
		focus_node = creates[0].node;
	} else if (!sets.is_empty()) {
		focus_node = sets[0].node;
	} else if (!group_steps.is_empty()) {
		focus_node = group_steps[0].node;
	}
	if (focus_node != nullptr && editor != nullptr) {
		editor->edit_node(focus_node);
		// Report the scene-relative path: an absolute editor path is useless to
		// the caller, which addresses nodes as "Camera" or "UI/Score".
		data["editor_focus"] = String(scene_root->get_path_to(focus_node));
	}

	static uint64_t mutate_sequence = 0;
	const uint64_t sequence = ++mutate_sequence;
	data["undo_seq"] = int64_t(sequence);
	data["scene_version"] = int64_t(p_ctx.host->get_scene_version(scene_root));
	ToolResult result = ToolResult::success(data, warnings);
	result.undo_seq = sequence;
	return result;
#else
	return ToolResult::failure("unsupported", "scene.mutate is only available in an editor build");
#endif
}

} // namespace agent
