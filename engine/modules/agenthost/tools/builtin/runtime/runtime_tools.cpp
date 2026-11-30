/**************************************************************************/
/*  runtime_tools.cpp                                                     */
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

// runtime_tools.cpp
// 运行中的游戏进程这一组：runtime.state.get / runtime.action.list /
// runtime.time.set / runtime.action.press / runtime.action.release。
//
// 为什么单独一个文件而不塞进 scene_tools：它们的操作对象是"当前进程里正在
// 跑的那份游戏"，而不是"编辑器里被编辑的那份场景"。两者互斥（一个进程只能
// 居其一），可见性规则也不同（控制/注入类在编辑器进程里隐藏），挤在一起会让
// scene_tools 的每条可见性判断都要先问"这是哪个进程"。
//
// 与 editor_ui.* 的分界：editor_ui.* 动的是编辑器的界面（面板、菜单、对话框、
// 视口相机），runtime.* 动的是游戏本体的时间与输入。前者在游戏进程里一个都不
// 存在（能力位以 editor. 开头会被隐藏），后者在编辑器进程里只有读的两个有意义。

#include "tools/builtin/register_builtin_tools.h"

#include "core/config/engine.h"
#include "core/input/input.h"
#include "core/input/input_map.h"
#include "core/math/math_funcs.h"
#include "core/object/class_db.h"
#include "core/templates/list.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"
#include "core/variant/typed_array.h"
#include "scene/main/node.h"
#include "scene/main/scene_tree.h"

#include "dispatch/tool_registry.h"
#include "event/task_queue.h"
#include "tools/builtin/scene/scene_internal.h"

namespace agenthost {

namespace {

// 单次 runtime.state.get 最多读多少个节点路径。与 specs/tools/runtime.toml 的
// "paths ≤ 64" 对应；超了直接报 invalid_params 而不是静默截断——agent 要读 100
// 个却只拿到 64 个，会以为剩下 36 个"不存在"。
constexpr int kMaxStatePaths = 64;

// runtime.action.list 的返回上限。工程里动作通常几十个，但导入的第三方插件可能
// 注册上百个；给个上限并置 truncated，避免一条请求把帧撑爆。
constexpr int kMaxActions = 4000;

// ---------------------------------------------------------------------------
// 元信息：一次读全，state.get 无论有没有 paths 都带上
// ---------------------------------------------------------------------------

Dictionary _runtime_meta() {
	Dictionary meta;
	Engine *engine = Engine::get_singleton();
	if (engine != nullptr) {
		meta["frame"] = int64_t(engine->get_process_frames());
		// time_scale 在冻结时是 0；unfrozen_time_scale 是解冻后会恢复到的值。
		// 两个都给：agent 只看 time_scale 会分不清"冻结"和"缩放设成 0"。
		meta["time_scale"] = engine->get_time_scale();
		meta["unfrozen_time_scale"] = engine->get_unfrozen_time_scale();
		meta["effective_time_scale"] = engine->get_effective_time_scale();
		meta["frozen"] = engine->is_frozen_time_scale();
	}
	SceneTree *tree = SceneTree::get_singleton();
	meta["paused"] = tree != nullptr ? tree->is_paused() : false;
	if (tree != nullptr) {
		Node *current = tree->get_current_scene();
		if (current != nullptr) {
			meta["main_scene"] = current->get_scene_file_path();
			meta["main_scene_name"] = String(current->get_name());
			meta["main_scene_class"] = String(current->get_class());
		}
	}
	return meta;
}

// ---------------------------------------------------------------------------
// runtime.state.get
// ---------------------------------------------------------------------------

ToolOutcome _tool_runtime_state_get(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	Vector<String> paths;
	if (args.has("paths")) {
		const Array list = args["paths"];
		if (list.size() > kMaxStatePaths) {
			Dictionary data;
			data["param"] = "paths";
			data["max"] = kMaxStatePaths;
			data["got"] = int(list.size());
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("paths 一次最多 %d 个"), kMaxStatePaths), data);
		}
		for (int i = 0; i < list.size(); i++) {
			const Variant &item = list[i];
			if (item.get_type() != Variant::STRING) {
				Dictionary data;
				data["param"] = "paths";
				data["index"] = i;
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("paths 的元素必须是字符串"), data);
			}
			paths.push_back(item);
		}
	}

	Vector<String> requested_props;
	if (args.has("properties")) {
		const Array list = args["properties"];
		for (int i = 0; i < list.size(); i++) {
			const Variant &item = list[i];
			if (item.get_type() != Variant::STRING) {
				Dictionary data;
				data["param"] = "properties";
				data["index"] = i;
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("properties 的元素必须是字符串"), data);
			}
			requested_props.push_back(item);
		}
	}

	Dictionary result;
	result["meta"] = _runtime_meta();

	Array nodes;
	Array missing;
	Array missing_props;

	SceneTree *tree = SceneTree::get_singleton();
	// 用当前主场景当锚点做绝对路径解析：Node::get_node_or_null("/root/Main/Box")
	// 从任意处都能解析绝对路径，不必先把 Window 拿出来（那样要多 include 一层
	// scene/main/window.h，而这层依赖对"读状态"没有任何用处）。
	Node *anchor = tree != nullptr ? tree->get_current_scene() : nullptr;

	if (!paths.is_empty()) {
		for (const String &p_path : paths) {
			Node *node = anchor != nullptr ? anchor->get_node_or_null(NodePath(p_path)) : nullptr;
			if (node == nullptr) {
				missing.push_back(p_path);
				continue;
			}
			Dictionary entry;
			entry["path"] = p_path;
			entry["type"] = String(node->get_class());
			entry["name"] = String(node->get_name());
			Dictionary props;
			if (!requested_props.is_empty()) {
				List<PropertyInfo> own;
				node->get_property_list(&own);
				for (const String &name : requested_props) {
					bool exists = false;
					for (const PropertyInfo &pi : own) {
						if (pi.name == StringName(name)) {
							exists = true;
							break;
						}
					}
					if (!exists) {
						// 不静默成 null：agent 分不清"没这个属性"和"值就是 null"。
						Dictionary mp;
						mp["path"] = p_path;
						mp["property"] = name;
						missing_props.push_back(mp);
						continue;
					}
					props[name] = scene_detail::_jsonable(node->get(name), false, 0);
				}
			} else {
				List<PropertyInfo> list;
				node->get_property_list(&list);
				for (const PropertyInfo &pi : list) {
					if (pi.usage & PROPERTY_USAGE_INTERNAL) {
						continue;
					}
					if (pi.usage & (PROPERTY_USAGE_GROUP | PROPERTY_USAGE_CATEGORY | PROPERTY_USAGE_SUBGROUP)) {
						continue;
					}
					if (!(pi.usage & (PROPERTY_USAGE_STORAGE | PROPERTY_USAGE_EDITOR))) {
						continue;
					}
					const Variant value = node->get(pi.name);
					// 只报非默认值：默认值占 token 且不带信息量（与 scene.node.get 一致）。
					bool valid = false;
					const Variant dv = ClassDB::class_get_default_property_value(node->get_class(), pi.name, &valid);
					if (valid && dv == value) {
						continue;
					}
					props[String(pi.name)] = scene_detail::_jsonable(value, false, 0);
				}
			}
			entry["properties"] = props;
			nodes.push_back(entry);
		}
	}

	result["nodes"] = nodes;
	result["missing"] = missing;
	result["missing_properties"] = missing_props;
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// runtime.action.list
// ---------------------------------------------------------------------------

