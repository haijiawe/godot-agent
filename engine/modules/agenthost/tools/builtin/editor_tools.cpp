#include "tools/builtin/register_builtin_tools.h"

#include "core/config/project_settings.h"
#include "core/io/file_access.h"
#include "core/io/json.h"
#include "core/io/resource_loader.h"
#include "core/string/ustring.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"

#include "dispatch/tool_registry.h"
#include "handle/handle_table.h"
#include "protocol/errors.h"
#include "undo/undo_seam.h"

// 这个文件里的工具**全部**依赖 editor/ 的头文件，所以在模板构建里
// 一个都不注册（见文件末尾）。把它们关在一个 .cpp 里而不是散进 scene_tools.cpp
// 的好处：非编辑器构建不需要给每个函数套守卫，也不会有人"顺手"在 scene 工具里
// 引一个 editor/ 的头，把模板构建编坏。
#ifdef TOOLS_ENABLED

#include "editor/editor_data.h" // EditorSelection
#include "editor/editor_interface.h"
// EditorNode 不是可选的 include：EditorInterface 的 get_selection() /
// get_edited_scene_root() / get_editor_viewport_2d() 内部全是
// `EditorNode::get_singleton()->...` 的裸解引用（editor/editor_interface.cpp:105 /
// :745 / :435），游戏进程里那一步就是空指针。要先拿 EditorNode::get_singleton()
// 判空，就必须认识这个类型。
#include "editor/editor_node.h"
#include "scene/main/node.h"
// 逻辑场景路径（/root/...）的实现与声明，见 docs/06-tool-surface.md §3.3.1。
#include "tools/builtin/scene/scene_internal.h"

#endif // TOOLS_ENABLED

namespace agenthost {

namespace {

#ifdef TOOLS_ENABLED

// ---------------------------------------------------------------------------
// agent 动作名的前缀
//
// 契约来源：specs/tools/scene.toml:443（agent_only 参数描述）规定 action 名带
// "[agent]" 前缀。方括号后面**带一个空格**，即 "[agent] 新建 Node3D"。
//
// 这里只认一种写法，不做兼容双认（曾经认过 "agent:"）：双认会让"拼名时前缀写错"
// 这种 bug 静默通过——写工具拼成 "agnet: ..." 时，撤销工具会认为它不是 agent 做的，
// agent 于是永远撤不动自己刚做的事，而日志里没有任何异常。单认会立刻暴露。
//
// 前缀是契约，不是这里的局部约定：改这一行必须同改
//   1. specs/tools/scene.toml 的 agent_only 描述；
//   2. tools/builtin/ 里所有写工具的"拼名 helper"（那些地方负责把 "[agent] "
//      拼到 begin() 的 action_name 前面）。
constexpr const char *kAgentActionPrefix = "[agent] ";

bool _is_agent_action(const String &p_action_name) {
	return p_action_name.begins_with(kAgentActionPrefix);
}

// UndoOutcome 的 Error → rpc::ErrorCode。
//
// 为什么不直接把 Error 往线上透：Error 是引擎内部的错误域（ERR_BUSY、
// ERR_DOES_NOT_EXIST…），而 JSON-RPC 的错误码是**给 agent 看的决策依据**
// （它据此决定要不要重试）。两套枚举不是一一对应，所以必须在这里显式映射，
// 而不是取一个"数字最接近的"。
rpc::ErrorCode _undo_error_to_rpc(Error p_error, bool p_nothing_to_undo) {
	if (p_nothing_to_undo) {
		// 栈空 / 没有可撤的那一步：这是状态问题，不是"找不到东西"。
		return rpc::ErrorCode::PreconditionFailed;
	}
	switch (p_error) {
		case ERR_UNAVAILABLE:
		case ERR_UNCONFIGURED:
			return rpc::ErrorCode::CapabilityDenied;
		case ERR_BUSY:
			return rpc::ErrorCode::Busy;
		case ERR_DOES_NOT_EXIST:
			return rpc::ErrorCode::PreconditionFailed;
		case ERR_INVALID_PARAMETER:
			return rpc::ErrorCode::InvalidParams;
		default:
			return rpc::ErrorCode::InternalError;
	}
}

// ---------------------------------------------------------------------------
// editor.undo
//
// 这个工具**不碰** EditorUndoRedoManager：它只经 UndoService 说话。
// 理由写在 undo/undo_seam.h 开头——dispatch 与工具层都不该认识编辑器类型，
// 否则模板构建要么编不过，要么得给每个函数套一层守卫。
// ---------------------------------------------------------------------------
ToolOutcome _tool_editor_undo(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	UndoService *undo = p_ctx.undo;
	if (undo == nullptr || !undo->is_available()) {
		// 为什么是 capability_denied 而不是 internal_error：agent 该据此判断
		// "这个引擎没有撤销能力"，而不是"我重试一次也许就好了"。
		return ToolOutcome::failure(rpc::ErrorCode::CapabilityDenied,
				String::utf8("当前引擎没有撤销能力（模板构建，或编辑器没有打开任何场景）"));
	}

	const int steps = args.has("steps") ? int(args["steps"]) : 1;
	const bool agent_only = args.has("agent_only") ? bool(args["agent_only"]) : true;

	Array action_names;
	int undone_count = 0;

	for (int i = 0; i < steps; i++) {
		// 每一步都重新问一次：撤销一步之后"还有没有可撤的"就变了。
		if (!undo->can_undo()) {
			if (i == 0) {
				Dictionary data;
				data["reason"] = "nothing_to_undo";
				return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
						String::utf8("撤销栈里没有可撤销的动作"), data);
			}
			// 中途撤不动了：返回已经撤掉的那些，不要整体报错。
			// 报错会让 agent 以为一步都没撤，于是它再调一次——那就是重复撤销。
			break;
		}

		const String current_name = undo->current_action_name();

		if (agent_only && !_is_agent_action(current_name)) {
			if (i == 0) {
				Dictionary data;
				data["reason"] = "not_agent_action";
				data["action_name"] = current_name;
				return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
						String::utf8("最近一步不是 agent 做的（agent_only=true 时不撤用户的操作）；"
									 "若确实要撤用户历史，传 agent_only=false"),
						data);
			}
			break;
		}

