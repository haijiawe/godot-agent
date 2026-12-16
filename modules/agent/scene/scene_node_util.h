#pragma once

#include "core/string/ustring.h"

class Node;

namespace agent {

String scene_node_logical_path(Node *p_root, Node *p_node);
Node *resolve_scene_node_path(Node *p_root, const String &p_path);
Node *resolve_scene_node_or_tree_path(Node *p_root, const String &p_path);

} // namespace agent