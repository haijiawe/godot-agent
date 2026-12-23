/**************************************************************************/
/*  ui_layout.cpp                                                         */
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

#include "ui/tools/ui_layout.h"

#include "agent_host.h"

#include "core/io/resource_loader.h"
#include "core/object/class_db.h"
#include "core/object/undo_redo.h"
#include "scene/gui/control.h"
#include "scene/main/node.h"

#ifdef TOOLS_ENABLED
#include "editor/editor_interface.h"
#include "editor/editor_undo_redo_manager.h"
#endif

namespace agent {

namespace {

#ifdef TOOLS_ENABLED

bool _resolve_preset(const String &p_name, Control::LayoutPreset &r_preset) {
	if (p_name == "full_rect") {
		r_preset = Control::PRESET_FULL_RECT;
	} else if (p_name == "top_wide") {
		r_preset = Control::PRESET_TOP_WIDE;
	} else if (p_name == "bottom_wide") {
		r_preset = Control::PRESET_BOTTOM_WIDE;
	} else if (p_name == "left_wide") {
		r_preset = Control::PRESET_LEFT_WIDE;
	} else if (p_name == "right_wide") {
		r_preset = Control::PRESET_RIGHT_WIDE;
	} else if (p_name == "hcenter_wide") {
		r_preset = Control::PRESET_HCENTER_WIDE;
	} else if (p_name == "vcenter_wide") {
		r_preset = Control::PRESET_VCENTER_WIDE;
	} else if (p_name == "center") {
		r_preset = Control::PRESET_CENTER;
	} else if (p_name == "top_left") {
		r_preset = Control::PRESET_TOP_LEFT;
	} else if (p_name == "top_right") {
		r_preset = Control::PRESET_TOP_RIGHT;
	} else if (p_name == "bottom_left") {
		r_preset = Control::PRESET_BOTTOM_LEFT;
	} else if (p_name == "bottom_right") {
		r_preset = Control::PRESET_BOTTOM_RIGHT;
	} else {
		return false;
	}
	return true;
}

Vector2 _vec2_from(const Variant &p_value) {
	if (p_value.get_type() == Variant::ARRAY) {
		Array arr = p_value;
		if (arr.size() >= 2) {
			return Vector2(float(arr[0]), float(arr[1]));
		}
	} else if (p_value.get_type() == Variant::VECTOR2) {
		return p_value;
	}
	return Vector2();
}

bool _vec4_from(const Variant &p_value, Vector4 &r_out) {
	if (p_value.get_type() != Variant::ARRAY) {
		return false;
	}
	Array arr = p_value;
	if (arr.size() != 4) {
		return false;
	}
	r_out = Vector4(float(arr[0]), float(arr[1]), float(arr[2]), float(arr[3]));
	return true;
}

#endif

} // namespace

ToolResult tool_ui_layout(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	if (!p_ctx.host->is_editor()) {
		return ToolResult::failure("unsupported", "ui.layout is only available in the editor process");
	}
	EditorInterface *editor = EditorInterface::get_singleton();
	if (editor == nullptr) {
		return ToolResult::failure("precondition_failed", "the editor interface is not ready");
	}
	Node *scene_root = editor->get_edited_scene_root();
	if (scene_root == nullptr) {
		return ToolResult::failure("precondition_failed", "open a scene before building UI");
	}
	if (!p_ctx.args.has("nodes")) {
		Dictionary data;
		data["param"] = "nodes";
		data["expected"] = "array of {name,type,parent?,anchor?,size?,offset?,text?,properties?}";
		return ToolResult::failure("invalid_params", "nodes is required", data);
	}
	const Array nodes = p_ctx.args["nodes"];
	if (nodes.is_empty()) {
		Dictionary data;
		data["param"] = "nodes";
		return ToolResult::failure("invalid_params", "nodes must not be empty", data);
	}

	String parent_path = p_ctx.args.has("parent") ? String(p_ctx.args["parent"]).strip_edges() : String();
	Node *base_parent = scene_root;
	if (!parent_path.is_empty()) {
		base_parent = scene_root->get_node_or_null(NodePath(parent_path));
		if (base_parent == nullptr) {
			Dictionary data;
			data["param"] = "parent";
			data["node_path"] = parent_path;
			data["reason"] = "not_found";
			return ToolResult::failure("invalid_params", "parent node does not exist in the edited scene", data);
		}
	}

	Dictionary created_by_name;
	Array created_rows;
	String first_error;
	for (int i = 0; i < nodes.size(); i++) {
		const Variant entry = nodes[i];
		if (entry.get_type() != Variant::DICTIONARY) {
			Dictionary data;
			data["index"] = i;
			data["reason"] = "not_a_dictionary";
			if (first_error.is_empty()) {
				first_error = "every nodes[] entry must be an object";
			}
			created_rows.push_back(data);
			continue;
		}
		Dictionary spec = entry;
		const String type = String(spec.get("type", "Control")).strip_edges();
		if (!ClassDB::can_instantiate(type)) {
			Dictionary data;
			data["index"] = i;
			data["type"] = type;
			data["reason"] = "not_instantiable";
			created_rows.push_back(data);
			if (first_error.is_empty()) {
				first_error = "node type cannot be instantiated: " + type;
			}
			continue;
		}
		Node *parent = base_parent;
		const String local_parent = String(spec.get("parent", "")).strip_edges();
		if (!local_parent.is_empty()) {
			Variant *found = created_by_name.getptr(local_parent);
			if (found != nullptr) {
				parent = Object::cast_to<Node>(*found);
			}
			if (parent == nullptr) {
				Dictionary data;
				data["index"] = i;
				data["parent"] = local_parent;
				data["reason"] = "parent_not_in_batch";
				created_rows.push_back(data);
				if (first_error.is_empty()) {
					first_error = "nodes[].parent must reference a node created earlier in this call or be empty";
				}
				continue;
			}
		}

		Node *node = Object::cast_to<Node>(ClassDB::instantiate(type));
		if (node == nullptr) {
			Dictionary data;
			data["index"] = i;
			data["type"] = type;
			data["reason"] = "instantiate_failed";
			created_rows.push_back(data);
			if (first_error.is_empty()) {
				first_error = "failed to instantiate " + type;
			}
			continue;
		}
		String requested = spec.has("name") ? String(spec["name"]) : type;
		requested = requested.validate_node_name();
		if (requested.is_empty()) {
			requested = type;
		}
		String unique = requested;
		int suffix = 1;
		while (parent->has_node(NodePath(unique))) {
			unique = requested + itos(++suffix);
		}
		node->set_name(unique);

		parent->add_child(node);
		if (scene_root != node) {
			node->set_owner(scene_root);
		}

		if (Control *control = Object::cast_to<Control>(node)) {
			const String anchor = String(spec.get("anchor", "")).strip_edges().to_lower();
			if (!anchor.is_empty()) {
				Control::LayoutPreset preset = Control::PRESET_FULL_RECT;
				if (_resolve_preset(anchor, preset)) {
					control->set_anchors_and_offsets_preset(preset);
				}
			}
			if (spec.has("size")) {
				control->set_size(_vec2_from(spec["size"]));
			}
			if (spec.has("offset")) {
				Vector4 offset;
				if (_vec4_from(spec["offset"], offset)) {
					control->set_offset(SIDE_LEFT, offset.x);
					control->set_offset(SIDE_TOP, offset.y);
					control->set_offset(SIDE_RIGHT, offset.z);
					control->set_offset(SIDE_BOTTOM, offset.w);
				}
			}
			const String text = String(spec.get("text", ""));
			if (!text.is_empty()) {
				if (type == "Button") {
					node->set("text", text);
				} else if (type == "Label") {
					node->set("text", text);
				} else if (type == "LineEdit") {
					node->set("text", text);
				}
			}
			if (spec.has("properties") && spec["properties"].get_type() == Variant::DICTIONARY) {
				Dictionary props = spec["properties"];
				LocalVector<Variant> keys = props.get_key_list();
				for (int k = 0; k < int(keys.size()); k++) {
					const String key = String(keys[k]);
					Variant value = props[key];
					if (value.get_type() == Variant::STRING && String(value).begins_with("res://")) {
						Variant current = node->get(key);
						if (current.get_type() == Variant::OBJECT || current.get_type() == Variant::NIL) {
							Ref<Resource> loaded = ResourceLoader::load(value);
							if (loaded.is_valid()) {
								value = loaded;
							}
						}
					}
					node->set(key, value);
				}
			}
		}

		Dictionary row;
		row["index"] = i;
		row["name"] = unique;
		row["type"] = type;
		row["node_path"] = String(scene_root->get_path_to(node));
		created_rows.push_back(row);
		created_by_name[unique] = node;
	}

	if (!first_error.is_empty()) {
		// Roll back whatever was built so a failed layout leaves no half tree.
		for (int i = 0; i < created_rows.size(); i++) {
			Dictionary row = created_rows[i];
			if (!row.has("node_path")) {
				continue;
			}
			Variant *entry = created_by_name.getptr(String(row["name"]));
			if (entry == nullptr) {
				continue;
			}
			Node *node = Object::cast_to<Node>(*entry);
			if (node != nullptr && node->get_parent() != nullptr) {
				node->get_parent()->remove_child(node);
			}
		}
		Dictionary data;
		data["rows"] = created_rows;
		data["reason"] = first_error;
		return ToolResult::failure("invalid_params", first_error, data);
	}

	Dictionary data;
	data["parent"] = base_parent == scene_root ? String("<scene root>") : parent_path;
	data["parent_node"] = String(scene_root->get_path_to(base_parent));
	data["created"] = created_rows;
	data["count"] = int(created_rows.size());

	if (p_ctx.dry_run) {
		// The tree above was built in memory only; remove it again for dry runs.
		for (int i = created_rows.size(); i > 0; i--) {
			Dictionary row = created_rows[i - 1];
			Variant *entry = created_by_name.getptr(String(row["name"]));
			if (entry == nullptr) {
				continue;
			}
			Node *node = Object::cast_to<Node>(*entry);
			if (node != nullptr && node->get_parent() != nullptr) {
				node->get_parent()->remove_child(node);
			}
		}
		data["applied"] = false;
		data["dry_run"] = true;
		return ToolResult::success(data);
	}

	EditorUndoRedoManager *undo_redo = editor->get_editor_undo_redo();
	if (undo_redo != nullptr) {
		// Detach the freshly built nodes first so the undo action owns an add/remove
		// pair; without it Ctrl+Y would leave the layout missing after one undo.
		Vector<Node *> detached;
		Vector<Node *> detached_parents;
		for (int i = 0; i < created_rows.size(); i++) {
			Dictionary row = created_rows[i];
			Variant *entry = created_by_name.getptr(String(row["name"]));
			if (entry == nullptr) {
				continue;
			}
			Node *node = Object::cast_to<Node>(*entry);
			if (node == nullptr || node->get_parent() == nullptr) {
				continue;
			}
			detached_parents.push_back(node->get_parent());
			node->get_parent()->remove_child(node);
			detached.push_back(node);
		}
		undo_redo->create_action("Agent: ui.layout", UndoRedo::MERGE_DISABLE, scene_root);
		for (int i = 0; i < detached.size(); i++) {
			undo_redo->add_do_method(detached_parents[i], "add_child", detached[i]);
			undo_redo->add_do_method(detached[i], "set_owner", scene_root);
			undo_redo->add_undo_method(detached_parents[i], "remove_child", detached[i]);
		}
		undo_redo->commit_action();
	}
	data["applied"] = true;
	return ToolResult::success(data);
#else
	return ToolResult::failure("unsupported", "ui.layout is only available in an editor build");
#endif
}

} // namespace agent