ToolOutcome _tool_runtime_action_list(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	InputMap *map = InputMap::get_singleton();
	if (map == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, String::utf8("InputMap 尚未初始化"));
	}

	const String needle = args.has("filter") ? String(args["filter"]).to_lower() : String();
	Array actions;
	int matched = 0;
	bool truncated = false;
	const TypedArray<StringName> all = map->get_actions();
	for (int i = 0; i < all.size(); i++) {
		const String name = String(all[i]);
		if (!needle.is_empty() && !name.to_lower().contains(needle)) {
			continue;
		}
		matched++;
		if (actions.size() >= kMaxActions) {
			truncated = true;
			continue;
		}
		actions.push_back(name);
	}

	Dictionary result;
	result["actions"] = actions;
	result["truncated"] = truncated;
	result["total_matched"] = matched;
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// runtime.time.set
// ---------------------------------------------------------------------------

ToolOutcome _tool_runtime_time_set(ToolContext &p_ctx) {
	Engine *engine = Engine::get_singleton();
	if (engine == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, String::utf8("引擎尚未初始化"));
	}
	const Dictionary &args = *p_ctx.args;
	const bool has_scale = args.has("scale");
	const bool has_frozen = args.has("frozen");

	// "省略 = 保持当前值"。这里读的是**当前**状态，随后只在给了的旋钮上改动：
	// 只传 frozen 不会顺手把 scale 重置成 1。
	const double before_scale = engine->get_unfrozen_time_scale();
	const bool before_frozen = engine->is_frozen_time_scale();
	const double want_scale = has_scale ? double(args["scale"]) : before_scale;
	const bool want_frozen = has_frozen ? bool(args["frozen"]) : before_frozen;

	const bool changed = (has_scale && !Math::is_equal_approx(want_scale, before_scale)) ||
			(has_frozen && want_frozen != before_frozen);

	Dictionary result;
	result["changed"] = changed;

	if (p_ctx.dry_run) {
		// dry_run 的语义是"只回答会发生什么"，所以一个旋钮都不许动。
		result["time_scale"] = want_frozen ? 0.0 : want_scale;
		result["effective_time_scale"] = want_frozen ? 0.0 : want_scale;
		result["frozen"] = want_frozen;
		return ToolOutcome::success(result);
	}

	if (has_scale) {
		engine->set_time_scale(want_scale);
	}
	if (has_frozen) {
		engine->set_freeze_time_scale(want_frozen);
	}

	result["time_scale"] = engine->get_time_scale();
	result["effective_time_scale"] = engine->get_effective_time_scale();
	result["frozen"] = engine->is_frozen_time_scale();
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// runtime.action.press / release
// ---------------------------------------------------------------------------

