/**************************************************************************/
/*  scene_path.h                                                          */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GodotAgent                                 */
/**************************************************************************/

#pragma once

#include "core/string/ustring.h"

// Godot 的 Node 在全局命名空间。只能前向声明全局的 Node：
// 写进 namespace agenthost 会声明出 agenthost::Node 这个别的类型。
class Node;

namespace agenthost {

// ---------------------------------------------------------------------------
// 逻辑场景路径（契约：docs/06-tool-surface.md §3.3.1）
//
// 为什么不能直接回 String(node->get_path())：编辑器把当前编辑场景挂在一个
// SubViewport 底下，真实路径长这样
//     /root/@EditorNode@20502/@Panel@14/.../@SubViewport@9892/Main/Box
// 其中 @EditorNode@20502 是实例号，**每次启动都不同**。这种路径回给 agent 之后：
//   ① 它没法写进笔记或跨轮次复用（下一轮启动就失效）；
//   ② 日志、截图、dry-run 计划三者对不上；
//   ③ 任何按路径写死的测试都不稳定。
//
// 所以对外一律用"从当前编辑场景根算起"的逻辑路径（/root/Main/Box）。
// 判定不出来的节点（自动加载单例、编辑器自己的控件、游离节点）退回真实路径，
// 同时把 r_is_logical 置 false —— 调用方据此在记录上多输出 path_is_logical:false,
// 让 agent 知道"这串路径别拿去复用，这个节点只能用 handle 操作"。
//
// r_is_logical 可以为 nullptr（不关心时省一次判断）。
//
// ---------------------------------------------------------------------------
// 为什么这个函数住在 scene_util/（layer 1）而不是它原来的家 tools/builtin/
//
// 有两个上层同时需要它，而它们互不相识：
//   · tools/builtin（layer 3）：每个工具的回包里写 path；
//   · undo/（layer 2）：dry-run 计划的 steps[i].target 里写 path。
//
// 实现若留在 tools/builtin，undo 就得反向依赖 layer 3 —— 依赖方向错，
// check-layout.py 会当场报"依赖方向违规"。唯一正确落点是比两者都低的 layer 1。
//
// 搬下来之前 undo 只能退回 Node::get_path()，于是 dry-run 的 target 是
// /root/@EditorNode@20502/.../Main/Box，而真执行回包是 /root/Main/Box ——
// **同一份计划，两种路径**，人和模型都会困惑。这是本条搬家的直接原因。
//
// 本文件刻意只依赖 String 与（前向声明的）Node：不读全局单例、不碰编辑器、
// 不分配引擎对象。一旦放进 Engine::get_singleton() 之类的东西，layer 1 就会
// 变成"谁都能用但谁都不敢改"的垃圾场。
// ---------------------------------------------------------------------------
String scene_path(const Node *p_node, bool *r_is_logical = nullptr);

} // namespace agenthost