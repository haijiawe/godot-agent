/**************************************************************************/
/*  tilemap_tools.cpp                                                     */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/

// tilemap.* / gridmap.*：二维单格与三维单格的最小读写闭环。
//
// 两类工具都只做"一格"：读一格、改一格。批量铺图属于上层编排，不该让一个
// 工具在单帧里遍历上万个格子。改格子的 set_* 全部进 UndoRedo：这是场景文档
// 的一部分，用户按 Ctrl+Z 必须能撤掉。
//
// 兼容 TileMap 与 TileMapLayer：Godot 4 仍保留 TileMap（内部是多层），但新场景
// 默认用 TileMapLayer。get_cell / set_cell 走对象类型分叉，layer 参数只对 TileMap
// 生效；TileMapLayer 传非零 layer 会明确拒绝，避免"以为改的是第 3 层"。

#include "tools/builtin/scene/scene_internal.h"

#include "modules/gridmap/grid_map.h"
#include "modules/tilemap/tile_map.h"
#include "modules/tilemap/tile_map_layer.h"

#include "undo/undo_seam.h"

namespace agenthost {
namespace {

bool _require_undo(ToolContext &p_ctx, ToolOutcome &r_out) {
	if (p_ctx.undo == nullptr || !p_ctx.undo->is_available()) {
		r_out = ToolOutcome::failure(rpc::ErrorCode::CapabilityDenied,
				String::utf8("这个进程没有可用的撤销栈（模板构建或编辑器未初始化），写操作一律不可用"));
		return false;
	}
	if (p_ctx.undo->has_open_transaction()) {
		r_out = ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("上一个写操作的事务还没结束（commit 或 abort），请稍后重试"));
		return false;
	}
	return true;
}

int64_t _write_seq(ToolContext &p_ctx) {
	if (p_ctx.dry_run || p_ctx.undo == nullptr) {
		return 0;
	}
	return int64_t(p_ctx.undo->get_stats().get("commit", 0));
}

// editor.undo 的 agent_only 过滤只看动作名前缀。P5 的 tilemap/gridmap 写工具
// 必须和 scene.* 一样带 "[agent] "，否则用户/agent 调 editor.undo(agent_only=true)
// 撤不掉它们（工具看起来成功，撤销却返回 precondition_failed）。
String _agent_action(const String &p_what) {
	return String("[agent] ") + p_what;
}

bool _resolve_node_arg(ToolContext &p_ctx, Node *&r_node, ToolOutcome &r_failure) {
	const String path = (*p_ctx.args)["node"];
	String root_error;
	Node *root = scene_detail::_current_scene_root(root_error);
	if (root == nullptr) {
		r_failure = ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, root_error);
		return false;
	}
	Node *node = scene_detail::_resolve_scene_node(root, path);
	if (node == nullptr) {
		Dictionary data;
		data["path"] = path;
		data["param"] = "node";
		data["fix"] = String::utf8("先用 scene.node.find 确认节点存在；路径形如 /root/Main/TileMap");
		r_failure = ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("当前场景里找不到节点 \"%s\""), path), data);
		return false;
	}
	r_node = node;
	return true;
}

ToolOutcome _wrong_class(const String &p_path, Node *p_node, const char *p_expected) {
	Dictionary data;
	data["path"] = p_path;
	data["expected"] = String(p_expected);
	data["got"] = p_node->get_class();
	return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
			vformat(String::utf8("节点 \"%s\" 是 %s，不是 %s"), p_path, p_node->get_class(), p_expected), data);
}

struct TileCell {
	int source_id = -1;
	Vector2i atlas = Vector2i(-1, -1);
	int alternative = -1;
	bool operator==(const TileCell &p_other) const {
		return source_id == p_other.source_id && atlas == p_other.atlas && alternative == p_other.alternative;
	}
};

TileCell _read_tile(Node *p_node, int p_layer, const Vector2i &p_coords) {
	TileCell cell;
	if (TileMapLayer *layer = Object::cast_to<TileMapLayer>(p_node)) {
		const TileMapCell raw = layer->get_cell(p_coords);
		cell.source_id = raw.source_id;
		cell.atlas = raw.get_atlas_coords();
		cell.alternative = raw.alternative_tile;
	} else if (TileMap *tilemap = Object::cast_to<TileMap>(p_node)) {
		cell.source_id = tilemap->get_cell_source_id(p_layer, p_coords);
		cell.atlas = tilemap->get_cell_atlas_coords(p_layer, p_coords);
		cell.alternative = tilemap->get_cell_alternative_tile(p_layer, p_coords);
	}
	return cell;
}

