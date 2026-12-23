/**************************************************************************/
/*  world_tools.cpp                                                       */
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

#include "world/world_tools.h"

#include "agent_host.h"

#include "core/object/class_db.h"
#include "core/os/os.h"
#include "core/poll_wait.h"
#ifdef TOOLS_ENABLED
#include "editor/editor_interface.h"
#include "editor/editor_undo_redo_manager.h"
#endif
#include "scene/2d/cpu_particles_2d.h"
#include "scene/2d/gpu_particles_2d.h"
#include "scene/2d/navigation/navigation_agent_2d.h"
#include "scene/2d/navigation/navigation_link_2d.h"
#include "scene/2d/navigation/navigation_obstacle_2d.h"
#include "scene/2d/navigation/navigation_region_2d.h"
#include "scene/2d/physics/collision_object_2d.h"
#include "scene/2d/physics/collision_shape_2d.h"
#include "scene/3d/cpu_particles_3d.h"
#include "scene/3d/gpu_particles_3d.h"
#include "scene/3d/light_3d.h"
#include "scene/3d/navigation/navigation_agent_3d.h"
#include "scene/3d/navigation/navigation_link_3d.h"
#include "scene/3d/navigation/navigation_obstacle_3d.h"
#include "scene/3d/navigation/navigation_region_3d.h"
#include "scene/3d/node_3d.h"
#include "scene/3d/physics/collision_object_3d.h"
#include "scene/3d/physics/collision_shape_3d.h"
#include "scene/3d/world_environment.h"
#include "scene/main/canvas_item.h"
#include "scene/main/node.h"
#include "scene/main/scene_tree.h"
#include "scene/main/window.h"
#include "scene/resources/2d/navigation_polygon.h"
#include "scene/resources/environment.h"
#include "scene/resources/navigation_mesh.h"
#include "scene/resources/world_2d.h"
#include "scene/scene_node_util.h"
#include "servers/navigation_2d/navigation_server_2d.h"
#include "servers/navigation_3d/navigation_server_3d.h"
#include "servers/physics_2d/physics_server_2d.h"
#include "servers/physics_3d/physics_server_3d.h"

