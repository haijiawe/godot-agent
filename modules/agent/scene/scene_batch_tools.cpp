#include "scene/scene_batch_tools.h"

#include "agent_host.h"
#include "core/io/file_access.h"
#include "core/io/resource_loader.h"
#include "core/io/resource_saver.h"
#include "core/object/class_db.h"
#include "modules/gridmap/grid_map.h"
#include "modules/tilemap/tile_map_layer.h"
#include "resource/resource_value.h"
#include "scene/main/node.h"
#include "scene/resources/packed_scene.h"

namespace agent {

namespace {

bool _read_int_pair(const Variant &p_value, Vector2i &r_out) {
	if (p_value.get_type() != Variant::ARRAY) {
		return false;
	}
	const Array raw = p_value;
	if (raw.size() != 2) {
		return false;
	}
	for (int i = 0; i < 2; i++) {
		if (raw[i].get_type() != Variant::INT && raw[i].get_type() != Variant::FLOAT) {
			return false;
		}
	}
	r_out = Vector2i(int(raw[0]), int(raw[1]));
	return true;
}

bool _read_int_triple(const Variant &p_value, Vector3i &r_out) {
	if (p_value.get_type() != Variant::ARRAY) {
		return false;
	}
	const Array raw = p_value;
	if (raw.size() != 3) {
		return false;
	}
	for (int i = 0; i < 3; i++) {
		if (raw[i].get_type() != Variant::INT && raw[i].get_type() != Variant::FLOAT) {
			return false;
		}
	}
	r_out = Vector3i(int(raw[0]), int(raw[1]), int(raw[2]));
	return true;
}

String _batch_relative_path(const String &p_path) {
	String path = p_path.strip_edges();
	if (path.is_empty() || path == ".") {
		return ".";
	}
	if (path.begins_with("/root/")) {
		path = path.substr(6);
	} else if (path.begins_with("root/")) {
		path = path.substr(5);
	} else if (path.begins_with("/")) {
		path = path.substr(1);
	}
	return path.is_empty() ? String(".") : path;
}

Node *_batch_node(Node *p_root, const String &p_path) {
	const String path = _batch_relative_path(p_path);
	if (path == ".") {
		return p_root;
	}
	return p_root->get_node_or_null(NodePath(path));
}

bool _batch_property(Node *p_node, const StringName &p_name, PropertyInfo &r_info) {
	List<PropertyInfo> properties;
	p_node->get_property_list(&properties);
	for (const PropertyInfo &info : properties) {
		if (info.name == p_name) {
			r_info = info;
			return true;
		}
	}
	return false;
}

bool _batch_number(const Variant &p_value, double &r_out) {
	if (p_value.get_type() != Variant::INT && p_value.get_type() != Variant::FLOAT) {
		return false;
	}
	r_out = double(p_value);
	return true;
}

bool _batch_numbers(const Variant &p_value, int p_count, double *r_values) {
	if (p_value.get_type() != Variant::ARRAY) {
		return false;
	}
	const Array values = p_value;
	if (values.size() != p_count) {
		return false;
	}
	for (int i = 0; i < p_count; i++) {
		if (!_batch_number(values[i], r_values[i])) {
			return false;
		}
	}
	return true;
}

bool _coerce_batch_property(const Variant &p_value, const PropertyInfo &p_info, ToolContext *p_ctx, Variant &r_out, String &r_expected) {
	r_expected = Variant::get_type_name(p_info.type);
	if (p_value.get_type() == Variant::NIL) {
		if (p_info.type == Variant::OBJECT || p_info.type == Variant::ARRAY || p_info.type == Variant::DICTIONARY) {
			r_out = Variant();
			return true;
		}
		return false;
	}
	if (p_info.type == Variant::OBJECT) {
		if (p_ctx == nullptr || p_ctx->host == nullptr) {
			r_expected = "live resource handle or resource path (no host)";
			return false;
		}
		String got;
		String code;
		if (!resource_value::coerce(p_value, p_info, p_ctx->host->get_resource_store(), p_ctx->session_id,
					r_out, r_expected, got, code)) {
			r_expected += " (got " + got + ")";
			return false;
		}
		return true;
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
			double value = 0.0;
			if (!_batch_number(p_value, value) || value != Math::floor(value)) {
				return false;
			}
			r_out = int64_t(value);
			return true;
		}
		case Variant::FLOAT: {
			double value = 0.0;
			if (!_batch_number(p_value, value)) {
				return false;
			}
			r_out = value;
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
			double values[2];
			if (!_batch_numbers(p_value, 2, values)) {
				return false;
			}
			r_out = Vector2((float)values[0], (float)values[1]);
			return true;
		}
		case Variant::VECTOR2I: {
			double values[2];
			if (!_batch_numbers(p_value, 2, values) || values[0] != Math::floor(values[0]) || values[1] != Math::floor(values[1])) {
				return false;
			}
			r_out = Vector2i((int)values[0], (int)values[1]);
			return true;
		}
		case Variant::VECTOR3: {
			double values[3];
			if (!_batch_numbers(p_value, 3, values)) {
				return false;
			}
			r_out = Vector3((float)values[0], (float)values[1], (float)values[2]);
			return true;
		}
		case Variant::VECTOR3I: {
			double values[3];
			if (!_batch_numbers(p_value, 3, values) || values[0] != Math::floor(values[0]) ||
					values[1] != Math::floor(values[1]) || values[2] != Math::floor(values[2])) {
				return false;
			}
			r_out = Vector3i((int)values[0], (int)values[1], (int)values[2]);
			return true;
		}
		case Variant::COLOR: {
			if (p_value.get_type() == Variant::STRING && Color::html_is_valid(p_value)) {
				r_out = Color::html(p_value);
				return true;
			}
			double values[4] = { 1.0, 1.0, 1.0, 1.0 };
			if (p_value.get_type() != Variant::ARRAY) {
				return false;
			}
			const Array raw = p_value;
			if (raw.size() != 3 && raw.size() != 4) {
				return false;
			}
			for (int i = 0; i < raw.size(); i++) {
				if (!_batch_number(raw[i], values[i])) {
					return false;
				}
			}
			r_out = Color((float)values[0], (float)values[1], (float)values[2], (float)values[3]);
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
		default:
			return false;
	}
}

bool _apply_node_batch(Node *p_root, const String &p_node_path, const Array &p_operations,
		ToolContext *p_ctx, int &r_applied, String &r_error, int &r_failed_index) {
	r_applied = 0;
	r_failed_index = -1;
	Node *base = _batch_node(p_root, p_node_path);
	if (base == nullptr) {
		r_error = "base node not found";
		return false;
	}
	for (int i = 0; i < p_operations.size(); i++) {
		const Dictionary op = p_operations[i];
		const String action = String(op.get("op", String())).strip_edges().to_lower();
		const String path = _batch_relative_path(op.has("path") ? String(op["path"]) : p_node_path);
		Node *target = nullptr;
		if (action != "add") {
			target = _batch_node(p_root, path);
			if (target == nullptr) {
				r_error = "node not found: " + path;
				r_failed_index = i;
				return false;
			}
		}
		if (action == "set") {
			if (!op.has("property") || String(op["property"]).strip_edges().is_empty()) {
				r_error = "set needs a property name";
				r_failed_index = i;
				return false;
			}
			const StringName property = String(op["property"]).strip_edges();
			PropertyInfo info;
			if (!_batch_property(target, property, info)) {
				r_error = "property not found: " + String(property);
				r_failed_index = i;
				return false;
			}
			Variant value;
			String expected;
			if (!_coerce_batch_property(op.get("value", Variant()), info, p_ctx, value, expected)) {
				r_error = "property value does not match " + String(property) + " (" + expected + ")";
				r_failed_index = i;
				return false;
			}
			bool valid = false;
			target->set(property, value, &valid);
			if (!valid) {
				r_error = "could not set property: " + String(property);
				r_failed_index = i;
				return false;
			}
			r_applied++;
			continue;
		}
		if (action == "add") {
			const String type = String(op.get("type", String())).strip_edges();
			const String name = String(op.get("name", String())).strip_edges();
			if (type.is_empty() || name.is_empty()) {
				r_error = "add needs type and name";
				r_failed_index = i;
				return false;
			}
			if (!ClassDB::can_instantiate(type) || !ClassDB::is_parent_class(type, StringName("Node"))) {
				r_error = "unknown node type: " + type;
				r_failed_index = i;
				return false;
			}
			Object *created = ClassDB::instantiate(type);
			Node *child = Object::cast_to<Node>(created);
			if (child == nullptr) {
				if (created != nullptr) {
					memdelete(created);
				}
				r_error = "unknown node type: " + type;
				r_failed_index = i;
				return false;
			}
			const String parent_path = _batch_relative_path(op.has("parent") ? String(op["parent"]) : path);
			Node *parent = _batch_node(p_root, parent_path);
			if (parent == nullptr) {
				memdelete(child);
				r_error = "parent node not found: " + parent_path;
				r_failed_index = i;
				return false;
			}
			if (parent->get_node_or_null(NodePath(name)) != nullptr) {
				memdelete(child);
				r_error = "node already exists: " + name;
				r_failed_index = i;
				return false;
			}
			child->set_name(name);
			parent->add_child(child);
			child->set_owner(p_root);
			r_applied++;
			continue;
		}
		if (action == "remove") {
			if (target == p_root) {
				r_error = "cannot remove the scene root";
				r_failed_index = i;
				return false;
			}
			Node *parent = target->get_parent();
			if (parent == nullptr) {
				r_error = "node has no parent";
				r_failed_index = i;
				return false;
			}
			parent->remove_child(target);
			memdelete(target);
			r_applied++;
			continue;
		}
		if (action == "rename") {
			const String name = String(op.get("name", String())).strip_edges();
			if (name.is_empty()) {
				r_error = "rename needs a name";
				r_failed_index = i;
				return false;
			}
			Node *parent = target->get_parent();
			if (parent != nullptr) {
				Node *existing = parent->get_node_or_null(NodePath(name));
				if (existing != nullptr && existing != target) {
					r_error = "node already exists: " + name;
					r_failed_index = i;
					return false;
				}
			}
			target->set_name(name);
			r_applied++;
			continue;
		}
		if (action == "move") {
			if (target == p_root) {
				r_error = "cannot move the scene root";
				r_failed_index = i;
				return false;
			}
			const String parent_path = _batch_relative_path(op.has("parent") ? String(op["parent"]) : String("."));
			Node *parent = _batch_node(p_root, parent_path);
			if (parent == nullptr) {
				r_error = "parent node not found: " + parent_path;
				r_failed_index = i;
				return false;
			}
			if (parent == target || target->is_ancestor_of(parent)) {
				r_error = "cannot move a node under itself";
				r_failed_index = i;
				return false;
			}
			if (parent->get_node_or_null(NodePath(target->get_name())) != nullptr) {
				r_error = "node already exists: " + String(target->get_name());
				r_failed_index = i;
				return false;
			}
			Node *old_parent = target->get_parent();
			if (old_parent == nullptr) {
				r_error = "node has no parent";
				r_failed_index = i;
				return false;
			}
			old_parent->remove_child(target);
			parent->add_child(target);
			target->set_owner(p_root);
			r_applied++;
			continue;
		}
		r_error = "unknown node operation: " + action;
		r_failed_index = i;
		return false;
	}
	return true;
}


// The atomic two-phase branch uses this. The streaming branch below keeps its
// original inline flow so per-scene failure accounting stays identical to G64;
// operation semantics must be kept in sync when either side changes.
bool _prepare_scene_batch(const String &p_kind, const String &p_node_path, const Array &p_operations,
		const String &p_path, ToolContext *p_ctx, Dictionary &r_result, Ref<PackedScene> &r_output) {
	Ref<PackedScene> packed = ResourceLoader::load(p_path);
	if (packed.is_null()) {
		r_result["ok"] = false;
		r_result["error"] = "could not load scene";
		return false;
	}
	Node *root = packed->instantiate(PackedScene::GEN_EDIT_STATE_INSTANCE);
	if (root == nullptr) {
		r_result["ok"] = false;
		r_result["error"] = "could not instantiate scene";
		return false;
	}
	Node *target = root->get_node_or_null(NodePath(p_node_path));
	if (target == nullptr) {
		r_result["ok"] = false;
		r_result["error"] = "node not found";
		memdelete(root);
		return false;
	}
	r_result["node_class"] = target->get_class();

	int applied = 0;
	String apply_error;
	if (p_kind == "node") {
		int failed_index = -1;
		if (!_apply_node_batch(root, p_node_path, p_operations, p_ctx, applied, apply_error, failed_index)) {
			r_result["failed_index"] = failed_index;
		}
	} else if (p_kind == "tilemap") {
		TileMapLayer *layer = Object::cast_to<TileMapLayer>(target);
		if (layer == nullptr) {
			apply_error = "target is not a TileMapLayer";
		} else {
			for (int op_index = 0; op_index < p_operations.size() && apply_error.is_empty(); op_index++) {
				const Dictionary op = p_operations[op_index];
				const String action = String(op.get("op", String())).strip_edges().to_lower();
				if (action == "clear") {
					layer->clear();
					applied++;
					continue;
				}
				Vector2i cell;
				_read_int_pair(op.get("cell", Variant()), cell);
				if (action == "erase") {
					layer->erase_cell(cell);
					applied++;
				} else {
					const int source_id = int(op.get("source_id", -1));
					const Array atlas = op.get("atlas", Array());
					Vector2i atlas_coords(-1, -1);
					if (atlas.size() == 2) {
						atlas_coords = Vector2i(int(atlas[0]), int(atlas[1]));
					}
					layer->set_cell(cell, source_id, atlas_coords, int(op.get("alternative", 0)));
					applied++;
				}
			}
		}
	} else {
		GridMap *grid = Object::cast_to<GridMap>(target);
		if (grid == nullptr) {
			apply_error = "target is not a GridMap";
		} else {
			for (int op_index = 0; op_index < p_operations.size() && apply_error.is_empty(); op_index++) {
				const Dictionary op = p_operations[op_index];
				const String action = String(op.get("op", String())).strip_edges().to_lower();
				if (action == "clear") {
					grid->clear();
					applied++;
					continue;
				}
				Vector3i cell;
				_read_int_triple(op.get("cell", Variant()), cell);
				if (action == "erase") {
					grid->set_cell_item(cell, GridMap::INVALID_CELL_ITEM);
					applied++;
				} else {
					grid->set_cell_item(cell, int(op.get("item", GridMap::INVALID_CELL_ITEM)), int(op.get("orientation", 0)));
					applied++;
				}
			}
		}
	}
	if (!apply_error.is_empty()) {
		r_result["ok"] = false;
		r_result["error"] = apply_error;
		memdelete(root);
		return false;
	}
	r_result["applied"] = applied;

	Ref<PackedScene> output;
	output.instantiate();
	const Error pack_error = output->pack(root);
	if (pack_error != OK) {
		r_result["ok"] = false;
		r_result["error"] = "could not repack the scene";
		r_result["pack_error"] = int(pack_error);
		memdelete(root);
		return false;
	}
	memdelete(root);
	r_result["ok"] = true;
	r_output = output;
	return true;
}

} // namespace

ToolResult scene_batch_apply(ToolContext &p_ctx) {
	const String kind = String(p_ctx.args.get("kind", "tilemap")).strip_edges().to_lower();
	if (kind != "tilemap" && kind != "gridmap" && kind != "node") {
		Dictionary data;
		data["param"] = "kind";
		data["got"] = kind;
		Array supported;
		supported.push_back("tilemap");
		supported.push_back("gridmap");
		supported.push_back("node");
		data["supported"] = supported;
		return ToolResult::failure("invalid_params", "scene.mutate kind must be tilemap, gridmap or node", data);
	}
	const String node_path = String(p_ctx.args.get("node", String())).strip_edges();
	if (node_path.is_empty()) {
		Dictionary data;
		data["param"] = "node";
		data["expected"] = "node path inside each scene";
		return ToolResult::failure("invalid_params", "scene.mutate needs a node path", data);
	}

	Array scenes;
	if (p_ctx.args.get("scenes", Variant()).get_type() != Variant::ARRAY) {
		Dictionary data;
		data["param"] = "scenes";
		data["expected"] = "array of res:// scene paths";
		return ToolResult::failure("invalid_params", "scenes must be an array", data);
	}
	scenes = p_ctx.args["scenes"];
	if (scenes.is_empty() || scenes.size() > 32) {
		Dictionary data;
		data["param"] = "scenes";
		data["count"] = scenes.size();
		data["expected"] = "1..32 scenes";
		return ToolResult::failure("invalid_params", "scene.mutate needs 1..32 scenes", data);
	}

	if (p_ctx.args.get("operations", Variant()).get_type() != Variant::ARRAY) {
		Dictionary data;
		data["param"] = "operations";
		data["expected"] = "array of {op, cell?, ...} objects";
		return ToolResult::failure("invalid_params", "operations must be an array", data);
	}
	const Array operations = p_ctx.args["operations"];
	if (operations.is_empty() || operations.size() > 512) {
		Dictionary data;
		data["param"] = "operations";
		data["count"] = operations.size();
		data["expected"] = "1..512 operations";
		return ToolResult::failure("invalid_params", "scene.mutate needs 1..512 operations", data);
	}
	for (int i = 0; i < operations.size(); i++) {
		if (operations[i].get_type() != Variant::DICTIONARY) {
			Dictionary data;
			data["param"] = "operations";
			data["index"] = i;
			data["expected"] = "object";
			return ToolResult::failure("invalid_params", "each operation must be an object", data);
		}
		const Dictionary op = operations[i];
		const String action = String(op.get("op", String())).strip_edges().to_lower();
		if (kind == "node") {
			if (action != "set" && action != "add" && action != "remove" && action != "rename" && action != "move") {
				Dictionary data;
				data["param"] = "operations";
				data["index"] = i;
				data["got"] = action;
				Array supported;
				supported.push_back("set");
				supported.push_back("add");
				supported.push_back("remove");
				supported.push_back("rename");
				supported.push_back("move");
				data["supported"] = supported;
				return ToolResult::failure("invalid_params", "unknown scene.mutate node operation", data);
			}
			continue;
		}
		if (action != "set" && action != "erase" && action != "clear") {
			Dictionary data;
			data["param"] = "operations";
			data["index"] = i;
			data["got"] = action;
			Array supported;
			supported.push_back("set");
			supported.push_back("erase");
			supported.push_back("clear");
			data["supported"] = supported;
			return ToolResult::failure("invalid_params", "unknown scene.mutate operation", data);
		}
		if (action == "clear") {
			continue;
		}
		if (kind == "tilemap") {
			Vector2i cell;
			if (!_read_int_pair(op.get("cell", Variant()), cell)) {
				Dictionary data;
				data["param"] = "operations";
				data["index"] = i;
				data["expected"] = "cell: [x, y]";
				return ToolResult::failure("invalid_params", "tilemap operation needs a [x, y] cell", data);
			}
		} else {
			Vector3i cell;
			if (!_read_int_triple(op.get("cell", Variant()), cell)) {
				Dictionary data;
				data["param"] = "operations";
				data["index"] = i;
				data["expected"] = "cell: [x, y, z]";
				return ToolResult::failure("invalid_params", "gridmap operation needs a [x, y, z] cell", data);
			}
		}
	}

	const bool save = bool(p_ctx.args.get("save", true));
	const bool atomic = bool(p_ctx.args.get("atomic", false));
	if (!p_ctx.dry_run && save && !p_ctx.confirmed) {
		Dictionary data;
		data["scene_count"] = scenes.size();
		data["atomic"] = atomic;
		data["confirm_request"] = vformat("write %d scene(s) across the project", scenes.size());
		data["fix"] = "retry with the confirm_token returned by this response";
		return ToolResult::failure("confirmation_required", "cross-scene writes require confirmation", data);
	}
	if (atomic) {
		Array results;
		Vector<String> paths;
		Vector<Ref<PackedScene>> outputs;
		Vector<PackedByteArray> originals;
		int applied_count = 0;
		int failed_count = 0;
		String failure_path;

		// Phase 1: load, mutate and repack every scene in memory. Nothing is
		// written until every scene has prepared successfully.
		for (int i = 0; i < scenes.size(); i++) {
			Dictionary result;
			result["path"] = scenes[i];
			if (scenes[i].get_type() != Variant::STRING) {
				result["ok"] = false;
				result["error"] = "scene path is not a string";
				results.push_back(result);
				failed_count++;
				failure_path = String(scenes[i]);
				break;
			}
			const String path = String(scenes[i]).strip_edges();
			result["path"] = path;
			if (!path.begins_with("res://") || !path.ends_with(".tscn") || path.contains("..")) {
				result["ok"] = false;
				result["error"] = "scene path must be a res:// .tscn path without '..'";
				results.push_back(result);
				failed_count++;
				failure_path = path;
				break;
			}
			Error read_error = OK;
			const PackedByteArray original = FileAccess::get_file_as_bytes(path, &read_error);
			if (read_error != OK) {
				result["ok"] = false;
				result["error"] = "could not read the original scene for rollback";
				result["read_error"] = int(read_error);
				results.push_back(result);
				failed_count++;
				failure_path = path;
				break;
			}
			Ref<PackedScene> output;
			if (!_prepare_scene_batch(kind, node_path, operations, path, &p_ctx, result, output)) {
				results.push_back(result);
				failed_count++;
				failure_path = path;
				break;
			}
			applied_count += int(result.get("applied", 0));
			paths.push_back(path);
			outputs.push_back(output);
			originals.push_back(original);
			result["prepared"] = true;
			results.push_back(result);
		}

		Dictionary data;
		data["kind"] = kind;
		data["node"] = node_path;
		data["scene_count"] = scenes.size();
		data["applied_count"] = applied_count;
		data["failed_count"] = failed_count;
		data["save"] = save;
		data["dry_run"] = p_ctx.dry_run;
		data["atomic"] = true;

		if (failed_count > 0) {
			data["scenes"] = results;
			data["prepared_count"] = outputs.size();
			data["saved_count"] = 0;
			data["committed"] = false;
			data["rolled_back"] = false;
			data["failure_path"] = failure_path;
			data["undo_note"] = "nothing was written: the atomic batch failed during preparation";
			return ToolResult::success(data);
		}
		if (p_ctx.dry_run || !save) {
			data["scenes"] = results;
			data["prepared_count"] = outputs.size();
			data["saved_count"] = 0;
			data["committed"] = false;
			data["would_commit"] = true;
			data["undo_note"] = "dry run or save=false: all scenes prepared in memory, no file was written";
			return ToolResult::success(data);
		}

		// Phase 2: commit. If a save fails, restore every file already written
		// from the bytes captured before phase 1.
		int saved_count = 0;
		Vector<int> saved_indices;
		bool commit_failed = false;
		int failed_index = -1;
		Error commit_error = OK;
		for (int i = 0; i < outputs.size(); i++) {
			const Error save_error = ResourceSaver::save(outputs[i], paths[i]);
			if (save_error != OK) {
				commit_failed = true;
				failed_index = i;
				commit_error = save_error;
				Dictionary result = results[i];
				result["ok"] = false;
				result["saved"] = false;
				result["save_error"] = int(save_error);
				result["error"] = "could not save the scene";
				results[i] = result;
				break;
			}
			saved_count++;
			saved_indices.push_back(i);
			Dictionary result = results[i];
			result["saved"] = true;
			results[i] = result;
		}

		if (commit_failed) {
			Array rollback_failed;
			for (int i = 0; i < saved_indices.size(); i++) {
				const int index = saved_indices[i];
				Ref<FileAccess> file = FileAccess::open(paths[index], FileAccess::WRITE);
				if (file.is_null()) {
					rollback_failed.push_back(paths[index]);
					continue;
				}
				file->store_buffer(originals[index]);
				file->flush();
				const Error flush_error = file->get_error();
				if (flush_error != OK) {
					rollback_failed.push_back(paths[index]);
				}
			}
			for (int i = 0; i < results.size(); i++) {
				Dictionary result = results[i];
				if (i == failed_index) {
					result["rolled_back"] = i < saved_indices.size();
				} else if (i >= saved_indices.size()) {
					result["saved"] = false;
					result["error"] = "not saved because the atomic batch rolled back";
				} else {
					result["rolled_back"] = true;
				}
				results[i] = result;
			}
			data["scenes"] = results;
			data["prepared_count"] = outputs.size();
			data["saved_count"] = 0;
			data["saved_before_rollback"] = saved_indices.size();
			data["committed"] = false;
			data["rolled_back"] = rollback_failed.is_empty();
			data["rollback_failed"] = rollback_failed;
			data["commit_error"] = int(commit_error);
			data["undo_note"] = rollback_failed.is_empty()
					? "all scenes were restored to their original bytes"
					: "rollback was incomplete; inspect rollback_failed before retrying";
			return ToolResult::success(data);
		}

		data["scenes"] = results;
		data["prepared_count"] = outputs.size();
		data["saved_count"] = saved_count;
		data["committed"] = true;
		data["undo_note"] = "atomic cross-scene commit; editor undo is not available across scenes";
		return ToolResult::success(data);
	}

	Array results;
	int applied_count = 0;
	int saved_count = 0;
	int failed_count = 0;
	for (int i = 0; i < scenes.size(); i++) {
		Dictionary result;
		result["path"] = scenes[i];
		if (scenes[i].get_type() != Variant::STRING) {
			result["ok"] = false;
			result["error"] = "scene path is not a string";
			results.push_back(result);
			failed_count++;
			continue;
		}
		const String path = String(scenes[i]).strip_edges();
		result["path"] = path;
		if (!path.begins_with("res://") || !path.ends_with(".tscn") || path.contains("..")) {
			result["ok"] = false;
			result["error"] = "scene path must be a res:// .tscn path without '..'";
			results.push_back(result);
			failed_count++;
			continue;
		}
		Ref<PackedScene> packed = ResourceLoader::load(path);
		if (packed.is_null()) {
			result["ok"] = false;
			result["error"] = "could not load scene";
			results.push_back(result);
			failed_count++;
			continue;
		}
		Node *root = packed->instantiate(PackedScene::GEN_EDIT_STATE_INSTANCE);
		if (root == nullptr) {
			result["ok"] = false;
			result["error"] = "could not instantiate scene";
			results.push_back(result);
			failed_count++;
			continue;
		}
		Node *target = root->get_node_or_null(NodePath(node_path));
		if (target == nullptr) {
			result["ok"] = false;
			result["error"] = "node not found";
			memdelete(root);
			results.push_back(result);
			failed_count++;
			continue;
		}
		result["node_class"] = target->get_class();

		int applied = 0;
		String apply_error;
		if (kind == "node") {
			int failed_index = -1;
			if (!_apply_node_batch(root, node_path, operations, &p_ctx, applied, apply_error, failed_index)) {
				result["failed_index"] = failed_index;
			}
		} else if (kind == "tilemap") {
			TileMapLayer *layer = Object::cast_to<TileMapLayer>(target);
			if (layer == nullptr) {
				apply_error = "target is not a TileMapLayer";
			} else {
				for (int op_index = 0; op_index < operations.size() && apply_error.is_empty(); op_index++) {
					const Dictionary op = operations[op_index];
					const String action = String(op.get("op", String())).strip_edges().to_lower();
					if (action == "clear") {
						layer->clear();
						applied++;
						continue;
					}
					Vector2i cell;
					_read_int_pair(op.get("cell", Variant()), cell);
					if (action == "erase") {
						layer->erase_cell(cell);
						applied++;
					} else {
						const int source_id = int(op.get("source_id", -1));
						const Array atlas = op.get("atlas", Array());
						Vector2i atlas_coords(-1, -1);
						if (atlas.size() == 2) {
							atlas_coords = Vector2i(int(atlas[0]), int(atlas[1]));
						}
						layer->set_cell(cell, source_id, atlas_coords, int(op.get("alternative", 0)));
						applied++;
					}
				}
			}
		} else {
			GridMap *grid = Object::cast_to<GridMap>(target);
			if (grid == nullptr) {
				apply_error = "target is not a GridMap";
			} else {
				for (int op_index = 0; op_index < operations.size() && apply_error.is_empty(); op_index++) {
					const Dictionary op = operations[op_index];
					const String action = String(op.get("op", String())).strip_edges().to_lower();
					if (action == "clear") {
						grid->clear();
						applied++;
						continue;
					}
					Vector3i cell;
					_read_int_triple(op.get("cell", Variant()), cell);
					if (action == "erase") {
						grid->set_cell_item(cell, GridMap::INVALID_CELL_ITEM);
						applied++;
					} else {
						grid->set_cell_item(cell, int(op.get("item", GridMap::INVALID_CELL_ITEM)), int(op.get("orientation", 0)));
						applied++;
					}
				}
			}
		}
		if (!apply_error.is_empty()) {
			result["ok"] = false;
			result["error"] = apply_error;
			memdelete(root);
			results.push_back(result);
			failed_count++;
			continue;
		}
		result["applied"] = applied;
		applied_count += applied;
		if (!p_ctx.dry_run && save) {
			Ref<PackedScene> output;
			output.instantiate();
			const Error pack_error = output->pack(root);
			if (pack_error != OK) {
				result["ok"] = false;
				result["error"] = "could not repack the scene";
				result["pack_error"] = int(pack_error);
				memdelete(root);
				results.push_back(result);
				failed_count++;
				continue;
			}
			const Error save_error = ResourceSaver::save(output, path);
			result["saved"] = save_error == OK;
			result["save_error"] = int(save_error);
			if (save_error != OK) {
				result["ok"] = false;
				result["error"] = "could not save the scene";
				memdelete(root);
				results.push_back(result);
				failed_count++;
				continue;
			}
			saved_count++;
		}
		result["ok"] = true;
		memdelete(root);
		results.push_back(result);
	}

	Dictionary data;
	data["kind"] = kind;
	data["node"] = node_path;
	data["scenes"] = results;
	data["scene_count"] = scenes.size();
	data["applied_count"] = applied_count;
	data["failed_count"] = failed_count;
	data["saved_count"] = saved_count;
	data["save"] = save;
	data["dry_run"] = p_ctx.dry_run;
	data["atomic"] = false;
	data["undo_note"] = "cross-scene batches save each scene independently; undo is not available across scenes";
	return ToolResult::success(data);
}

} // namespace agent