Dictionary _tile_to_dict(const TileCell &p_cell) {
	Dictionary out;
	out["source_id"] = p_cell.source_id;
	Array atlas;
	atlas.push_back(p_cell.atlas.x);
	atlas.push_back(p_cell.atlas.y);
	out["atlas"] = atlas;
	out["alternative_tile"] = p_cell.alternative;
	out["empty"] = p_cell.source_id < 0;
	return out;
}

ToolOutcome _tool_tilemap_get_cell(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	Node *node = nullptr;
	ToolOutcome failure;
	if (!_resolve_node_arg(p_ctx, node, failure)) {
		return failure;
	}
	if (!Object::cast_to<TileMapLayer>(node) && !Object::cast_to<TileMap>(node)) {
		return _wrong_class(args["node"], node, "TileMap 或 TileMapLayer");
	}
	const int layer = args.has("layer") ? int(args["layer"]) : 0;
	const Vector2i coords = Vector2i(int(args["x"]), int(args["y"]));
	if (TileMapLayer *layer_node = Object::cast_to<TileMapLayer>(node)) {
		if (layer != 0) {
			Dictionary data;
			data["param"] = "layer";
			data["got"] = layer;
			data["fix"] = String::utf8("TileMapLayer 没有 layer 参数；要改多层请用 TileMap 节点，或直接对目标 TileMapLayer 操作");
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("TileMapLayer 只接受 layer=0"), data);
		}
		(void)layer_node;
	} else if (TileMap *tilemap = Object::cast_to<TileMap>(node)) {
		if (layer < 0 || layer >= tilemap->get_layers_count()) {
			Dictionary data;
			data["param"] = "layer";
			data["min"] = 0;
			data["max"] = tilemap->get_layers_count() - 1;
			data["got"] = layer;
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("layer 必须在 0..%d 之间（这个 TileMap 的层数）"),
							tilemap->get_layers_count() - 1), data);
		}
	}
	Dictionary result;
	result["node"] = scene_detail::scene_path(node);
	result["class"] = node->get_class();
	result["layer"] = layer;
	result["cell"] = _tile_to_dict(_read_tile(node, layer, coords));
	return ToolOutcome::success(result);
}