// 找一个最像的动作名，填进 not_found 的 error.data.nearest。
// 为什么值得做：动作名是拼写错误的高发区（jump vs Jump vs jumping），
// 只回"没有这个动作"agent 下一轮还会拼错。String::similarity 是引擎现成的
// 相似度（0..1），阈值取 0.5——低于它就纯属噪音，不如不给。
String _nearest_action(InputMap *p_map, const String &p_wanted) {
	String best;
	double best_score = 0.0;
	const TypedArray<StringName> all = p_map->get_actions();
	for (int i = 0; i < all.size(); i++) {
		const String name = String(all[i]);
		const double score = name.similarity(p_wanted);
		if (score > best_score) {
			best_score = score;
			best = name;
		}
	}
	return best_score >= 0.5 ? best : String();
}

ToolOutcome _tool_runtime_action_press(ToolContext &p_ctx) {
	InputMap *map = InputMap::get_singleton();
	Input *input = Input::get_singleton();
	if (map == nullptr || input == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, String::utf8("输入系统尚未初始化"));
	}
	const Dictionary &args = *p_ctx.args;
	const String action = args["action"];
	if (!map->has_action(StringName(action))) {
		Dictionary data;
		data["action"] = action;
		const String nearest = _nearest_action(map, action);
		if (!nearest.is_empty()) {
			data["nearest"] = nearest;
		}
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("没有输入动作 \"%s\"（用 runtime.action.list 查可用动作名）"), action), data);
	}

	const double strength = args.has("strength") ? double(args["strength"]) : 1.0;
	// 走 Input::action_press 而不是伪造 InputEvent：只改动作状态，不依赖坐标、
	// 不依赖窗口，headless 下同样成立。游戏脚本要用 Input.is_action_pressed()
	// 轮询才看得到（_input() 收不到，因为没有事件流入）。
	input->action_press(StringName(action), float(strength));

	Dictionary result;
	result["action"] = action;
	result["pressed"] = input->is_action_pressed(StringName(action));
	result["strength"] = strength;
	return ToolOutcome::success(result);
}

ToolOutcome _tool_runtime_action_release(ToolContext &p_ctx) {
	InputMap *map = InputMap::get_singleton();
	Input *input = Input::get_singleton();
	if (map == nullptr || input == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, String::utf8("输入系统尚未初始化"));
	}
	const Dictionary &args = *p_ctx.args;
	const String action = args["action"];
	if (!map->has_action(StringName(action))) {
		Dictionary data;
		data["action"] = action;
		const String nearest = _nearest_action(map, action);
		if (!nearest.is_empty()) {
			data["nearest"] = nearest;
		}
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("没有输入动作 \"%s\"（用 runtime.action.list 查可用动作名）"), action), data);
	}

	input->action_release(StringName(action));

	Dictionary result;
	result["action"] = action;
	result["pressed"] = input->is_action_pressed(StringName(action));
	result["strength"] = 0.0;
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// runtime.step
//
// 同步工具做不到"等 N 帧"：它在主线程的某一帧里执行，等就是不让出主线程。
// 所以这里只做两件事：把"等 N 帧"提交给 TaskQueue（帧门控，一帧只记一次），
// 然后立刻把 task_id 还给调用方。真正的等待由主循环推进，进度/完成走
// task.progress / task.finished。
//
// 这也是 runtime 命名空间里唯一 async=true 的工具：工具面必须如实声明，
// 让 agent 按"稍后收事件"而不是"调用返回即已完成"来设计。
// ---------------------------------------------------------------------------
ToolOutcome _tool_runtime_step(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	const int frames = args.has("frames") ? int(args["frames"]) : 1;

	if (p_ctx.dry_run) {
		Dictionary result;
		result["frames"] = frames;
		result["would_wait"] = true;
		result["dry_run"] = true;
		return ToolOutcome::success(result);
	}

	if (p_ctx.tasks == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::Unsupported,
				String::utf8("本进程没有异步任务队列（模板构建或未注入），无法建立帧门控任务"), Dictionary());
	}

	String error;
	const String task_id = p_ctx.tasks->submit_frames("runtime.step", frames, error);
	if (task_id.is_empty()) {
		Dictionary data;
		data["frames"] = frames;
		data["fix"] = String::utf8("等已有异步任务结束后重试；任务事件是 task.finished");
		return ToolOutcome::failure(rpc::ErrorCode::QuotaExceeded, error, data);
	}

	Dictionary result;
	result["task_id"] = task_id;
	result["queued"] = true;
	result["frames"] = frames;
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// 声明表（本组六个工具）
//
// 每个参数的 name/type/required/min/max 都必须与 specs/tools/runtime.toml
// 完全一致——这份表同时是 tools.schema 的来源。注意 float 参数的 min/max 写
// 整数（0 / 100），与 spec 的整数边界约定一致，实际按数值比较。
// ---------------------------------------------------------------------------

