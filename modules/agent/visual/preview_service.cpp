#include "visual/preview_service.h"

#include <algorithm>

#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/image.h"
#include "core/io/json.h"
#include "core/os/time.h"
#include "core/string/ustring.h"
#include "servers/display/display_server.h"

#ifdef TOOLS_ENABLED
#include "editor/editor_data.h"
#include "editor/editor_interface.h"
#include "editor/editor_main_screen.h"
#include "editor/editor_node.h"
#include "editor/scene/3d/node_3d_editor_plugin.h"
#include "editor/scene/3d/node_3d_editor_viewport.h"
#include "editor/scene/canvas_item_editor_plugin.h"
#include "modules/tilemap/tile_map.h"
#include "modules/tilemap/tile_map_layer.h"
#include "modules/tilemap/tile_set.h"
#include "scene/2d/line_2d.h"
#include "scene/2d/path_2d.h"
#include "scene/2d/physics/collision_polygon_2d.h"
#include "scene/2d/physics/collision_shape_2d.h"
#include "scene/2d/polygon_2d.h"
#include "scene/3d/camera_3d.h"
#include "scene/3d/mesh_instance_3d.h"
#include "scene/3d/visual_instance_3d.h"
#include "scene/gui/control.h"
#include "scene/main/canvas_item.h"
#include "scene/main/node.h"
#include "scene/main/viewport.h"
#include "scene/resources/2d/capsule_shape_2d.h"
#include "scene/resources/2d/circle_shape_2d.h"
#include "scene/resources/2d/concave_polygon_shape_2d.h"
#include "scene/resources/2d/convex_polygon_shape_2d.h"
#include "scene/resources/2d/rectangle_shape_2d.h"
#include "scene/resources/2d/segment_shape_2d.h"
#include "scene/resources/2d/shape_2d.h"
#include "scene/resources/curve.h"
#include "scene/resources/mesh.h"
#endif