ToolOutcome _tool_tilemap_set_cell(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	Node *node = nullptr;
	ToolOutcome failure;
	if (!_resolve_node_arg(p_ctx, node, failure)) {
		return failure;
	}
	const bool is_layer = Object::cast_to<TileMapLayer>(node) != nullptr;
	if (!is_layer && !Object::cast_to<TileMap>(node)) {
		return _wrong_class(args["node"], node, "TileMap 或 TileMapLayer");
	}
	const int layer = args.has("layer") ? int(args["layer"]) : 0;
	if (is_layer && layer != 0) {
		Dictionary data;
		data["param"] = "layer";
		data["got"] = layer;
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("TileMapLayer 只接受 layer=0"), data);
	}
	if (!is_layer) {
		TileMap *tilemap = Object::cast_to<TileMap>(node);
		if (layer < 0 || layer >= tilemap->get_layers_count()) {
			Dictionary data;
			data["param"] = "layer";
			data["min"] = 0;
			data["max"] = tilemap->get_layers_count() - 1;
			data["got"] = layer;
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("layer 必须在 0..%d 之间（这个 TileMap 的层数）"),
							tilemap->get_layers_count() - 1), data);
		}
	}
	const Vector2i coords = Vector2i(int(args["x"]), int(args["y"]));
	const int source_id = args["source_id"];
	const int atlas_x = args["atlas_x"];
	const int atlas_y = args["atlas_y"];
	const int alternative = args.has("alternative_tile") ? int(args["alternative_tile"]) : 0;
	if (source_id < -1) {
		Dictionary data;
		data["param"] = "source_id";
		data["min"] = -1;
		data["got"] = source_id;
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("source_id 必须是 -1（清空）或非负整数"), data);
	}
	if (source_id >= 0 && (atlas_x < 0 || atlas_y < 0)) {
		Dictionary data;
		data["param"] = "atlas_x";
		data["fix"] = String::utf8("放置图块时 atlas_x/atlas_y 必须 >= 0；只清空时才用 source_id=-1");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("放置图块时必须给非负的 atlas_x 与 atlas_y"), data);
	}

	TileCell old_cell = _read_tile(node, layer, coords);
	TileCell new_cell;
	new_cell.source_id = source_id;
	new_cell.atlas = source_id >= 0 ? Vector2i(atlas_x, atlas_y) : Vector2i(-1, -1);
	new_cell.alternative = source_id >= 0 ? alternative : -1;
	if (old_cell == new_cell) {
		Dictionary result;
		result["node"] = scene_detail::scene_path(node);
		result["layer"] = layer;
		result["old_cell"] = _tile_to_dict(old_cell);
		result["new_cell"] = _tile_to_dict(new_cell);
		result["changed"] = false;
		return ToolOutcome::success(result);
	}
	if (p_ctx.dry_run) {
		Dictionary result;
		result["node"] = scene_detail::scene_path(node);
		result["layer"] = layer;
		result["old_cell"] = _tile_to_dict(old_cell);
		result["new_cell"] = _tile_to_dict(new_cell);
		result["would_set"] = true;
		return ToolOutcome::success(result);
	}

	ToolOutcome deny;
	if (!_require_undo(p_ctx, deny)) {
		return deny;
	}
	const UndoOutcome begun = p_ctx.undo->begin(
			_agent_action(vformat(String::utf8("设置 %s 图块 (%d,%d)"), String(node->get_name()), coords.x, coords.y)));
	if (!begun.ok()) {
		Dictionary data;
		data["detail"] = begun.detail;
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, begun.detail, data);
	}

	Vector<Variant> do_args;
	Vector<Variant> undo_args;
	if (is_layer) {
		do_args.push_back(coords);
		do_args.push_back(new_cell.source_id);
		do_args.push_back(new_cell.atlas);
		do_args.push_back(new_cell.alternative);
		undo_args.push_back(coords);
		undo_args.push_back(old_cell.source_id);
		undo_args.push_back(old_cell.atlas);
		undo_args.push_back(old_cell.alternative);
	} else {
		do_args.push_back(layer);
		do_args.push_back(coords);
		do_args.push_back(new_cell.source_id);
		do_args.push_back(new_cell.atlas);
		do_args.push_back(new_cell.alternative);
		undo_args.push_back(layer);
		undo_args.push_back(coords);
		undo_args.push_back(old_cell.source_id);
		undo_args.push_back(old_cell.atlas);
		undo_args.push_back(old_cell.alternative);
	}
	const UndoOutcome reg_do = p_ctx.undo->add_call(UndoOp::Do, node, "set_cell", do_args);
	if (!reg_do.ok()) {
		p_ctx.undo->abort();
		Dictionary data;
		data["detail"] = reg_do.detail;
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, reg_do.detail, data);
	}
	const UndoOutcome reg_undo = p_ctx.undo->add_call(UndoOp::Undo, node, "set_cell", undo_args);
	if (!reg_undo.ok()) {
		p_ctx.undo->abort();
		Dictionary data;
		data["detail"] = reg_undo.detail;
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, reg_undo.detail, data);
	}
	const UndoOutcome committed = p_ctx.undo->commit();
	if (!committed.ok()) {
		Dictionary data;
		data["detail"] = committed.detail;
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, committed.detail, data);
	}
	ToolOutcome out = ToolOutcome::success([&]() {
		Dictionary result;
		result["node"] = scene_detail::scene_path(node);
		result["layer"] = layer;
		result["old_cell"] = _tile_to_dict(old_cell);
		result["new_cell"] = _tile_to_dict(_read_tile(node, layer, coords));
		result["changed"] = true;
		return Variant(result);
	}());
	out.undo_seq = _write_seq(p_ctx);
	return out;
}

// ---------------------------------------------------------------------------
// GridMap：三维单格
// ---------------------------------------------------------------------------

bool _resolve_gridmap(ToolContext &p_ctx, GridMap *&r_grid, Node *&r_node, ToolOutcome &r_failure) {
	Node *node = nullptr;
	if (!_resolve_node_arg(p_ctx, node, r_failure)) {
		return false;
	}
	GridMap *grid = Object::cast_to<GridMap>(node);
	if (grid == nullptr) {
		r_failure = _wrong_class((*p_ctx.args)["node"], node, "GridMap");
		return false;
	}
	r_grid = grid;
	r_node = node;
	return true;
}