const ParamSpec kRuntimeStateGetParams[] = {
	{ "paths", "array", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"要读的节点逻辑路径数组（如 /root/Main/Box）。省略 = 只回引擎元信息。单次最多 64 个" },
	{ "properties", "array", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"要读的属性名数组；省略则读该节点全部非默认属性" },
};

const ParamSpec kRuntimeActionListParams[] = {
	{ "filter", "string", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"大小写不敏感的子串过滤；省略则返回全部动作名" },
};

const ParamSpec kRuntimeTimeSetParams[] = {
	{ "scale", "float", false, dv_none(), 0, 100, false, nullptr,
			"游戏时间缩放（0..100）：1.0 正常、0 等价冻结、2.0 两倍速。省略则保持当前值" },
	{ "frozen", "bool", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"true = 冻结时间（有效缩放为 0）；false = 解冻。省略则保持当前值" },
};

const ParamSpec kRuntimeActionPressParams[] = {
	{ "action", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"输入动作名（先用 runtime.action.list 查）" },
	{ "strength", "float", false, dv_none(), 0, 1, false, nullptr,
			"动作强度 0..1；省略按 1.0（完全按下）处理" },
};

const ParamSpec kRuntimeActionReleaseParams[] = {
	{ "action", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"输入动作名" },
};

const ParamSpec kRuntimeStepParams[] = {
	{ "frames", "int", false, dv_int(1), 1, 600, false, nullptr,
			"要等多少个进程帧（1..600）。任务完成前每帧发 task.progress，完成发 task.finished" },
};

const ToolDef kRuntimeTools[] = {
	{ "runtime.state.get", "runtime", "scene.read",
			"读运行中游戏的状态：省略 paths 返回引擎元信息（帧号/时间缩放/是否冻结/主场景），给了 paths 则按逻辑路径批量读节点非默认属性",
			"T1", false, false, false, kRuntimeStateGetParams, 2, &_tool_runtime_state_get },
	{ "runtime.action.list", "runtime", "engine.read",
			"列出工程已定义的输入动作名。注入输入前先用它确认动作名拼对",
			"T1", false, false, false, kRuntimeActionListParams, 1, &_tool_runtime_action_list },
	{ "runtime.time.set", "runtime", "engine.control",
			"设置游戏时间缩放或冻结时间。冻结时 _process 仍每帧被调用但 delta 为 0，物理与动画不推进，从而得到确定的观察窗口",
			"T2", false, true, false, kRuntimeTimeSetParams, 2, &_tool_runtime_time_set },
	{ "runtime.action.press", "runtime", "input",
			"按住（保持）一个输入动作，之后 Input.is_action_pressed 为真，直到 runtime.action.release。给游戏做操作的核心入口",
			"T2", false, false, false, kRuntimeActionPressParams, 2, &_tool_runtime_action_press },
	{ "runtime.action.release", "runtime", "input",
			"松开一个之前按下的输入动作",
			"T2", false, false, false, kRuntimeActionReleaseParams, 1, &_tool_runtime_action_release },
	{ "runtime.step", "runtime", "engine.control",
			"异步等待 N 个进程帧后完成：立刻返回 task_id，进度走 task.progress，结束发 task.finished。用于给游戏脚本/物理留出推进时间",
			"T2", false, true, true, kRuntimeStepParams, 1, &_tool_runtime_step },
};

} // namespace

void register_runtime_tools(ToolRegistry &r_registry) {
	for (const ToolDef &def : kRuntimeTools) {
		r_registry.add(def);
	}
}

} // namespace agenthost