		const UndoOutcome out = undo->undo();
		if (!out.ok()) {
			if (i == 0) {
				Dictionary data;
				data["reason"] = "undo_failed";
				data["detail"] = out.detail;
				data["error"] = int(out.error);
				return ToolOutcome::failure(_undo_error_to_rpc(out.error, false),
						out.detail, data);
			}
			break;
		}

		// undo() 的 data.action_name 是"被撤掉的那一步"的名字。服务实现会保证它在
		// 撤销**之前**取样（undo_service.cpp:224-225），所以这里拿到的不是新栈顶。
		const String undone = out.data.has("action_name") ? String(out.data["action_name"]) : current_name;
		action_names.push_back(undone);
		undone_count++;
	}

	Dictionary result;
	// undone 是本次撤掉的**步数**（int），action_names 是那几步的名字（按撤销顺序）。
	// 这是 specs/tools/scene.toml:446（[[tool.returns]] fields = ["undone","action_names"]）
	// 只给了字段名、没给类型的那一半，在这里说清：undone 放计数而不是名字，
	// 因为名字已经由 action_names 承载，两个字段都放名字等于同一个决定写两遍。
	result["undone"] = undone_count;
	result["action_names"] = action_names;

	// 撤销本身不产生新的撤销步骤，所以 undo_seq 保持 0（dispatch 会输出 null）。
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// editor.redo
//
// 和 editor.undo 严格对称：同一份栈、同样按步数走、同样默认只动 agent 自己的
// 动作。区别是它必须**先看**栈顶名字再执行——redo() 成功后栈指针就前移了，
// 事后再问"刚才重做的是不是 agent 的"已经拿到下一步的名字。
// ---------------------------------------------------------------------------
ToolOutcome _tool_editor_redo(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	UndoService *undo = p_ctx.undo;
	if (undo == nullptr || !undo->is_available()) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("撤销服务不可用（不是编辑器进程，或编辑器还没起来）"));
	}
	if (undo->has_open_transaction()) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("有事务开着，不能重做。先 commit 或 abort。"),
				Dictionary());
	}

	int64_t steps = 1;
	if (args.has("steps")) {
		steps = int64_t(args["steps"]);
	}
	if (steps < 1 || steps > 100) {
		Dictionary data;
		data["param"] = "steps";
		data["min"] = 1;
		data["max"] = 100;
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("steps 必须在 1..100"), data);
	}

	bool agent_only = true;
	if (args.has("agent_only")) {
		agent_only = bool(args["agent_only"]);
	}

	// 开局就没有可重做的：空数组成功返回，与 editor.undo 的收尾一致。
	// 不报 "nothing_to_redo" 的原因也一样：那是正常的终态，不是调用错误。
	if (!undo->can_redo()) {
		Dictionary result;
		result["redone"] = 0;
		result["action_names"] = Array();
		return ToolOutcome::success(result);
	}

	int redone_count = 0;
	Array action_names;

	for (int64_t i = 0; i < steps; i++) {
		if (!undo->can_redo()) {
			break;
		}

		const String next_name = undo->next_redo_action_name();
		if (agent_only && !_is_agent_action(next_name)) {
			if (i == 0) {
				Dictionary data;
				data["reason"] = "not_agent_action";
				data["action_name"] = next_name;
				return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
						String::utf8("下一步重做不是 agent 做的（agent_only=true 时不重做用户的操作）；"
									 "若确实要重做用户历史，传 agent_only=false"),
						data);
			}
			break;
		}

		const UndoOutcome out = undo->redo();
		if (!out.ok()) {
			if (i == 0) {
				Dictionary data;
				data["reason"] = "redo_failed";
				data["detail"] = out.detail;
				data["error"] = int(out.error);
				return ToolOutcome::failure(_undo_error_to_rpc(out.error, false),
						out.detail, data);
			}
			break;
		}

		const String name = out.data.has("action_name") ? String(out.data["action_name"]) : next_name;
		action_names.push_back(name);
		redone_count++;
	}

	Dictionary result;
	result["redone"] = redone_count;
	result["action_names"] = action_names;
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// editor.selection.get
//
// 为什么这个只读工具值得存在：agent 收到"把选中的那个挪远点"这类指令时，
// 没有它就只能猜。它是 scene.node.find 之外唯一能反映"用户此刻在指哪里"的通道。
// ---------------------------------------------------------------------------
ToolOutcome _tool_editor_selection_get(ToolContext &p_ctx) {
	EditorInterface *ei = EditorInterface::get_singleton();
	if (ei == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("EditorInterface 不可用（这不是编辑器进程）"));
	}

	EditorSelection *selection = EditorNode::get_singleton() != nullptr ? ei->get_selection() : nullptr;
	if (selection == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("编辑器还没有选择管理器（仍在启动）"));
	}

	HandleTable &handles = *p_ctx.handles;
	TypedArray<Node> selected = selection->get_selected_nodes();

	Array nodes;
	for (int i = 0; i < selected.size(); i++) {
		// TypedArray<Node>::operator[] 返回的是 Variant（不是 Node*），
		// 所以必须走一次显式转型；cast_to 对 null 也安全。
		Node *node = Object::cast_to<Node>(selected[i]);
		if (node == nullptr) {
			continue;
		}

		const int handle = handles.acquire(node, p_ctx.peer_id);
		if (handle == 0) {
			// 句柄表满：这是配额问题，和"结果太多"不同 —— 报错比返回一半更诚实。
			Dictionary data;
			data["limit"] = handles.max_leases();
			data["leases"] = handles.lease_count();
			return ToolOutcome::failure(rpc::ErrorCode::QuotaExceeded,
					String::utf8("句柄租约已满，无法为新选中的节点发号"), data);
		}

		// 字段集合与 scene.tree.get / scene.node.find 完全一致（handle/path/type/name），
		// 这样 agent 拿到任何一个工具的结果都能用同一套代码处理。
		Dictionary item;
		item["handle"] = handle;
		bool path_is_logical = false;
		item["path"] = scene_detail::scene_path(node, &path_is_logical);
		if (!path_is_logical) {
			// 契约 §3.3.1：退回真实路径时必须明说（只在 false 时出现这个键）。
			item["path_is_logical"] = false;
		}
		item["type"] = node->get_class();
		item["name"] = String(node->get_name());
		nodes.push_back(item);
	}

	Dictionary result;
	result["nodes"] = nodes;
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// editor.scene.open
//
// 这是本命名空间里唯一会改变**编辑器界面**的工具，所以它是 dry_run 的：
// 先把"会发生什么"报出来，让 agent（或人）决定要不要真做。
//
// 关于"打开完成"：open_scene_from_path 是异步的（它把加载排进编辑器队列），
// 所以本次调用**无法**同步确认新场景已经就位。这里不 sleep、不轮询：
//   - 立刻返回 root_handle=null 表示"还没就位"；
//   - agent 应当随后用 scene.tree.get 复读一次（那一调用如果拿到新场景，说明完成）。
// 用 sleep 等它，会把主线程卡住几百毫秒——那正好是 docs/08 明令禁止的。
// ---------------------------------------------------------------------------
ToolOutcome _tool_editor_scene_open(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	EditorInterface *ei = EditorInterface::get_singleton();
	if (ei == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("EditorInterface 不可用（这不是编辑器进程）"));
	}

	const String path = args.has("path") ? String(args["path"]) : String();
	const bool reload = args.has("reload") ? bool(args["reload"]) : false;

	// 1) 路径必须落在 res:// 下。这是安全边界：允许绝对路径 / user:// 意味着
	//    agent 能把编辑器指向用户磁盘上任意一个 .tscn（包括别的项目）。
	if (!path.begins_with("res://")) {
		Dictionary data;
		data["path"] = path;
		data["reason"] = "not_res_path";
		return ToolOutcome::failure(rpc::ErrorCode::PathDenied,
				String::utf8("只允许打开 res:// 下的场景文件"), data);
	}
	if (!path.ends_with(".tscn") && !path.ends_with(".scn")) {
		Dictionary data;
		data["path"] = path;
		data["reason"] = "not_scene_extension";
		return ToolOutcome::failure(rpc::ErrorCode::PathDenied,
				String::utf8("只允许打开 .tscn / .scn 场景文件"), data);
	}

	// 2) 存在性。ResourceLoader::exists 而不是 FileAccess::exists：前者会一并
	//    检查导入映射，导出的包里也一样准。
	if (!ResourceLoader::exists(path)) {
		Dictionary data;
		data["path"] = path;
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				String::utf8("场景文件不存在"), data);
	}

	// 3) 状态：是否已打开、是否有未保存修改。两个都从 EditorInterface 问，
	//    不自己维护一份影子状态（那份影子一定会漂移）。
	const PackedStringArray open_scenes = ei->get_open_scenes();
	const bool currently_open = open_scenes.has(path);

	const PackedStringArray unsaved_scenes = ei->get_unsaved_scenes();
	const bool path_unsaved = unsaved_scenes.has(path);

	// 4) reload 会丢弃未保存修改 —— 这是"不可逆的破坏"，必须在做之前拦住。
	//    按 specs/tools/scene.toml:476 的 errors 列表，用 conflict 表达。
	//    （不是 precondition_failed：那不是"用户还没决定"的意思。）
	if (reload && path_unsaved) {
		Array scenes;
		for (int i = 0; i < unsaved_scenes.size(); i++) {
			scenes.push_back(unsaved_scenes[i]);
		}
		Dictionary data;
		data["path"] = path;
		data["reason"] = "unsaved_scenes";
		data["scenes"] = scenes;
		return ToolOutcome::failure(rpc::ErrorCode::Conflict,
				String::utf8("这个场景有未保存修改，reload=true 会丢弃它们；"
							 "先让用户保存，或改用 reload=false"),
				data);
	}

	// 5) 干跑：只说会发生什么，一个字都不改。
	if (p_ctx.dry_run) {
		Dictionary result;
		result["root_handle"] = Variant();
		result["path"] = path;
		// dry_run 下 dirty 表示"这次操作会不会丢掉未保存的内容"，
		// 与真正执行后"场景是否脏"不是同一个问题，所以只在这一档有意义。
		result["dirty"] = path_unsaved;
		result["dry_run"] = true;
		result["exists"] = true;
		result["currently_open"] = currently_open;
		result["will_close_unsaved"] = reload && path_unsaved;
		return ToolOutcome::success(result);
	}

	// 6) 真执行。
	if (reload) {
		ei->reload_scene_from_path(path);
	} else {
		ei->open_scene_from_path(path);
	}

	// 7) 尝试立刻取根节点句柄。异步加载时这里多半还是旧场景，所以**必须**
	//    核对 scene_file_path 再发号：给一个"旧场景的根"配一个新路径的句柄，
	//    agent 后面所有基于句柄的写操作都会打错目标。
	Node *root_handle_node = nullptr;
	// get_edited_scene_root() 内部解引用 EditorNode（editor_interface.cpp:745-747），
	// 游戏进程里它不在，所以这里先判。
	Node *edited_root = EditorNode::get_singleton() != nullptr ? ei->get_edited_scene_root() : nullptr;
	if (edited_root != nullptr && edited_root->get_scene_file_path() == path) {
		root_handle_node = edited_root;
	}

	Dictionary result;
	if (root_handle_node != nullptr) {
		const int handle = p_ctx.handles->acquire(root_handle_node, p_ctx.peer_id);
		if (handle == 0) {
			Dictionary data;
			data["limit"] = p_ctx.handles->max_leases();
			return ToolOutcome::failure(rpc::ErrorCode::QuotaExceeded,
					String::utf8("句柄租约已满，无法为打开的场景根发号"), data);
		}
		result["root_handle"] = handle;
	} else {
		// null 的语义是"请求已提交，加载还没完成"，而不是"失败"。
		result["root_handle"] = Variant();
	}
	result["path"] = path;
	result["dirty"] = false; // 刚打开/刚重载的场景按定义是干净的。
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// engine.settings.set
//
// ProjectSettings 是全局可变状态，改一个键能影响所有场景的运行时行为（物理层、
// 渲染、输入映射）。它不产生撤销步骤，所以确认门是唯一的人工刹车。
// ---------------------------------------------------------------------------
ToolOutcome _tool_engine_settings_set(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	const String key = args["key"];
	const String value_text = args["value"];
	const String value_type = args.has("value_type") ? String(args["value_type"]) : String("string");
	const bool save = args.has("save") ? bool(args["save"]) : true;

	Variant value;
	if (value_type == "string") {
		value = value_text;
	} else if (value_type == "int") {
		value = value_text.to_int();
	} else if (value_type == "float") {
		value = value_text.to_float();
	} else if (value_type == "bool") {
		const String lowered = value_text.strip_edges().to_lower();
		if (lowered != "true" && lowered != "false") {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("value_type=bool 时 value 只能是 true/false"));
		}
		value = lowered == "true";
	} else if (value_type == "json") {
		JSON json;
		const Error err = json.parse(value_text);
		if (err != OK) {
			Dictionary data;
			data["value"] = value_text;
			data["error_line"] = json.get_error_line();
			data["error_message"] = json.get_error_message();
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("value_type=json 但 value 不是合法 JSON"), data);
		}
		value = json.get_data();
	} else {
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("value_type 只能是 string/int/float/bool/json"));
	}

	ProjectSettings *settings = ProjectSettings::get_singleton();
	if (settings == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("ProjectSettings 不可用"));
	}
	if (key.strip_edges().is_empty()) {
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("key 不能为空"));
	}

	const bool had = settings->has_setting(key);
	const Variant old_value = had ? settings->get_setting(key) : Variant();

	if (p_ctx.dry_run) {
		Dictionary result;
		result["key"] = key;
		result["had_value"] = had;
		result["old_value"] = old_value;
		result["new_value"] = value;
		result["would_save"] = save;
		result["requires_restart"] = true;
		return ToolOutcome::success(result);
	}

	// 设置项写入是项目级、跨场景的改动，而且可以改到渲染/物理后端；每次都要签字。
	if (!p_ctx.confirmed) {
		Dictionary data;
		data["key"] = key;
		data["old_value"] = old_value;
		data["new_value"] = value;
		data["save"] = save;
		data["confirm_request"] = vformat(String::utf8("修改项目设置 %s（旧值会被替换；部分设置需重启编辑器才完全生效）"),
				key);
		data["fix"] = String::utf8("确认要改，就按协议把 data.confirm_token 原样放进下一次 tools.call 的 params.confirm（30 秒内有效，参数不能改）");
		return ToolOutcome::failure(rpc::ErrorCode::ConfirmationRequired,
				vformat(String::utf8("修改项目设置 %s 需要确认"), key), data);
	}

	settings->set_setting(key, value);
	Error save_error = OK;
	if (save) {
		save_error = settings->save();
	}

	Dictionary result;
	result["key"] = key;
	result["old_value"] = old_value;
	result["new_value"] = settings->get_setting(key);
	result["changed"] = true;
	result["saved"] = save && save_error == OK;
	result["save_error"] = int(save_error);
	result["requires_restart"] = true;
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// editor.run.scene
//
// 只做"起停"，不做等待：play 会把游戏作为子进程拉起（或嵌入视口），
// 编辑器主线程不该在这里 sleep 等它。stop 会丢弃正在运行的游戏状态，
// 所以只有 stop 需要确认。
// ---------------------------------------------------------------------------
ToolOutcome _tool_editor_run_scene(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	const String action = args.has("action") ? String(args["action"]) : String("run");
	const String scene = args.has("scene") ? String(args["scene"]) : String();

	EditorInterface *ei = EditorInterface::get_singleton();
	if (ei == nullptr || EditorNode::get_singleton() == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("EditorInterface 不可用（这不是编辑器进程）"));
	}

	if (action != "run" && action != "stop") {
		Dictionary data;
		data["action"] = action;
		Array allowed;
		allowed.push_back("run");
		allowed.push_back("stop");
		data["allowed"] = allowed;
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("action 只能是 run 或 stop"), data);
	}

	if (!scene.is_empty()) {
		if (!scene.begins_with("res://") || (!scene.ends_with(".tscn") && !scene.ends_with(".scn"))) {
			Dictionary data;
			data["scene"] = scene;
			return ToolOutcome::failure(rpc::ErrorCode::PathDenied,
					String::utf8("scene 必须是 res:// 下的 .tscn / .scn 路径"), data);
		}
		if (!ResourceLoader::exists(scene)) {
			Dictionary data;
			data["scene"] = scene;
			return ToolOutcome::failure(rpc::ErrorCode::NotFound,
					String::utf8("场景文件不存在"), data);
		}
	}

	if (p_ctx.dry_run) {
		Dictionary result;
		result["action"] = action;
		result["scene"] = scene;
		result["currently_playing"] = ei->is_playing_scene();
		result["playing_scene"] = ei->get_playing_scene();
		result["would_run"] = action == "run";
		return ToolOutcome::success(result);
	}

	if (action == "stop") {
		// stop 丢掉的是正在运行的游戏进程/状态，确认门与 engine.quit 同级。
		if (!p_ctx.confirmed) {
			Dictionary data;
			data["action"] = action;
			data["currently_playing"] = ei->is_playing_scene();
			data["playing_scene"] = ei->get_playing_scene();
			data["confirm_request"] = String::utf8("停止正在运行的游戏（运行中的进度会丢失）");
			data["fix"] = String::utf8("确认要停，就按协议把 data.confirm_token 原样放进下一次 tools.call 的 params.confirm（30 秒内有效，参数不能改）");
			return ToolOutcome::failure(rpc::ErrorCode::ConfirmationRequired,
					String::utf8("停止运行需要确认"), data);
		}
		ei->stop_playing_scene();
	} else if (scene.is_empty()) {
		ei->play_current_scene();
	} else {
		ei->play_custom_scene(scene);
	}

	Dictionary result;
	result["action"] = action;
	result["scene"] = scene;
	// 子进程拉起/停止是异步的，这里只能报"请求已发出"的即时状态；
	// agent 要确认，应随后用 dry_run 复读 playing_scene。
	result["started"] = action == "run";
	result["stopped"] = action == "stop";
	result["playing_scene"] = ei->get_playing_scene();
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// scene.save / scene.new
//
// 这两个工具改的是编辑器的场景身份，而不是场景树里的节点，所以不进 UndoRedo。
// scene.save 的当前文件路径由编辑器维护；scene.new 只开一个空场景标签，
// 不伪装成"已经有一个可写的根节点"。
// ---------------------------------------------------------------------------