Vector3i _grid_pos(const Dictionary &p_args) {
	return Vector3i(int(p_args["x"]), int(p_args["y"]), int(p_args["z"]));
}

ToolOutcome _tool_gridmap_get_cell(ToolContext &p_ctx) {
	GridMap *grid = nullptr;
	Node *node = nullptr;
	ToolOutcome failure;
	if (!_resolve_gridmap(p_ctx, grid, node, failure)) {
		return failure;
	}
	const Vector3i pos = _grid_pos(*p_ctx.args);
	const int item = grid->get_cell_item(pos);
	Dictionary cell;
	cell["item"] = item;
	cell["orientation"] = grid->get_cell_item_orientation(pos);
	cell["empty"] = item < 0;
	Dictionary result;
	result["node"] = scene_detail::scene_path(node);
	result["position"] = Array();
	Array p;
	p.push_back(pos.x);
	p.push_back(pos.y);
	p.push_back(pos.z);
	result["position"] = p;
	result["cell"] = cell;
	return ToolOutcome::success(result);
}

ToolOutcome _tool_gridmap_set_cell(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	GridMap *grid = nullptr;
	Node *node = nullptr;
	ToolOutcome failure;
	if (!_resolve_gridmap(p_ctx, grid, node, failure)) {
		return failure;
	}
	const Vector3i pos = _grid_pos(args);
	const int item = args["item"];
	const int orientation = args.has("orientation") ? int(args["orientation"]) : 0;
	if (item < -1) {
		Dictionary data;
		data["param"] = "item";
		data["min"] = -1;
		data["got"] = item;
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("item 必须是 -1（清空）或非负整数"), data);
	}
	if (item >= 0 && (orientation < 0 || orientation > 23)) {
		Dictionary data;
		data["param"] = "orientation";
		data["min"] = 0;
		data["max"] = 23;
		data["got"] = orientation;
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("orientation 必须在 0..23 之间"), data);
	}
	const int old_item = grid->get_cell_item(pos);
	const int old_orientation = grid->get_cell_item_orientation(pos);
	if (old_item == item && old_orientation == orientation) {
		Dictionary result;
		result["node"] = scene_detail::scene_path(node);
		result["old_item"] = old_item;
		result["new_item"] = item;
		result["changed"] = false;
		return ToolOutcome::success(result);
	}
	if (p_ctx.dry_run) {
		Dictionary result;
		result["node"] = scene_detail::scene_path(node);
		result["old_item"] = old_item;
		result["new_item"] = item;
		result["orientation"] = orientation;
		result["would_set"] = true;
		return ToolOutcome::success(result);
	}

	ToolOutcome deny;
	if (!_require_undo(p_ctx, deny)) {
		return deny;
	}
	const UndoOutcome begun = p_ctx.undo->begin(
			_agent_action(vformat(String::utf8("设置 %s 网格 (%d,%d,%d)"), String(node->get_name()), pos.x, pos.y, pos.z)));
	if (!begun.ok()) {
		Dictionary data;
		data["detail"] = begun.detail;
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, begun.detail, data);
	}
	Vector<Variant> do_args;
	do_args.push_back(pos);
	do_args.push_back(item);
	do_args.push_back(orientation);
	Vector<Variant> undo_args;
	undo_args.push_back(pos);
	undo_args.push_back(old_item);
	undo_args.push_back(old_orientation);
	const UndoOutcome reg_do = p_ctx.undo->add_call(UndoOp::Do, grid, "set_cell_item", do_args);
	if (!reg_do.ok()) {
		p_ctx.undo->abort();
		Dictionary data;
		data["detail"] = reg_do.detail;
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, reg_do.detail, data);
	}
	const UndoOutcome reg_undo = p_ctx.undo->add_call(UndoOp::Undo, grid, "set_cell_item", undo_args);
	if (!reg_undo.ok()) {
		p_ctx.undo->abort();
		Dictionary data;
		data["detail"] = reg_undo.detail;
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, reg_undo.detail, data);
	}
	const UndoOutcome committed = p_ctx.undo->commit();
	if (!committed.ok()) {
		Dictionary data;
		data["detail"] = committed.detail;
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, committed.detail, data);
	}
	Dictionary result;
	result["node"] = scene_detail::scene_path(node);
	result["old_item"] = old_item;
	result["new_item"] = grid->get_cell_item(pos);
	result["orientation"] = grid->get_cell_item_orientation(pos);
	result["changed"] = true;
	ToolOutcome out = ToolOutcome::success(result);
	out.undo_seq = _write_seq(p_ctx);
	return out;
}

