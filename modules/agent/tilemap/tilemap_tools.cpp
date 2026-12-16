#include "tilemap/tilemap_tools.h"

#include <climits>
#include <cmath>

#include "agent_host.h"
#include "core/errors.h"
#include "core/io/resource_loader.h"
#include "core/io/resource_saver.h"
#include "core/math/math_funcs.h"
#include "core/math/random_number_generator.h"
#include "core/object/undo_redo.h"
#include "core/variant/typed_array.h"
#include "modules/gridmap/grid_map.h"
#include "modules/tilemap/tile_map.h"
#include "modules/tilemap/tile_map_layer.h"
#include "modules/tilemap/tile_set.h"
#include "scene/resources/3d/mesh_library.h"
#include "scene/resources/3d/primitive_meshes.h"
#include "scene/resources/placeholder_textures.h"

#ifdef TOOLS_ENABLED
#include "editor/editor_interface.h"
#include "editor/editor_undo_redo_manager.h"
#endif

namespace agent {

namespace {

constexpr int kMaxQueryCells = 4096;
constexpr int kMaxOperationCells = 4096;
constexpr int kMaxOperations = 256;
constexpr int kMaxTileSetSources = 64;
constexpr int kMaxTilesPerSource = 128;
constexpr int kMaxLibraryItems = 64;
constexpr int kMaxAbsCoord = 1000000;

struct SceneNodeRef {
	Node *root = nullptr;
	Node *node = nullptr;
};

#ifdef TOOLS_ENABLED
struct TilemapRef {
	SceneNodeRef scene;
	TileMapLayer *layer_node = nullptr;
	TileMap *tilemap = nullptr;
};

struct GridmapRef {
	SceneNodeRef scene;
	GridMap *gridmap = nullptr;
};

struct TileChange {
	int target_index = 0;
	int layer = 0;
	Vector2i coords;
	int old_source = -1;
	Vector2i old_atlas = Vector2i(-1, -1);
	int old_alternative = 0;
	int new_source = -1;
	Vector2i new_atlas = Vector2i(-1, -1);
	int new_alternative = 0;
};

struct GridChange {
	int target_index = 0;
	Vector3i coords;
	int old_item = -1;
	int old_orientation = 0;
	int new_item = -1;
	int new_orientation = 0;
};
#endif

static ToolResult invalid_params(const String &p_message, const Dictionary &p_data = Dictionary()) {
	return ToolResult::failure("invalid_params", p_message, p_data);
}

static bool read_vec2i_value(const Variant &p_value, Vector2i &r_out) {
	if (p_value.get_type() != Variant::ARRAY) {
		return false;
	}
	const Array array = p_value;
	if (array.size() != 2) {
		return false;
	}
	r_out = Vector2i(int(array[0]), int(array[1]));
	return true;
}

static bool read_transform3d_value(const Variant &p_value, Transform3D &r_out) {
	if (p_value.get_type() != Variant::ARRAY) {
		return false;
	}
	const Array array = p_value;
	if (array.size() != 12) {
		return false;
	}
	r_out = Transform3D(
			double(array[0]), double(array[1]), double(array[2]),
			double(array[3]), double(array[4]), double(array[5]),
			double(array[6]), double(array[7]), double(array[8]),
			double(array[9]), double(array[10]), double(array[11]));
	return true;
}

static ToolResult load_resource_for_write(const String &p_path, const String &p_type, Ref<Resource> &r_resource) {
	const String path = p_path.strip_edges();
	if (!path.begins_with("res://") || path.contains("..")) {
		return invalid_params("path must be a res:// resource path");
	}
	if (ResourceLoader::exists(path, p_type)) {
		r_resource = ResourceLoader::load(path, p_type);
		if (r_resource.is_null()) {
			Dictionary data;
			data["path"] = path;
			data["type"] = p_type;
			return ToolResult::failure("load_failed", "resource could not be loaded", data);
		}
		return ToolResult::success(Dictionary());
	}
	Dictionary data;
	data["path"] = path;
	data["type"] = p_type;
	return ToolResult::failure("not_found", "resource does not exist", data);
}

static Dictionary param_error_data(const String &p_param, const Variant &p_expected = Variant(),
		const Variant &p_got = Variant(), const String &p_fix = String()) {
	Dictionary data;
	data["param"] = p_param;
	if (p_expected.get_type() != Variant::NIL) {
		data["expected"] = p_expected;
	}
	if (p_got.get_type() != Variant::NIL) {
		data["got"] = p_got;
	}
	if (!p_fix.is_empty()) {
		data["fix"] = p_fix;
	}
	return data;
}

static bool read_number(const Variant &p_value, double &r_out) {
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

static bool read_int(const Variant &p_value, int &r_out) {
	double value = 0.0;
	if (!read_number(p_value, value) || value != Math::floor(value) ||
			value < double(INT32_MIN) || value > double(INT32_MAX)) {
		return false;
	}
	r_out = int(value);
	return true;
}

static bool read_int_field(const Dictionary &p_dict, const String &p_key, int &r_out) {
	return p_dict.has(p_key) && read_int(p_dict[p_key], r_out);
}

static bool read_float(const Variant &p_value, double &r_out) {
	if (p_value.get_type() != Variant::FLOAT && p_value.get_type() != Variant::INT) {
		return false;
	}
	r_out = double(p_value);
	return true;
}

static bool read_bool_field(const Dictionary &p_dict, const String &p_key, bool &r_out) {
	if (!p_dict.has(p_key) || p_dict[p_key].get_type() != Variant::BOOL) {
		return false;
	}
	r_out = bool(p_dict[p_key]);
	return true;
}

static bool read_vec2_array(const Variant &p_value, Vector<Vector2> &r_out) {
	if (p_value.get_type() != Variant::ARRAY) {
		return false;
	}
	const Array points = p_value;
	if (points.size() < 3 || points.size() > 1024) {
		return false;
	}
	r_out.clear();
	for (int i = 0; i < points.size(); i++) {
		if (points[i].get_type() != Variant::ARRAY) {
			return false;
		}
		const Array pair = points[i];
		if (pair.size() != 2) {
			return false;
		}
		double x = 0.0;
		double y = 0.0;
		if (!read_float(pair[0], x) || !read_float(pair[1], y)) {
			return false;
		}
		r_out.push_back(Vector2(x, y));
	}
	return true;
}

static bool read_color_value(const Variant &p_value, Color &r_out) {
	if (p_value.get_type() == Variant::STRING) {
		const String text = String(p_value).strip_edges();
		if (!Color::html_is_valid(text)) {
			return false;
		}
		r_out = Color::html(text);
		return true;
	}
	if (p_value.get_type() == Variant::ARRAY) {
		const Array values = p_value;
		if (values.size() != 3 && values.size() != 4) {
			return false;
		}
		double rgba[4] = { 0.0, 0.0, 0.0, 1.0 };
		for (int i = 0; i < values.size(); i++) {
			if (!read_float(values[i], rgba[i])) {
				return false;
			}
		}
		r_out = Color(rgba[0], rgba[1], rgba[2], rgba[3]);
		return true;
	}
	return false;
}

static bool read_int_array(const Variant &p_value, int p_count, int *r_out) {
	if (p_value.get_type() != Variant::ARRAY) {
		return false;
	}
	const Array values = p_value;
	if (values.size() != p_count) {
		return false;
	}
	for (int i = 0; i < p_count; i++) {
		if (!read_int(values[i], r_out[i])) {
			return false;
		}
	}
	return true;
}

static Array vec2i_array(const Vector2i &p_value) {
	Array out;
	out.push_back(p_value.x);
	out.push_back(p_value.y);
	return out;
}

static Array vec3_array(const Vector3 &p_value) {
	Array out;
	out.push_back(p_value.x);
	out.push_back(p_value.y);
	out.push_back(p_value.z);
	return out;
}

static String node_logical_path(Node *p_root, Node *p_node) {
	if (p_root == nullptr || p_node == nullptr) {
		return String();
	}
	const String root_logical = "/root/" + String(p_root->get_name());
	if (p_node == p_root) {
		return root_logical;
	}
	const String relative = String(p_root->get_path_to(p_node));
	return relative.is_empty() ? root_logical : root_logical + "/" + relative;
}

static Node *resolve_scene_node(Node *p_root, const String &p_path) {
	if (p_root == nullptr) {
		return nullptr;
	}
	String path = p_path.strip_edges();
	const String root_logical = "/root/" + String(p_root->get_name());
	if (path.is_empty() || path == "." || path == String(p_root->get_name()) || path == root_logical) {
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
	if (path.is_empty()) {
		return p_root;
	}
	return p_root->get_node_or_null(NodePath(path));
}

static bool resolve_scene_node_arg(ToolContext &p_ctx, SceneNodeRef &r_ref, ToolResult &r_failure) {
#ifdef TOOLS_ENABLED
	EditorInterface *editor = EditorInterface::get_singleton();
	if (!p_ctx.host->is_editor() || editor == nullptr) {
		r_failure = ToolResult::failure("precondition_failed", "tilemap and gridmap tools are only available in the editor process");
		return false;
	}
	r_ref.root = editor->get_edited_scene_root();
	if (r_ref.root == nullptr) {
		Dictionary data;
		data["fix"] = "open a scene in the editor before calling tilemap or gridmap tools";
		r_failure = ToolResult::failure("precondition_failed", "there is no edited scene", data);
		return false;
	}
	if (!p_ctx.args.has("node") || p_ctx.args["node"].get_type() != Variant::STRING) {
		r_failure = invalid_params("node must be a logical node path string");
		return false;
	}
	const String path = String(p_ctx.args["node"]);
	r_ref.node = resolve_scene_node(r_ref.root, path);
	if (r_ref.node == nullptr) {
		Dictionary data = param_error_data("node", "logical node path", path,
				"use a path such as /root/Main/TileMapLayer");
		r_failure = ToolResult::failure("not_found", "node was not found in the edited scene", data);
		return false;
	}
	return true;
#else
	r_failure = ToolResult::failure("unsupported", "tilemap and gridmap tools are only available in an editor build");
	return false;
#endif
}

#ifdef TOOLS_ENABLED
static bool parse_tilemap(ToolContext &p_ctx, TilemapRef &r_ref, ToolResult &r_failure) {
	if (!resolve_scene_node_arg(p_ctx, r_ref.scene, r_failure)) {
		return false;
	}
	r_ref.layer_node = Object::cast_to<TileMapLayer>(r_ref.scene.node);
	r_ref.tilemap = Object::cast_to<TileMap>(r_ref.scene.node);
	if (r_ref.layer_node == nullptr && r_ref.tilemap == nullptr) {
		Dictionary data = param_error_data("node", "TileMap or TileMapLayer", r_ref.scene.node->get_class(),
				"pass a TileMapLayer (recommended) or a TileMap node");
		data["path"] = node_logical_path(r_ref.scene.root, r_ref.scene.node);
		r_failure = invalid_params("node is not a TileMap or TileMapLayer", data);
		return false;
	}
	return true;
}

static bool parse_gridmap(ToolContext &p_ctx, GridmapRef &r_ref, ToolResult &r_failure) {
	if (!resolve_scene_node_arg(p_ctx, r_ref.scene, r_failure)) {
		return false;
	}
	r_ref.gridmap = Object::cast_to<GridMap>(r_ref.scene.node);
	if (r_ref.gridmap == nullptr) {
		Dictionary data = param_error_data("node", "GridMap", r_ref.scene.node->get_class(),
				"pass a GridMap node");
		data["path"] = node_logical_path(r_ref.scene.root, r_ref.scene.node);
		r_failure = invalid_params("node is not a GridMap", data);
		return false;
	}
	return true;
}

static bool resolve_target_scene_node(ToolContext &p_ctx, const String &p_path, SceneNodeRef &r_ref, ToolResult &r_failure) {
	EditorInterface *editor = EditorInterface::get_singleton();
	if (!p_ctx.host->is_editor() || editor == nullptr) {
		r_failure = ToolResult::failure("precondition_failed", "tilemap and gridmap tools are only available in the editor process");
		return false;
	}
	r_ref.root = editor->get_edited_scene_root();
	if (r_ref.root == nullptr) {
		Dictionary data;
		data["fix"] = "open a scene in the editor before calling tilemap or gridmap tools";
		r_failure = ToolResult::failure("precondition_failed", "there is no edited scene", data);
		return false;
	}
	r_ref.node = resolve_scene_node(r_ref.root, p_path);
	if (r_ref.node == nullptr) {
		Dictionary data = param_error_data("nodes", "logical node path", p_path,
				"use paths such as /root/Main/TileMapLayer");
		r_failure = ToolResult::failure("not_found", "node was not found in the edited scene", data);
		return false;
	}
	return true;
}

static bool parse_tilemap_target(ToolContext &p_ctx, const String &p_path, TilemapRef &r_ref, ToolResult &r_failure) {
	if (!resolve_target_scene_node(p_ctx, p_path, r_ref.scene, r_failure)) {
		return false;
	}
	r_ref.layer_node = Object::cast_to<TileMapLayer>(r_ref.scene.node);
	r_ref.tilemap = Object::cast_to<TileMap>(r_ref.scene.node);
	if (r_ref.layer_node == nullptr && r_ref.tilemap == nullptr) {
		Dictionary data = param_error_data("nodes", "TileMap or TileMapLayer", r_ref.scene.node->get_class(),
				"pass TileMapLayer (recommended) or TileMap nodes");
		data["path"] = p_path;
		r_failure = invalid_params("node is not a TileMap or TileMapLayer", data);
		return false;
	}
	return true;
}

static bool parse_gridmap_target(ToolContext &p_ctx, const String &p_path, GridmapRef &r_ref, ToolResult &r_failure) {
	if (!resolve_target_scene_node(p_ctx, p_path, r_ref.scene, r_failure)) {
		return false;
	}
	r_ref.gridmap = Object::cast_to<GridMap>(r_ref.scene.node);
	if (r_ref.gridmap == nullptr) {
		Dictionary data = param_error_data("nodes", "GridMap", r_ref.scene.node->get_class(),
				"pass GridMap nodes");
		data["path"] = p_path;
		r_failure = invalid_params("node is not a GridMap", data);
		return false;
	}
	return true;
}

static bool resolve_tilemap_targets(ToolContext &p_ctx, Vector<TilemapRef> &r_targets, ToolResult &r_failure) {
	if (p_ctx.args.has("nodes")) {
		if (p_ctx.args["nodes"].get_type() != Variant::ARRAY) {
			r_failure = invalid_params("nodes must be an array of logical node paths", param_error_data("nodes", "array of strings", Variant()));
			return false;
		}
		const Array raw = p_ctx.args["nodes"];
		if (raw.is_empty() || raw.size() > 16) {
			r_failure = invalid_params("nodes must contain 1..16 paths", param_error_data("nodes", "array length 1..16", raw.size()));
			return false;
		}
		for (int i = 0; i < raw.size(); i++) {
			if (raw[i].get_type() != Variant::STRING) {
				r_failure = invalid_params("nodes entries must be strings", param_error_data("nodes", "string", raw[i]));
				return false;
			}
			TilemapRef target;
			if (!parse_tilemap_target(p_ctx, String(raw[i]), target, r_failure)) {
				return false;
			}
			r_targets.push_back(target);
		}
		return true;
	}
	TilemapRef target;
	if (!parse_tilemap(p_ctx, target, r_failure)) {
		return false;
	}
	r_targets.push_back(target);
	return true;
}

static bool resolve_gridmap_targets(ToolContext &p_ctx, Vector<GridmapRef> &r_targets, ToolResult &r_failure) {
	if (p_ctx.args.has("nodes")) {
		if (p_ctx.args["nodes"].get_type() != Variant::ARRAY) {
			r_failure = invalid_params("nodes must be an array of logical node paths", param_error_data("nodes", "array of strings", Variant()));
			return false;
		}
		const Array raw = p_ctx.args["nodes"];
		if (raw.is_empty() || raw.size() > 16) {
			r_failure = invalid_params("nodes must contain 1..16 paths", param_error_data("nodes", "array length 1..16", raw.size()));
			return false;
		}
		for (int i = 0; i < raw.size(); i++) {
			if (raw[i].get_type() != Variant::STRING) {
				r_failure = invalid_params("nodes entries must be strings", param_error_data("nodes", "string", raw[i]));
				return false;
			}
			GridmapRef target;
			if (!parse_gridmap_target(p_ctx, String(raw[i]), target, r_failure)) {
				return false;
			}
			r_targets.push_back(target);
		}
		return true;
	}
	GridmapRef target;
	if (!parse_gridmap(p_ctx, target, r_failure)) {
		return false;
	}
	r_targets.push_back(target);
	return true;
}

// G44: per-node batches. Each entry carries its own operations and optional
// default layer; all targets are resolved and validated before any live cell
// is touched.
static bool parse_per_node_targets(ToolContext &p_ctx, bool p_allow_layer,
		Vector<String> &r_nodes, Vector<Array> &r_operations, Vector<int> &r_layers,
		ToolResult &r_failure) {
	const Array raw = p_ctx.args["targets"];
	if (raw.is_empty() || raw.size() > 16) {
		r_failure = invalid_params("targets must contain 1..16 entries", param_error_data("targets", "array length 1..16", raw.size()));
		return false;
	}
	for (int i = 0; i < raw.size(); i++) {
		if (raw[i].get_type() != Variant::DICTIONARY) {
			r_failure = invalid_params("targets entries must be objects", param_error_data("targets", "array of objects", raw[i]));
			return false;
		}
		const Dictionary item = raw[i];
		if (!item.has("node") || item["node"].get_type() != Variant::STRING) {
			r_failure = invalid_params("targets entries require node", param_error_data("targets", "node string", item.get("node", Variant())));
			return false;
		}
		const String node = String(item["node"]).strip_edges();
		if (node.is_empty()) {
			r_failure = invalid_params("targets node must not be empty", param_error_data("targets", "non-empty node path", item["node"]));
			return false;
		}
		for (int existing = 0; existing < r_nodes.size(); existing++) {
			if (r_nodes[existing] == node) {
				r_failure = invalid_params("targets must not repeat the same node", param_error_data("targets", "unique node paths", node));
				return false;
			}
		}
		if (!item.has("operations") || item["operations"].get_type() != Variant::ARRAY) {
			r_failure = invalid_params("targets entries require operations", param_error_data("targets", "operations array", item.get("operations", Variant())));
			return false;
		}
		const Array operations = item["operations"];
		if (operations.is_empty()) {
			r_failure = invalid_params("targets operations must not be empty", param_error_data("targets", "1..256 operations", 0));
			return false;
		}
		if (operations.size() > kMaxOperations) {
			r_failure = ToolResult::failure("too_large", "too many operations for one target", param_error_data("targets", "at most 256 operations per target", operations.size()));
			return false;
		}
		int layer = 0;
		if (item.has("layer")) {
			if (!p_allow_layer) {
				r_failure = invalid_params("layer is only supported by tilemap targets", param_error_data("targets", "layer is not supported here", item["layer"]));
				return false;
			}
			if (!read_int_field(item, "layer", layer) || layer < 0) {
				r_failure = invalid_params("targets layer must be a non-negative integer", param_error_data("targets", "layer >= 0", item["layer"]));
				return false;
			}
		}
		r_nodes.push_back(node);
		r_operations.push_back(operations);
		r_layers.push_back(layer);
	}
	return true;
}

static bool resolve_layer(const TilemapRef &p_ref, int p_requested, int &r_layer, ToolResult &r_failure,
		int p_operation_index = -1) {
	if (p_ref.layer_node != nullptr) {
		if (p_requested != 0) {
			Dictionary data = param_error_data("layer", 0, p_requested,
					"TileMapLayer has exactly one layer; pass layer=0 or omit it");
			if (p_operation_index >= 0) {
				data["operation_index"] = p_operation_index;
			}
			r_failure = invalid_params("TileMapLayer only accepts layer=0", data);
			return false;
		}
		r_layer = 0;
		return true;
	}
	const int count = p_ref.tilemap->get_layers_count();
	if (p_requested < 0 || p_requested >= count) {
		Dictionary data = param_error_data("layer", "int in layer range", p_requested,
				"use a layer index returned by tilemap.query");
		data["min"] = 0;
		data["max"] = count - 1;
		if (p_operation_index >= 0) {
			data["operation_index"] = p_operation_index;
		}
		r_failure = invalid_params("layer is outside the TileMap layer range", data);
		return false;
	}
	r_layer = p_requested;
	return true;
}

static bool check_base_version(ToolContext &p_ctx, Node *p_root, ToolResult &r_failure) {
	if (!p_ctx.args.has("base_version")) {
		return true;
	}
	int base_version = 0;
	if (!read_int_field(p_ctx.args, "base_version", base_version) || base_version <= 0) {
		r_failure = invalid_params("base_version must be a positive integer");
		return false;
	}
	const uint64_t current_version = p_ctx.host->get_scene_version(p_root);
	if (uint64_t(base_version) != current_version) {
		Dictionary data;
		data["reason"] = "scene_version_mismatch";
		data["base_version"] = base_version;
		data["scene_version"] = int64_t(current_version);
		data["fix"] = "run tilemap.query or scene.query again and pass the returned scene_version";
		r_failure = ToolResult::failure("conflict", "scene changed since base_version was read", data);
		return false;
	}
	return true;
}

static Ref<TileSet> tilemap_tile_set(const TilemapRef &p_ref) {
	if (p_ref.layer_node != nullptr) {
		return p_ref.layer_node->get_tile_set();
	}
	return p_ref.tilemap->get_tileset();
}

static bool validate_tile_reference(const TilemapRef &p_ref, int p_source_id, const Vector2i &p_atlas,
		ToolResult &r_failure, int p_operation_index, const char *p_field) {
	if (p_source_id < 0) {
		return true;
	}
	const Ref<TileSet> tile_set = tilemap_tile_set(p_ref);
	if (tile_set.is_null()) {
		Dictionary data = param_error_data(p_field, "an existing TileSet source id", p_source_id,
				"assign a TileSet to the node, or pass source_id=-1 to erase the cell");
		data["operation_index"] = p_operation_index;
		r_failure = invalid_params("tilemap has no TileSet", data);
		return false;
	}
	if (!tile_set->has_source(p_source_id)) {
		Dictionary data = param_error_data(p_field, "an existing TileSet source id", p_source_id,
				"call tilemap.query with include_tileset=true and use a listed source id");
		data["operation_index"] = p_operation_index;
		r_failure = invalid_params("TileSet source does not exist", data);
		return false;
	}
	const Ref<TileSetSource> source = tile_set->get_source(p_source_id);
	if (source.is_null() || !source->has_tile(p_atlas)) {
		Dictionary data = param_error_data("atlas", "an existing atlas tile in the source", vec2i_array(p_atlas),
				"call tilemap.query with include_tileset=true and use a listed tile coordinate");
		data["operation_index"] = p_operation_index;
		r_failure = invalid_params("TileSet atlas tile does not exist", data);
		return false;
	}
	return true;
}

static bool tile_ref_from_op(const Dictionary &p_op, int &r_source_id, Vector2i &r_atlas,
		int &r_alternative, ToolResult &r_failure) {
	if (!p_op.has("source_id") || !read_int_field(p_op, "source_id", r_source_id)) {
		r_failure = invalid_params("source_id is required", param_error_data("source_id", "existing atlas source id"));
		return false;
	}
	if (!p_op.has("atlas") || !read_vec2i_value(p_op["atlas"], r_atlas)) {
		r_failure = invalid_params("atlas must be [x, y]", param_error_data("atlas", "[int, int]"));
		return false;
	}
	r_alternative = p_op.has("alternative") ? int(p_op["alternative"]) : 0;
	if (r_alternative < 0) {
		r_failure = invalid_params("alternative must be non-negative", param_error_data("alternative", ">= 0"));
		return false;
	}
	return true;
}

static TileSetAtlasSource *tile_atlas_source(TileSet *p_tile_set, int p_source_id,
		const Vector2i &p_atlas, int p_alternative, TileData *&r_tile_data, ToolResult &r_failure) {
	if (p_tile_set == nullptr) {
		r_failure = invalid_params("TileSet is not available");
		return nullptr;
	}
	const Ref<TileSetSource> source = p_tile_set->get_source(p_source_id);
	TileSetAtlasSource *atlas = Object::cast_to<TileSetAtlasSource>(source.ptr());
	if (atlas == nullptr) {
		r_failure = invalid_params("source_id does not exist", param_error_data("source_id", "existing atlas source", p_source_id));
		return nullptr;
	}
	if (!atlas->has_tile(p_atlas)) {
		r_failure = invalid_params("atlas tile does not exist", param_error_data("atlas", "existing atlas tile", vec2i_array(p_atlas)));
		return nullptr;
	}
	if (!atlas->has_alternative_tile(p_atlas, p_alternative)) {
		r_failure = invalid_params("alternative tile does not exist", param_error_data("alternative", "existing alternative id", p_alternative));
		return nullptr;
	}
	r_tile_data = atlas->get_tile_data(p_atlas, p_alternative);
	if (r_tile_data == nullptr) {
		r_failure = invalid_params("tile data is not available");
		return nullptr;
	}
	return atlas;
}

static bool cell_neighbor_from_name(const String &p_name, TileSet::CellNeighbor &r_out) {
	static const char *names[] = {
		"right_side", "right_corner", "bottom_right_side", "bottom_right_corner",
		"bottom_side", "bottom_corner", "bottom_left_side", "bottom_left_corner",
		"left_side", "left_corner", "top_left_side", "top_left_corner",
		"top_side", "top_corner", "top_right_side", "top_right_corner"
	};
	for (int i = 0; i < int(TileSet::CELL_NEIGHBOR_MAX); i++) {
		if (p_name == names[i]) {
			r_out = TileSet::CellNeighbor(i);
			return true;
		}
	}
	return false;
}

static bool validate_grid_item(const GridmapRef &p_ref, int p_item, ToolResult &r_failure,
		int p_operation_index) {
	if (p_item < 0) {
		return true;
	}
	const Ref<MeshLibrary> library = p_ref.gridmap->get_mesh_library();
	if (library.is_null() || !library->has_item(p_item)) {
		Dictionary data = param_error_data("item", "an existing MeshLibrary item id", p_item,
				"call gridmap.query with include_library=true and use a listed item id, or pass item=-1 to erase");
		data["operation_index"] = p_operation_index;
		r_failure = invalid_params("MeshLibrary item does not exist", data);
		return false;
	}
	return true;
}

static void read_tile_cell(Node *p_node, int p_layer, const Vector2i &p_coords, int &r_source,
		Vector2i &r_atlas, int &r_alternative) {
	if (TileMapLayer *layer_node = Object::cast_to<TileMapLayer>(p_node)) {
		r_source = layer_node->get_cell_source_id(p_coords);
		r_atlas = layer_node->get_cell_atlas_coords(p_coords);
		r_alternative = layer_node->get_cell_alternative_tile(p_coords);
	} else if (TileMap *tilemap = Object::cast_to<TileMap>(p_node)) {
		r_source = tilemap->get_cell_source_id(p_layer, p_coords);
		r_atlas = tilemap->get_cell_atlas_coords(p_layer, p_coords);
		r_alternative = tilemap->get_cell_alternative_tile(p_layer, p_coords);
	}
}

#ifdef TOOLS_ENABLED
struct TileSnapshot {
	Vector<Vector2i> coords;
	Vector<int> sources;
	Vector<Vector2i> atlases;
	Vector<int> alternatives;
};

static void snapshot_tile_cells(Node *p_node, int p_layer, TileSnapshot &r_out) {
	TypedArray<Vector2i> used;
	if (TileMapLayer *layer_node = Object::cast_to<TileMapLayer>(p_node)) {
		used = layer_node->get_used_cells();
	} else if (TileMap *tilemap = Object::cast_to<TileMap>(p_node)) {
		used = tilemap->get_used_cells(p_layer);
	}
	for (int i = 0; i < used.size(); i++) {
		const Vector2i coords = used[i];
		int source = -1;
		Vector2i atlas(-1, -1);
		int alternative = 0;
		read_tile_cell(p_node, p_layer, coords, source, atlas, alternative);
		r_out.coords.push_back(coords);
		r_out.sources.push_back(source);
		r_out.atlases.push_back(atlas);
		r_out.alternatives.push_back(alternative);
	}
}

static void append_terrain_changes(const TileSnapshot &p_before, const TileSnapshot &p_after,
		int p_target_index, int p_layer, LocalVector<TileChange> &r_changes) {
	HashMap<Vector2i, int> before_index;
	for (int i = 0; i < p_before.coords.size(); i++) {
		before_index[p_before.coords[i]] = i;
	}
	HashMap<Vector2i, int> after_index;
	for (int i = 0; i < p_after.coords.size(); i++) {
		after_index[p_after.coords[i]] = i;
	}
	for (int i = 0; i < p_before.coords.size(); i++) {
		const Vector2i coords = p_before.coords[i];
		TileChange change;
		change.target_index = p_target_index;
		change.layer = p_layer;
		change.coords = coords;
		change.old_source = p_before.sources[i];
		change.old_atlas = p_before.atlases[i];
		change.old_alternative = p_before.alternatives[i];
		const int *after = after_index.getptr(coords);
		if (after != nullptr) {
			change.new_source = p_after.sources[*after];
			change.new_atlas = p_after.atlases[*after];
			change.new_alternative = p_after.alternatives[*after];
		}
		if (change.old_source != change.new_source || change.old_atlas != change.new_atlas ||
				change.old_alternative != change.new_alternative) {
			r_changes.push_back(change);
		}
	}
	for (int i = 0; i < p_after.coords.size(); i++) {
		const Vector2i coords = p_after.coords[i];
		if (before_index.has(coords)) {
			continue;
		}
		TileChange change;
		change.target_index = p_target_index;
		change.layer = p_layer;
		change.coords = coords;
		change.new_source = p_after.sources[i];
		change.new_atlas = p_after.atlases[i];
		change.new_alternative = p_after.alternatives[i];
		r_changes.push_back(change);
	}
}

static bool read_terrain_cells(const Variant &p_value, TypedArray<Vector2i> &r_cells, String &r_error) {
	if (p_value.get_type() != Variant::ARRAY) {
		r_error = "cells must be an array of [x, y] pairs";
		return false;
	}
	const Array cells = p_value;
	if (cells.is_empty()) {
		r_error = "cells must not be empty";
		return false;
	}
	if (cells.size() > kMaxOperationCells) {
		r_error = "cells exceeds the 4096 cell limit";
		return false;
	}
	for (int i = 0; i < cells.size(); i++) {
		if (cells[i].get_type() != Variant::ARRAY) {
			r_error = "each cell must be [x, y]";
			return false;
		}
		int values[2] = {};
		if (!read_int_array(cells[i], 2, values)) {
			r_error = "each cell must be [x, y] integers";
			return false;
		}
		if (values[0] < -kMaxAbsCoord || values[0] > kMaxAbsCoord ||
				values[1] < -kMaxAbsCoord || values[1] > kMaxAbsCoord) {
			r_error = "cell coordinate is outside the supported range";
			return false;
		}
		r_cells.push_back(Vector2i(values[0], values[1]));
	}
	return true;
}

static bool apply_terrain_cells(Node *p_node, int p_layer, const TypedArray<Vector2i> &p_cells,
		int p_terrain_set, int p_terrain, bool p_ignore_empty, bool p_path) {
	if (TileMapLayer *layer_node = Object::cast_to<TileMapLayer>(p_node)) {
		if (p_path) {
			layer_node->set_cells_terrain_path(p_cells, p_terrain_set, p_terrain, p_ignore_empty);
		} else {
			layer_node->set_cells_terrain_connect(p_cells, p_terrain_set, p_terrain, p_ignore_empty);
		}
		return true;
	}
	if (TileMap *tilemap = Object::cast_to<TileMap>(p_node)) {
		if (p_path) {
			tilemap->set_cells_terrain_path(p_layer, p_cells, p_terrain_set, p_terrain, p_ignore_empty);
		} else {
			tilemap->set_cells_terrain_connect(p_layer, p_cells, p_terrain_set, p_terrain, p_ignore_empty);
		}
		return true;
	}
	return false;
}
#endif

#ifdef TOOLS_ENABLED
static void add_tile_method(EditorUndoRedoManager *p_undo, const TilemapRef &p_ref,
		const TileChange &p_change, bool p_is_undo) {
	const int source = p_is_undo ? p_change.old_source : p_change.new_source;
	const Vector2i atlas = p_is_undo ? p_change.old_atlas : p_change.new_atlas;
	const int alternative = p_is_undo ? p_change.old_alternative : p_change.new_alternative;
	if (p_ref.layer_node != nullptr) {
		if (source < 0) {
			if (p_is_undo) {
				p_undo->add_undo_method(p_ref.layer_node, "erase_cell", p_change.coords);
			} else {
				p_undo->add_do_method(p_ref.layer_node, "erase_cell", p_change.coords);
			}
		} else if (p_is_undo) {
			p_undo->add_undo_method(p_ref.layer_node, "set_cell", p_change.coords, source, atlas,
					alternative);
		} else {
			p_undo->add_do_method(p_ref.layer_node, "set_cell", p_change.coords, source, atlas,
					alternative);
		}
	} else {
		if (source < 0) {
			if (p_is_undo) {
				p_undo->add_undo_method(p_ref.tilemap, "erase_cell", p_change.layer, p_change.coords);
			} else {
				p_undo->add_do_method(p_ref.tilemap, "erase_cell", p_change.layer, p_change.coords);
			}
		} else if (p_is_undo) {
			p_undo->add_undo_method(p_ref.tilemap, "set_cell", p_change.layer, p_change.coords,
					source, atlas, alternative);
		} else {
			p_undo->add_do_method(p_ref.tilemap, "set_cell", p_change.layer, p_change.coords,
					source, atlas, alternative);
		}
	}
}
#endif

static Dictionary tile_set_summary(const Ref<TileSet> &p_tile_set, bool &r_truncated) {
	Dictionary out;
	if (p_tile_set.is_null()) {
		out["empty"] = true;
		return out;
	}
	out["path"] = String(p_tile_set->get_path());
	out["tile_size"] = vec2i_array(p_tile_set->get_tile_size());
	out["tile_shape"] = int(p_tile_set->get_tile_shape());
	out["tile_layout"] = int(p_tile_set->get_tile_layout());
	const int occlusion_count = p_tile_set->get_occlusion_layers_count();
	Array occlusion_layers;
	for (int i = 0; i < occlusion_count; i++) {
		Dictionary layer;
		layer["index"] = i;
		layer["light_mask"] = p_tile_set->get_occlusion_layer_light_mask(i);
		layer["sdf_collision"] = p_tile_set->get_occlusion_layer_sdf_collision(i);
		occlusion_layers.push_back(layer);
	}
	out["occlusion_layers"] = occlusion_layers;
	const int physics_count = p_tile_set->get_physics_layers_count();
	Array physics_layers;
	for (int i = 0; i < physics_count; i++) {
		Dictionary layer;
		layer["index"] = i;
		layer["collision_layer"] = int64_t(p_tile_set->get_physics_layer_collision_layer(i));
		layer["collision_mask"] = int64_t(p_tile_set->get_physics_layer_collision_mask(i));
		layer["collision_priority"] = p_tile_set->get_physics_layer_collision_priority(i);
		physics_layers.push_back(layer);
	}
	out["physics_layers"] = physics_layers;
	const int navigation_count = p_tile_set->get_navigation_layers_count();
	Array navigation_layers;
	for (int i = 0; i < navigation_count; i++) {
		Dictionary layer;
		layer["index"] = i;
		layer["layers"] = int64_t(p_tile_set->get_navigation_layer_layers(i));
		navigation_layers.push_back(layer);
	}
	out["navigation_layers"] = navigation_layers;
	const int terrain_set_count = p_tile_set->get_terrain_sets_count();
	Array terrain_sets;
	for (int i = 0; i < terrain_set_count; i++) {
		Dictionary terrain_set;
		terrain_set["index"] = i;
		terrain_set["mode"] = int(p_tile_set->get_terrain_set_mode(i));
		Array terrains;
		const int terrain_count = p_tile_set->get_terrains_count(i);
		for (int j = 0; j < terrain_count; j++) {
			Dictionary terrain;
			terrain["index"] = j;
			terrain["name"] = p_tile_set->get_terrain_name(i, j);
			const Color color = p_tile_set->get_terrain_color(i, j);
			terrain["color"] = Array{ color.r, color.g, color.b, color.a };
			terrains.push_back(terrain);
		}
		terrain_set["terrains"] = terrains;
		terrain_sets.push_back(terrain_set);
	}
	out["terrain_sets"] = terrain_sets;
	const int custom_data_count = p_tile_set->get_custom_data_layers_count();
	Array custom_data_layers;
	for (int i = 0; i < custom_data_count; i++) {
		Dictionary layer;
		layer["index"] = i;
		layer["name"] = p_tile_set->get_custom_data_layer_name(i);
		layer["type"] = int(p_tile_set->get_custom_data_layer_type(i));
		custom_data_layers.push_back(layer);
	}
	out["custom_data_layers"] = custom_data_layers;
	const int count = p_tile_set->get_source_count();
	out["source_count"] = count;
	Array sources;
	const int source_limit = MIN(count, kMaxTileSetSources);
	for (int i = 0; i < source_limit; i++) {
		const int source_id = p_tile_set->get_source_id(i);
		const Ref<TileSetSource> source = p_tile_set->get_source(source_id);
		if (source.is_null()) {
			continue;
		}
		Dictionary item;
		item["id"] = source_id;
		item["type"] = source->get_class();
		item["name"] = source->get_name();
		const int tile_count = source->get_tiles_count();
		item["tile_count"] = tile_count;
		if (TileSetAtlasSource *atlas = Object::cast_to<TileSetAtlasSource>(source.ptr())) {
			const Ref<Texture2D> texture = atlas->get_texture();
			item["texture"] = texture.is_valid() ? String(texture->get_path()) : String();
			Array tiles;
			const int tile_limit = MIN(tile_count, kMaxTilesPerSource);
			for (int j = 0; j < tile_limit; j++) {
				tiles.push_back(vec2i_array(atlas->get_tile_id(j)));
			}
			item["tiles"] = tiles;
			item["tiles_truncated"] = tile_count > tile_limit;
			int alternative_total = 0;
			Array alternatives;
			for (int j = 0; j < tile_limit; j++) {
				const Vector2i coords = atlas->get_tile_id(j);
				const int alternative_count = atlas->get_alternative_tiles_count(coords);
				alternative_total += alternative_count;
				Dictionary entry;
				entry["atlas"] = vec2i_array(coords);
				entry["count"] = alternative_count;
				Array ids;
				for (int k = 0; k < alternative_count && k < 16; k++) {
					ids.push_back(atlas->get_alternative_tile_id(coords, k));
				}
				entry["ids"] = ids;
				alternatives.push_back(entry);
			}
			item["alternative_count"] = alternative_total;
			item["alternatives"] = alternatives;
			if (tile_count > tile_limit) {
				r_truncated = true;
			}
		}
		sources.push_back(item);
	}
	out["sources"] = sources;
	if (count > source_limit) {
		r_truncated = true;
	}
	out["sources_truncated"] = count > source_limit;
	return out;
}

static Dictionary mesh_library_summary(const Ref<MeshLibrary> &p_library, bool &r_truncated) {
	Dictionary out;
	if (p_library.is_null()) {
		out["empty"] = true;
		return out;
	}
	out["path"] = String(p_library->get_path());
	const Vector<int> items = p_library->get_item_list();
	out["item_count"] = items.size();
	Array list;
	const int limit = MIN(items.size(), kMaxLibraryItems);
	for (int i = 0; i < limit; i++) {
		const int item = items[i];
		Dictionary entry;
		entry["item"] = item;
		entry["name"] = p_library->get_item_name(item);
		const Ref<Mesh> mesh = p_library->get_item_mesh(item);
		entry["mesh"] = mesh.is_valid() ? String(mesh->get_path()) : String();
		list.push_back(entry);
	}
	out["items"] = list;
	if (items.size() > limit) {
		r_truncated = true;
	}
	out["items_truncated"] = items.size() > limit;
	return out;
}

static bool read_rect(const Dictionary &p_args, int &r_x, int &r_y, int &r_w, int &r_h) {
	if (!p_args.has("rect")) {
		return false;
	}
	int values[4] = {};
	if (!read_int_array(p_args["rect"], 4, values)) {
		return false;
	}
	r_x = values[0];
	r_y = values[1];
	r_w = values[2];
	r_h = values[3];
	return true;
}
#endif // TOOLS_ENABLED

} // namespace

ToolResult tool_tilemap_query(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	TilemapRef ref;
	ToolResult failure;
	if (!parse_tilemap(p_ctx, ref, failure)) {
		return failure;
	}
	int requested_layer = 0;
	if (p_ctx.args.has("layer") && (!read_int_field(p_ctx.args, "layer", requested_layer) || requested_layer < 0)) {
		return invalid_params("layer must be a non-negative integer");
	}
	int layer = 0;
	if (!resolve_layer(ref, requested_layer, layer, failure)) {
		return failure;
	}
	int limit = 512;
	if (p_ctx.args.has("limit")) {
		if (!read_int_field(p_ctx.args, "limit", limit) || limit < 1 || limit > kMaxQueryCells) {
			return invalid_params("limit must be an integer between 1 and 4096");
		}
	}
	bool include_tileset = true;
	if (p_ctx.args.has("include_tileset")) {
		if (p_ctx.args["include_tileset"].get_type() != Variant::BOOL) {
			return invalid_params("include_tileset must be a boolean");
		}
		include_tileset = bool(p_ctx.args["include_tileset"]);
	}
	bool has_rect = p_ctx.args.has("rect");
	int rect_x = 0;
	int rect_y = 0;
	int rect_w = 0;
	int rect_h = 0;
	if (has_rect && (!read_rect(p_ctx.args, rect_x, rect_y, rect_w, rect_h) || rect_w <= 0 || rect_h <= 0)) {
		return invalid_params("rect must be [x, y, width, height] with positive width and height");
	}
	if (has_rect && (rect_x < -kMaxAbsCoord || rect_y < -kMaxAbsCoord ||
								int64_t(rect_x) + rect_w > kMaxAbsCoord ||
								int64_t(rect_y) + rect_h > kMaxAbsCoord)) {
		return invalid_params("rect is outside the supported coordinate range");
	}
	const int64_t rect_right = int64_t(rect_x) + rect_w;
	const int64_t rect_bottom = int64_t(rect_y) + rect_h;

	Array cells;
	int total = 0;
	bool truncated = false;
	TypedArray<Vector2i> used;
	if (ref.layer_node != nullptr) {
		used = ref.layer_node->get_used_cells();
	} else {
		used = ref.tilemap->get_used_cells(layer);
	}
	for (int i = 0; i < used.size(); i++) {
		const Vector2i coords = used[i];
		if (has_rect && (coords.x < rect_x || coords.y < rect_y ||
								coords.x >= rect_right || coords.y >= rect_bottom)) {
			continue;
		}
		total++;
		if (cells.size() >= limit) {
			truncated = true;
			continue;
		}
		int source = -1;
		Vector2i atlas(-1, -1);
		int alternative = 0;
		read_tile_cell(ref.scene.node, layer, coords, source, atlas, alternative);
		Dictionary cell;
		cell["x"] = coords.x;
		cell["y"] = coords.y;
		cell["source_id"] = source;
		cell["atlas"] = vec2i_array(atlas);
		cell["alternative_tile"] = alternative;
		cells.push_back(cell);
	}

	Dictionary data;
	data["node"] = node_logical_path(ref.scene.root, ref.scene.node);
	data["class"] = ref.scene.node->get_class();
	data["layer"] = layer;
	data["layers_count"] = ref.layer_node != nullptr ? 1 : ref.tilemap->get_layers_count();
	data["layer_name"] = ref.layer_node != nullptr ? String(ref.layer_node->get_name()) :
			ref.tilemap->get_layer_name(layer);
	data["used_cells"] = cells;
	data["used_cell_count"] = cells.size();
	data["total_used_cells"] = total;
	data["truncated"] = truncated;
	data["scene_version"] = int64_t(p_ctx.host->get_scene_version(ref.scene.root));
	if (include_tileset) {
		bool tileset_truncated = false;
		const Ref<TileSet> tile_set = ref.layer_node != nullptr ? ref.layer_node->get_tile_set() :
				ref.tilemap->get_tileset();
		data["tile_set"] = tile_set_summary(tile_set, tileset_truncated);
		data["tile_set_truncated"] = tileset_truncated;
	}
	Array warnings;
	if (truncated) {
		warnings.push_back("tile cell list was truncated at the requested limit");
	}
	return ToolResult::success(data, warnings);
#else
	return ToolResult::failure("unsupported", "tilemap.query is only available in an editor build");
#endif
}

ToolResult tool_tileset_mutate(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	const String path = String(p_ctx.args.get("path", "")).strip_edges();
	if (path.is_empty()) {
		return invalid_params("path is required", param_error_data("path", "res://...tres"));
	}
	const Array operations = p_ctx.args.get("operations", Array());
	if (operations.is_empty()) {
		return invalid_params("operations must not be empty", param_error_data("operations", "non-empty array"));
	}
	if (operations.size() > kMaxOperations) {
		return invalid_params("too many operations", param_error_data("operations", kMaxOperations, operations.size()));
	}
	const bool should_save = bool(p_ctx.args.get("save", true));

	Ref<TileSet> tile_set;
	for (int index = 0; index < operations.size(); index++) {
		if (operations[index].get_type() != Variant::DICTIONARY) {
			return invalid_params("operation must be an object", param_error_data("operations", "object", operations[index]));
		}
		const Dictionary op = operations[index];
		const String action = String(op.get("action", "")).strip_edges();
		if (action.is_empty()) {
			return invalid_params("operation.action is required", param_error_data("operations.action", "string"));
		}
		if (action == "create") {
			if (tile_set.is_valid()) {
				return invalid_params("tileset already exists", param_error_data("operations.action", "create once"));
			}
			if (ResourceLoader::exists(path, "TileSet")) {
				return invalid_params("resource already exists; omit create to edit it", param_error_data("operations.action", "load existing", path));
			}
			tile_set.instantiate();
			Vector2i tile_size(16, 16);
			if (op.has("tile_size") && !read_vec2i_value(op["tile_size"], tile_size)) {
				return invalid_params("tile_size must be [x, y]", param_error_data("tile_size", "[int, int]"));
			}
			if (tile_size.x <= 0 || tile_size.y <= 0 || tile_size.x > 2048 || tile_size.y > 2048) {
				return invalid_params("tile_size is out of range", param_error_data("tile_size", "1..2048"));
			}
			tile_set->set_tile_size(tile_size);
			continue;
		}
		if (tile_set.is_null()) {
			Ref<Resource> resource;
			ToolResult loaded = load_resource_for_write(path, "TileSet", resource);
			if (!loaded.ok) {
				return loaded;
			}
			Ref<Resource> target = p_ctx.dry_run ? resource->duplicate(true) : resource;
			tile_set = Ref<TileSet>(Object::cast_to<TileSet>(target.ptr()));
			if (tile_set.is_null()) {
				return invalid_params("resource is not a TileSet", param_error_data("path", "TileSet resource", path));
			}
		}
		if (action == "set_tile_size") {
			Vector2i tile_size;
			if (!op.has("tile_size") || !read_vec2i_value(op["tile_size"], tile_size)) {
				return invalid_params("tile_size must be [x, y]", param_error_data("tile_size", "[int, int]"));
			}
			tile_set->set_tile_size(tile_size);
		} else if (action == "set_tile_shape") {
			const int shape = int(op.get("shape", 0));
			if (shape < 0 || shape > 3) {
				return invalid_params("shape is out of range", param_error_data("shape", "0..3"));
			}
			tile_set->set_tile_shape((TileSet::TileShape)shape);
		} else if (action == "add_atlas") {
			int source_id = op.has("source_id") ? int(op["source_id"]) : tile_set->get_next_source_id();
			if (source_id < 0) {
				return invalid_params("source_id must be non-negative", param_error_data("source_id", ">= 0"));
			}
			if (tile_set->has_source(source_id)) {
				return invalid_params("source_id already exists", param_error_data("source_id", "unused id", source_id));
			}
			Vector2i tile_size = tile_set->get_tile_size();
			if (op.has("tile_size") && !read_vec2i_value(op["tile_size"], tile_size)) {
				return invalid_params("tile_size must be [x, y]", param_error_data("tile_size", "[int, int]"));
			}
			Ref<TileSetAtlasSource> atlas;
			atlas.instantiate();
			atlas->set_texture_region_size(tile_size);
			if (op.has("margins")) {
				Vector2i margins;
				if (!read_vec2i_value(op["margins"], margins)) {
					return invalid_params("margins must be [x, y]", param_error_data("margins", "[int, int]"));
				}
				atlas->set_margins(margins);
			}
			if (op.has("separation")) {
				Vector2i separation;
				if (!read_vec2i_value(op["separation"], separation)) {
					return invalid_params("separation must be [x, y]", param_error_data("separation", "[int, int]"));
				}
				atlas->set_separation(separation);
			}
			const String texture_path = String(op.get("texture", "")).strip_edges();
			if (texture_path.is_empty()) {
				Ref<PlaceholderTexture2D> placeholder;
				placeholder.instantiate();
				placeholder->set_size(Size2(tile_size.x * 4, tile_size.y * 4));
				atlas->set_texture(placeholder);
			} else {
				Ref<Texture2D> texture = ResourceLoader::load(texture_path, "Texture2D");
				if (texture.is_null()) {
					return invalid_params("texture could not be loaded", param_error_data("texture", "Texture2D path", texture_path));
				}
				atlas->set_texture(texture);
			}
			tile_set->add_source(atlas, source_id);
		} else if (action == "add_tile") {
			const int source_id = int(op.get("source_id", -1));
			Ref<TileSetSource> source = tile_set->get_source(source_id);
			TileSetAtlasSource *atlas = Object::cast_to<TileSetAtlasSource>(source.ptr());
			if (atlas == nullptr) {
				return invalid_params("source_id does not exist", param_error_data("source_id", "existing atlas source", source_id));
			}
			Vector2i atlas_coords;
			if (!op.has("atlas") || !read_vec2i_value(op["atlas"], atlas_coords)) {
				return invalid_params("atlas must be [x, y]", param_error_data("atlas", "[int, int]"));
			}
			Vector2i tile_size(1, 1);
			if (op.has("size") && !read_vec2i_value(op["size"], tile_size)) {
				return invalid_params("size must be [x, y]", param_error_data("size", "[int, int]"));
			}
			if (!atlas->has_tile(atlas_coords)) {
				atlas->create_tile(atlas_coords, tile_size);
			}
		} else if (action == "remove_tile") {
			const int source_id = int(op.get("source_id", -1));
			Ref<TileSetSource> source = tile_set->get_source(source_id);
			TileSetAtlasSource *atlas = Object::cast_to<TileSetAtlasSource>(source.ptr());
			if (atlas == nullptr) {
				return invalid_params("source_id does not exist", param_error_data("source_id", "existing atlas source", source_id));
			}
			Vector2i atlas_coords;
			if (!op.has("atlas") || !read_vec2i_value(op["atlas"], atlas_coords)) {
				return invalid_params("atlas must be [x, y]", param_error_data("atlas", "[int, int]"));
			}
			if (atlas->has_tile(atlas_coords)) {
				atlas->remove_tile(atlas_coords);
			}
		} else if (action == "remove_source") {
			const int source_id = int(op.get("source_id", -1));
			if (!tile_set->has_source(source_id)) {
				return invalid_params("source_id does not exist", param_error_data("source_id", "existing source", source_id));
			}
			tile_set->remove_source(source_id);
		} else if (action == "add_occlusion_layer" || action == "add_physics_layer" ||
				action == "add_navigation_layer" || action == "add_terrain_set" ||
				action == "add_custom_data_layer") {
			const int index = op.has("index") ? int(op["index"]) : -1;
			if (index < -1) {
				return invalid_params("index must be -1 or non-negative", param_error_data("index", "-1 or >= 0"));
			}
			if (action == "add_occlusion_layer") {
				tile_set->add_occlusion_layer(index);
			} else if (action == "add_physics_layer") {
				tile_set->add_physics_layer(index);
				const int layer = index < 0 ? tile_set->get_physics_layers_count() - 1 : index;
				if (op.has("collision_layer")) {
					tile_set->set_physics_layer_collision_layer(layer, uint32_t(int64_t(op["collision_layer"])));
				}
				if (op.has("collision_mask")) {
					tile_set->set_physics_layer_collision_mask(layer, uint32_t(int64_t(op["collision_mask"])));
				}
				if (op.has("collision_priority")) {
					tile_set->set_physics_layer_collision_priority(layer, double(op["collision_priority"]));
				}
			} else if (action == "add_navigation_layer") {
				tile_set->add_navigation_layer(index);
				const int layer = index < 0 ? tile_set->get_navigation_layers_count() - 1 : index;
				if (op.has("layers")) {
					tile_set->set_navigation_layer_layers(layer, uint32_t(int64_t(op["layers"])));
				}
			} else if (action == "add_terrain_set") {
				tile_set->add_terrain_set(index);
				const int terrain_set_index = index < 0 ? tile_set->get_terrain_sets_count() - 1 : index;
				if (op.has("mode")) {
					const int mode = int(op["mode"]);
					if (mode < 0 || mode > 2) {
						return invalid_params("terrain mode is out of range", param_error_data("mode", "0..2"));
					}
					tile_set->set_terrain_set_mode(terrain_set_index, (TileSet::TerrainMode)mode);
				}
			} else {
				tile_set->add_custom_data_layer(index);
				const int layer = index < 0 ? tile_set->get_custom_data_layers_count() - 1 : index;
				if (op.has("name")) {
					tile_set->set_custom_data_layer_name(layer, String(op["name"]));
				}
				if (op.has("type")) {
					const String type_name = String(op["type"]).to_lower();
					Variant::Type type = Variant::NIL;
					if (type_name == "bool") {
						type = Variant::BOOL;
					} else if (type_name == "int") {
						type = Variant::INT;
					} else if (type_name == "float") {
						type = Variant::FLOAT;
					} else if (type_name == "string") {
						type = Variant::STRING;
					} else if (type_name == "color") {
						type = Variant::COLOR;
					} else if (type_name == "vector2") {
						type = Variant::VECTOR2;
					} else if (type_name == "vector2i") {
						type = Variant::VECTOR2I;
					} else {
						return invalid_params("unknown custom data type", param_error_data("type", "bool|int|float|string|color|vector2|vector2i"));
					}
					tile_set->set_custom_data_layer_type(layer, type);
				}
			}
		} else if (action == "set_occlusion_layer") {
			if (!op.has("layer") || int(op["layer"]) < 0 || int(op["layer"]) >= tile_set->get_occlusion_layers_count()) {
				return invalid_params("occlusion layer is out of range", param_error_data("layer", "existing occlusion layer"));
			}
			const int layer = int(op["layer"]);
			if (op.has("light_mask")) {
				tile_set->set_occlusion_layer_light_mask(layer, int(op["light_mask"]));
			}
			if (op.has("sdf_collision")) {
				tile_set->set_occlusion_layer_sdf_collision(layer, bool(op["sdf_collision"]));
			}
		} else if (action == "set_physics_layer") {
			if (!op.has("layer") || int(op["layer"]) < 0 || int(op["layer"]) >= tile_set->get_physics_layers_count()) {
				return invalid_params("physics layer is out of range", param_error_data("layer", "existing physics layer"));
			}
			const int layer = int(op["layer"]);
			if (op.has("collision_layer")) {
				tile_set->set_physics_layer_collision_layer(layer, uint32_t(int64_t(op["collision_layer"])));
			}
			if (op.has("collision_mask")) {
				tile_set->set_physics_layer_collision_mask(layer, uint32_t(int64_t(op["collision_mask"])));
			}
			if (op.has("collision_priority")) {
				tile_set->set_physics_layer_collision_priority(layer, double(op["collision_priority"]));
			}
		} else if (action == "set_navigation_layer") {
			if (!op.has("layer") || int(op["layer"]) < 0 || int(op["layer"]) >= tile_set->get_navigation_layers_count()) {
				return invalid_params("navigation layer is out of range", param_error_data("layer", "existing navigation layer"));
			}
			const int layer = int(op["layer"]);
			if (op.has("layers")) {
				tile_set->set_navigation_layer_layers(layer, uint32_t(int64_t(op["layers"])));
			}
			if (op.has("layer_values") && op["layer_values"].get_type() == Variant::DICTIONARY) {
				const Dictionary values = op["layer_values"];
				const Array keys = values.keys();
				for (int i = 0; i < keys.size(); i++) {
					const int layer_number = int(keys[i]);
					if (layer_number < 1 || layer_number > 32) {
						return invalid_params("navigation layer_values key must be 1..32", param_error_data("layer_values", "1..32"));
					}
					tile_set->set_navigation_layer_layer_value(layer, layer_number, bool(values[keys[i]]));
				}
			}
		} else if (action == "set_terrain_set") {
			if (!op.has("terrain_set") || int(op["terrain_set"]) < 0 || int(op["terrain_set"]) >= tile_set->get_terrain_sets_count()) {
				return invalid_params("terrain_set is out of range", param_error_data("terrain_set", "existing terrain set"));
			}
			if (!op.has("mode")) {
				return invalid_params("mode is required", param_error_data("mode", "0..2"));
			}
			const int mode = int(op["mode"]);
			if (mode < 0 || mode > 2) {
				return invalid_params("terrain mode is out of range", param_error_data("mode", "0..2"));
			}
			tile_set->set_terrain_set_mode(int(op["terrain_set"]), (TileSet::TerrainMode)mode);
		} else if (action == "add_terrain" || action == "set_terrain") {
			if (!op.has("terrain_set") || int(op["terrain_set"]) < 0 || int(op["terrain_set"]) >= tile_set->get_terrain_sets_count()) {
				return invalid_params("terrain_set is out of range", param_error_data("terrain_set", "existing terrain set"));
			}
			const int terrain_set_index = int(op["terrain_set"]);
			if (action == "add_terrain") {
				const int index = op.has("index") ? int(op["index"]) : -1;
				tile_set->add_terrain(terrain_set_index, index);
			}
			const int terrain_index = op.has("terrain") ? int(op["terrain"]) : tile_set->get_terrains_count(terrain_set_index) - 1;
			if (terrain_index < 0 || terrain_index >= tile_set->get_terrains_count(terrain_set_index)) {
				return invalid_params("terrain is out of range", param_error_data("terrain", "existing terrain"));
			}
			if (op.has("name")) {
				tile_set->set_terrain_name(terrain_set_index, terrain_index, String(op["name"]));
			}
			if (op.has("color")) {
				Color color;
				if (!read_color_value(op["color"], color)) {
					return invalid_params("color must be #rrggbb or [r, g, b, a]", param_error_data("color", "#rrggbb or [r, g, b, a]"));
				}
				tile_set->set_terrain_color(terrain_set_index, terrain_index, color);
			}
		} else if (action == "remove_occlusion_layer" || action == "remove_physics_layer" ||
				action == "remove_navigation_layer" || action == "remove_terrain_set" ||
				action == "remove_custom_data_layer" || action == "remove_terrain") {
			if (action == "remove_terrain") {
				if (!op.has("terrain_set") || !op.has("terrain")) {
					return invalid_params("remove_terrain needs terrain_set and terrain", param_error_data("terrain", "existing terrain"));
				}
				tile_set->remove_terrain(int(op["terrain_set"]), int(op["terrain"]));
			} else if (action == "remove_occlusion_layer") {
				tile_set->remove_occlusion_layer(int(op.get("layer", -1)));
			} else if (action == "remove_physics_layer") {
				tile_set->remove_physics_layer(int(op.get("layer", -1)));
			} else if (action == "remove_navigation_layer") {
				tile_set->remove_navigation_layer(int(op.get("layer", -1)));
			} else if (action == "remove_terrain_set") {
				tile_set->remove_terrain_set(int(op.get("terrain_set", -1)));
			} else {
				tile_set->remove_custom_data_layer(int(op.get("layer", -1)));
			}
		} else if (action == "set_custom_data_layer") {
			if (!op.has("layer") || int(op["layer"]) < 0 || int(op["layer"]) >= tile_set->get_custom_data_layers_count()) {
				return invalid_params("custom data layer is out of range", param_error_data("layer", "existing custom data layer"));
			}
			const int layer = int(op["layer"]);
			if (op.has("name")) {
				tile_set->set_custom_data_layer_name(layer, String(op["name"]));
			}
			if (op.has("type")) {
				const String type_name = String(op["type"]).to_lower();
				Variant::Type type = Variant::NIL;
				if (type_name == "bool") {
					type = Variant::BOOL;
				} else if (type_name == "int") {
					type = Variant::INT;
				} else if (type_name == "float") {
					type = Variant::FLOAT;
				} else if (type_name == "string") {
					type = Variant::STRING;
				} else if (type_name == "color") {
					type = Variant::COLOR;
				} else if (type_name == "vector2") {
					type = Variant::VECTOR2;
				} else if (type_name == "vector2i") {
					type = Variant::VECTOR2I;
				} else {
					return invalid_params("unknown custom data type", param_error_data("type", "bool|int|float|string|color|vector2|vector2i"));
				}
				tile_set->set_custom_data_layer_type(layer, type);
			}
		} else if (action == "add_alternative" || action == "remove_alternative") {
			int source_id = -1;
			Vector2i atlas_coords;
			int alternative = 0;
			ToolResult tile_failure;
			if (!tile_ref_from_op(op, source_id, atlas_coords, alternative, tile_failure)) {
				return tile_failure;
			}
			const Ref<TileSetSource> source = tile_set->get_source(source_id);
			TileSetAtlasSource *atlas = Object::cast_to<TileSetAtlasSource>(source.ptr());
			if (atlas == nullptr || !atlas->has_tile(atlas_coords)) {
				return invalid_params("atlas tile does not exist", param_error_data("atlas", "existing atlas tile"));
			}
			if (action == "add_alternative") {
				const int id = op.has("alternative") ? int(op["alternative"]) : atlas->get_next_alternative_tile_id(atlas_coords);
				if (id < 1) {
					return invalid_params("alternative must be positive", param_error_data("alternative", ">= 1"));
				}
				if (atlas->has_alternative_tile(atlas_coords, id)) {
					return invalid_params("alternative tile already exists", param_error_data("alternative", "unused id", id));
				}
				atlas->create_alternative_tile(atlas_coords, id);
			} else {
				if (!atlas->has_alternative_tile(atlas_coords, alternative) || alternative == 0) {
					return invalid_params("alternative tile does not exist", param_error_data("alternative", "existing non-zero alternative id", alternative));
				}
				atlas->remove_alternative_tile(atlas_coords, alternative);
			}
		} else if (action == "set_tile_terrain") {
			int source_id = -1;
			Vector2i atlas_coords;
			int alternative = 0;
			ToolResult tile_failure;
			if (!tile_ref_from_op(op, source_id, atlas_coords, alternative, tile_failure)) {
				return tile_failure;
			}
			TileData *tile = nullptr;
			if (tile_atlas_source(tile_set.ptr(), source_id, atlas_coords, alternative, tile, tile_failure) == nullptr) {
				return tile_failure;
			}
			if (!op.has("terrain_set") || int(op["terrain_set"]) < 0 || int(op["terrain_set"]) >= tile_set->get_terrain_sets_count()) {
				return invalid_params("terrain_set is out of range", param_error_data("terrain_set", "existing terrain set"));
			}
			if (!op.has("terrain") || int(op["terrain"]) < 0 || int(op["terrain"]) >= tile_set->get_terrains_count(int(op["terrain_set"]))) {
				return invalid_params("terrain is out of range", param_error_data("terrain", "existing terrain"));
			}
			tile->set_terrain_set(int(op["terrain_set"]));
			tile->set_terrain(int(op["terrain"]));
			if (op.has("peering_bits") && op["peering_bits"].get_type() == Variant::DICTIONARY) {
				const Dictionary bits = op["peering_bits"];
				const Array keys = bits.keys();
				for (int i = 0; i < keys.size(); i++) {
					TileSet::CellNeighbor neighbor;
					if (!cell_neighbor_from_name(String(keys[i]), neighbor)) {
						return invalid_params("unknown peering bit name", param_error_data("peering_bits", "right_side|..."));
					}
					const int value = int(bits[keys[i]]);
					if (value < -1 || value >= tile_set->get_terrains_count(int(op["terrain_set"]))) {
						return invalid_params("peering bit terrain is out of range", param_error_data("peering_bits", "-1..terrain count"));
					}
					tile->set_terrain_peering_bit(neighbor, value);
				}
			}
		} else if (action == "set_tile_physics") {
			int source_id = -1;
			Vector2i atlas_coords;
			int alternative = 0;
			ToolResult tile_failure;
			if (!tile_ref_from_op(op, source_id, atlas_coords, alternative, tile_failure)) {
				return tile_failure;
			}
			TileData *tile = nullptr;
			if (tile_atlas_source(tile_set.ptr(), source_id, atlas_coords, alternative, tile, tile_failure) == nullptr) {
				return tile_failure;
			}
			if (!op.has("layer") || int(op["layer"]) < 0 || int(op["layer"]) >= tile_set->get_physics_layers_count()) {
				return invalid_params("physics layer is out of range", param_error_data("layer", "existing physics layer"));
			}
			const int layer = int(op["layer"]);
			if (op.has("polygons")) {
				if (op["polygons"].get_type() != Variant::ARRAY) {
					return invalid_params("polygons must be an array", param_error_data("polygons", "array of point arrays"));
				}
				const Array polygons = op["polygons"];
				if (polygons.size() > 64) {
					return invalid_params("too many collision polygons", param_error_data("polygons", "<= 64", polygons.size()));
				}
				tile->set_collision_polygons_count(layer, polygons.size());
				for (int i = 0; i < polygons.size(); i++) {
					Vector<Vector2> points;
					if (!read_vec2_array(polygons[i], points)) {
						return invalid_params("collision polygon must have 3..1024 [x, y] points", param_error_data("polygons", "3..1024 points"));
					}
					tile->set_collision_polygon_points(layer, i, points);
					if (op.has("one_way")) {
						tile->set_collision_polygon_one_way(layer, i, bool(op["one_way"]));
					}
					if (op.has("one_way_margin")) {
						tile->set_collision_polygon_one_way_margin(layer, i, double(op["one_way_margin"]));
					}
				}
			}
			if (op.has("linear_velocity") && op["linear_velocity"].get_type() == Variant::ARRAY) {
				const Array values = op["linear_velocity"];
				if (values.size() != 2) {
					return invalid_params("linear_velocity must be [x, y]", param_error_data("linear_velocity", "[float, float]"));
				}
				tile->set_constant_linear_velocity(layer, Vector2(double(values[0]), double(values[1])));
			}
			if (op.has("angular_velocity")) {
				tile->set_constant_angular_velocity(layer, double(op["angular_velocity"]));
			}
		} else if (action == "set_tile_navigation") {
			int source_id = -1;
			Vector2i atlas_coords;
			int alternative = 0;
			ToolResult tile_failure;
			if (!tile_ref_from_op(op, source_id, atlas_coords, alternative, tile_failure)) {
				return tile_failure;
			}
			TileData *tile = nullptr;
			if (tile_atlas_source(tile_set.ptr(), source_id, atlas_coords, alternative, tile, tile_failure) == nullptr) {
				return tile_failure;
			}
			if (!op.has("layer") || int(op["layer"]) < 0 || int(op["layer"]) >= tile_set->get_navigation_layers_count()) {
				return invalid_params("navigation layer is out of range", param_error_data("layer", "existing navigation layer"));
			}
			Vector<Vector2> points;
			if (!op.has("polygon") || !read_vec2_array(op["polygon"], points)) {
				return invalid_params("polygon must have 3..1024 [x, y] points", param_error_data("polygon", "3..1024 points"));
			}
			Ref<NavigationPolygon> navigation;
			navigation.instantiate();
			navigation->add_outline(points);
			navigation->make_polygons_from_outlines();
			tile->set_navigation_polygon(int(op["layer"]), navigation);
		} else if (action == "set_tile_occlusion") {
			int source_id = -1;
			Vector2i atlas_coords;
			int alternative = 0;
			ToolResult tile_failure;
			if (!tile_ref_from_op(op, source_id, atlas_coords, alternative, tile_failure)) {
				return tile_failure;
			}
			TileData *tile = nullptr;
			if (tile_atlas_source(tile_set.ptr(), source_id, atlas_coords, alternative, tile, tile_failure) == nullptr) {
				return tile_failure;
			}
			if (!op.has("layer") || int(op["layer"]) < 0 || int(op["layer"]) >= tile_set->get_occlusion_layers_count()) {
				return invalid_params("occlusion layer is out of range", param_error_data("layer", "existing occlusion layer"));
			}
			Vector<Vector2> points;
			if (!op.has("polygon") || !read_vec2_array(op["polygon"], points)) {
				return invalid_params("polygon must have 3..1024 [x, y] points", param_error_data("polygon", "3..1024 points"));
			}
			Ref<OccluderPolygon2D> occluder;
			occluder.instantiate();
			occluder->set_polygon(points);
			const int layer = int(op["layer"]);
			if (tile->get_occluder_polygons_count(layer) == 0) {
				tile->set_occluder_polygons_count(layer, 1);
			}
			tile->set_occluder_polygon(layer, 0, occluder);
		} else if (action == "set_tile_animation") {
			int source_id = -1;
			Vector2i atlas_coords;
			int alternative = 0;
			ToolResult tile_failure;
			if (!tile_ref_from_op(op, source_id, atlas_coords, alternative, tile_failure)) {
				return tile_failure;
			}
			const Ref<TileSetSource> source = tile_set->get_source(source_id);
			TileSetAtlasSource *atlas = Object::cast_to<TileSetAtlasSource>(source.ptr());
			if (atlas == nullptr || !atlas->has_tile(atlas_coords)) {
				return invalid_params("atlas tile does not exist", param_error_data("atlas", "existing atlas tile"));
			}
			if (op.has("columns")) {
				const int columns = int(op["columns"]);
				if (columns < 0 || columns > 64) {
					return invalid_params("columns is out of range", param_error_data("columns", "0..64"));
				}
				atlas->set_tile_animation_columns(atlas_coords, columns);
			}
			if (op.has("separation")) {
				Vector2i separation;
				if (!read_vec2i_value(op["separation"], separation) || separation.x < 0 || separation.y < 0) {
					return invalid_params("separation must be [x, y] >= 0", param_error_data("separation", "[int, int]"));
				}
				atlas->set_tile_animation_separation(atlas_coords, separation);
			}
			if (op.has("speed")) {
				const double speed = double(op["speed"]);
				if (speed <= 0.0 || speed > 120.0) {
					return invalid_params("speed is out of range", param_error_data("speed", "0..120"));
				}
				atlas->set_tile_animation_speed(atlas_coords, speed);
			}
			if (op.has("mode")) {
				const int mode = int(op["mode"]);
				if (mode < 0 || mode > 1) {
					return invalid_params("animation mode is out of range", param_error_data("mode", "0..1"));
				}
				atlas->set_tile_animation_mode(atlas_coords, (TileSetAtlasSource::TileAnimationMode)mode);
			}
			if (op.has("frames")) {
				int frame_count = 1;
				Vector<double> durations;
				if (op["frames"].get_type() == Variant::INT) {
					frame_count = int(op["frames"]);
				} else if (op["frames"].get_type() == Variant::ARRAY) {
					const Array values = op["frames"];
					frame_count = values.size();
					for (int i = 0; i < values.size(); i++) {
						double duration = 1.0;
						if (!read_float(values[i], duration) || duration <= 0.0 || duration > 1000.0) {
							return invalid_params("frame duration is out of range", param_error_data("frames", "positive durations"));
						}
						durations.push_back(duration);
					}
				} else {
					return invalid_params("frames must be an int or an array of durations", param_error_data("frames", "int or [float]"));
				}
				if (frame_count < 1 || frame_count > 64) {
					return invalid_params("frame count is out of range", param_error_data("frames", "1..64"));
				}
				atlas->set_tile_animation_frames_count(atlas_coords, frame_count);
				for (int i = 0; i < durations.size(); i++) {
					atlas->set_tile_animation_frame_duration(atlas_coords, i, durations[i]);
				}
			}
			if (alternative != 0) {
				// Animation metadata lives on the atlas tile; alternatives share it.
			}
		} else if (action == "set_tile_custom_data") {
			int source_id = -1;
			Vector2i atlas_coords;
			int alternative = 0;
			ToolResult tile_failure;
			if (!tile_ref_from_op(op, source_id, atlas_coords, alternative, tile_failure)) {
				return tile_failure;
			}
			TileData *tile = nullptr;
			if (tile_atlas_source(tile_set.ptr(), source_id, atlas_coords, alternative, tile, tile_failure) == nullptr) {
				return tile_failure;
			}
			if (!op.has("values") || op["values"].get_type() != Variant::DICTIONARY) {
				return invalid_params("values must be an object", param_error_data("values", "object"));
			}
			const Dictionary values = op["values"];
			const Array keys = values.keys();
			for (int i = 0; i < keys.size(); i++) {
				const String name = String(keys[i]);
				if (!tile_set->has_custom_data_layer_by_name(name)) {
					return invalid_params("custom data layer does not exist", param_error_data("values", "existing custom data layer name", name));
				}
				tile->set_custom_data(name, values[keys[i]]);
			}
		} else {
			return invalid_params("unknown tileset operation", param_error_data("operations.action", "create|set_tile_size|set_tile_shape|add_atlas|add_tile|remove_tile|remove_source|add_*_layer|set_*_layer|remove_*_layer|add_terrain_set|set_terrain_set|remove_terrain_set|add_terrain|set_terrain|remove_terrain|add_alternative|remove_alternative|set_tile_terrain|set_tile_physics|set_tile_navigation|set_tile_occlusion|set_tile_animation|set_tile_custom_data", action));
		}
	}
	if (tile_set.is_null()) {
		return invalid_params("operations did not create a tileset", param_error_data("operations", "create"));
	}

	Dictionary data;
	data["path"] = path;
	data["source_count"] = tile_set->get_source_count();
	data["tile_size"] = Vector2i(tile_set->get_tile_size());
	bool summary_truncated = false;
	data["tile_set"] = tile_set_summary(tile_set, summary_truncated);
	data["truncated"] = summary_truncated;
	data["dry_run"] = p_ctx.dry_run;
	data["would_save"] = should_save;
	if (!p_ctx.dry_run && should_save) {
		const Error error = ResourceSaver::save(tile_set, path);
		if (error != OK) {
			Dictionary failure;
			failure["path"] = path;
			failure["error"] = (int)error;
			return ToolResult::failure("save_failed", "tileset could not be saved", failure);
		}
	}
	data["saved"] = !p_ctx.dry_run && should_save;
	return ToolResult::success(data);
#else
	return ToolResult::failure("unsupported", "tileset.mutate is only available in an editor build");
#endif
}

ToolResult tool_mesh_library_mutate(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	const String path = String(p_ctx.args.get("path", "")).strip_edges();
	if (path.is_empty()) {
		return invalid_params("path is required", param_error_data("path", "res://...tres"));
	}
	const Array operations = p_ctx.args.get("operations", Array());
	if (operations.is_empty()) {
		return invalid_params("operations must not be empty", param_error_data("operations", "non-empty array"));
	}
	if (operations.size() > kMaxOperations) {
		return invalid_params("too many operations", param_error_data("operations", kMaxOperations, operations.size()));
	}
	const bool should_save = bool(p_ctx.args.get("save", true));

	Ref<MeshLibrary> library;
	for (int index = 0; index < operations.size(); index++) {
		if (operations[index].get_type() != Variant::DICTIONARY) {
			return invalid_params("operation must be an object", param_error_data("operations", "object", operations[index]));
		}
		const Dictionary op = operations[index];
		const String action = String(op.get("action", "")).strip_edges();
		if (action.is_empty()) {
			return invalid_params("operation.action is required", param_error_data("operations.action", "string"));
		}
		if (action == "create") {
			if (library.is_valid()) {
				return invalid_params("mesh library already exists", param_error_data("operations.action", "create once"));
			}
			if (ResourceLoader::exists(path, "MeshLibrary")) {
				return invalid_params("resource already exists; omit create to edit it", param_error_data("operations.action", "load existing", path));
			}
			library.instantiate();
			continue;
		}
		if (library.is_null()) {
			Ref<Resource> resource;
			ToolResult loaded = load_resource_for_write(path, "MeshLibrary", resource);
			if (!loaded.ok) {
				return loaded;
			}
			Ref<Resource> target = p_ctx.dry_run ? resource->duplicate(true) : resource;
			library = Ref<MeshLibrary>(Object::cast_to<MeshLibrary>(target.ptr()));
			if (library.is_null()) {
				return invalid_params("resource is not a MeshLibrary", param_error_data("path", "MeshLibrary resource", path));
			}
		}
		if (action == "add_item") {
			const int item_id = int(op.get("id", -1));
			if (item_id < 0 || item_id > 1000000) {
				return invalid_params("id must be non-negative", param_error_data("id", "0..1000000", item_id));
			}
			if (library->has_item(item_id)) {
				return invalid_params("item already exists", param_error_data("id", "unused id", item_id));
			}
			library->create_item(item_id);
			const String item_name = String(op.get("name", String::num_int64(item_id)));
			library->set_item_name(item_id, item_name);
			const String mesh_path = String(op.get("mesh", "")).strip_edges();
			if (mesh_path.is_empty()) {
				Ref<BoxMesh> box;
				box.instantiate();
				library->set_item_mesh(item_id, box);
			} else {
				Ref<Mesh> mesh = ResourceLoader::load(mesh_path, "Mesh");
				if (mesh.is_null()) {
					return invalid_params("mesh could not be loaded", param_error_data("mesh", "Mesh path", mesh_path));
				}
				library->set_item_mesh(item_id, mesh);
			}
			if (op.has("transform")) {
				Transform3D transform;
				if (!read_transform3d_value(op["transform"], transform)) {
					return invalid_params("transform must be a 12-number array", param_error_data("transform", "12 floats"));
				}
				library->set_item_mesh_transform(item_id, transform);
			}
		} else if (action == "remove_item") {
			const int item_id = int(op.get("id", -1));
			if (!library->has_item(item_id)) {
				return invalid_params("item does not exist", param_error_data("id", "existing item", item_id));
			}
			library->remove_item(item_id);
		} else {
			return invalid_params("unknown mesh library operation", param_error_data("operations.action", "create|add_item|remove_item", action));
		}
	}
	if (library.is_null()) {
		return invalid_params("operations did not create a mesh library", param_error_data("operations", "create"));
	}

	Dictionary data;
	data["path"] = path;
	data["item_count"] = library->get_item_count();
	Array items;
	const Vector<int> item_ids = library->get_item_list();
	for (int item_id : item_ids) {
		items.push_back(item_id);
	}
	data["items"] = items;
	data["dry_run"] = p_ctx.dry_run;
	data["would_save"] = should_save;
	if (!p_ctx.dry_run && should_save) {
		const Error error = ResourceSaver::save(library, path);
		if (error != OK) {
			Dictionary failure;
			failure["path"] = path;
			failure["error"] = (int)error;
			return ToolResult::failure("save_failed", "mesh library could not be saved", failure);
		}
	}
	data["saved"] = !p_ctx.dry_run && should_save;
	return ToolResult::success(data);
#else
	return ToolResult::failure("unsupported", "mesh_library.mutate is only available in an editor build");
#endif
}

ToolResult tool_tilemap_mutate(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	TilemapRef ref;
	ToolResult failure;
	Vector<TilemapRef> targets;
	Vector<Array> target_operations;
	Vector<int> target_layers;
	const bool per_node = p_ctx.args.has("targets");
	if (per_node) {
		const char *conflicts[] = { "node", "nodes", "operations" };
		for (const char *conflict : conflicts) {
			if (p_ctx.args.has(conflict)) {
				return invalid_params(String("targets cannot be combined with ") + conflict);
			}
		}
		Vector<String> node_paths;
		if (!parse_per_node_targets(p_ctx, true, node_paths, target_operations, target_layers, failure)) {
			return failure;
		}
		for (int i = 0; i < node_paths.size(); i++) {
			TilemapRef target;
			if (!parse_tilemap_target(p_ctx, node_paths[i], target, failure)) {
				return failure;
			}
			targets.push_back(target);
		}
	} else {
		if (!resolve_tilemap_targets(p_ctx, targets, failure)) {
			return failure;
		}
		if (!p_ctx.args.has("operations") || p_ctx.args["operations"].get_type() != Variant::ARRAY) {
			return invalid_params("operations must be an array");
		}
		const Array operations = p_ctx.args["operations"];
		if (operations.size() > kMaxOperations) {
			return ToolResult::failure("too_large", "too many tilemap operations in one call", param_error_data("operations", "at most 256 operations", operations.size()));
		}
		int shared_layer = 0;
		if (p_ctx.args.has("layer") && (!read_int_field(p_ctx.args, "layer", shared_layer) || shared_layer < 0)) {
			return invalid_params("layer must be a non-negative integer");
		}
		for (int i = 0; i < targets.size(); i++) {
			target_operations.push_back(operations);
			target_layers.push_back(shared_layer);
		}
	}
	ref = targets[0];
	EditorInterface *editor = EditorInterface::get_singleton();
	EditorUndoRedoManager *undo_redo = editor != nullptr ? editor->get_editor_undo_redo() : nullptr;
	if (undo_redo == nullptr) {
		return ToolResult::failure("precondition_failed", "the editor undo manager is not available");
	}
	if (!check_base_version(p_ctx, ref.scene.root, failure)) {
		return failure;
	}

	LocalVector<TileChange> changes;
	int cells_set = 0;
	int cells_erased = 0;
	int cells_skipped = 0;
	int terrain_operations = 0;
	int terrain_cells_requested = 0;
	int total_operations = 0;
	for (int target_index = 0; target_index < targets.size(); target_index++) {
		ref = targets[target_index];
		const Array &operations = target_operations[target_index];
		total_operations += operations.size();
		int default_layer_index = 0;
		if (!resolve_layer(ref, target_layers[target_index], default_layer_index, failure)) {
			return failure;
		}
		for (int i = 0; i < operations.size(); i++) {
		if (operations[i].get_type() != Variant::DICTIONARY) {
			return invalid_params("operation must be an object", param_error_data("operations", "array of objects", Variant()));
		}
		const Dictionary op = operations[i];
		String op_name;
		if (!op.has("op") || op["op"].get_type() != Variant::STRING) {
			return invalid_params("operation requires op", param_error_data("op", "string", Variant()));
		}
		op_name = op["op"];
		int layer = default_layer_index;
		if (op.has("layer")) {
			int requested = 0;
			if (!read_int_field(op, "layer", requested) || requested < 0) {
				return invalid_params("operation layer must be a non-negative integer", param_error_data("layer", "int >= 0", op.get("layer", Variant())));
			}
			if (!resolve_layer(ref, requested, layer, failure, i)) {
				return failure;
			}
		}

		if (op_name == "cell.set" || op_name == "cell.erase") {
			int x = 0;
			int y = 0;
			if (!read_int_field(op, "x", x) || !read_int_field(op, "y", y)) {
				return invalid_params("cell operation requires integer x and y", param_error_data("x/y", "int", Variant()));
			}
			TileChange change;
			change.target_index = target_index;
			change.layer = layer;
			change.coords = Vector2i(x, y);
			read_tile_cell(ref.scene.node, layer, change.coords, change.old_source, change.old_atlas, change.old_alternative);
			change.new_source = -1;
			change.new_atlas = Vector2i(-1, -1);
			change.new_alternative = 0;
			if (op_name == "cell.set") {
				if (!read_int_field(op, "source_id", change.new_source) || change.new_source < -1) {
					return invalid_params("cell.set requires source_id >= -1", param_error_data("source_id", "int >= -1", op.get("source_id", Variant())));
				}
				if (change.new_source >= 0) {
					int atlas[2] = {};
					if (!op.has("atlas") || !read_int_array(op["atlas"], 2, atlas) || atlas[0] < 0 || atlas[1] < 0) {
						return invalid_params("cell.set requires a non-negative atlas [x, y] when source_id >= 0", param_error_data("atlas", "[int, int]", op.get("atlas", Variant())));
					}
					change.new_atlas = Vector2i(atlas[0], atlas[1]);
					if (op.has("alternative_tile")) {
						if (!read_int_field(op, "alternative_tile", change.new_alternative) || change.new_alternative < 0) {
							return invalid_params("alternative_tile must be a non-negative integer", param_error_data("alternative_tile", "int >= 0", op.get("alternative_tile", Variant())));
						}
					}
					if (!validate_tile_reference(ref, change.new_source, change.new_atlas, failure, i, "source_id")) {
						return failure;
					}
				}
			}
			if (changes.size() >= kMaxOperationCells) {
				return ToolResult::failure("too_large", "tilemap mutation exceeds the cell limit", param_error_data("operations", "at most 4096 changed cells", changes.size() + 1));
			}
			changes.push_back(change);
			if (change.new_source < 0) {
				cells_erased++;
			} else {
				cells_set++;
			}
			continue;
		}

		if (op_name == "cells.fill") {
			int rect[4] = {};
			if (!op.has("rect") || !read_int_array(op["rect"], 4, rect) || rect[2] <= 0 || rect[3] <= 0) {
				return invalid_params("cells.fill requires rect [x, y, width, height] with positive size", param_error_data("rect", "[int, int, int, int]", op.get("rect", Variant())));
			}
			int source = -1;
			if (!read_int_field(op, "source_id", source) || source < -1) {
				return invalid_params("cells.fill requires source_id >= -1", param_error_data("source_id", "int >= -1", op.get("source_id", Variant())));
			}
			Vector2i atlas(-1, -1);
			int alternative = 0;
			if (source >= 0) {
				int atlas_values[2] = {};
				if (!op.has("atlas") || !read_int_array(op["atlas"], 2, atlas_values) || atlas_values[0] < 0 || atlas_values[1] < 0) {
					return invalid_params("cells.fill requires a non-negative atlas [x, y] when source_id >= 0", param_error_data("atlas", "[int, int]", op.get("atlas", Variant())));
				}
				atlas = Vector2i(atlas_values[0], atlas_values[1]);
				if (op.has("alternative_tile") && (!read_int_field(op, "alternative_tile", alternative) || alternative < 0)) {
					return invalid_params("alternative_tile must be a non-negative integer", param_error_data("alternative_tile", "int >= 0", op.get("alternative_tile", Variant())));
				}
				if (!validate_tile_reference(ref, source, atlas, failure, i, "source_id")) {
					return failure;
				}
			}
			const int64_t count = int64_t(rect[2]) * int64_t(rect[3]);
			if (count <= 0 || count > kMaxOperationCells) {
				return ToolResult::failure("too_large", "cells.fill rectangle exceeds the cell limit", param_error_data("rect", "area <= 4096", count));
			}
			if (rect[0] < -kMaxAbsCoord || rect[1] < -kMaxAbsCoord ||
					int64_t(rect[0]) + rect[2] > kMaxAbsCoord ||
					int64_t(rect[1]) + rect[3] > kMaxAbsCoord) {
				return invalid_params("cells.fill rectangle is outside the supported coordinate range");
			}
			for (int y = rect[1]; y < rect[1] + rect[3]; y++) {
				for (int x = rect[0]; x < rect[0] + rect[2]; x++) {
					if (changes.size() >= kMaxOperationCells) {
						return ToolResult::failure("too_large", "tilemap mutation exceeds the cell limit", param_error_data("operations", "at most 4096 changed cells", changes.size() + 1));
					}
					TileChange change;
			change.target_index = target_index;
					change.layer = layer;
					change.coords = Vector2i(x, y);
					read_tile_cell(ref.scene.node, layer, change.coords, change.old_source, change.old_atlas, change.old_alternative);
					change.new_source = source;
					change.new_atlas = atlas;
					change.new_alternative = alternative;
					changes.push_back(change);
					if (source < 0) {
						cells_erased++;
					} else {
						cells_set++;
					}
				}
			}
			continue;
		}

		if (op_name == "cells.random_fill") {
			int rect[4] = {};
			if (!op.has("rect") || !read_int_array(op["rect"], 4, rect) || rect[2] <= 0 || rect[3] <= 0) {
				return invalid_params("cells.random_fill requires rect [x, y, width, height] with positive size", param_error_data("rect", "[int, int, int, int]", op.get("rect", Variant())));
			}
			const int64_t count = int64_t(rect[2]) * int64_t(rect[3]);
			if (count <= 0 || count > kMaxOperationCells) {
				return ToolResult::failure("too_large", "cells.random_fill rectangle exceeds the cell limit", param_error_data("rect", "area <= 4096", count));
			}
			if (rect[0] < -kMaxAbsCoord || rect[1] < -kMaxAbsCoord ||
					int64_t(rect[0]) + rect[2] > kMaxAbsCoord ||
					int64_t(rect[1]) + rect[3] > kMaxAbsCoord) {
				return invalid_params("cells.random_fill rectangle is outside the supported coordinate range");
			}
			if (!op.has("tiles") || op["tiles"].get_type() != Variant::ARRAY) {
				return invalid_params("cells.random_fill requires a non-empty tiles array", param_error_data("tiles", "array of tile objects", op.get("tiles", Variant())));
			}
			const Array tile_array = op["tiles"];
			if (tile_array.is_empty() || tile_array.size() > 64) {
				return invalid_params("cells.random_fill tiles must contain 1..64 entries", param_error_data("tiles", "array length 1..64", tile_array.size()));
			}
			struct RandomTile {
				int source = -1;
				Vector2i atlas = Vector2i(-1, -1);
				int alternative = 0;
			};
			LocalVector<RandomTile> random_tiles;
			for (int t = 0; t < tile_array.size(); t++) {
				if (tile_array[t].get_type() != Variant::DICTIONARY) {
					return invalid_params("cells.random_fill tile entries must be objects", param_error_data("tiles", "array of objects", tile_array[t]));
				}
				const Dictionary tile = tile_array[t];
				RandomTile entry;
				if (!read_int_field(tile, "source_id", entry.source) || entry.source < -1) {
					return invalid_params("cells.random_fill tile source_id must be >= -1", param_error_data("tiles", "source_id >= -1", tile.get("source_id", Variant())));
				}
				if (entry.source >= 0) {
					int atlas[2] = {};
					if (!tile.has("atlas") || !read_int_array(tile["atlas"], 2, atlas) || atlas[0] < 0 || atlas[1] < 0) {
						return invalid_params("cells.random_fill tile requires a non-negative atlas [x, y]", param_error_data("tiles", "atlas [x, y]", tile.get("atlas", Variant())));
					}
					entry.atlas = Vector2i(atlas[0], atlas[1]);
					if (tile.has("alternative_tile") && (!read_int_field(tile, "alternative_tile", entry.alternative) || entry.alternative < 0)) {
						return invalid_params("cells.random_fill tile alternative_tile must be a non-negative integer", param_error_data("tiles", "alternative_tile >= 0", tile.get("alternative_tile", Variant())));
					}
					if (!validate_tile_reference(ref, entry.source, entry.atlas, failure, i, "tiles")) {
						return failure;
					}
				}
				random_tiles.push_back(entry);
			}
			double probability = 1.0;
			if (op.has("probability") && (!read_number(op["probability"], probability) || probability < 0.0 || probability > 1.0)) {
				return invalid_params("cells.random_fill probability must be between 0 and 1", param_error_data("probability", "number in [0, 1]", op.get("probability", Variant())));
			}
			int seed = 0;
			if (op.has("seed") && (!read_int_field(op, "seed", seed) || seed < 0)) {
				return invalid_params("cells.random_fill seed must be a non-negative integer", param_error_data("seed", "int >= 0", op.get("seed", Variant())));
			}
			RandomNumberGenerator rng;
			rng.set_seed(uint64_t(seed));
			for (int y = rect[1]; y < rect[1] + rect[3]; y++) {
				for (int x = rect[0]; x < rect[0] + rect[2]; x++) {
					if (probability <= 0.0 || rng.randf() >= probability) {
						cells_skipped++;
						continue;
					}
					const RandomTile &picked = random_tiles[rng.randi_range(0, int(random_tiles.size()) - 1)];
					if (changes.size() >= kMaxOperationCells) {
						return ToolResult::failure("too_large", "tilemap mutation exceeds the cell limit", param_error_data("operations", "at most 4096 changed cells", changes.size() + 1));
					}
					TileChange change;
			change.target_index = target_index;
					change.layer = layer;
					change.coords = Vector2i(x, y);
					read_tile_cell(ref.scene.node, layer, change.coords, change.old_source, change.old_atlas, change.old_alternative);
					change.new_source = picked.source;
					change.new_atlas = picked.source >= 0 ? picked.atlas : Vector2i(-1, -1);
					change.new_alternative = picked.source >= 0 ? picked.alternative : 0;
					changes.push_back(change);
					if (change.new_source < 0) {
						cells_erased++;
					} else {
						cells_set++;
					}
				}
			}
			continue;
		}

		if (op_name == "cells.terrain_connect" || op_name == "cells.terrain_path") {
			if (operations.size() != 1) {
				return invalid_params("cells.terrain_* must be the only operation in a call", param_error_data("operations", "exactly one terrain operation", operations.size()));
			}
			const bool is_path = op_name == "cells.terrain_path";
			TypedArray<Vector2i> terrain_cells;
			String cell_error;
			if (!read_terrain_cells(op[is_path ? "path" : "cells"], terrain_cells, cell_error)) {
				return invalid_params(cell_error, param_error_data(is_path ? "path" : "cells", "array of [x, y]", op.get(is_path ? "path" : "cells", Variant())));
			}
			int terrain_set = 0;
			int terrain = 0;
			if (!read_int_field(op, "terrain_set", terrain_set) || terrain_set < 0) {
				return invalid_params("cells.terrain_* requires terrain_set >= 0", param_error_data("terrain_set", "int >= 0", op.get("terrain_set", Variant())));
			}
			if (!read_int_field(op, "terrain", terrain) || terrain < 0) {
				return invalid_params("cells.terrain_* requires terrain >= 0", param_error_data("terrain", "int >= 0", op.get("terrain", Variant())));
			}
			bool ignore_empty_terrains = true;
			if (op.has("ignore_empty_terrains")) {
				if (op["ignore_empty_terrains"].get_type() != Variant::BOOL) {
					return invalid_params("ignore_empty_terrains must be a boolean");
				}
				ignore_empty_terrains = bool(op["ignore_empty_terrains"]);
			}
			const Ref<TileSet> tile_set = tilemap_tile_set(ref);
			if (tile_set.is_null()) {
				return ToolResult::failure("precondition_failed", "the target has no TileSet; terrain painting requires a TileSet with terrain data");
			}
			if (terrain_set >= tile_set->get_terrain_sets_count()) {
				return invalid_params("terrain_set is out of range", param_error_data("terrain_set", String("0..") + itos(tile_set->get_terrain_sets_count() - 1), terrain_set));
			}
			if (terrain >= tile_set->get_terrains_count(terrain_set)) {
				return invalid_params("terrain is out of range", param_error_data("terrain", String("0..") + itos(tile_set->get_terrains_count(terrain_set) - 1), terrain));
			}
			TileSnapshot before;
			snapshot_tile_cells(ref.scene.node, layer, before);
			if (before.coords.size() > kMaxOperationCells) {
				return ToolResult::failure("too_large", "terrain painting exceeds the cell limit", param_error_data("node", "at most 4096 used cells", before.coords.size()));
			}
			Node *clone = ref.scene.node->duplicate();
			if (clone == nullptr) {
				return ToolResult::failure("process_failed", "could not duplicate the TileMap node for terrain simulation");
			}
			const int changes_before = int(changes.size());
			if (!apply_terrain_cells(clone, layer, terrain_cells, terrain_set, terrain, ignore_empty_terrains, is_path)) {
				memdelete(clone);
				return invalid_params("cells.terrain_* target must be a TileMapLayer or legacy TileMap");
			}
			TileSnapshot after;
			snapshot_tile_cells(clone, layer, after);
			memdelete(clone);
			append_terrain_changes(before, after, target_index, layer, changes);
			const int produced = int(changes.size()) - changes_before;
			if (produced > kMaxOperationCells) {
				return ToolResult::failure("too_large", "terrain painting changed too many cells", param_error_data("cells", "at most 4096 changed cells", produced));
			}
			terrain_operations++;
			terrain_cells_requested += terrain_cells.size();
			continue;
		}

		if (op_name == "layer.clear") {
			TypedArray<Vector2i> used;
			if (ref.layer_node != nullptr) {
				used = ref.layer_node->get_used_cells();
			} else {
				used = ref.tilemap->get_used_cells(layer);
			}
			if (used.size() > kMaxOperationCells) {
				return ToolResult::failure("too_large", "layer.clear exceeds the cell limit", param_error_data("layer", "layer with <= 4096 used cells", used.size()));
			}
			for (int j = 0; j < used.size(); j++) {
				TileChange change;
			change.target_index = target_index;
				change.layer = layer;
				change.coords = used[j];
				read_tile_cell(ref.scene.node, layer, change.coords, change.old_source, change.old_atlas, change.old_alternative);
				change.new_source = -1;
				change.new_atlas = Vector2i(-1, -1);
				change.new_alternative = 0;
				changes.push_back(change);
				cells_erased++;
			}
			continue;
		}

		Dictionary data;
		data["operation_index"] = i;
		data["op"] = op_name;
		data["allowed"] = "cell.set,cell.erase,cells.fill,cells.random_fill,cells.terrain_connect,cells.terrain_path,layer.clear";
		return ToolResult::failure("invalid_params", "unknown tilemap operation", data);
	}
	}

	Dictionary data;
	Array node_paths;
	for (int i = 0; i < targets.size(); i++) {
		node_paths.push_back(node_logical_path(targets[i].scene.root, targets[i].scene.node));
	}
	data["node"] = node_logical_path(ref.scene.root, ref.scene.node);
	data["nodes"] = node_paths;
	data["target_count"] = targets.size();
	data["batch_mode"] = per_node ? "per_node" : "shared";
	data["class"] = ref.scene.node->get_class();
	data["operation_count"] = total_operations;
	data["cells_changed"] = changes.size();
	data["cells_set"] = cells_set;
	data["cells_erased"] = cells_erased;
	data["cells_skipped"] = cells_skipped;
	data["terrain_operations"] = terrain_operations;
	data["terrain_cells_requested"] = terrain_cells_requested;
	data["changed"] = !changes.is_empty();
	data["undo_recorded"] = false;
	data["scene_version"] = int64_t(p_ctx.host->get_scene_version(ref.scene.root));
	if (p_ctx.dry_run) {
		data["dry_run"] = true;
		return ToolResult::success(data);
	}
	if (changes.is_empty()) {
		return ToolResult::success(data);
	}
	undo_redo->create_action("Agent: tilemap.mutate", UndoRedo::MERGE_DISABLE, ref.scene.root);
	for (int i = 0; i < int(changes.size()); i++) {
		add_tile_method(undo_redo, targets[changes[i].target_index], changes[i], false);
		add_tile_method(undo_redo, targets[changes[i].target_index], changes[i], true);
	}
	undo_redo->commit_action(true);
	static uint64_t sequence_counter = 0;
	const uint64_t sequence = ++sequence_counter;
	data["undo_recorded"] = true;
	data["undo_seq"] = int64_t(sequence);
	data["scene_version"] = int64_t(p_ctx.host->get_scene_version(ref.scene.root));
	ToolResult result = ToolResult::success(data);
	result.undo_seq = sequence;
	return result;
#else
	return ToolResult::failure("unsupported", "tilemap.mutate is only available in an editor build");
#endif
}

ToolResult tool_gridmap_query(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	GridmapRef ref;
	ToolResult failure;
	if (!parse_gridmap(p_ctx, ref, failure)) {
		return failure;
	}
	int limit = 512;
	if (p_ctx.args.has("limit") && (!read_int_field(p_ctx.args, "limit", limit) || limit < 1 || limit > kMaxQueryCells)) {
		return invalid_params("limit must be an integer between 1 and 4096");
	}
	bool has_bounds = p_ctx.args.has("min") || p_ctx.args.has("max");
	Vector3i bounds_min;
	Vector3i bounds_max;
	if (has_bounds) {
		int min_values[3] = {};
		int max_values[3] = {};
		if (!p_ctx.args.has("min") || !p_ctx.args.has("max") ||
				!read_int_array(p_ctx.args["min"], 3, min_values) ||
				!read_int_array(p_ctx.args["max"], 3, max_values)) {
			return invalid_params("min and max must both be [x, y, z] integer arrays");
		}
		bounds_min = Vector3i(min_values[0], min_values[1], min_values[2]);
		bounds_max = Vector3i(max_values[0], max_values[1], max_values[2]);
		if (bounds_min.x > bounds_max.x || bounds_min.y > bounds_max.y || bounds_min.z > bounds_max.z) {
			return invalid_params("min must be less than or equal to max on every axis");
		}
	}
	bool has_item = p_ctx.args.has("item");
	int item_filter = -1;
	if (has_item && (!read_int_field(p_ctx.args, "item", item_filter) || item_filter < -1)) {
		return invalid_params("item must be an integer >= -1");
	}
	bool include_library = true;
	if (p_ctx.args.has("include_library")) {
		if (p_ctx.args["include_library"].get_type() != Variant::BOOL) {
			return invalid_params("include_library must be a boolean");
		}
		include_library = bool(p_ctx.args["include_library"]);
	}

	TypedArray<Vector3i> used = item_filter >= 0 ? ref.gridmap->get_used_cells_by_item(item_filter) : ref.gridmap->get_used_cells();
	Array cells;
	int total = 0;
	bool truncated = false;
	for (int i = 0; i < used.size(); i++) {
		const Vector3i coords = used[i];
		if (has_bounds && (coords.x < bounds_min.x || coords.y < bounds_min.y || coords.z < bounds_min.z ||
								  coords.x > bounds_max.x || coords.y > bounds_max.y || coords.z > bounds_max.z)) {
			continue;
		}
		total++;
		if (cells.size() >= limit) {
			truncated = true;
			continue;
		}
		Dictionary cell;
		cell["x"] = coords.x;
		cell["y"] = coords.y;
		cell["z"] = coords.z;
		cell["item"] = ref.gridmap->get_cell_item(coords);
		cell["orientation"] = ref.gridmap->get_cell_item_orientation(coords);
		cells.push_back(cell);
	}

	Dictionary data;
	data["node"] = node_logical_path(ref.scene.root, ref.scene.node);
	data["class"] = ref.scene.node->get_class();
	data["cell_size"] = vec3_array(ref.gridmap->get_cell_size());
	data["octant_size"] = ref.gridmap->get_octant_size();
	data["used_cells"] = cells;
	data["used_cell_count"] = cells.size();
	data["total_used_cells"] = total;
	data["truncated"] = truncated;
	data["scene_version"] = int64_t(p_ctx.host->get_scene_version(ref.scene.root));
	if (include_library) {
		bool library_truncated = false;
		data["mesh_library"] = mesh_library_summary(ref.gridmap->get_mesh_library(), library_truncated);
		data["mesh_library_truncated"] = library_truncated;
	}
	Array warnings;
	if (truncated) {
		warnings.push_back("grid cell list was truncated at the requested limit");
	}
	return ToolResult::success(data, warnings);
#else
	return ToolResult::failure("unsupported", "gridmap.query is only available in an editor build");
#endif
}

ToolResult tool_gridmap_mutate(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	GridmapRef ref;
	ToolResult failure;
	Vector<GridmapRef> targets;
	Vector<Array> target_operations;
	Vector<int> target_layers;
	const bool per_node = p_ctx.args.has("targets");
	if (per_node) {
		const char *conflicts[] = { "node", "nodes", "operations" };
		for (const char *conflict : conflicts) {
			if (p_ctx.args.has(conflict)) {
				return invalid_params(String("targets cannot be combined with ") + conflict);
			}
		}
		Vector<String> node_paths;
		if (!parse_per_node_targets(p_ctx, false, node_paths, target_operations, target_layers, failure)) {
			return failure;
		}
		for (int i = 0; i < node_paths.size(); i++) {
			GridmapRef target;
			if (!parse_gridmap_target(p_ctx, node_paths[i], target, failure)) {
				return failure;
			}
			targets.push_back(target);
		}
	} else {
		if (!resolve_gridmap_targets(p_ctx, targets, failure)) {
			return failure;
		}
		if (!p_ctx.args.has("operations") || p_ctx.args["operations"].get_type() != Variant::ARRAY) {
			return invalid_params("operations must be an array");
		}
		const Array operations = p_ctx.args["operations"];
		if (operations.size() > kMaxOperations) {
			return ToolResult::failure("too_large", "too many gridmap operations in one call", param_error_data("operations", "at most 256 operations", operations.size()));
		}
		for (int i = 0; i < targets.size(); i++) {
			target_operations.push_back(operations);
			target_layers.push_back(0);
		}
	}
	ref = targets[0];
	EditorInterface *editor = EditorInterface::get_singleton();
	EditorUndoRedoManager *undo_redo = editor != nullptr ? editor->get_editor_undo_redo() : nullptr;
	if (undo_redo == nullptr) {
		return ToolResult::failure("precondition_failed", "the editor undo manager is not available");
	}
	if (!check_base_version(p_ctx, ref.scene.root, failure)) {
		return failure;
	}

	LocalVector<GridChange> changes;
	int cells_set = 0;
	int cells_erased = 0;
	int cells_skipped = 0;
	int total_operations = 0;
	for (int target_index = 0; target_index < targets.size(); target_index++) {
		ref = targets[target_index];
		const Array &operations = target_operations[target_index];
		total_operations += operations.size();
		for (int i = 0; i < operations.size(); i++) {
		if (operations[i].get_type() != Variant::DICTIONARY) {
			return invalid_params("operation must be an object", param_error_data("operations", "array of objects", Variant()));
		}
		const Dictionary op = operations[i];
		String op_name;
		if (!op.has("op") || op["op"].get_type() != Variant::STRING) {
			return invalid_params("operation requires op", param_error_data("op", "string", Variant()));
		}
		op_name = op["op"];

		if (op_name == "cell.set" || op_name == "cell.erase") {
			int values[3] = {};
			if (!read_int_field(op, "x", values[0]) || !read_int_field(op, "y", values[1]) || !read_int_field(op, "z", values[2])) {
				return invalid_params("grid cell operation requires integer x, y and z", param_error_data("x/y/z", "int", Variant()));
			}
			GridChange change;
			change.target_index = target_index;
			change.coords = Vector3i(values[0], values[1], values[2]);
			change.old_item = ref.gridmap->get_cell_item(change.coords);
			change.old_orientation = change.old_item >= 0 ? ref.gridmap->get_cell_item_orientation(change.coords) : 0;
			change.new_item = -1;
			change.new_orientation = 0;
			if (op_name == "cell.set") {
				if (!read_int_field(op, "item", change.new_item) || change.new_item < -1) {
					return invalid_params("cell.set requires item >= -1", param_error_data("item", "int >= -1", op.get("item", Variant())));
				}
				if (op.has("orientation")) {
					if (!read_int_field(op, "orientation", change.new_orientation) || change.new_orientation < 0 || change.new_orientation > 23) {
						return invalid_params("orientation must be an integer between 0 and 23", param_error_data("orientation", "0..23", op.get("orientation", Variant())));
					}
				}
				if (!validate_grid_item(ref, change.new_item, failure, i)) {
					return failure;
				}
			}
			if (changes.size() >= kMaxOperationCells) {
				return ToolResult::failure("too_large", "gridmap mutation exceeds the cell limit", param_error_data("operations", "at most 4096 changed cells", changes.size() + 1));
			}
			changes.push_back(change);
			if (change.new_item < 0) {
				cells_erased++;
			} else {
				cells_set++;
			}
			continue;
		}

		if (op_name == "cells.fill") {
			int min_values[3] = {};
			int max_values[3] = {};
			if (!op.has("min") || !op.has("max") ||
					!read_int_array(op["min"], 3, min_values) || !read_int_array(op["max"], 3, max_values)) {
				return invalid_params("cells.fill requires min and max [x, y, z] arrays", param_error_data("min/max", "[int, int, int]", Variant()));
			}
			const Vector3i min = Vector3i(min_values[0], min_values[1], min_values[2]);
			const Vector3i max = Vector3i(max_values[0], max_values[1], max_values[2]);
			if (min.x > max.x || min.y > max.y || min.z > max.z) {
				return invalid_params("cells.fill min must be less than or equal to max on every axis");
			}
			int item = -1;
			if (!read_int_field(op, "item", item) || item < -1) {
				return invalid_params("cells.fill requires item >= -1", param_error_data("item", "int >= -1", op.get("item", Variant())));
			}
			int orientation = 0;
			if (op.has("orientation") && (!read_int_field(op, "orientation", orientation) || orientation < 0 || orientation > 23)) {
				return invalid_params("orientation must be an integer between 0 and 23", param_error_data("orientation", "0..23", op.get("orientation", Variant())));
			}
			if (!validate_grid_item(ref, item, failure, i)) {
				return failure;
			}
			const int64_t count = (int64_t(max.x) - int64_t(min.x) + 1) *
					(int64_t(max.y) - int64_t(min.y) + 1) *
					(int64_t(max.z) - int64_t(min.z) + 1);
			if (count <= 0 || count > kMaxOperationCells) {
				return ToolResult::failure("too_large", "cells.fill volume exceeds the cell limit", param_error_data("min/max", "volume <= 4096", count));
			}
			if (min.x < -kMaxAbsCoord || min.y < -kMaxAbsCoord || min.z < -kMaxAbsCoord ||
					max.x > kMaxAbsCoord || max.y > kMaxAbsCoord || max.z > kMaxAbsCoord) {
				return invalid_params("cells.fill bounds are outside the supported coordinate range");
			}
			for (int z = min.z; z <= max.z; z++) {
				for (int y = min.y; y <= max.y; y++) {
					for (int x = min.x; x <= max.x; x++) {
						if (changes.size() >= kMaxOperationCells) {
							return ToolResult::failure("too_large", "gridmap mutation exceeds the cell limit", param_error_data("operations", "at most 4096 changed cells", changes.size() + 1));
						}
						GridChange change;
			change.target_index = target_index;
						change.coords = Vector3i(x, y, z);
						change.old_item = ref.gridmap->get_cell_item(change.coords);
						change.old_orientation = change.old_item >= 0 ? ref.gridmap->get_cell_item_orientation(change.coords) : 0;
						change.new_item = item;
						change.new_orientation = item >= 0 ? orientation : 0;
						changes.push_back(change);
						if (item < 0) {
							cells_erased++;
						} else {
							cells_set++;
						}
					}
				}
			}
			continue;
		}

		if (op_name == "cells.random_fill") {
			int min_values[3] = {};
			int max_values[3] = {};
			if (!op.has("min") || !op.has("max") ||
					!read_int_array(op["min"], 3, min_values) || !read_int_array(op["max"], 3, max_values)) {
				return invalid_params("cells.random_fill requires min and max [x, y, z] arrays", param_error_data("min/max", "[int, int, int]", Variant()));
			}
			const Vector3i min = Vector3i(min_values[0], min_values[1], min_values[2]);
			const Vector3i max = Vector3i(max_values[0], max_values[1], max_values[2]);
			if (min.x > max.x || min.y > max.y || min.z > max.z) {
				return invalid_params("cells.random_fill min must be less than or equal to max on every axis");
			}
			const int64_t count = (int64_t(max.x) - int64_t(min.x) + 1) *
					(int64_t(max.y) - int64_t(min.y) + 1) *
					(int64_t(max.z) - int64_t(min.z) + 1);
			if (count <= 0 || count > kMaxOperationCells) {
				return ToolResult::failure("too_large", "cells.random_fill volume exceeds the cell limit", param_error_data("min/max", "volume <= 4096", count));
			}
			if (min.x < -kMaxAbsCoord || min.y < -kMaxAbsCoord || min.z < -kMaxAbsCoord ||
					max.x > kMaxAbsCoord || max.y > kMaxAbsCoord || max.z > kMaxAbsCoord) {
				return invalid_params("cells.random_fill bounds are outside the supported coordinate range");
			}
			if (!op.has("items") || op["items"].get_type() != Variant::ARRAY) {
				return invalid_params("cells.random_fill requires a non-empty items array", param_error_data("items", "array of item objects", op.get("items", Variant())));
			}
			const Array item_array = op["items"];
			if (item_array.is_empty() || item_array.size() > 64) {
				return invalid_params("cells.random_fill items must contain 1..64 entries", param_error_data("items", "array length 1..64", item_array.size()));
			}
			struct RandomItem {
				int item = -1;
				int orientation = 0;
			};
			LocalVector<RandomItem> random_items;
			for (int t = 0; t < item_array.size(); t++) {
				if (item_array[t].get_type() != Variant::DICTIONARY) {
					return invalid_params("cells.random_fill item entries must be objects", param_error_data("items", "array of objects", item_array[t]));
				}
				const Dictionary item_value = item_array[t];
				RandomItem entry;
				if (!read_int_field(item_value, "item", entry.item) || entry.item < -1) {
					return invalid_params("cells.random_fill item must be >= -1", param_error_data("items", "item >= -1", item_value.get("item", Variant())));
				}
				if (item_value.has("orientation") && (!read_int_field(item_value, "orientation", entry.orientation) || entry.orientation < 0 || entry.orientation > 23)) {
					return invalid_params("cells.random_fill orientation must be between 0 and 23", param_error_data("items", "orientation 0..23", item_value.get("orientation", Variant())));
				}
				if (!validate_grid_item(ref, entry.item, failure, i)) {
					return failure;
				}
				random_items.push_back(entry);
			}
			double probability = 1.0;
			if (op.has("probability") && (!read_number(op["probability"], probability) || probability < 0.0 || probability > 1.0)) {
				return invalid_params("cells.random_fill probability must be between 0 and 1", param_error_data("probability", "number in [0, 1]", op.get("probability", Variant())));
			}
			int seed = 0;
			if (op.has("seed") && (!read_int_field(op, "seed", seed) || seed < 0)) {
				return invalid_params("cells.random_fill seed must be a non-negative integer", param_error_data("seed", "int >= 0", op.get("seed", Variant())));
			}
			RandomNumberGenerator rng;
			rng.set_seed(uint64_t(seed));
			for (int z = min.z; z <= max.z; z++) {
				for (int y = min.y; y <= max.y; y++) {
					for (int x = min.x; x <= max.x; x++) {
						if (probability <= 0.0 || rng.randf() >= probability) {
							cells_skipped++;
							continue;
						}
						const RandomItem &picked = random_items[rng.randi_range(0, int(random_items.size()) - 1)];
						if (changes.size() >= kMaxOperationCells) {
							return ToolResult::failure("too_large", "gridmap mutation exceeds the cell limit", param_error_data("operations", "at most 4096 changed cells", changes.size() + 1));
						}
						GridChange change;
			change.target_index = target_index;
						change.coords = Vector3i(x, y, z);
						change.old_item = ref.gridmap->get_cell_item(change.coords);
						change.old_orientation = change.old_item >= 0 ? ref.gridmap->get_cell_item_orientation(change.coords) : 0;
						change.new_item = picked.item;
						change.new_orientation = picked.item >= 0 ? picked.orientation : 0;
						changes.push_back(change);
						if (change.new_item < 0) {
							cells_erased++;
						} else {
							cells_set++;
						}
					}
				}
			}
			continue;
		}

		if (op_name == "cells.clear") {
			const TypedArray<Vector3i> used = ref.gridmap->get_used_cells();
			if (used.size() > kMaxOperationCells) {
				return ToolResult::failure("too_large", "cells.clear exceeds the cell limit", param_error_data("operations", "<= 4096 used cells", used.size()));
			}
			for (int j = 0; j < used.size(); j++) {
				GridChange change;
			change.target_index = target_index;
				change.coords = used[j];
				change.old_item = ref.gridmap->get_cell_item(change.coords);
				change.old_orientation = change.old_item >= 0 ? ref.gridmap->get_cell_item_orientation(change.coords) : 0;
				change.new_item = -1;
				change.new_orientation = 0;
				changes.push_back(change);
				cells_erased++;
			}
			continue;
		}

		Dictionary data;
		data["operation_index"] = i;
		data["op"] = op_name;
		data["allowed"] = "cell.set,cell.erase,cells.fill,cells.random_fill,cells.clear";
		return ToolResult::failure("invalid_params", "unknown gridmap operation", data);
	}
	}

	Dictionary data;
	Array node_paths;
	for (int i = 0; i < targets.size(); i++) {
		node_paths.push_back(node_logical_path(targets[i].scene.root, targets[i].scene.node));
	}
	data["node"] = node_logical_path(ref.scene.root, ref.scene.node);
	data["nodes"] = node_paths;
	data["target_count"] = targets.size();
	data["batch_mode"] = per_node ? "per_node" : "shared";
	data["class"] = ref.scene.node->get_class();
	data["operation_count"] = total_operations;
	data["cells_changed"] = changes.size();
	data["cells_set"] = cells_set;
	data["cells_erased"] = cells_erased;
	data["cells_skipped"] = cells_skipped;
	data["changed"] = !changes.is_empty();
	data["undo_recorded"] = false;
	data["scene_version"] = int64_t(p_ctx.host->get_scene_version(ref.scene.root));
	if (p_ctx.dry_run) {
		data["dry_run"] = true;
		return ToolResult::success(data);
	}
	if (changes.is_empty()) {
		return ToolResult::success(data);
	}
	undo_redo->create_action("Agent: gridmap.mutate", UndoRedo::MERGE_DISABLE, ref.scene.root);
	for (int i = 0; i < int(changes.size()); i++) {
		const GridChange &change = changes[i];
		const GridmapRef &target = targets[change.target_index];
		undo_redo->add_do_method(target.gridmap, "set_cell_item", change.coords, change.new_item, change.new_orientation);
		undo_redo->add_undo_method(target.gridmap, "set_cell_item", change.coords, change.old_item, change.old_orientation);
	}
	undo_redo->commit_action(true);
	static uint64_t sequence_counter = 0;
	const uint64_t sequence = ++sequence_counter;
	data["undo_recorded"] = true;
	data["undo_seq"] = int64_t(sequence);
	data["scene_version"] = int64_t(p_ctx.host->get_scene_version(ref.scene.root));
	ToolResult result = ToolResult::success(data);
	result.undo_seq = sequence;
	return result;
#else
	return ToolResult::failure("unsupported", "gridmap.mutate is only available in an editor build");
#endif
}

} // namespace agent