ToolOutcome _tool_scene_save(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	EditorInterface *ei = EditorInterface::get_singleton();
	if (ei == nullptr || EditorNode::get_singleton() == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("EditorInterface 不可用（这不是编辑器进程）"));
	}

	Node *root = ei->get_edited_scene_root();
	if (root == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("当前没有打开的场景可保存"));
	}

	const String requested = args.has("path") ? String(args["path"]) : String();
	const bool overwrite = args.has("overwrite") ? bool(args["overwrite"]) : false;
	const bool with_preview = args.has("with_preview") ? bool(args["with_preview"]) : true;

	if (!requested.is_empty()) {
		if (!requested.begins_with("res://")) {
			Dictionary data;
			data["path"] = requested;
			data["reason"] = "not_res_path";
			return ToolOutcome::failure(rpc::ErrorCode::PathDenied,
					String::utf8("只允许保存到 res:// 下的场景文件"), data);
		}
		if (requested.contains("..") || requested.contains("\\")) {
			Dictionary data;
			data["path"] = requested;
			data["reason"] = "path_traversal";
			return ToolOutcome::failure(rpc::ErrorCode::PathDenied,
					String::utf8("场景路径不能包含 .. 或反斜杠"), data);
		}
		if (!requested.ends_with(".tscn") && !requested.ends_with(".scn")) {
			Dictionary data;
			data["path"] = requested;
			data["reason"] = "not_scene_extension";
			return ToolOutcome::failure(rpc::ErrorCode::PathDenied,
					String::utf8("只允许保存 .tscn / .scn 场景文件"), data);
		}
		if (FileAccess::exists(requested) && !overwrite) {
			Dictionary data;
			data["path"] = requested;
			data["reason"] = "already_exists";
			data["hint"] = String::utf8("这是另存为覆盖已有文件；确认要覆盖就传 overwrite=true");
			return ToolOutcome::failure(rpc::ErrorCode::Conflict,
					String::utf8("目标场景已存在，拒绝静默覆盖"), data);
		}
	}

	const String current_path = String(root->get_scene_file_path());
	if (requested.is_empty() && current_path.is_empty()) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("当前场景还没有文件路径；用 path 指定一个 res:// 下的场景文件"));
	}

	if (p_ctx.dry_run) {
		Dictionary result;
		result["path"] = requested.is_empty() ? current_path : requested;
		result["overwrite"] = overwrite;
		result["with_preview"] = with_preview;
		result["would_save"] = true;
		return ToolOutcome::success(result);
	}

	String saved_path = requested.is_empty() ? current_path : requested;
	if (requested.is_empty()) {
		const Error err = ei->save_scene();
		if (err != OK) {
			Dictionary data;
			data["path"] = saved_path;
			data["error"] = int(err);
			return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
					vformat(String::utf8("保存场景失败（Error=%d）"), int(err)), data);
		}
	} else {
		ei->save_scene_as(requested, with_preview);
		if (!FileAccess::exists(requested)) {
			Dictionary data;
			data["path"] = requested;
			return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
					String::utf8("save_scene_as 返回后目标文件仍不存在"), data);
		}
	}

	Dictionary result;
	result["path"] = saved_path;
	result["saved"] = true;
	result["overwrite"] = overwrite;
	return ToolOutcome::success(result);
}

