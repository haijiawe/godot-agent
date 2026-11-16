/**************************************************************************/
/*  scene_path.cpp                                                        */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GodotAgent                                 */
/**************************************************************************/

#include "scene_path.h"

#include "core/string/string_name.h"
#include "core/templates/local_vector.h"

#include "scene/main/node.h"

namespace agenthost {

String scene_path(const Node *p_node, bool *r_is_logical) {
	if (r_is_logical != nullptr) {
		*r_is_logical = false;
	}
	if (p_node == nullptr) {
		return String();
	}

	// 契约 §3.3.1 的判据：**场景根的父节点是一个 SubViewport**。
	//
	// 为什么不用 SceneTree::get_edited_scene_root() 当唯一判据：它只覆盖"当前正在
	// 编辑的那一个"场景，而编辑器里可以同时开着多个场景（每个都挂在各自的
	// SubViewport 下）。用"父节点是 SubViewport"这条结构判据，对任何打开的场景都成立。
	//
	// 为什么取"最高的那一个"（离 root 最近的）：场景内容里完全可能自己放一个
	// SubViewport 节点（做小地图、3D 预览很常见）。若取最低的，会把它成
	// /root/Main/Preview/<子节点> 而丢掉主场景根。取最高的才会得到 /root/Main/...。
	LocalVector<const Node *> chain; // p_node 在前，root 在后
	const Node *cursor = p_node;
	while (cursor != nullptr) {
		chain.push_back(cursor);
		cursor = cursor->get_parent();
	}

	int scene_root_index = -1;
	for (int i = 0; i < int(chain.size()); i++) {
		const Node *parent = chain[i]->get_parent();
		if (parent != nullptr && parent->is_class(StringName("SubViewport"))) {
			scene_root_index = i; // 继续往上找，最终留下的是最高的那个
		}
	}

	if (scene_root_index >= 0) {
		// chain[scene_root_index] 就是场景根；它下面的 chain[0..index-1] 是尾段。
		// 不用 Node::get_path_to()：4.8 的签名是
		// get_path_to(RequiredParam<const Node>, bool)（scene/main/node.h:570），
		// 而且它要处理的 ".." 分支在这里根本走不到。
		String out = String("/root/") + String(chain[scene_root_index]->get_name());
		for (int i = scene_root_index - 1; i >= 0; i--) {
			out += String("/") + String(chain[i]->get_name());
		}
		if (r_is_logical != nullptr) {
			*r_is_logical = true;
		}
		return out;
	}

	// 退回真实路径：自动加载单例、编辑器自己的控件、游离节点、以及"没有
	// SubViewport 包裹"的普通运行场景都走这里。前一类节点的真实路径里带
	// @EditorNode@<实例号> 这种每次启动都变的分量，拿去复用就是错的，所以调用方
	// 要把 path_is_logical:false 一起报出去。
	return String(p_node->get_path());
}

} // namespace agenthost