const ParamSpec kTileGetParams[] = {
	{ "node", "path", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"TileMap 或 TileMapLayer 的逻辑路径" },
	{ "layer", "int", false, dv_int(0), 0, 64, false, nullptr,
			"层号（只对 TileMap 有效；TileMapLayer 必须为 0）" },
	{ "x", "int", true, dv_none(), -1048576, 1048576, false, nullptr, "格子 X" },
	{ "y", "int", true, dv_none(), -1048576, 1048576, false, nullptr, "格子 Y" },
};

const ParamSpec kTileSetParams[] = {
	{ "node", "path", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"TileMap 或 TileMapLayer 的逻辑路径" },
	{ "layer", "int", false, dv_int(0), 0, 64, false, nullptr,
			"层号（只对 TileMap 有效；TileMapLayer 必须为 0）" },
	{ "x", "int", true, dv_none(), -1048576, 1048576, false, nullptr, "格子 X" },
	{ "y", "int", true, dv_none(), -1048576, 1048576, false, nullptr, "格子 Y" },
	{ "source_id", "int", true, dv_none(), -1, 1048576, false, nullptr,
			"TileSet source id；-1 = 清空该格" },
	{ "atlas_x", "int", false, dv_int(-1), -1, 1048576, false, nullptr,
			"图集 X；放置图块时必填且 >= 0" },
	{ "atlas_y", "int", false, dv_int(-1), -1, 1048576, false, nullptr,
			"图集 Y；放置图块时必填且 >= 0" },
	{ "alternative_tile", "int", false, dv_int(0), 0, 1048576, false, nullptr,
			"替代图块 id，默认 0" },
};

const ParamSpec kGridGetParams[] = {
	{ "node", "path", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"GridMap 节点的逻辑路径" },
	{ "x", "int", true, dv_none(), -1048576, 1048576, false, nullptr, "格子 X" },
	{ "y", "int", true, dv_none(), -1048576, 1048576, false, nullptr, "格子 Y" },
	{ "z", "int", true, dv_none(), -1048576, 1048576, false, nullptr, "格子 Z" },
};

const ParamSpec kGridSetParams[] = {
	{ "node", "path", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"GridMap 节点的逻辑路径" },
	{ "x", "int", true, dv_none(), -1048576, 1048576, false, nullptr, "格子 X" },
	{ "y", "int", true, dv_none(), -1048576, 1048576, false, nullptr, "格子 Y" },
	{ "z", "int", true, dv_none(), -1048576, 1048576, false, nullptr, "格子 Z" },
	{ "item", "int", true, dv_none(), -1, 1048576, false, nullptr,
			"MeshLibrary item id；-1 = 清空该格" },
	{ "orientation", "int", false, dv_int(0), 0, 23, false, nullptr,
			"朝向 0..23，默认 0" },
};

const ToolDef kTileTools[] = {
	{ "tilemap.get_cell", "tilemap", "scene.read",
			"读一个 TileMap/TileMapLayer 格子的 source_id、atlas 坐标与 alternative_tile",
			"T1", false, false, false, kTileGetParams, 4, &_tool_tilemap_get_cell },
	{ "tilemap.set_cell", "tilemap", "scene.write",
			"设置或清空一个 TileMap/TileMapLayer 格子；进 UndoRedo，支持 dry_run",
			"T2", true, true, false, kTileSetParams, 8, &_tool_tilemap_set_cell },
	{ "gridmap.get_cell", "gridmap", "scene.read",
			"读一个 GridMap 格子的 MeshLibrary item 与朝向",
			"T1", false, false, false, kGridGetParams, 4, &_tool_gridmap_get_cell },
	{ "gridmap.set_cell", "gridmap", "scene.write",
			"设置或清空一个 GridMap 格子；进 UndoRedo，支持 dry_run",
			"T2", true, true, false, kGridSetParams, 6, &_tool_gridmap_set_cell },
};

} // namespace

void register_tilemap_tools(ToolRegistry &r_registry) {
	for (const ToolDef &def : kTileTools) {
		r_registry.add(def);
	}
}

} // namespace agenthost