ToolOutcome _tool_scene_new(ToolContext &p_ctx) {
	EditorInterface *ei = EditorInterface::get_singleton();
	EditorNode *editor = EditorNode::get_singleton();
	if (ei == nullptr || editor == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("EditorInterface 不可用（这不是编辑器进程）"));
	}

	if (p_ctx.dry_run) {
		Dictionary result;
		result["would_create"] = true;
		result["scene_count"] = int(ei->get_open_scenes().size());
		return ToolOutcome::success(result);
	}

	const int index = editor->new_scene();
	Dictionary result;
	result["created"] = true;
	result["index"] = index;
	result["scene_count"] = int(ei->get_open_scenes().size());
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// 声明表
//
// 参数名/类型/默认值/min/max 与 specs/tools/scene.toml:419-492 逐个对应。
// ---------------------------------------------------------------------------

// spec 写 type="path"，校验器暂无 path 分支，与 kNodeFindParams.path 一致用 "string"；校验器加 path 后两处同改。
// 依据：ParamSpec 的校验器只认 handle/int/bool/string/array/object/enum 七种
// （dispatch/tool_registry.cpp:198-250），没有 "path" 分支；scene_tools.cpp 的
// kNodeFindParams.path 早已是这个处理，两处必须同进同退。

const ParamSpec kSceneSaveParams[] = {
	{ "path", "string", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"另存为的 res:// 路径；省略 = 保存到当前场景文件" },
	{ "overwrite", "bool", false, dv_bool(false), INT64_MIN, INT64_MAX, false, nullptr,
			"path 已存在时是否允许覆盖；false 时回 conflict" },
	{ "with_preview", "bool", false, dv_bool(true), INT64_MIN, INT64_MAX, false, nullptr,
			"另存为时是否生成编辑器预览图" },
};

