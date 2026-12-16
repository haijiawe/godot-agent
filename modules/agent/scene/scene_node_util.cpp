#include "scene/scene_node_util.h"

#include "scene/main/node.h"
#include "scene/main/scene_tree.h"
#include "scene/main/window.h"

namespace agent {

String scene_node_logical_path(Node *p_root, Node *p_node) {
	if (p_node == nullptr) {
		return String();
	}
	if (p_root == nullptr) {
		return String(p_node->get_path());
	}
	const String root_path = String(p_root->get_path());
	const String node_path = String(p_node->get_path());
	if (node_path == root_path) {
		return "/root/" + String(p_root->get_name());
	}
	if (node_path.begins_with(root_path + "/")) {
		return "/root/" + String(p_root->get_name()) + node_path.substr(root_path.length());
	}
	return node_path;
}

Node *resolve_scene_node_path(Node *p_root, const String &p_path) {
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

Node *resolve_scene_node_or_tree_path(Node *p_root, const String &p_path) {
	if (p_root == nullptr || p_path.is_empty() || p_path == "." ||
			p_path == String(p_root->get_name()) || p_path == String(p_root->get_path())) {
		return p_root;
	}
	const String root_path = String(p_root->get_path());
	if (p_path.begins_with(root_path + "/")) {
		return p_root->get_node_or_null(p_path.substr(root_path.length() + 1));
	}
	const String logical_root = "/root/" + String(p_root->get_name());
	if (p_path == logical_root) {
		return p_root;
	}
	if (p_path.begins_with(logical_root + "/")) {
		return p_root->get_node_or_null(p_path.substr(logical_root.length() + 1));
	}
	if (p_path.begins_with("/root/")) {
		SceneTree *tree = p_root->get_tree();
		if (tree != nullptr) {
			Node *found = tree->get_root()->get_node_or_null(p_path.trim_prefix("/root/"));
			if (found != nullptr) {
				return found;
			}
		}
		const String suffix = "/" + String(p_root->get_name()) + "/";
		const int split = p_path.find(suffix);
		if (split >= 0) {
			return p_root->get_node_or_null(p_path.substr(split + suffix.length()));
		}
	}
	if (p_path.begins_with("/")) {
		return p_root->get_node_or_null(p_path);
	}
	return p_root->get_node_or_null(p_path);
}

} // namespace agent