namespace agent {

namespace {

constexpr int WORLD_MAX_OPERATIONS = 64;
constexpr int WORLD_MAX_PROPERTIES = 64;
constexpr int WORLD_MAX_NODES = 2048;

ToolResult world_failure(const String &p_code, const String &p_message, const Dictionary &p_data = Dictionary()) {
	return ToolResult::failure(p_code, p_message, p_data);
}

Node *edited_root() {
#ifdef TOOLS_ENABLED
	EditorInterface *editor = EditorInterface::get_singleton();
	return editor != nullptr ? editor->get_edited_scene_root() : nullptr;
#else
	return nullptr;
#endif
}

bool node_argument(ToolContext &p_ctx, const Dictionary &p_args, const String &p_key, Node *&r_node, ToolResult &r_failure) {
	r_node = nullptr;
	const Node *root = edited_root();
	if (root == nullptr) {
		r_failure = world_failure("precondition_failed", "no edited scene is open");
		return false;
	}
	const String path = String(p_args.get(p_key, "")).strip_edges();
	if (path.is_empty()) {
		r_failure = world_failure("precondition_failed", p_key + " is required");
		return false;
	}
	r_node = resolve_scene_node_or_tree_path(const_cast<Node *>(root), path);
	if (r_node == nullptr) {
		Dictionary data;
		data["node"] = path;
		r_failure = world_failure("not_found", "node was not found", data);
		return false;
	}
	return true;
}

void collect_nodes(Node *p_node, const String &p_class, Vector<Node *> &r_out) {
	if (p_node == nullptr || r_out.size() >= WORLD_MAX_NODES) {
		return;
	}
	if (p_node->is_class(p_class)) {
		r_out.push_back(p_node);
	}
	for (int i = 0; i < p_node->get_child_count(); i++) {
		collect_nodes(p_node->get_child(i), p_class, r_out);
	}
}

String node_path(Node *p_node) {
	if (p_node == nullptr) {
		return String();
	}
	Node *root = edited_root();
	if (root == nullptr) {
		return String(p_node->get_path());
	}
	const String logical_root = "/root/" + String(root->get_name());
	if (p_node == root) {
		return logical_root;
	}
	if (root->is_ancestor_of(p_node)) {
		return logical_root + "/" + String(root->get_path_to(p_node));
	}
	return String(p_node->get_path());
}

bool validate_properties(Object *p_node, const Dictionary &p_properties, Vector<String> &r_names,
		Vector<Variant> &r_values, ToolResult &r_failure) {
	if (p_properties.size() > WORLD_MAX_PROPERTIES) {
		r_failure = world_failure("too_large", "too many properties");
		return false;
	}
	List<PropertyInfo> properties;
	p_node->get_property_list(&properties);
	const Array keys = p_properties.keys();
	for (int i = 0; i < keys.size(); i++) {
		const String name = keys[i];
		bool found = false;
		for (const PropertyInfo &info : properties) {
			if (String(info.name) == name) {
				found = true;
				if (info.usage & PROPERTY_USAGE_READ_ONLY) {
					Dictionary data;
					data["property"] = name;
					r_failure = world_failure("invalid_params", "property is read-only", data);
					return false;
				}
				break;
			}
		}
		if (!found) {
			Dictionary data;
			data["property"] = name;
			data["node"] = Object::cast_to<Node>(p_node) != nullptr ? node_path(Object::cast_to<Node>(p_node)) : String();
			r_failure = world_failure("invalid_params", "property does not exist", data);
			return false;
		}
		r_names.push_back(name);
		r_values.push_back(p_properties[keys[i]]);
	}
	return true;
}

bool apply_properties(Object *p_node, const Vector<String> &p_names, const Vector<Variant> &p_values,
		ToolResult &r_failure) {
	for (int i = 0; i < p_names.size(); i++) {
		p_node->set(p_names[i], p_values[i]);
	}
	return true;
}

Array environment_snapshot(const Ref<Environment> &p_environment) {
	Array out;
	if (p_environment.is_null()) {
		return out;
	}
	const char *names[] = {
		"background_mode", "background_color", "background_energy_multiplier",
		"ambient_light_source", "ambient_light_color", "ambient_light_energy",
		"tonemap_mode", "tonemap_exposure", "glow_enabled", "fog_enabled",
		"fog_light_color", "fog_density", "volumetric_fog_enabled", "volumetric_fog_density"
	};
	Dictionary values;
	for (const char *name : names) {
		const Variant value = p_environment->get(name);
		if (value.get_type() != Variant::NIL) {
			values[name] = value;
		}
	}
	out.push_back(values);
	return out;
}

Dictionary particles_snapshot(Node *p_node) {
	Dictionary item;
	item["node"] = node_path(p_node);
	item["class"] = p_node->get_class();
	item["emitting"] = p_node->get("emitting");
	item["amount"] = p_node->get("amount");
	item["lifetime"] = p_node->get("lifetime");
	item["one_shot"] = p_node->get("one_shot");
	item["explosiveness"] = p_node->get("explosiveness");
	const Variant material = p_node->get("process_material");
	if (material.get_type() == Variant::OBJECT) {
		Object *object = material;
		item["process_material"] = object != nullptr ? object->get_class() : String();
	} else {
		item["process_material"] = "";
	}
	return item;
}

Array vec3_array(const Vector3 &p_value) {
	Array out;
	out.push_back(p_value.x);
	out.push_back(p_value.y);
	out.push_back(p_value.z);
	return out;
}

Array vec2_array(const Vector2 &p_value) {
	Array out;
	out.push_back(p_value.x);
	out.push_back(p_value.y);
	return out;
}

bool read_vector(const Variant &p_value, int p_dimension, Vector3 &r_out, ToolResult &r_failure, const String &p_key) {
	if (p_value.get_type() != Variant::ARRAY) {
		r_failure = world_failure("invalid_params", p_key + " must be an array of numbers");
		return false;
	}
	const Array values = p_value;
	if (values.size() != p_dimension) {
		Dictionary data;
		data["param"] = p_key;
		data["expected"] = p_dimension;
		data["got"] = values.size();
		r_failure = world_failure("invalid_params", p_key + " has the wrong number of components", data);
		return false;
	}
	real_t components[3] = { 0, 0, 0 };
	for (int i = 0; i < p_dimension; i++) {
		const Variant::Type type = values[i].get_type();
		if (type != Variant::INT && type != Variant::FLOAT) {
			Dictionary data;
			data["param"] = p_key;
			data["index"] = i;
			r_failure = world_failure("invalid_params", p_key + " components must be numbers", data);
			return false;
		}
		components[i] = values[i];
	}
	r_out = Vector3(components[0], components[1], components[2]);
	return true;
}

String collider_path(Object *p_collider) {
	Node *node = Object::cast_to<Node>(p_collider);
	return node != nullptr ? node_path(node) : String();
}

bool read_exclude_nodes(Node *p_root, const Dictionary &p_args, HashSet<RID> &r_exclude, ToolResult &r_failure) {
	if (!p_args.has("exclude")) {
		return true;
	}
	if (p_args["exclude"].get_type() != Variant::ARRAY) {
		r_failure = world_failure("invalid_params", "exclude must be an array of node paths");
		return false;
	}
	const Array paths = p_args["exclude"];
	if (paths.size() > 64) {
		r_failure = world_failure("too_large", "exclude has too many entries");
		return false;
	}
	for (int i = 0; i < paths.size(); i++) {
		Node *node = resolve_scene_node_or_tree_path(p_root, String(paths[i]));
		if (node == nullptr) {
			Dictionary data;
			data["node"] = paths[i];
			r_failure = world_failure("not_found", "excluded node was not found", data);
			return false;
		}
		if (CollisionObject3D *body = Object::cast_to<CollisionObject3D>(node)) {
			r_exclude.insert(body->get_rid());
		} else if (CollisionObject2D *body = Object::cast_to<CollisionObject2D>(node)) {
			r_exclude.insert(body->get_rid());
		} else {
			Dictionary data;
			data["node"] = paths[i];
			data["class"] = node->get_class();
			r_failure = world_failure("invalid_params", "excluded node is not a collision object", data);
			return false;
		}
	}
	return true;
}

Dictionary shape_hit_dictionary(Object *p_collider, const RID &p_rid, ObjectID p_collider_id, int p_shape) {
	Dictionary hit;
	hit["rid"] = int64_t(p_rid.get_id());
	hit["collider_id"] = int64_t(p_collider_id);
	hit["collider"] = collider_path(p_collider);
	hit["collider_class"] = p_collider != nullptr ? p_collider->get_class() : String();
	hit["shape"] = p_shape;
	return hit;
}

bool select_shape_node(Node *p_root, const Dictionary &p_args, Node *&r_node, bool &r_is_3d, RID &r_shape, Transform3D &r_transform_3d, Transform2D &r_transform_2d, ToolResult &r_failure) {
	const String path = String(p_args.get("node", "")).strip_edges();
	if (path.is_empty()) {
		r_failure = world_failure("invalid_params", "node is required for shape and cast_motion");
		return false;
	}
	r_node = resolve_scene_node_or_tree_path(p_root, path);
	if (r_node == nullptr) {
		Dictionary data;
		data["node"] = path;
		r_failure = world_failure("not_found", "shape node was not found", data);
		return false;
	}
	if (CollisionShape3D *shape_node = Object::cast_to<CollisionShape3D>(r_node)) {
		Ref<Shape3D> shape = shape_node->get_shape();
		if (shape.is_null() || !shape->get_rid().is_valid()) {
			Dictionary data;
			data["node"] = path;
			r_failure = world_failure("precondition_failed", "CollisionShape3D has no Shape3D", data);
			return false;
		}
		r_is_3d = true;
		r_shape = shape->get_rid();
		r_transform_3d = shape_node->get_global_transform();
		if (p_args.has("position")) {
			Vector3 position;
			if (!read_vector(p_args["position"], 3, position, r_failure, "position")) {
				return false;
			}
			r_transform_3d.origin = position;
		}
		return true;
	}
	if (CollisionShape2D *shape_node = Object::cast_to<CollisionShape2D>(r_node)) {
		Ref<Shape2D> shape = shape_node->get_shape();
		if (shape.is_null() || !shape->get_rid().is_valid()) {
			Dictionary data;
			data["node"] = path;
			r_failure = world_failure("precondition_failed", "CollisionShape2D has no Shape2D", data);
			return false;
		}
		r_is_3d = false;
		r_shape = shape->get_rid();
		r_transform_2d = shape_node->get_global_transform();
		if (p_args.has("position")) {
			Vector3 position;
			if (!read_vector(p_args["position"], 2, position, r_failure, "position")) {
				return false;
			}
			r_transform_2d.set_origin(Vector2(position.x, position.y));
		}
		return true;
	}
	Dictionary data;
	data["node"] = path;
	data["class"] = r_node->get_class();
	r_failure = world_failure("invalid_params", "node must be a CollisionShape2D or CollisionShape3D", data);
	return false;
}

ToolResult navigation_path(Node *p_root, const Dictionary &p_args) {
	if (!p_args.has("from") || !p_args.has("to")) {
		return world_failure("invalid_params", "from and to are required for action=path");
	}

	bool is_3d = true;
	Node *selected = nullptr;
	const String selected_path = String(p_args.get("node", "")).strip_edges();
	if (!selected_path.is_empty()) {
		selected = resolve_scene_node_or_tree_path(p_root, selected_path);
		if (selected == nullptr) {
			Dictionary data;
			data["node"] = selected_path;
			return world_failure("not_found", "node was not found", data);
		}
		if (Object::cast_to<NavigationRegion2D>(selected) != nullptr || Object::cast_to<NavigationAgent2D>(selected) != nullptr) {
			is_3d = false;
		} else if (Object::cast_to<NavigationRegion3D>(selected) == nullptr && Object::cast_to<NavigationAgent3D>(selected) == nullptr) {
			Dictionary data;
			data["node"] = selected_path;
			data["class"] = selected->get_class();
			return world_failure("invalid_params", "node is not a navigation region or agent", data);
		}
	} else {
		Vector<Node *> regions;
		collect_nodes(p_root, "NavigationRegion3D", regions);
		for (int i = 0; i < regions.size(); i++) {
			NavigationRegion3D *region = Object::cast_to<NavigationRegion3D>(regions[i]);
			if (region != nullptr && region->is_enabled() && region->get_navigation_mesh().is_valid()) {
				selected = region;
				break;
			}
		}
		if (selected == nullptr) {
			regions.clear();
			collect_nodes(p_root, "NavigationRegion2D", regions);
			for (int i = 0; i < regions.size(); i++) {
				NavigationRegion2D *region = Object::cast_to<NavigationRegion2D>(regions[i]);
				if (region != nullptr && region->is_enabled() && region->get_navigation_polygon().is_valid()) {
					selected = region;
					is_3d = false;
					break;
				}
			}
		}
		if (selected == nullptr) {
			return world_failure("not_found", "no enabled navigation region with a baked map was found");
		}
	}

	Vector3 from;
	Vector3 to;
	ToolResult failure;
	const int dimension = is_3d ? 3 : 2;
	if (!read_vector(p_args["from"], dimension, from, failure, "from")) {
		return failure;
	}
	if (!read_vector(p_args["to"], dimension, to, failure, "to")) {
		return failure;
	}
	const bool optimize = p_args.has("optimize") ? bool(p_args["optimize"]) : true;
	const uint32_t layers = p_args.has("navigation_layers") ? uint32_t(int64_t(p_args["navigation_layers"])) : 1;

	Dictionary data;
	data["action"] = "path";
	data["region"] = node_path(selected);
	data["kind"] = is_3d ? "3d" : "2d";
	data["from"] = is_3d ? vec3_array(from) : vec2_array(Vector2(from.x, from.y));
	data["to"] = is_3d ? vec3_array(to) : vec2_array(Vector2(to.x, to.y));

	if (is_3d) {
		RID map;
		if (NavigationRegion3D *region = Object::cast_to<NavigationRegion3D>(selected)) {
			map = region->get_navigation_map();
		} else if (Node3D *agent = Object::cast_to<Node3D>(selected)) {
			map = agent->get_world_3d()->get_navigation_map();
		}
		if (!map.is_valid()) {
			if (Node3D *root_3d = Object::cast_to<Node3D>(p_root)) {
				map = root_3d->get_world_3d()->get_navigation_map();
			}
		}
		if (!map.is_valid()) {
			return world_failure("precondition_failed", "no 3D navigation map is available");
		}
		NavigationServer3D *server = NavigationServer3D::get_singleton();
		server->sync();
		if (!server->map_is_active(map)) {
			server->map_set_active(map, true);
		}
		server->map_force_update(map);
		data["map_active"] = server->map_is_active(map);
		data["map_regions"] = server->map_get_regions(map).size();
		data["iteration"] = int64_t(server->map_get_iteration_id(map));
		Vector<Vector3> path = server->map_get_path(map, from, to, optimize, layers);
		// A bake or scene.open can leave the region rebuilding on a worker
		// thread. Wait in short backoff slices until the map consumes one new iteration,
		// then accept an empty result as "no route" instead of a race.
		const uint32_t initial_iteration = server->map_get_iteration_id(map);
		PollBackoff wait(2);
		for (int attempt = 0; attempt < 64 && path.is_empty(); attempt++) {
			wait.wait();
			server->map_force_update(map);
			path = server->map_get_path(map, from, to, optimize, layers);
			if (path.is_empty() && server->map_get_iteration_id(map) != initial_iteration) {
				break;
			}
		}
		data["iteration"] = int64_t(server->map_get_iteration_id(map));
		Array points;
		for (int i = 0; i < path.size(); i++) {
			points.push_back(vec3_array(path[i]));
		}
		data["path"] = points;
		data["point_count"] = points.size();
		data["reached"] = !path.is_empty() && path[path.size() - 1].distance_to(to) < 0.01;
	} else {
		RID map;
		if (NavigationRegion2D *region = Object::cast_to<NavigationRegion2D>(selected)) {
			map = region->get_navigation_map();
		} else if (CanvasItem *agent = Object::cast_to<CanvasItem>(selected)) {
			map = agent->get_world_2d()->get_navigation_map();
		}
		if (!map.is_valid()) {
			if (CanvasItem *root_2d = Object::cast_to<CanvasItem>(p_root)) {
				map = root_2d->get_world_2d()->get_navigation_map();
			}
		}
		if (!map.is_valid()) {
			return world_failure("precondition_failed", "no 2D navigation map is available");
		}
		NavigationServer2D *server = NavigationServer2D::get_singleton();
		server->sync();
		if (!server->map_is_active(map)) {
			server->map_set_active(map, true);
		}
		server->map_force_update(map);
		data["map_active"] = server->map_is_active(map);
		data["map_regions"] = server->map_get_regions(map).size();
		data["iteration"] = int64_t(server->map_get_iteration_id(map));
		Vector<Vector2> path = server->map_get_path(map, Vector2(from.x, from.y), Vector2(to.x, to.y), optimize, layers);
		// The region builds its navmesh on a worker thread. A path query that
		// arrives right after scene.open can race that task, so give the worker
		// bounded backoff slices until the map consumes a new iteration.
		const uint32_t initial_iteration = server->map_get_iteration_id(map);
		PollBackoff wait(2);
		for (int attempt = 0; attempt < 64 && path.is_empty(); attempt++) {
			wait.wait();
			server->map_force_update(map);
			path = server->map_get_path(map, Vector2(from.x, from.y), Vector2(to.x, to.y), optimize, layers);
			if (path.is_empty() && server->map_get_iteration_id(map) != initial_iteration) {
				break;
			}
		}
		data["iteration"] = int64_t(server->map_get_iteration_id(map));
		Array points;
		for (int i = 0; i < path.size(); i++) {
			points.push_back(vec2_array(path[i]));
		}
		data["path"] = points;
		data["point_count"] = points.size();
		data["reached"] = !path.is_empty() && path[path.size() - 1].distance_to(Vector2(to.x, to.y)) < 0.01;
	}
	return ToolResult::success(data);
}

struct HitQuerySetup {
	int max_results = 0;
	uint32_t mask = 0;
	bool hit_areas = false;
	HashSet<RID> exclude;
};

bool read_hit_query_setup(const Dictionary &p_args, Node *p_root, HitQuerySetup &r_setup, ToolResult &r_failure) {
	r_setup.max_results = p_args.has("max_results") ? int(p_args["max_results"]) : 16;
	if (r_setup.max_results < 1 || r_setup.max_results > 64) {
		r_failure = world_failure("invalid_params", "max_results must be between 1 and 64");
		return false;
	}
	r_setup.mask = p_args.has("collision_mask") ? uint32_t(int64_t(p_args["collision_mask"])) : UINT32_MAX;
	r_setup.hit_areas = p_args.has("hit_areas") ? bool(p_args["hit_areas"]) : false;
	return read_exclude_nodes(p_root, p_args, r_setup.exclude, r_failure);
}

PhysicsDirectSpaceState3D *get_physics_space_3d(Node *p_root, ToolResult &r_failure) {
	Node3D *root_3d = Object::cast_to<Node3D>(p_root);
	if (root_3d == nullptr) {
		r_failure = world_failure("precondition_failed", "the edited scene has no 3D world");
		return nullptr;
	}
	PhysicsDirectSpaceState3D *space = root_3d->get_world_3d()->get_direct_space_state();
	if (space == nullptr) {
		r_failure = world_failure("precondition_failed", "the 3D physics space is not available");
	}
	return space;
}

PhysicsDirectSpaceState2D *get_physics_space_2d(Node *p_root, ToolResult &r_failure) {
	CanvasItem *root_2d = Object::cast_to<CanvasItem>(p_root);
	if (root_2d == nullptr) {
		r_failure = world_failure("precondition_failed", "the edited scene has no 2D world");
		return nullptr;
	}
	PhysicsDirectSpaceState2D *space = root_2d->get_world_2d()->get_direct_space_state();
	if (space == nullptr) {
		r_failure = world_failure("precondition_failed", "the 2D physics space is not available");
	}
	return space;
}

ToolResult physics_point(Node *p_root, const Dictionary &p_args) {
	if (!p_args.has("position")) {
		return world_failure("invalid_params", "position is required for action=point");
	}
	Variant position_value = p_args["position"];
	if (position_value.get_type() != Variant::ARRAY) {
		return world_failure("invalid_params", "position must be an array of numbers");
	}
	const Array position_array = position_value;
	if (position_array.size() != 2 && position_array.size() != 3) {
		return world_failure("invalid_params", "position must have 2 or 3 components");
	}
	const String requested_dimension = p_args.has("dimension") ? String(p_args["dimension"]).strip_edges().to_lower() : String();
	bool is_3d = position_array.size() == 3;
	if (!requested_dimension.is_empty() && requested_dimension != "auto") {
		if (requested_dimension != "2d" && requested_dimension != "3d") {
			return world_failure("invalid_params", "dimension must be 2d or 3d");
		}
		is_3d = requested_dimension == "3d";
	}
	Vector3 position;
	ToolResult failure;
	if (!read_vector(position_value, is_3d ? 3 : 2, position, failure, "position")) {
		return failure;
	}
	HitQuerySetup setup;
	ToolResult setup_failure;
	if (!read_hit_query_setup(p_args, p_root, setup, setup_failure)) {
		return setup_failure;
	}

	Array hits;
	if (is_3d) {
		PhysicsDirectSpaceState3D *space = get_physics_space_3d(p_root, failure);
		if (space == nullptr) {
			return failure;
		}
		PhysicsServer3DTypes::PointParameters parameters;
		parameters.position = position;
		parameters.collision_mask = setup.mask;
		parameters.collide_with_bodies = true;
		parameters.collide_with_areas = setup.hit_areas;
		parameters.exclude = setup.exclude;
		PhysicsServer3DTypes::ShapeResult results[64];
		const int count = space->intersect_point(parameters, results, setup.max_results);
		for (int i = 0; i < count; i++) {
			hits.push_back(shape_hit_dictionary(results[i].get_collider(), results[i].rid, results[i].collider_id, results[i].shape));
		}
	} else {
		PhysicsDirectSpaceState2D *space = get_physics_space_2d(p_root, failure);
		if (space == nullptr) {
			return failure;
		}
		PhysicsServer2DTypes::PointParameters parameters;
		parameters.position = Vector2(position.x, position.y);
		parameters.collision_mask = setup.mask;
		parameters.collide_with_bodies = true;
		parameters.collide_with_areas = setup.hit_areas;
		parameters.exclude = setup.exclude;
		PhysicsServer2DTypes::ShapeResult results[64];
		const int count = space->intersect_point(parameters, results, setup.max_results);
		for (int i = 0; i < count; i++) {
			hits.push_back(shape_hit_dictionary(results[i].get_collider(), results[i].rid, results[i].collider_id, results[i].shape));
		}
	}
	Dictionary data;
	data["action"] = "point";
	data["dimension"] = is_3d ? "3d" : "2d";
	data["position"] = is_3d ? vec3_array(position) : vec2_array(Vector2(position.x, position.y));
	data["collision_mask"] = int64_t(setup.mask);
	data["hits"] = hits;
	data["count"] = hits.size();
	return ToolResult::success(data);
}

ToolResult physics_shape(Node *p_root, const Dictionary &p_args) {
	Node *shape_node = nullptr;
	bool is_3d = true;
	RID shape;
	Transform3D transform_3d;
	Transform2D transform_2d;
	ToolResult failure;
	if (!select_shape_node(p_root, p_args, shape_node, is_3d, shape, transform_3d, transform_2d, failure)) {
		return failure;
	}
	const String requested_dimension = p_args.has("dimension") ? String(p_args["dimension"]).strip_edges().to_lower() : String();
	if (!requested_dimension.is_empty() && requested_dimension != "auto" && requested_dimension != (is_3d ? "3d" : "2d")) {
		return world_failure("invalid_params", "dimension does not match the shape node");
	}
	HitQuerySetup setup;
	ToolResult setup_failure;
	if (!read_hit_query_setup(p_args, p_root, setup, setup_failure)) {
		return setup_failure;
	}

	Array hits;
	if (is_3d) {
		PhysicsDirectSpaceState3D *space = get_physics_space_3d(p_root, failure);
		if (space == nullptr) {
			return failure;
		}
		PhysicsServer3DTypes::ShapeParameters parameters;
		parameters.shape_rid = shape;
		parameters.transform = transform_3d;
		parameters.collision_mask = setup.mask;
		parameters.collide_with_bodies = true;
		parameters.collide_with_areas = setup.hit_areas;
		parameters.exclude = setup.exclude;
		PhysicsServer3DTypes::ShapeResult results[64];
		const int count = space->intersect_shape(parameters, results, setup.max_results);
		for (int i = 0; i < count; i++) {
			hits.push_back(shape_hit_dictionary(results[i].get_collider(), results[i].rid, results[i].collider_id, results[i].shape));
		}
	} else {
		PhysicsDirectSpaceState2D *space = get_physics_space_2d(p_root, failure);
		if (space == nullptr) {
			return failure;
		}
		PhysicsServer2DTypes::ShapeParameters parameters;
		parameters.shape_rid = shape;
		parameters.transform = transform_2d;
		parameters.collision_mask = setup.mask;
		parameters.collide_with_bodies = true;
		parameters.collide_with_areas = setup.hit_areas;
		parameters.exclude = setup.exclude;
		PhysicsServer2DTypes::ShapeResult results[64];
		const int count = space->intersect_shape(parameters, results, setup.max_results);
		for (int i = 0; i < count; i++) {
			hits.push_back(shape_hit_dictionary(results[i].get_collider(), results[i].rid, results[i].collider_id, results[i].shape));
		}
	}
	Dictionary data;
	data["action"] = "shape";
	data["dimension"] = is_3d ? "3d" : "2d";
	data["node"] = node_path(shape_node);
	data["collision_mask"] = int64_t(setup.mask);
	data["hits"] = hits;
	data["count"] = hits.size();
	return ToolResult::success(data);
}

ToolResult physics_cast_motion(Node *p_root, const Dictionary &p_args) {
	Node *shape_node = nullptr;
	bool is_3d = true;
	RID shape;
	Transform3D transform_3d;
	Transform2D transform_2d;
	ToolResult failure;
	if (!select_shape_node(p_root, p_args, shape_node, is_3d, shape, transform_3d, transform_2d, failure)) {
		return failure;
	}
	if (!p_args.has("motion")) {
		return world_failure("invalid_params", "motion is required for action=cast_motion");
	}
	const String requested_dimension = p_args.has("dimension") ? String(p_args["dimension"]).strip_edges().to_lower() : String();
	if (!requested_dimension.is_empty() && requested_dimension != "auto" && requested_dimension != (is_3d ? "3d" : "2d")) {
		return world_failure("invalid_params", "dimension does not match the shape node");
	}
	Vector3 motion;
	if (!read_vector(p_args["motion"], is_3d ? 3 : 2, motion, failure, "motion")) {
		return failure;
	}
	const uint32_t mask = p_args.has("collision_mask") ? uint32_t(int64_t(p_args["collision_mask"])) : UINT32_MAX;
	const bool hit_areas = p_args.has("hit_areas") ? bool(p_args["hit_areas"]) : false;
	HashSet<RID> exclude;
	ToolResult exclude_failure;
	if (!read_exclude_nodes(p_root, p_args, exclude, exclude_failure)) {
		return exclude_failure;
	}

	Dictionary data;
	data["action"] = "cast_motion";
	data["dimension"] = is_3d ? "3d" : "2d";
	data["node"] = node_path(shape_node);
	data["motion"] = is_3d ? vec3_array(motion) : vec2_array(Vector2(motion.x, motion.y));
	data["collision_mask"] = int64_t(mask);
	if (is_3d) {
		Node3D *root_3d = Object::cast_to<Node3D>(p_root);
		if (root_3d == nullptr) {
			return world_failure("precondition_failed", "the edited scene has no 3D world");
		}
		PhysicsDirectSpaceState3D *space = root_3d->get_world_3d()->get_direct_space_state();
		if (space == nullptr) {
			return world_failure("precondition_failed", "the 3D physics space is not available");
		}
		PhysicsServer3DTypes::ShapeParameters parameters;
		parameters.shape_rid = shape;
		parameters.transform = transform_3d;
		parameters.motion = motion;
		parameters.collision_mask = mask;
		parameters.collide_with_bodies = true;
		parameters.collide_with_areas = hit_areas;
		parameters.exclude = exclude;
		real_t closest_safe = 1.0;
		real_t closest_unsafe = 1.0;
		PhysicsServer3DTypes::ShapeRestInfo info;
		const bool hit = space->cast_motion(parameters, closest_safe, closest_unsafe, &info);
		data["hit"] = hit;
		data["safe"] = closest_safe;
		data["unsafe"] = closest_unsafe;
		if (hit) {
			Dictionary collision;
			collision["position"] = vec3_array(info.point);
			collision["normal"] = vec3_array(info.normal);
			collision["collider"] = collider_path(info.collider_id.is_valid() ? ObjectDB::get_instance(info.collider_id) : nullptr);
			collision["collider_id"] = int64_t(info.collider_id);
			collision["shape"] = info.shape;
			data["collision"] = collision;
		}
	} else {
		CanvasItem *root_2d = Object::cast_to<CanvasItem>(p_root);
		if (root_2d == nullptr) {
			return world_failure("precondition_failed", "the edited scene has no 2D world");
		}
		PhysicsDirectSpaceState2D *space = root_2d->get_world_2d()->get_direct_space_state();
		if (space == nullptr) {
			return world_failure("precondition_failed", "the 2D physics space is not available");
		}
		PhysicsServer2DTypes::ShapeParameters parameters;
		parameters.shape_rid = shape;
		parameters.transform = transform_2d;
		parameters.motion = Vector2(motion.x, motion.y);
		parameters.collision_mask = mask;
		parameters.collide_with_bodies = true;
		parameters.collide_with_areas = hit_areas;
		parameters.exclude = exclude;
		real_t closest_safe = 1.0;
		real_t closest_unsafe = 1.0;
		const bool hit = space->cast_motion(parameters, closest_safe, closest_unsafe);
		data["hit"] = hit;
		data["safe"] = closest_safe;
		data["unsafe"] = closest_unsafe;
	}
	return ToolResult::success(data);
}

ToolResult physics_ray(Node *p_root, const Dictionary &p_args) {
	if (!p_args.has("from") || !p_args.has("to")) {
		return world_failure("invalid_params", "from and to are required for action=ray");
	}
	const String dimension_raw = p_args.has("dimension") ? String(p_args["dimension"]).strip_edges().to_lower() : String("auto");
	const String dimension = dimension_raw == "auto" ? "3d" : dimension_raw;
	const bool is_3d = dimension != "2d";
	if (dimension != "2d" && dimension != "3d") {
		Dictionary data;
		data["dimension"] = dimension;
		return world_failure("invalid_params", "dimension must be 2d or 3d", data);
	}
	const int components = is_3d ? 3 : 2;
	Vector3 from;
	Vector3 to;
	ToolResult failure;
	if (!read_vector(p_args["from"], components, from, failure, "from")) {
		return failure;
	}
	if (!read_vector(p_args["to"], components, to, failure, "to")) {
		return failure;
	}
	const uint32_t mask = p_args.has("collision_mask") ? uint32_t(int64_t(p_args["collision_mask"])) : UINT32_MAX;
	const bool hit_areas = p_args.has("hit_areas") ? bool(p_args["hit_areas"]) : false;
	const bool hit_from_inside = p_args.has("hit_from_inside") ? bool(p_args["hit_from_inside"]) : false;

	HashSet<RID> exclude;
	ToolResult exclude_failure;
	if (!read_exclude_nodes(p_root, p_args, exclude, exclude_failure)) {
		return exclude_failure;
	}

	Dictionary data;
	data["action"] = "ray";
	data["dimension"] = is_3d ? "3d" : "2d";
	data["from"] = is_3d ? vec3_array(from) : vec2_array(Vector2(from.x, from.y));
	data["to"] = is_3d ? vec3_array(to) : vec2_array(Vector2(to.x, to.y));
	data["collision_mask"] = int64_t(mask);

	if (is_3d) {
		Node3D *root_3d = Object::cast_to<Node3D>(p_root);
		if (root_3d == nullptr) {
			return world_failure("precondition_failed", "the edited scene has no 3D world");
		}
		PhysicsDirectSpaceState3D *space = root_3d->get_world_3d()->get_direct_space_state();
		if (space == nullptr) {
			return world_failure("precondition_failed", "the 3D physics space is not available");
		}
		PhysicsServer3DTypes::RayParameters parameters;
		parameters.from = from;
		parameters.to = to;
		parameters.collision_mask = mask;
		parameters.collide_with_bodies = true;
		parameters.collide_with_areas = hit_areas;
		parameters.hit_from_inside = hit_from_inside;
		parameters.exclude = exclude;
		PhysicsServer3DTypes::RayResult result;
		const bool hit = space->intersect_ray(parameters, result);
		data["hit"] = hit;
		if (hit) {
			data["position"] = vec3_array(result.position);
			data["normal"] = vec3_array(result.normal);
			data["collider_id"] = int64_t(result.collider_id);
			data["collider"] = collider_path(result.get_collider());
			data["collider_class"] = result.get_collider() != nullptr ? result.get_collider()->get_class() : String();
			data["shape"] = result.shape;
		}
	} else {
		CanvasItem *root_2d = Object::cast_to<CanvasItem>(p_root);
		if (root_2d == nullptr) {
			return world_failure("precondition_failed", "the edited scene has no 2D world");
		}
		PhysicsDirectSpaceState2D *space = root_2d->get_world_2d()->get_direct_space_state();
		if (space == nullptr) {
			return world_failure("precondition_failed", "the 2D physics space is not available");
		}
		PhysicsServer2DTypes::RayParameters parameters;
		parameters.from = Vector2(from.x, from.y);
		parameters.to = Vector2(to.x, to.y);
		parameters.collision_mask = mask;
		parameters.collide_with_bodies = true;
		parameters.collide_with_areas = hit_areas;
		parameters.hit_from_inside = hit_from_inside;
		parameters.exclude = exclude;
		PhysicsServer2DTypes::RayResult result;
		const bool hit = space->intersect_ray(parameters, result);
		data["hit"] = hit;
		if (hit) {
			data["position"] = vec2_array(result.position);
			data["normal"] = vec2_array(result.normal);
			data["collider_id"] = int64_t(result.collider_id);
			data["collider"] = collider_path(result.get_collider());
			data["collider_class"] = result.get_collider() != nullptr ? result.get_collider()->get_class() : String();
			data["shape"] = result.shape;
		}
	}
	return ToolResult::success(data);
}

} // namespace

ToolResult tool_navigation_query(ToolContext &p_ctx) {
	Node *root = edited_root();
	if (root == nullptr) {
		return world_failure("precondition_failed", "no edited scene is open");
	}
	const String action = p_ctx.args.has("action") ? String(p_ctx.args["action"]) : String("regions");
	if (action == "path") {
		return navigation_path(root, p_ctx.args);
	}
	if (action != "regions") {
		Dictionary data;
		data["action"] = action;
		return world_failure("invalid_params", "unknown navigation.query action", data);
	}
	Dictionary data;
	Array regions;
	Vector<Node *> nodes;
	collect_nodes(root, "NavigationRegion3D", nodes);
	for (int i = 0; i < nodes.size(); i++) {
		NavigationRegion3D *region = Object::cast_to<NavigationRegion3D>(nodes[i]);
		if (region == nullptr) {
			continue;
		}
		Dictionary item;
		item["node"] = node_path(region);
		item["kind"] = "3d";
		item["enabled"] = region->is_enabled();
		item["baking"] = region->is_baking();
		item["navigation_layers"] = int64_t(region->get_navigation_layers());
		Ref<NavigationMesh> mesh = region->get_navigation_mesh();
		item["has_mesh"] = mesh.is_valid();
		item["polygons"] = mesh.is_valid() ? mesh->get_polygon_count() : 0;
		item["vertices"] = mesh.is_valid() ? mesh->get_vertices().size() : 0;
		regions.push_back(item);
	}
	nodes.clear();
	collect_nodes(root, "NavigationRegion2D", nodes);
	for (int i = 0; i < nodes.size(); i++) {
		NavigationRegion2D *region = Object::cast_to<NavigationRegion2D>(nodes[i]);
		if (region == nullptr) {
			continue;
		}
		Dictionary item;
		item["node"] = node_path(region);
		item["kind"] = "2d";
		item["enabled"] = region->is_enabled();
		item["baking"] = region->is_baking();
		item["navigation_layers"] = int64_t(region->get_navigation_layers());
		Ref<NavigationPolygon> polygon = region->get_navigation_polygon();
		item["has_polygon"] = polygon.is_valid();
		item["polygons"] = polygon.is_valid() ? polygon->get_polygon_count() : 0;
		item["vertices"] = polygon.is_valid() ? polygon->get_vertices().size() : 0;
		regions.push_back(item);
	}
	Array agents;
	nodes.clear();
	collect_nodes(root, "NavigationAgent3D", nodes);
	for (int i = 0; i < nodes.size(); i++) {
		Dictionary item;
		item["node"] = node_path(nodes[i]);
		item["class"] = nodes[i]->get_class();
		agents.push_back(item);
	}
	nodes.clear();
	collect_nodes(root, "NavigationAgent2D", nodes);
	for (int i = 0; i < nodes.size(); i++) {
		Dictionary item;
		item["node"] = node_path(nodes[i]);
		item["class"] = nodes[i]->get_class();
		agents.push_back(item);
	}
	data["regions"] = regions;
	data["region_count"] = regions.size();
	data["agents"] = agents;
	data["agent_count"] = agents.size();
	return ToolResult::success(data);
}

ToolResult tool_navigation_bake(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	Node *node = nullptr;
	ToolResult failure;
	if (!node_argument(p_ctx, p_ctx.args, "node", node, failure)) {
		return failure;
	}
	const bool save = p_ctx.args.has("save") ? bool(p_ctx.args["save"]) : false;
	Dictionary data;
	data["node"] = node_path(node);
	if (NavigationRegion3D *region = Object::cast_to<NavigationRegion3D>(node)) {
		data["kind"] = "3d";
		Ref<NavigationMesh> before = region->get_navigation_mesh();
		Ref<NavigationMesh> after;
		if (before.is_valid()) {
			after = before->duplicate(true);
		} else {
			after = Ref<NavigationMesh>(memnew(NavigationMesh));
		}
		data["before_polygons"] = before.is_valid() ? before->get_polygon_count() : 0;
		if (p_ctx.dry_run) {
			data["would_bake"] = true;
			return ToolResult::success(data);
		}
		region->set_navigation_mesh(after);
		region->bake_navigation_mesh(false);
		region->set_navigation_mesh(before);
		if (region->is_baking()) {
			data["reason"] = "still_baking";
			return world_failure("precondition_failed", "navigation bake did not finish synchronously", data);
		}
		EditorUndoRedoManager *undo = EditorUndoRedoManager::get_singleton();
		if (undo == nullptr) {
			return world_failure("precondition_failed", "the editor undo manager is not available");
		}
		undo->create_action("Agent: navigation.bake", UndoRedo::MERGE_DISABLE, node);
		undo->add_do_property(region, "navigation_mesh", after);
		undo->add_undo_property(region, "navigation_mesh", before);
		undo->commit_action(true);
		data["after_polygons"] = after->get_polygon_count();
		data["after_vertices"] = after->get_vertices().size();
		data["baked"] = true;
	} else if (NavigationRegion2D *region = Object::cast_to<NavigationRegion2D>(node)) {
		data["kind"] = "2d";
		Ref<NavigationPolygon> before = region->get_navigation_polygon();
		Ref<NavigationPolygon> after;
		if (before.is_valid()) {
			after = before->duplicate(true);
		} else {
			after = Ref<NavigationPolygon>(memnew(NavigationPolygon));
		}
		data["before_polygons"] = before.is_valid() ? before->get_polygon_count() : 0;
		if (p_ctx.dry_run) {
			data["would_bake"] = true;
			return ToolResult::success(data);
		}
		region->set_navigation_polygon(after);
		region->bake_navigation_polygon(false);
		region->set_navigation_polygon(before);
		if (region->is_baking()) {
			data["reason"] = "still_baking";
			return world_failure("precondition_failed", "navigation bake did not finish synchronously", data);
		}
		EditorUndoRedoManager *undo = EditorUndoRedoManager::get_singleton();
		if (undo == nullptr) {
			return world_failure("precondition_failed", "the editor undo manager is not available");
		}
		undo->create_action("Agent: navigation.bake", UndoRedo::MERGE_DISABLE, node);
		undo->add_do_property(region, "navigation_polygon", after);
		undo->add_undo_property(region, "navigation_polygon", before);
		undo->commit_action(true);
		data["after_polygons"] = after->get_polygon_count();
		data["after_vertices"] = after->get_vertices().size();
		data["baked"] = true;
	} else {
		data["class"] = node->get_class();
		return world_failure("invalid_params", "node is not a NavigationRegion2D/3D", data);
	}
	if (save) {
		EditorInterface *editor = EditorInterface::get_singleton();
		const Error saved = editor != nullptr ? editor->save_scene() : ERR_UNAVAILABLE;
		data["saved"] = saved == OK;
	}
	return ToolResult::success(data);
#else
	(void)p_ctx;
	return world_failure("unsupported", "navigation.bake requires the editor build");
#endif
}

ToolResult tool_physics_query(ToolContext &p_ctx) {
	Node *root = edited_root();
	if (root == nullptr) {
		return world_failure("precondition_failed", "no edited scene is open");
	}
	const String action = p_ctx.args.has("action") ? String(p_ctx.args["action"]).strip_edges().to_lower() : String("bodies");
	if (action == "ray") {
		return physics_ray(root, p_ctx.args);
	}
	if (action == "point") {
		return physics_point(root, p_ctx.args);
	}
	if (action == "shape") {
		return physics_shape(root, p_ctx.args);
	}
	if (action == "cast_motion") {
		return physics_cast_motion(root, p_ctx.args);
	}
	if (action != "bodies") {
		Dictionary data;
		data["action"] = action;
		return world_failure("invalid_params", "unknown physics.query action", data);
	}
	Array bodies;
	Vector<Node *> nodes;
	collect_nodes(root, "CollisionObject3D", nodes);
	collect_nodes(root, "CollisionObject2D", nodes);
	for (int i = 0; i < nodes.size() && bodies.size() < WORLD_MAX_NODES; i++) {
		Dictionary item;
		item["node"] = node_path(nodes[i]);
		item["class"] = nodes[i]->get_class();
		item["layer"] = int64_t(nodes[i]->get("collision_layer"));
		item["mask"] = int64_t(nodes[i]->get("collision_mask"));
		item["mode"] = nodes[i]->get("mode");
		item["monitoring"] = nodes[i]->get("monitoring");
		Array shapes;
		for (int j = 0; j < nodes[i]->get_child_count(); j++) {
			Node *child = nodes[i]->get_child(j);
			if (child->is_class("CollisionShape3D") || child->is_class("CollisionShape2D")) {
				Dictionary shape;
				shape["node"] = node_path(child);
				shape["class"] = child->get_class();
				shape["disabled"] = child->get("disabled");
				const Variant resource = child->get("shape");
				if (resource.get_type() == Variant::OBJECT) {
					Object *object = resource;
					shape["shape"] = object != nullptr ? object->get_class() : String();
				} else {
					shape["shape"] = "";
				}
				shapes.push_back(shape);
			}
		}
		item["shapes"] = shapes;
		bodies.push_back(item);
	}
	Dictionary data;
	data["bodies"] = bodies;
	data["count"] = bodies.size();
	return ToolResult::success(data);
}

struct WorldChange {
	Node *node = nullptr;
	String property;
	Variant before;
	Variant after;
};

bool read_world_mutation(const ToolContext &p_ctx, Array &r_operations, Node *&r_root, ToolResult &r_failure) {
	if (!p_ctx.args.has("operations") || p_ctx.args["operations"].get_type() != Variant::ARRAY) {
		r_failure = world_failure("invalid_params", "operations must be an array");
		return false;
	}
	r_operations = p_ctx.args["operations"];
	if (r_operations.size() > WORLD_MAX_OPERATIONS) {
		r_failure = world_failure("too_large", "too many operations");
		return false;
	}
	r_root = edited_root();
	if (r_root == nullptr) {
		r_failure = world_failure("precondition_failed", "no edited scene is open");
		return false;
	}
	return true;
}

bool read_world_operation(ToolContext &p_ctx, const Array &p_operations, int p_index, Node *&r_node,
		Dictionary &r_operation, ToolResult &r_failure) {
	if (p_operations[p_index].get_type() != Variant::DICTIONARY) {
		r_failure = world_failure("invalid_params", "operation must be a dictionary");
		return false;
	}
	r_operation = p_operations[p_index];
	r_node = nullptr;
	return node_argument(p_ctx, r_operation, "node", r_node, r_failure);
}

ToolResult finish_world_mutation(const ToolContext &p_ctx, Node *p_root, const Vector<WorldChange> &p_changes,
		const Array &p_preview, const String &p_action) {
	Dictionary data;
	data["changes"] = p_preview;
	data["count"] = p_changes.size();
	if (p_ctx.dry_run) {
		data["dry_run"] = true;
		return ToolResult::success(data);
	}
	EditorUndoRedoManager *undo = EditorUndoRedoManager::get_singleton();
	if (undo == nullptr) {
		return world_failure("precondition_failed", "the editor undo manager is not available");
	}
	undo->create_action(p_action, UndoRedo::MERGE_DISABLE, p_root);
	for (int i = 0; i < p_changes.size(); i++) {
		undo->add_do_property(p_changes[i].node, p_changes[i].property, p_changes[i].after);
		undo->add_undo_property(p_changes[i].node, p_changes[i].property, p_changes[i].before);
	}
	undo->commit_action(true);
	data["mutated"] = true;
	return ToolResult::success(data);
}

struct WorldMutationSetup {
	Array operations;
	Node *root = nullptr;
	Vector<WorldChange> changes;
	Array preview;
};

bool begin_world_mutation(ToolContext &p_ctx, WorldMutationSetup &r_setup, ToolResult &r_failure) {
	return read_world_mutation(p_ctx, r_setup.operations, r_setup.root, r_failure);
}

ToolResult tool_physics_mutate(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	WorldMutationSetup mutation;
	ToolResult setup_failure;
	if (!begin_world_mutation(p_ctx, mutation, setup_failure)) {
		return setup_failure;
	}
	for (int i = 0; i < mutation.operations.size(); i++) {
		Dictionary operation;
		Node *node = nullptr;
		ToolResult failure;
		if (!read_world_operation(p_ctx, mutation.operations, i, node, operation, failure)) {
			return failure;
		}
		Dictionary item;
		item["node"] = node_path(node);
		Array properties;
		if (operation.has("layer")) {
			const int64_t value = int64_t(operation["layer"]);
			if (value < 0 || value > 0xFFFFFFFFll) {
				return world_failure("invalid_params", "layer must be a 32-bit unsigned value");
			}
			WorldChange change;
			change.node = node;
			change.property = "collision_layer";
			change.before = node->get("collision_layer");
			change.after = int64_t(value);
			mutation.changes.push_back(change);
			properties.push_back(change.property);
		}
		if (operation.has("mask")) {
			const int64_t value = int64_t(operation["mask"]);
			if (value < 0 || value > 0xFFFFFFFFll) {
				return world_failure("invalid_params", "mask must be a 32-bit unsigned value");
			}
			WorldChange change;
			change.node = node;
			change.property = "collision_mask";
			change.before = node->get("collision_mask");
			change.after = int64_t(value);
			mutation.changes.push_back(change);
			properties.push_back(change.property);
		}
		if (operation.has("disabled")) {
			if (!node->is_class("CollisionShape3D") && !node->is_class("CollisionShape2D")) {
				return world_failure("invalid_params", "disabled applies to a CollisionShape2D/3D node");
			}
			WorldChange change;
			change.node = node;
			change.property = "disabled";
			change.before = node->get("disabled");
			change.after = bool(operation["disabled"]);
			mutation.changes.push_back(change);
			properties.push_back(change.property);
		}
		if (properties.is_empty()) {
			return world_failure("invalid_params", "operation needs layer, mask or disabled");
		}
		item["properties"] = properties;
		mutation.preview.push_back(item);
	}
	return finish_world_mutation(p_ctx, mutation.root, mutation.changes, mutation.preview, "Agent: physics.mutate");
#else
	(void)p_ctx;
	return world_failure("unsupported", "physics.mutate requires the editor build");
#endif
}

ToolResult tool_world_query(ToolContext &p_ctx) {
	Node *root = edited_root();
	if (root == nullptr) {
		return world_failure("precondition_failed", "no edited scene is open");
	}
	Array environments;
	Array lights;
	Vector<Node *> nodes;
	collect_nodes(root, "WorldEnvironment", nodes);
	for (int i = 0; i < nodes.size(); i++) {
		WorldEnvironment *world = Object::cast_to<WorldEnvironment>(nodes[i]);
		if (world == nullptr) {
			continue;
		}
		Dictionary item;
		item["node"] = node_path(world);
		Ref<Environment> environment = world->get_environment();
		item["has_environment"] = environment.is_valid();
		if (environment.is_valid()) {
			item["environment"] = environment_snapshot(environment)[0];
		}
		environments.push_back(item);
	}
	nodes.clear();
	collect_nodes(root, "Light3D", nodes);
	for (int i = 0; i < nodes.size(); i++) {
		Light3D *light = Object::cast_to<Light3D>(nodes[i]);
		if (light == nullptr) {
			continue;
		}
		Dictionary item;
		item["node"] = node_path(light);
		item["class"] = light->get_class();
		item["color"] = light->get_color();
		item["energy"] = light->get_param(Light3D::PARAM_ENERGY);
		item["shadow_enabled"] = light->has_shadow();
		item["visible"] = light->is_visible();
		lights.push_back(item);
	}
	Dictionary data;
	data["environments"] = environments;
	data["environment_count"] = environments.size();
	data["lights"] = lights;
	data["light_count"] = lights.size();
	return ToolResult::success(data);
}

ToolResult tool_world_mutate(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	if (!p_ctx.args.has("operations") || p_ctx.args["operations"].get_type() != Variant::ARRAY) {
		return world_failure("invalid_params", "operations must be an array");
	}
	const Array operations = p_ctx.args["operations"];
	if (operations.size() > WORLD_MAX_OPERATIONS) {
		return world_failure("too_large", "too many operations");
	}
	Node *root = edited_root();
	if (root == nullptr) {
		return world_failure("precondition_failed", "no edited scene is open");
	}
	struct EnvChange {
		WorldEnvironment *node = nullptr;
		Ref<Environment> before;
		Ref<Environment> after;
	};
	struct LightChange {
		Node *node = nullptr;
		String property;
		Variant before;
		Variant after;
	};
	Vector<EnvChange> env_changes;
	Vector<LightChange> light_changes;
	Array preview;
	for (int i = 0; i < operations.size(); i++) {
		Dictionary operation;
		Node *node = nullptr;
		ToolResult failure;
		if (!read_world_operation(p_ctx, operations, i, node, operation, failure)) {
			return failure;
		}
		if (!operation.has("properties") || operation["properties"].get_type() != Variant::DICTIONARY) {
			return world_failure("invalid_params", "operation needs a properties dictionary");
		}
		const Dictionary properties = operation["properties"];
		Dictionary item;
		item["node"] = node_path(node);
		if (WorldEnvironment *world = Object::cast_to<WorldEnvironment>(node)) {
			Ref<Environment> before = world->get_environment();
			Ref<Environment> after;
			if (before.is_valid()) {
				after = before->duplicate(true);
			} else {
				after = Ref<Environment>(memnew(Environment));
			}
			Vector<String> names;
			Vector<Variant> values;
			if (!validate_properties(after.ptr(), properties, names, values, failure)) {
				return failure;
			}
			if (!apply_properties(after.ptr(), names, values, failure)) {
				return failure;
			}
			EnvChange change;
			change.node = world;
			change.before = before;
			change.after = after;
			env_changes.push_back(change);
			item["class"] = "environment";
			item["properties"] = properties.keys();
			preview.push_back(item);
		} else if (Light3D *light = Object::cast_to<Light3D>(node)) {
			Vector<String> names;
			Vector<Variant> values;
			if (!validate_properties(light, properties, names, values, failure)) {
				return failure;
			}
			for (int j = 0; j < names.size(); j++) {
				LightChange change;
				change.node = light;
				change.property = names[j];
				change.before = light->get(names[j]);
				change.after = values[j];
				light_changes.push_back(change);
			}
			item["class"] = "light";
			item["properties"] = properties.keys();
			preview.push_back(item);
		} else {
			Dictionary data;
			data["node"] = node_path(node);
			data["class"] = node->get_class();
			return world_failure("invalid_params", "node must be WorldEnvironment or Light3D", data);
		}
	}
	Dictionary data;
	data["changes"] = preview;
	data["environment_changes"] = env_changes.size();
	data["light_changes"] = light_changes.size();
	if (p_ctx.dry_run) {
		data["dry_run"] = true;
		return ToolResult::success(data);
	}
	EditorUndoRedoManager *undo = EditorUndoRedoManager::get_singleton();
	if (undo == nullptr) {
		return world_failure("precondition_failed", "the editor undo manager is not available");
	}
	undo->create_action("Agent: world.mutate", UndoRedo::MERGE_DISABLE, root);
	for (int i = 0; i < env_changes.size(); i++) {
		undo->add_do_property(env_changes[i].node, "environment", env_changes[i].after);
		undo->add_undo_property(env_changes[i].node, "environment", env_changes[i].before);
	}
	for (int i = 0; i < light_changes.size(); i++) {
		undo->add_do_property(light_changes[i].node, light_changes[i].property, light_changes[i].after);
		undo->add_undo_property(light_changes[i].node, light_changes[i].property, light_changes[i].before);
	}
	undo->commit_action(true);
	data["mutated"] = true;
	return ToolResult::success(data);
#else
	(void)p_ctx;
	return world_failure("unsupported", "world.mutate requires the editor build");
#endif
}

ToolResult tool_particles_query(ToolContext &p_ctx) {
	Node *root = edited_root();
	if (root == nullptr) {
		return world_failure("precondition_failed", "no edited scene is open");
	}
	Array particles;
	Vector<Node *> nodes;
	const char *classes[] = { "GPUParticles3D", "GPUParticles2D", "CPUParticles3D", "CPUParticles2D" };
	for (const char *class_name : classes) {
		nodes.clear();
		collect_nodes(root, class_name, nodes);
		for (int i = 0; i < nodes.size(); i++) {
			particles.push_back(particles_snapshot(nodes[i]));
		}
	}
	Dictionary data;
	data["particles"] = particles;
	data["count"] = particles.size();
	return ToolResult::success(data);
}

ToolResult tool_particles_mutate(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	WorldMutationSetup mutation;
	ToolResult setup_failure;
	if (!begin_world_mutation(p_ctx, mutation, setup_failure)) {
		return setup_failure;
	}
	for (int i = 0; i < mutation.operations.size(); i++) {
		Dictionary operation;
		Node *node = nullptr;
		ToolResult failure;
		if (!read_world_operation(p_ctx, mutation.operations, i, node, operation, failure)) {
			return failure;
		}
		if (!node->is_class("GPUParticles3D") && !node->is_class("GPUParticles2D") &&
				!node->is_class("CPUParticles3D") && !node->is_class("CPUParticles2D")) {
			return world_failure("invalid_params", "node is not a particles node");
		}
		if (!operation.has("properties") || operation["properties"].get_type() != Variant::DICTIONARY) {
			return world_failure("invalid_params", "operation needs a properties dictionary");
		}
		const Dictionary properties = operation["properties"];
		Vector<String> names;
		Vector<Variant> values;
		if (!validate_properties(node, properties, names, values, failure)) {
			return failure;
		}
		for (int j = 0; j < names.size(); j++) {
			WorldChange change;
			change.node = node;
			change.property = names[j];
			change.before = node->get(names[j]);
			change.after = values[j];
			mutation.changes.push_back(change);
		}
		Dictionary item;
		item["node"] = node_path(node);
		item["properties"] = properties.keys();
		mutation.preview.push_back(item);
	}
	return finish_world_mutation(p_ctx, mutation.root, mutation.changes, mutation.preview, "Agent: particles.mutate");
#else
	(void)p_ctx;
	return world_failure("unsupported", "particles.mutate requires the editor build");
#endif
}

} // namespace agent