namespace agent {

namespace {

String _safe_segment(const String &p_value) {
	String out = p_value.replace("/", "_");
	out = out.replace("\\", "_");
	out = out.replace(":", "_");
	out = out.replace("*", "_");
	out = out.replace("?", "_");
	out = out.replace("\"", "_");
	out = out.replace("<", "_");
	out = out.replace(">", "_");
	out = out.replace("|", "_");
	if (out.length() > 64) {
		out = out.substr(0, 64);
	}
	return out.is_empty() ? String("default") : out;
}

Dictionary _unavailable(const String &p_reason) {
	Dictionary out;
	out["status"] = "unavailable";
	out["reason"] = p_reason;
	return out;
}

bool _is_uniform(const Ref<Image> &p_image) {
	if (p_image.is_null() || p_image->is_empty()) {
		return true;
	}
	const Color first = p_image->get_pixel(0, 0);
	const int step_x = MAX(1, p_image->get_width() / 8);
	const int step_y = MAX(1, p_image->get_height() / 8);
	for (int y = 0; y < p_image->get_height(); y += step_y) {
		for (int x = 0; x < p_image->get_width(); x += step_x) {
			if (!first.is_equal_approx(p_image->get_pixel(x, y))) {
				return false;
			}
		}
	}
	return true;
}

#ifdef TOOLS_ENABLED
// Accept /root/Root/Child, Root/Child and Child; always resolve inside the
// edited scene root so the theater can never select editor-internal nodes.
Node *_resolve_scene_node(Node *p_root, const String &p_path) {
	if (p_root == nullptr || p_path.is_empty()) {
		return nullptr;
	}
	String relative = p_path.strip_edges();
	if (relative.begins_with("/root/")) {
		relative = relative.substr(6);
	}
	const String root_name = String(p_root->get_name());
	if (relative == root_name) {
		return p_root;
	}
	if (relative.begins_with(root_name + "/")) {
		relative = relative.substr(root_name.length() + 1);
	}
	return p_root->get_node_or_null(NodePath(relative));
}

real_t _screen_cross(const Vector2 &p_origin, const Vector2 &p_a, const Vector2 &p_b) {
	return (p_a - p_origin).cross(p_b - p_origin);
}

// The projected outline of a 3D box is a convex polygon, not an axis-aligned
// rectangle. Keep only the hull so the overlay can draw and hit-test the shape
// the user actually sees.
PackedVector2Array _convex_hull(PackedVector2Array p_points) {
	const int count = p_points.size();
	if (count < 3) {
		return p_points;
	}
	Vector2 *points = p_points.ptrw();
	std::sort(points, points + count, [](const Vector2 &p_a, const Vector2 &p_b) {
		if (p_a.x == p_b.x) {
			return p_a.y < p_b.y;
		}
		return p_a.x < p_b.x;
	});
	PackedVector2Array hull;
	for (int i = 0; i < count; i++) {
		while (hull.size() >= 2 &&
				_screen_cross(hull[hull.size() - 2], hull[hull.size() - 1], points[i]) <= 0.0f) {
			hull.resize(hull.size() - 1);
		}
		hull.push_back(points[i]);
	}
	const int lower_size = hull.size();
	for (int i = count - 2; i >= 0; i--) {
		while (hull.size() > lower_size &&
				_screen_cross(hull[hull.size() - 2], hull[hull.size() - 1], points[i]) <= 0.0f) {
			hull.resize(hull.size() - 1);
		}
		hull.push_back(points[i]);
	}
	if (hull.size() > 1) {
		hull.resize(hull.size() - 1);
	}
	return hull;
}

Rect2 _screen_rect_for_points(const PackedVector2Array &p_points) {
	if (p_points.is_empty()) {
		return Rect2();
	}
	Vector2 min_point = p_points[0];
	Vector2 max_point = p_points[0];
	for (int i = 1; i < p_points.size(); i++) {
		min_point = min_point.min(p_points[i]);
		max_point = max_point.max(p_points[i]);
	}
	return Rect2(min_point, max_point - min_point);
}

PackedVector2Array _project_aabb(const AABB &p_box, const Transform3D &p_transform, Camera3D *p_camera) {
	PackedVector2Array points;
	for (int x = 0; x < 2; x++) {
		for (int y = 0; y < 2; y++) {
			for (int z = 0; z < 2; z++) {
				const Vector3 corner = p_box.position + Vector3(
						p_box.size.x * x, p_box.size.y * y, p_box.size.z * z);
				const Vector3 world = p_transform.xform(corner);
				if (p_camera->is_position_behind(world)) {
					continue;
				}
				const Point2 screen = p_camera->unproject_position(world);
				if (screen.is_finite()) {
					points.push_back(screen);
				}
			}
		}
	}
	return points;
}

PackedVector2Array _project_mesh_vertices(MeshInstance3D *p_mesh_instance, Camera3D *p_camera) {
	Ref<Mesh> mesh = p_mesh_instance->get_mesh();
	if (mesh.is_null()) {
		return PackedVector2Array();
	}
	constexpr int max_points = 2048;
	PackedVector2Array points;
	const Transform3D transform = p_mesh_instance->get_global_transform();
	const int surface_count = MAX(1, mesh->get_surface_count());
	const int per_surface = MAX(1, max_points / surface_count);
	for (int surface = 0; surface < mesh->get_surface_count() && points.size() < max_points; surface++) {
		const Array arrays = mesh->surface_get_arrays(surface);
		if (arrays.size() <= Mesh::ARRAY_VERTEX) {
			continue;
		}
		const PackedVector3Array vertices = arrays[Mesh::ARRAY_VERTEX];
		const int stride = MAX(1, vertices.size() / per_surface);
		for (int i = 0; i < vertices.size() && points.size() < max_points; i += stride) {
			const Vector3 world = transform.xform(vertices[i]);
			if (p_camera->is_position_behind(world)) {
				continue;
			}
			const Point2 screen = p_camera->unproject_position(world);
			if (screen.is_finite()) {
				points.push_back(screen);
			}
		}
	}
	return points;
}

constexpr int kMaxProjectionDepth = 16;
constexpr int kMaxProjectionVisited = 256;
constexpr int kMaxProjectedNodePaths = 16;

PackedVector2Array _circle_outline(real_t p_radius, int p_segments = 24) {
	PackedVector2Array points;
	if (p_radius <= 0.0 || p_segments < 3) {
		return points;
	}
	for (int i = 0; i < p_segments; i++) {
		const real_t angle = Math::TAU * real_t(i) / real_t(p_segments);
		points.push_back(Vector2(Math::cos(angle), Math::sin(angle)) * p_radius);
	}
	return points;
}

PackedVector2Array _capsule_outline(real_t p_radius, real_t p_height) {
	PackedVector2Array points;
	if (p_radius <= 0.0) {
		return points;
	}
	const real_t height = MAX(p_height, p_radius * 2.0);
	const real_t half = height * 0.5;
	const real_t turn_step = Math::TAU / 24.0;
	for (int i = 0; i < 24; i++) {
		const Vector2 offset(0.0, (i > 6 && i <= 18) ? (-half + p_radius) : (half - p_radius));
		points.push_back(Vector2(Math::sin(turn_step * i), Math::cos(turn_step * i)) * p_radius + offset);
		if (i == 6 || i == 18) {
			points.push_back(Vector2(Math::sin(turn_step * i), Math::cos(turn_step * i)) * p_radius - offset);
		}
	}
	return points;
}

PackedVector2Array _segment_outline(const Vector2 &p_a, const Vector2 &p_b, real_t p_half_width = 1.5) {
	PackedVector2Array points;
	const Vector2 direction = p_b - p_a;
	if (direction.length_squared() <= 0.000001) {
		points.push_back(p_a);
		return points;
	}
	const Vector2 normal = direction.normalized().orthogonal() * p_half_width;
	points.push_back(p_a + normal);
	points.push_back(p_b + normal);
	points.push_back(p_b - normal);
	points.push_back(p_a - normal);
	return points;
}

// TileMapLayer / legacy TileMap authoring bounds: map_to_local() returns the
// center of a cell, so expand the first and last used cells by half a tile.
Rect2 _tilemap_local_rect(const Rect2i &p_used, const Vector2i &p_tile_size,
		const Vector2 &p_first_center, const Vector2 &p_last_center) {
	if (p_used.size.x <= 0 || p_used.size.y <= 0 || p_tile_size.x <= 0 || p_tile_size.y <= 0) {
		return Rect2();
	}
	const Vector2 half = Vector2(p_tile_size) * 0.5;
	const Vector2 top_left = p_first_center - half;
	const Vector2 bottom_right = p_last_center + half;
	return Rect2(top_left, bottom_right - top_left);
}

AABB _world_aabb(const AABB &p_local, const Transform3D &p_transform) {
	Vector3 min_point = p_transform.xform(p_local.position);
	Vector3 max_point = min_point;
	for (int x = 0; x < 2; x++) {
		for (int y = 0; y < 2; y++) {
			for (int z = 0; z < 2; z++) {
				const Vector3 corner = p_local.position + Vector3(
						p_local.size.x * x, p_local.size.y * y, p_local.size.z * z);
				const Vector3 world = p_transform.xform(corner);
				min_point = min_point.min(world);
				max_point = max_point.max(world);
			}
		}
	}
	return AABB(min_point, max_point - min_point);
}

// Plain Node3D pivots often have no drawable of their own; the object the user
// sees is a MeshInstance3D / CSG / sprite somewhere below. Union the visual
// descendants so the box covers what is actually on screen instead of drawing
// a tiny marker at the pivot.
AABB _node_3d_descendant_aabb(Node *p_node, int p_depth, int &r_visited) {
	if (p_node == nullptr || p_depth > kMaxProjectionDepth || r_visited >= kMaxProjectionVisited) {
		return AABB();
	}
	Node3D *node_3d = Object::cast_to<Node3D>(p_node);
	if (node_3d == nullptr) {
		return AABB();
	}
	r_visited++;
	AABB result;
	bool has_box = false;
	if (VisualInstance3D *visual = Object::cast_to<VisualInstance3D>(p_node)) {
		const AABB local = visual->get_aabb();
		if (local.size.length_squared() > 0.0) {
			result = _world_aabb(local, node_3d->get_global_transform());
			has_box = true;
		}
	}
	for (int i = 0; i < p_node->get_child_count(); i++) {
		const AABB child = _node_3d_descendant_aabb(p_node->get_child(i), p_depth + 1, r_visited);
		if (child.size.length_squared() <= 0.0) {
			continue;
		}
		result = has_box ? result.merge(child) : child;
		has_box = true;
	}
	return has_box ? result : AABB();
}

struct CanvasProjection {
	PackedVector2Array points;
	bool has_bounds = false;
};

PackedVector2Array _rect_corners(const Rect2 &p_rect, const Transform2D &p_transform) {
	PackedVector2Array points;
	points.push_back(p_transform.xform(p_rect.position));
	points.push_back(p_transform.xform(Vector2(p_rect.position.x + p_rect.size.x, p_rect.position.y)));
	points.push_back(p_transform.xform(p_rect.position + p_rect.size));
	points.push_back(p_transform.xform(Vector2(p_rect.position.x, p_rect.position.y + p_rect.size.y)));
	return points;
}

// One CanvasItem, using its real geometry when we know how to read it and its
// authoring rect otherwise (Sprite2D / AnimatedSprite2D override
// get_anchorable_rect() with the current frame rect, Control with size).
CanvasProjection _project_canvas_item(CanvasItem *p_item, const Transform2D &p_canvas_transform) {
	CanvasProjection result;
	if (p_item == nullptr) {
		return result;
	}
	const Transform2D transform = p_canvas_transform * p_item->get_global_transform();
	PackedVector2Array local_points;
	Rect2 local_rect;
	bool keep_order = false;
	if (Polygon2D *polygon = Object::cast_to<Polygon2D>(p_item)) {
		local_points = polygon->get_polygon();
		keep_order = true;
	} else if (CollisionPolygon2D *collision_polygon = Object::cast_to<CollisionPolygon2D>(p_item)) {
		local_points = collision_polygon->get_polygon();
		keep_order = true;
	} else if (Line2D *line = Object::cast_to<Line2D>(p_item)) {
		local_points = line->get_points();
	} else if (Path2D *path = Object::cast_to<Path2D>(p_item)) {
		Ref<Curve2D> curve = path->get_curve();
		if (curve.is_valid()) {
			local_points = curve->get_baked_points();
		}
	} else if (CollisionShape2D *collision_shape = Object::cast_to<CollisionShape2D>(p_item)) {
		Ref<Shape2D> shape = collision_shape->get_shape();
		if (shape.is_valid()) {
			Shape2D *shape_ptr = shape.ptr();
			if (CircleShape2D *circle = Object::cast_to<CircleShape2D>(shape_ptr)) {
				local_points = _circle_outline(circle->get_radius());
				keep_order = true;
			} else if (CapsuleShape2D *capsule = Object::cast_to<CapsuleShape2D>(shape_ptr)) {
				local_points = _capsule_outline(capsule->get_radius(), capsule->get_height());
				keep_order = true;
			} else if (SegmentShape2D *segment = Object::cast_to<SegmentShape2D>(shape_ptr)) {
				local_points = _segment_outline(segment->get_a(), segment->get_b());
				keep_order = true;
			} else if (ConvexPolygonShape2D *convex = Object::cast_to<ConvexPolygonShape2D>(shape_ptr)) {
				const Vector<Vector2> points = convex->get_points();
				for (int i = 0; i < points.size(); i++) {
					local_points.push_back(points[i]);
				}
				keep_order = true;
			} else if (ConcavePolygonShape2D *concave = Object::cast_to<ConcavePolygonShape2D>(shape_ptr)) {
				const Vector<Vector2> segments = concave->get_segments();
				for (int i = 0; i < segments.size(); i++) {
					local_points.push_back(segments[i]);
				}
				// ConcaveGeometry has no guaranteed winding; the screen-space hull
				// is still a truthful outer silhouette.
			} else if (RectangleShape2D *rectangle = Object::cast_to<RectangleShape2D>(shape_ptr)) {
				const Vector2 size = rectangle->get_size();
				local_rect = Rect2(-size * 0.5, size);
			} else {
				// WorldBoundary / SeparationRay / future Shape2D subclasses keep
				// their engine-provided authoring rect.
				local_rect = shape->get_rect();
			}
		}
	} else if (TileMapLayer *tile_map_layer = Object::cast_to<TileMapLayer>(p_item)) {
		Ref<TileSet> tile_set = tile_map_layer->get_tile_set();
		if (tile_set.is_valid()) {
			const Rect2i used = tile_map_layer->get_used_rect();
			if (used.size.x > 0 && used.size.y > 0) {
				const Vector2i last_cell = used.position + used.size - Vector2i(1, 1);
				local_rect = _tilemap_local_rect(used, tile_set->get_tile_size(),
						tile_map_layer->map_to_local(used.position),
						tile_map_layer->map_to_local(last_cell));
			}
		}
	} else if (TileMap *tile_map = Object::cast_to<TileMap>(p_item)) {
		Ref<TileSet> tile_set = tile_map->get_tileset();
		if (tile_set.is_valid()) {
			const Rect2i used = tile_map->get_used_rect();
			if (used.size.x > 0 && used.size.y > 0) {
				const Vector2i last_cell = used.position + used.size - Vector2i(1, 1);
				local_rect = _tilemap_local_rect(used, tile_set->get_tile_size(),
						tile_map->map_to_local(used.position),
						tile_map->map_to_local(last_cell));
			}
		}
	}
	if (local_points.size() >= 2) {
		PackedVector2Array screen_points;
		for (int i = 0; i < local_points.size(); i++) {
			const Point2 screen = transform.xform(local_points[i]);
			if (screen.is_finite()) {
				screen_points.push_back(screen);
			}
		}
		if (screen_points.size() == 2 && !keep_order) {
			// A two-point line has no interior; give it a thin readable body.
			result.points = _rect_corners(_screen_rect_for_points(screen_points).grow(2.5), Transform2D());
			result.has_bounds = result.points.size() >= 3;
			return result;
		}
		if (screen_points.size() >= 3) {
			result.points = keep_order ? screen_points : _convex_hull(screen_points);
			result.has_bounds = result.points.size() >= 3;
			return result;
		}
	}

	if (local_rect.size.x <= 0.0 || local_rect.size.y <= 0.0) {
		if (Control *control = Object::cast_to<Control>(p_item)) {
			local_rect = Rect2(Vector2(), control->get_size());
		}
	}
	if (local_rect.size.x <= 0.0 || local_rect.size.y <= 0.0) {
		local_rect = p_item->get_anchorable_rect();
	}
	if (local_rect.size.x > 0.0 && local_rect.size.y > 0.0) {
		result.points = _rect_corners(local_rect, transform);
		result.has_bounds = result.points.size() >= 3;
	}
	return result;
}

// A plain Node2D is only a pivot. Walk down until we find drawable CanvasItems
// and union their projected outlines, mirroring the 3D descendant rule.
PackedVector2Array _collect_canvas_points(CanvasItem *p_item, const Transform2D &p_canvas_transform, int p_depth, int &r_visited) {
	if (p_item == nullptr || p_depth > kMaxProjectionDepth || r_visited >= kMaxProjectionVisited) {
		return PackedVector2Array();
	}
	r_visited++;
	const CanvasProjection own = _project_canvas_item(p_item, p_canvas_transform);
	if (own.has_bounds) {
		return own.points;
	}
	PackedVector2Array merged;
	for (int i = 0; i < p_item->get_child_count(); i++) {
		CanvasItem *child = Object::cast_to<CanvasItem>(p_item->get_child(i));
		if (child == nullptr) {
			continue;
		}
		const PackedVector2Array child_points = _collect_canvas_points(child, p_canvas_transform, p_depth + 1, r_visited);
		merged.append_array(child_points);
	}
	if (merged.size() >= 3) {
		return _convex_hull(merged);
	}
	return merged;
}
#endif

} // namespace

String PreviewService::project_key;

String PreviewService::_visual_root() {
	if (project_key.is_empty()) {
		return "user://agent/visual";
	}
	return "user://agent/visual/" + project_key;
}

void PreviewService::set_project_root(const String &p_project_root) {
	project_key = p_project_root.is_empty()
			? String("default")
			: p_project_root.sha256_text().substr(0, 12);
}

String PreviewService::visual_chat_dir(const String &p_chat_id) {
	return _visual_root().path_join(_safe_segment(p_chat_id));
}

void PreviewService::save_execution_history(const String &p_chat_id, const Dictionary &p_state, const Array &p_history) {
	if (p_chat_id.is_empty()) {
		return;
	}
	const String path = visual_chat_dir(p_chat_id).path_join("execution.json");
	const String absolute = ProjectSettings::get_singleton()->globalize_path(path);
	const Error mkdir_error = DirAccess::make_dir_recursive_absolute(absolute.get_base_dir());
	if (mkdir_error != OK && mkdir_error != ERR_ALREADY_EXISTS) {
		return;
	}
	Dictionary payload;
	payload["version"] = 1;
	payload["chat_id"] = p_chat_id;
	payload["state"] = p_state;
	payload["history"] = p_history;
	const String text = JSON::stringify(payload, "\t");

	// Write through a sibling temp file so a crash cannot leave a half-written
	// index. Windows does not always replace an existing target in one rename,
	// so the fallback writes directly and is deliberately best-effort.
	const String temp = absolute + ".tmp";
	{
		Ref<FileAccess> file = FileAccess::open(temp, FileAccess::WRITE);
		if (file.is_valid()) {
			file->store_string(text);
			file->flush();
			file->close();
			if (DirAccess::rename_absolute(temp, absolute) == OK) {
				return;
			}
			DirAccess::remove_absolute(temp);
		}
	}
	Ref<FileAccess> file = FileAccess::open(absolute, FileAccess::WRITE);
	if (file.is_valid()) {
		file->store_string(text);
		file->flush();
		file->close();
	}
}

Dictionary PreviewService::load_execution_history(const String &p_chat_id) {
	Dictionary out;
	if (p_chat_id.is_empty()) {
		return out;
	}
	const String path = visual_chat_dir(p_chat_id).path_join("execution.json");
	Ref<FileAccess> file = FileAccess::open(path, FileAccess::READ);
	if (file.is_null()) {
		return out;
	}
	const String text = file->get_as_text();
	file->close();
	JSON json;
	if (json.parse(text) != OK) {
		return out;
	}
	const Variant parsed = json.get_data();
	if (parsed.get_type() != Variant::DICTIONARY) {
		return out;
	}
	const Dictionary root = parsed;
	auto shot_is_readable = [](const Variant &p_value) {
		if (p_value.get_type() != Variant::DICTIONARY) {
			return false;
		}
		const Dictionary shot = p_value;
		if (String(shot.get("status", "")) != "ok") {
			return false;
		}
		const String shot_path = String(shot.get("path", ""));
		return !shot_path.is_empty() && FileAccess::exists(shot_path);
	};

	const Dictionary state = root.get("state", Dictionary());
	if (!state.is_empty()) {
		Dictionary clean_state = state.duplicate(true);
		for (const char *key : { "before", "after" }) {
			if (clean_state.has(key) && !shot_is_readable(clean_state[key])) {
				clean_state[key] = Dictionary();
			}
		}
		out["state"] = clean_state;
	}

	Array clean_history;
	const Array history = root.get("history", Array());
	for (int i = 0; i < history.size(); i++) {
		if (history[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		Dictionary entry = Dictionary(history[i]).duplicate(true);
		bool readable = false;
		for (const char *key : { "before", "after" }) {
			if (entry.has(key) && shot_is_readable(entry[key])) {
				readable = true;
			} else if (entry.has(key)) {
				entry[key] = Dictionary();
			}
		}
		if (!readable) {
			continue;
		}
		const Dictionary after = entry.get("after", Dictionary());
		if (String(after.get("status", "")) != "ok") {
			entry["status"] = "missing";
		}
		clean_history.push_back(entry);
	}
	while (clean_history.size() > 12) {
		clean_history.remove_at(0);
	}
	out["history"] = clean_history;
	return out;
}

void PreviewService::cleanup_old_previews(int p_days) {
	if (p_days <= 0) {
		return;
	}
	const String root = _visual_root();
	if (!DirAccess::dir_exists_absolute(root)) {
		return;
	}
	Time *time = Time::get_singleton();
	if (time == nullptr) {
		return;
	}
	const double now = time->get_unix_time_from_system();
	const uint64_t cutoff = uint64_t(MAX(0.0, now - double(p_days) * 86400.0));

	// Returns true only for a directory that is empty after this pass, so the
	// caller can remove it without ever deleting a directory that still holds
	// fresh evidence.
	auto clean_dir = [&](auto &&self, const String &p_dir) -> bool {
		Ref<DirAccess> dir = DirAccess::open(p_dir);
		if (dir.is_null()) {
			return false;
		}
		bool empty = true;
		dir->list_dir_begin();
		String name = dir->get_next();
		while (!name.is_empty()) {
			if (name == "." || name == "..") {
				name = dir->get_next();
				continue;
			}
			const String child = p_dir.path_join(name);
			if (dir->current_is_dir()) {
				if (self(self, child)) {
					DirAccess::remove_absolute(child);
				} else {
					empty = false;
				}
			} else {
				const uint64_t modified = FileAccess::get_modified_time(child);
				if (modified > 0 && modified < cutoff) {
					DirAccess::remove_absolute(child);
				} else {
					empty = false;
				}
			}
			name = dir->get_next();
		}
		dir->list_dir_end();
		return empty;
	};
	clean_dir(clean_dir, root);
}

static void _blend_pixel(Image *p_image, int p_x, int p_y, const Color &p_color) {
	if (p_image == nullptr || p_x < 0 || p_y < 0 || p_x >= p_image->get_width() || p_y >= p_image->get_height()) {
		return;
	}
	const Color dst = p_image->get_pixel(p_x, p_y);
	const float alpha = CLAMP(p_color.a, 0.0f, 1.0f);
	Color out;
	out.r = dst.r * (1.0f - alpha) + p_color.r * alpha;
	out.g = dst.g * (1.0f - alpha) + p_color.g * alpha;
	out.b = dst.b * (1.0f - alpha) + p_color.b * alpha;
	out.a = MAX(dst.a, p_color.a);
	p_image->set_pixel(p_x, p_y, out);
}

static void _draw_segment(Image *p_image, const Vector2 &p_from, const Vector2 &p_to,
		const Color &p_color, int p_width) {
	const int steps = MAX(1, int(MAX(Math::abs(p_to.x - p_from.x), Math::abs(p_to.y - p_from.y))));
	const int radius = MAX(0, p_width / 2);
	for (int i = 0; i <= steps; i++) {
		const Vector2 point = p_from.lerp(p_to, float(i) / float(steps));
		const int cx = int(Math::round(point.x));
		const int cy = int(Math::round(point.y));
		for (int oy = -radius; oy <= radius; oy++) {
			for (int ox = -radius; ox <= radius; ox++) {
				if (ox * ox + oy * oy <= radius * radius + 1) {
					_blend_pixel(p_image, cx + ox, cy + oy, p_color);
				}
			}
		}
	}
}

static void _fill_polygon(Image *p_image, const PackedVector2Array &p_points, const Color &p_color) {
	if (p_points.size() < 3) {
		return;
	}
	float min_y = p_points[0].y;
	float max_y = p_points[0].y;
	for (int i = 1; i < p_points.size(); i++) {
		min_y = MIN(min_y, p_points[i].y);
		max_y = MAX(max_y, p_points[i].y);
	}
	const int y0 = MAX(0, int(Math::ceil(min_y)));
	const int y1 = MIN(p_image->get_height() - 1, int(Math::floor(max_y)));
	for (int y = y0; y <= y1; y++) {
		Vector<float> crossings;
		for (int i = 0; i < p_points.size(); i++) {
			const Vector2 a = p_points[i];
			const Vector2 b = p_points[(i + 1) % p_points.size()];
			if ((a.y <= y && b.y > y) || (b.y <= y && a.y > y)) {
				crossings.push_back(a.x + (y - a.y) * (b.x - a.x) / (b.y - a.y));
			}
		}
		crossings.sort();
		for (int i = 0; i + 1 < crossings.size(); i += 2) {
			const int x0 = MAX(0, int(Math::ceil(crossings[i])));
			const int x1 = MIN(p_image->get_width() - 1, int(Math::floor(crossings[i + 1])));
			for (int x = x0; x <= x1; x++) {
				_blend_pixel(p_image, x, y, p_color);
			}
		}
	}
}

Ref<Image> PreviewService::decorate_image_with_nodes(const Ref<Image> &p_image,
		const Array &p_node_paths, int *r_boxes, Array *r_box_info) {
	if (r_boxes != nullptr) {
		*r_boxes = 0;
	}
	if (r_box_info != nullptr) {
		r_box_info->clear();
	}
	if (p_image.is_null() || p_image->is_empty() || p_node_paths.is_empty()) {
		return p_image;
	}
	const Array boxes = project_editor_nodes(p_node_paths);
	if (boxes.is_empty()) {
		return p_image;
	}
	Ref<Image> out = p_image->duplicate();
	if (out.is_null() || out->is_empty()) {
		return p_image;
	}
	if (out->get_format() != Image::FORMAT_RGBA8) {
		out->convert(Image::FORMAT_RGBA8);
	}
	const Color fill(0.10f, 0.52f, 1.0f, 0.18f);
	const Color stroke(0.25f, 0.78f, 1.0f, 0.95f);
	int drawn = 0;
	for (int i = 0; i < boxes.size(); i++) {
		if (boxes[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary item = boxes[i];
		PackedVector2Array screen_points;
		const Array point_values = item.get("points", Array());
		for (int p = 0; p < point_values.size(); p++) {
			if (point_values[p].get_type() == Variant::VECTOR2) {
				const Vector2 normalized = Vector2(point_values[p]);
				screen_points.push_back(Vector2(
						normalized.x * out->get_width(), normalized.y * out->get_height()));
			}
		}
		if (screen_points.size() < 3) {
			const Rect2 rect = item.get("rect", Rect2());
			if (rect.size.x <= 0 || rect.size.y <= 0) {
				continue;
			}
			screen_points.push_back(Vector2(rect.position.x * out->get_width(), rect.position.y * out->get_height()));
			screen_points.push_back(Vector2((rect.position.x + rect.size.x) * out->get_width(), rect.position.y * out->get_height()));
			screen_points.push_back(Vector2((rect.position.x + rect.size.x) * out->get_width(), (rect.position.y + rect.size.y) * out->get_height()));
			screen_points.push_back(Vector2(rect.position.x * out->get_width(), (rect.position.y + rect.size.y) * out->get_height()));
		}
		if (screen_points.size() < 3) {
			continue;
		}
		_fill_polygon(out.ptr(), screen_points, fill);
		for (int p = 0; p < screen_points.size(); p++) {
			_draw_segment(out.ptr(), screen_points[p], screen_points[(p + 1) % screen_points.size()], stroke, 2);
		}
		// Small corner caps: the same visual language as the dock overlay, and
		// they keep thin / rotating 2D shapes readable at screenshot scale.
		if (screen_points.size() <= 12) {
			for (int p = 0; p < screen_points.size(); p++) {
				const int cx = int(Math::round(screen_points[p].x));
				const int cy = int(Math::round(screen_points[p].y));
				for (int oy = -2; oy <= 2; oy++) {
					for (int ox = -2; ox <= 2; ox++) {
						if (Math::abs(ox) + Math::abs(oy) <= 3) {
							_blend_pixel(out.ptr(), cx + ox, cy + oy, stroke);
						}
					}
				}
			}
		}
		if (r_box_info != nullptr) {
			Dictionary info;
			info["label"] = item.get("label", String());
			info["path"] = item.get("path", String());
			info["rect"] = item.get("rect", Rect2());
			info["points"] = screen_points.size();
			r_box_info->push_back(info);
		}
		drawn++;
	}
	if (r_boxes != nullptr) {
		*r_boxes = drawn;
	}
	return drawn > 0 ? out : p_image;
}

Ref<Image> PreviewService::capture_editor_image(int p_max_width, String *r_reason) {
	if (r_reason != nullptr) {
		*r_reason = String();
	}
#ifdef TOOLS_ENABLED
	// Housekeeping is intentionally lazy: it runs once on the first capture of
	// the process and never blocks editor startup. The live theater reuses this
	// path, so the check stays here rather than in the disk-writing wrapper.
	static bool cleanup_done = false;
	if (!cleanup_done) {
		cleanup_done = true;
		cleanup_old_previews(7);
	}
	DisplayServer *display = DisplayServer::get_singleton();
	if (display == nullptr || display->get_name() == "headless") {
		if (r_reason != nullptr) {
			*r_reason = "headless";
		}
		return Ref<Image>();
	}
	EditorInterface *editor = EditorInterface::get_singleton();
	if (editor == nullptr) {
		if (r_reason != nullptr) {
			*r_reason = "editor_unavailable";
		}
		return Ref<Image>();
	}
	// EditorNode::get_editor_main_screen() dereferences its singleton without a
	// null check, so a process that has an EditorInterface but no fully built
	// editor (a folder without project.godot lands there) crashed the editor the
	// first time a write tool asked for a preview (g313).
	if (EditorNode::get_singleton() == nullptr) {
		if (r_reason != nullptr) {
			*r_reason = "editor_unavailable";
		}
		return Ref<Image>();
	}

	bool prefer_2d = false;
	EditorMainScreen *main_screen = EditorNode::get_editor_main_screen();
	if (main_screen != nullptr) {
		const int tab = main_screen->get_current_tab();
		if (tab >= 0) {
			prefer_2d = main_screen->get_tab_title(tab).to_lower() == "2d";
		}
	}
	Viewport *viewport = prefer_2d ? editor->get_editor_viewport_2d() : editor->get_editor_viewport_3d(0);
	if (viewport == nullptr) {
		viewport = prefer_2d ? editor->get_editor_viewport_3d(0) : editor->get_editor_viewport_2d();
	}
	if (viewport == nullptr) {
		if (r_reason != nullptr) {
			*r_reason = "viewport_unavailable";
		}
		return Ref<Image>();
	}
	const Ref<ViewportTexture> texture = viewport->get_texture();
	if (texture.is_null()) {
		if (r_reason != nullptr) {
			*r_reason = "no_render_output";
		}
		return Ref<Image>();
	}
	Ref<Image> image = texture->get_image();
	if (image.is_null() || image->is_empty()) {
		if (r_reason != nullptr) {
			*r_reason = "empty_texture";
		}
		return Ref<Image>();
	}
	image = image->duplicate();
	if (image.is_null() || image->is_empty()) {
		if (r_reason != nullptr) {
			*r_reason = "empty_texture";
		}
		return Ref<Image>();
	}
	const int max_width = MAX(1, p_max_width);
	if (image->get_width() > max_width) {
		const int height = MAX(1, image->get_height() * max_width / image->get_width());
		image->resize(max_width, height, Image::INTERPOLATE_BILINEAR);
	}
	if (_is_uniform(image)) {
		// The viewport has not drawn its first frame yet. A uniform frame is not
		// useful evidence and must not masquerade as a real "before" image.
		if (r_reason != nullptr) {
			*r_reason = "uniform_frame";
		}
		return Ref<Image>();
	}
	return image;
#else
	if (r_reason != nullptr) {
		*r_reason = "editor_disabled";
	}
	return Ref<Image>();
#endif
}

Array PreviewService::project_editor_nodes(const Array &p_node_paths) {
	Array out;
#ifdef TOOLS_ENABLED
	if (p_node_paths.is_empty()) {
		return out;
	}
	EditorInterface *editor = EditorInterface::get_singleton();
	if (editor == nullptr) {
		return out;
	}
	EditorMainScreen *main_screen = EditorNode::get_editor_main_screen();
	if (main_screen == nullptr) {
		return out;
	}
	const int tab = main_screen->get_current_tab();
	if (tab < 0) {
		return out;
	}
	const String tab_title = main_screen->get_tab_title(tab).to_lower();
	const bool is_3d = tab_title == "3d";
	const bool is_2d = tab_title == "2d";
	if (!is_3d && !is_2d) {
		return out;
	}
	Viewport *viewport = is_2d ? editor->get_editor_viewport_2d() : editor->get_editor_viewport_3d(0);
	if (viewport == nullptr) {
		return out;
	}
	Node *root = editor->get_edited_scene_root();
	if (root == nullptr) {
		return out;
	}
	Camera3D *camera = is_3d ? viewport->get_camera_3d() : nullptr;
	if (is_3d && camera == nullptr) {
		return out;
	}
	const Size2 viewport_size = viewport->get_visible_rect().size;
	if (viewport_size.x <= 0 || viewport_size.y <= 0) {
		return out;
	}

	auto append_screen_polygon = [&](Node *p_node, const PackedVector2Array &p_points, const Rect2 &p_screen_rect) {
		if (out.size() >= kMaxProjectedNodePaths) {
			return;
		}
		Rect2 rect = p_screen_rect.grow(6.0);
		const Rect2 normalized(rect.position / viewport_size, rect.size / viewport_size);
		if (normalized.position.x > 1.0f || normalized.position.y > 1.0f ||
				normalized.position.x + normalized.size.x < 0.0f ||
				normalized.position.y + normalized.size.y < 0.0f) {
			return;
		}
		Dictionary item;
		item["label"] = String(p_node->get_name());
		const String relative = String(root->get_path_to(p_node));
		item["path"] = relative == "." ? String(root->get_name())
				: String(root->get_name()) + "/" + relative;
		item["rect"] = normalized;
		Array points;
		for (int p = 0; p < p_points.size(); p++) {
			points.push_back(p_points[p] / viewport_size);
		}
		item["points"] = points;
		out.push_back(item);
	};

	for (int i = 0; i < p_node_paths.size() && out.size() < kMaxProjectedNodePaths; i++) {
		const String path = String(p_node_paths[i]).strip_edges();
		Node *node = _resolve_scene_node(root, path);
		if (node == nullptr) {
			continue;
		}

		if (is_3d) {
			Node3D *node_3d = Object::cast_to<Node3D>(node);
			if (node_3d == nullptr) {
				continue;
			}
			PackedVector2Array screen_points;
			MeshInstance3D *mesh_instance = Object::cast_to<MeshInstance3D>(node);
			if (mesh_instance != nullptr) {
				screen_points = _project_mesh_vertices(mesh_instance, camera);
			}
			if (screen_points.size() < 3) {
				AABB box;
				bool has_box = false;
				if (VisualInstance3D *visual = Object::cast_to<VisualInstance3D>(node)) {
					const AABB local = visual->get_aabb();
					if (local.size.length_squared() > 0.0) {
						box = _world_aabb(local, node_3d->get_global_transform());
						has_box = true;
					}
				}
				if (!has_box) {
					int visited = 0;
					box = _node_3d_descendant_aabb(node, 0, visited);
					has_box = box.size.length_squared() > 0.0;
				}
				if (!has_box) {
					// Nothing drawable below this pivot either: mark the pivot itself.
					const Vector3 origin = node_3d->get_global_position();
					box = AABB(origin - Vector3(0.08, 0.08, 0.08), Vector3(0.16, 0.16, 0.16));
				}
				screen_points = _project_aabb(box, Transform3D(), camera);
			}
			const PackedVector2Array hull = _convex_hull(screen_points);
			if (hull.size() < 3) {
				continue;
			}
			append_screen_polygon(node, hull, _screen_rect_for_points(hull));
			continue;
		}

		CanvasItem *item = Object::cast_to<CanvasItem>(node);
		if (item == nullptr) {
			continue;
		}
		int visited = 0;
		PackedVector2Array screen_points = _collect_canvas_points(item, viewport->get_global_canvas_transform(), 0, visited);
		if (screen_points.size() < 3) {
			const Transform2D transform = viewport->get_global_canvas_transform() * item->get_global_transform();
			const Vector2 origin = transform.xform(Vector2());
			screen_points = _rect_corners(Rect2(origin - Vector2(4, 4), Vector2(8, 8)), Transform2D());
		}
		if (screen_points.size() < 3) {
			continue;
		}
		append_screen_polygon(node, screen_points, _screen_rect_for_points(screen_points));
	}
#endif
	return out;
}

int PreviewService::select_editor_nodes(const Array &p_node_paths, String *r_reason) {
	if (r_reason != nullptr) {
		*r_reason = String();
	}
#ifdef TOOLS_ENABLED
	EditorInterface *editor = EditorInterface::get_singleton();
	if (editor == nullptr) {
		if (r_reason != nullptr) {
			*r_reason = "editor_unavailable";
		}
		return 0;
	}
	Node *root = editor->get_edited_scene_root();
	if (root == nullptr) {
		if (r_reason != nullptr) {
			*r_reason = "no_edited_scene";
		}
		return 0;
	}
	Vector<Node *> nodes;
	for (int i = 0; i < p_node_paths.size(); i++) {
		Node *node = _resolve_scene_node(root, String(p_node_paths[i]).strip_edges());
		if (node == nullptr || nodes.find(node) >= 0) {
			continue;
		}
		nodes.push_back(node);
	}
	if (nodes.is_empty()) {
		if (r_reason != nullptr) {
			*r_reason = "no_nodes";
		}
		return 0;
	}
	EditorSelection *selection = editor->get_selection();
	if (selection == nullptr) {
		if (r_reason != nullptr) {
			*r_reason = "selection_unavailable";
		}
		return 0;
	}
	selection->clear();
	for (int i = 0; i < nodes.size(); i++) {
		selection->add_node(nodes[i]);
	}
	return nodes.size();
#else
	if (r_reason != nullptr) {
		*r_reason = "editor_disabled";
	}
	return 0;
#endif
}

int PreviewService::focus_editor_nodes(const Array &p_node_paths, String *r_reason) {
	if (r_reason != nullptr) {
		*r_reason = String();
	}
	const int selected = select_editor_nodes(p_node_paths, r_reason);
	if (selected <= 0) {
		return 0;
	}
#ifdef TOOLS_ENABLED
	EditorMainScreen *main_screen = EditorNode::get_editor_main_screen();
	if (main_screen == nullptr || main_screen->get_current_tab() < 0) {
		if (r_reason != nullptr) {
			*r_reason = "viewport_unavailable";
		}
		return selected;
	}
	const String tab_title = main_screen->get_tab_title(main_screen->get_current_tab()).to_lower();
	if (tab_title == "3d") {
		Node3DEditor *editor_3d = Node3DEditor::get_singleton();
		Node3DEditorViewport *viewport = editor_3d != nullptr ? editor_3d->get_last_used_viewport() : nullptr;
		if (viewport == nullptr && editor_3d != nullptr) {
			viewport = editor_3d->get_editor_viewport(0);
		}
		if (viewport != nullptr) {
			viewport->focus_selection();
		} else if (r_reason != nullptr) {
			*r_reason = "viewport_unavailable";
		}
	} else if (tab_title == "2d") {
		CanvasItemEditor *editor_2d = CanvasItemEditor::get_singleton();
		if (editor_2d != nullptr) {
			editor_2d->focus_selection();
		} else if (r_reason != nullptr) {
			*r_reason = "viewport_unavailable";
		}
	} else if (r_reason != nullptr) {
		*r_reason = "viewport_unavailable";
	}
#else
	if (r_reason != nullptr) {
		*r_reason = "editor_disabled";
	}
#endif
	return selected;
}

Dictionary PreviewService::capture_editor(const String &p_chat_id, const String &p_call_id, const String &p_kind) {
	String reason;
	Ref<Image> image = capture_editor_image(480, &reason);
	if (image.is_null()) {
		return _unavailable(reason);
	}

	const String chat = _safe_segment(p_chat_id);
	const String call = _safe_segment(p_call_id);
	const String kind = _safe_segment(p_kind);
	const String path = visual_chat_dir(chat).path_join(call + "-" + kind + ".png");
	const String absolute = ProjectSettings::get_singleton()->globalize_path(path);
	const Error mkdir_error = DirAccess::make_dir_recursive_absolute(absolute.get_base_dir());
	if (mkdir_error != OK && mkdir_error != ERR_ALREADY_EXISTS) {
		Dictionary out = _unavailable("mkdir_failed");
		out["error"] = int(mkdir_error);
		return out;
	}
	const Error save_error = image->save_png(absolute);
	if (save_error != OK) {
		Dictionary out = _unavailable("write_failed");
		out["error"] = int(save_error);
		return out;
	}

	Dictionary out;
	out["status"] = "ok";
	out["path"] = path;
	out["absolute_path"] = absolute;
	out["width"] = image->get_width();
	out["height"] = image->get_height();
	out["bytes"] = int64_t(FileAccess::get_size(path));
	return out;
}

} // namespace agent