const ParamSpec kEditorUndoParams[] = {
	{ "steps", "int", false, dv_int(1), 1, 100, false, nullptr,
			// 描述里不写错误码数值：错误码只有一个来源（protocol.toml 生成物），
			// 描述里抄一个数字就是第二个来源，迟早会不同步。
			"撤销几步。1..100；越界直接拒绝，不夹取" },
	{ "agent_only", "bool", false, dv_bool(true), INT64_MIN, INT64_MAX, false, nullptr,
			"true = 只撤 agent 自己做的操作；要撤用户历史传 false" },
};

const ParamSpec kSceneOpenParams[] = {
	{ "path", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"res:// 下的 .tscn / .scn 路径" },
	{ "reload", "bool", false, dv_bool(false), INT64_MIN, INT64_MAX, false, nullptr,
			"true = 从磁盘重新加载（会丢弃未保存修改：有未保存时直接冲突，不静默丢弃）" },
};

const ParamSpec kEngineSettingsSetParams[] = {
	{ "key", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"ProjectSettings 的键，如 application/config/name" },
	{ "value", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"新值的文本形式；按 value_type 解释（bool 用 true/false）" },
	{ "value_type", "enum", false, dv_str("string"), INT64_MIN, INT64_MAX, false,
			"string|int|float|bool|json",
			"value 的解释方式；json = 按 JSON 字面量解析（对象/数组）" },
	{ "save", "bool", false, dv_bool(true), INT64_MIN, INT64_MAX, false, nullptr,
			"true = 立即写回 project.godot；false 只改当前进程内的设置" },
};

const ParamSpec kEditorRunSceneParams[] = {
	{ "action", "enum", true, dv_str("run"), INT64_MIN, INT64_MAX, false,
			"run|stop",
			"run = 启动游戏；stop = 停止正在运行的游戏（stop 需确认）" },
	{ "scene", "string", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"run 时可指定 res:// 下的场景；省略则运行当前编辑场景" },
};

const ToolDef kEditorTools[] = {
	{ "editor.undo", "editor", "editor.undo",
			"执行撤销。默认只撤 agent 自己做的操作；要撤用户历史传 agent_only=false",
			"T1", false, false, false, kEditorUndoParams, 2, &_tool_editor_undo },
	{ "editor.redo", "editor", "editor.redo",
			"执行重做，撤销的逆操作。默认只重做 agent 自己做的操作；要重做用户历史传 agent_only=false",
			"T1", false, false, false, kEditorUndoParams, 2, &_tool_editor_redo },
	{ "editor.selection.get", "editor", "editor.select",
			"读用户当前选中了哪些节点。写工具前用它判断用户可能在说什么",
			"T1", false, false, false, nullptr, 0, &_tool_editor_selection_get },
	{ "editor.scene.open", "editor", "editor.scene",
			"打开一个场景文件。会改变编辑器界面；支持 dry_run 先看会发生什么",
			"T2", false, true, false, kSceneOpenParams, 2, &_tool_editor_scene_open },
	{ "scene.save", "scene", "editor.scene",
			"保存当前场景；也可另存为 res:// 下的场景文件。写盘，不进撤销栈",
			"T2", false, true, false, kSceneSaveParams, 3, &_tool_scene_save },
	{ "scene.new", "scene", "editor.scene",
			"新建一个空场景标签。只改编辑器场景列表，不创建根节点",
			"T2", false, true, false, nullptr, 0, &_tool_scene_new },
	{ "engine.settings.set", "engine", "engine.settings.write",
			"改 ProjectSettings 的一个键并可选写回 project.godot。项目级副作用，不进撤销栈",
			"T3", false, true, false, kEngineSettingsSetParams, 4, &_tool_engine_settings_set },
	{ "editor.run.scene", "editor", "editor.run",
			"启动/停止运行游戏（编辑器 play）。stop 会丢弃运行状态，必须确认",
			"T3", false, true, false, kEditorRunSceneParams, 2, &_tool_editor_run_scene },
};

#endif // TOOLS_ENABLED

} // namespace

void register_editor_tools(ToolRegistry &r_registry) {
#ifdef TOOLS_ENABLED
	for (const ToolDef &def : kEditorTools) {
		r_registry.add(def);
	}
#else
	// 模板构建：这 3 个工具全部依赖 editor/ 的头与 EditorInterface 单例，
	// 一个都不注册。让它们出现在 tools.list 里但一调就失败，比不存在更糟 ——
	// agent 会反复重试一个永远不可能成功的工具。
	(void)r_registry;
#endif
}

} // namespace agenthost