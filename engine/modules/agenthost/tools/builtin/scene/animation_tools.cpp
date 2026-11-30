/**************************************************************************/
/*  animation_tools.cpp                                                   */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/

// animation.*：动画播放器的最小闭环——列、播、定位。
//
// 能力位复用 scene.read / scene.write，不新增能力位：这三个工具读/改的是
// 当前场景里一个 AnimationPlayer 的**运行状态**，不是一份需要单独授权的资源。
// play/seek 刻意不进 UndoRedo：动画播放位置不是场景文档的一部分，用户按
// Ctrl+Z 不该把角色倒回上一帧。要可撤销的改动仍然走 scene.node.set。

#include "tools/builtin/scene/scene_internal.h"

#include "scene/animation/animation_player.h"
#include "scene/resources/animation.h"

namespace agenthost {
namespace {

// 一次最多列多少个动画。正常工程远小于这个数；上限只防"脚本生成了几千个"。
constexpr int kMaxAnimations = 256;

bool _resolve_player(ToolContext &p_ctx, const Dictionary &p_args, AnimationPlayer *&r_player,
		Node *&r_node, ToolOutcome &r_failure) {
	const String path = p_args["node"];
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
		data["fix"] = String::utf8("先用 scene.node.find 确认节点存在；路径形如 /root/Main/Player");
		r_failure = ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("当前场景里找不到节点 \"%s\""), path), data);
		return false;
	}
	AnimationPlayer *player = Object::cast_to<AnimationPlayer>(node);
	if (player == nullptr) {
		Dictionary data;
		data["path"] = path;
		data["expected"] = String("AnimationPlayer");
		data["got"] = node->get_class();
		r_failure = ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				vformat(String::utf8("节点 \"%s\" 是 %s，不是 AnimationPlayer"), path, node->get_class()), data);
		return false;
	}
	r_player = player;
	r_node = node;
	return true;
}

Array _animation_summaries(AnimationPlayer *p_player) {
	LocalVector<StringName> names;
	p_player->get_animation_list(&names);
	Array out;
	const int limit = names.size() < kMaxAnimations ? names.size() : kMaxAnimations;
	for (int i = 0; i < limit; i++) {
		const Ref<Animation> anim = p_player->get_animation(names[i]);
		Dictionary item;
		item["name"] = String(names[i]);
		if (anim.is_valid()) {
			item["length"] = anim->get_length();
			item["loop"] = anim->get_loop_mode() != Animation::LOOP_NONE;
		}
		out.push_back(item);
	}
	return out;
}

Array _queue_array(AnimationPlayer *p_player) {
	Array out;
	const TypedArray<StringName> queue = p_player->get_queue();
	for (int i = 0; i < queue.size(); i++) {
		out.push_back(String(queue[i]));
	}
	return out;
}

ToolOutcome _tool_animation_list(ToolContext &p_ctx) {
	AnimationPlayer *player = nullptr;
	Node *node = nullptr;
	ToolOutcome failure;
	if (!_resolve_player(p_ctx, *p_ctx.args, player, node, failure)) {
		return failure;
	}
	Dictionary result;
	result["node"] = scene_detail::scene_path(node);
	result["animations"] = _animation_summaries(player);
	result["current"] = String(player->get_current_animation());
	result["playing"] = player->is_playing();
	result["speed_scale"] = player->get_speed_scale();
	result["queue"] = _queue_array(player);
	result["default_blend_time"] = player->get_default_blend_time();
	return ToolOutcome::success(result);
}

ToolOutcome _tool_animation_play(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	AnimationPlayer *player = nullptr;
	Node *node = nullptr;
	ToolOutcome failure;
	if (!_resolve_player(p_ctx, args, player, node, failure)) {
		return failure;
	}
	const String name = args["animation"];
	if (!player->has_animation(StringName(name))) {
		Dictionary data;
		data["animation"] = name;
		data["available"] = _animation_summaries(player);
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("AnimationPlayer 没有动画 \"%s\""), name), data);
	}
	const Ref<Animation> anim = player->get_animation(StringName(name));
	const double length = anim.is_valid() ? anim->get_length() : 0.0;
	if (p_ctx.dry_run) {
		Dictionary result;
		result["node"] = scene_detail::scene_path(node);
		result["animation"] = name;
		result["length"] = length;
		result["would_play"] = true;
		return ToolOutcome::success(result);
	}
	player->play(StringName(name));
	Dictionary result;
	result["node"] = scene_detail::scene_path(node);
	result["animation"] = name;
	result["length"] = length;
	result["played"] = true;
	result["playing"] = player->is_playing();
	return ToolOutcome::success(result);
}

ToolOutcome _tool_animation_seek(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	AnimationPlayer *player = nullptr;
	Node *node = nullptr;
	ToolOutcome failure;
	if (!_resolve_player(p_ctx, args, player, node, failure)) {
		return failure;
	}
	const double position = args["position"];
	String name = args.has("animation") ? String(args["animation"]) : String(player->get_current_animation());
	if (name.is_empty()) {
		Dictionary data;
		data["param"] = "animation";
		data["fix"] = String::utf8("没有正在播放的动画时，必须显式给 animation 名字");
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("没有当前动画可定位；请给 animation 参数"), data);
	}
	if (!player->has_animation(StringName(name))) {
		Dictionary data;
		data["animation"] = name;
		data["available"] = _animation_summaries(player);
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("AnimationPlayer 没有动画 \"%s\""), name), data);
	}
	const Ref<Animation> anim = player->get_animation(StringName(name));
	const double length = anim.is_valid() ? anim->get_length() : 0.0;
	if (position < 0.0 || (length > 0.0 && position > length)) {
		Dictionary data;
		data["param"] = "position";
		data["min"] = 0.0;
		data["max"] = length;
		data["got"] = position;
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				vformat(String::utf8("position 必须在 0..%f 之间（动画 \"%s\" 的长度）"), length, name), data);
	}
	if (p_ctx.dry_run) {
		Dictionary result;
		result["node"] = scene_detail::scene_path(node);
		result["animation"] = name;
		result["position"] = position;
		result["length"] = length;
		result["would_seek"] = true;
		return ToolOutcome::success(result);
	}
	// play() 会把播放器切到该动画；随后 seek 定位。两个动作都是运行状态，
	// 不进 UndoRedo（见文件头）。
	player->play(StringName(name));
	player->seek(position, true);
	Dictionary result;
	result["node"] = scene_detail::scene_path(node);
	result["animation"] = name;
	result["position"] = player->get_current_animation_position();
	result["length"] = length;
	result["playing"] = player->is_playing();
	result["seeked"] = true;
	return ToolOutcome::success(result);
}

ToolOutcome _tool_animation_stop(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	AnimationPlayer *player = nullptr;
	Node *node = nullptr;
	ToolOutcome failure;
	if (!_resolve_player(p_ctx, args, player, node, failure)) {
		return failure;
	}
	const bool keep_state = args.has("keep_state") ? bool(args["keep_state"]) : false;
	const String playing_name = String(player->get_current_animation());
	const double position_before = playing_name.is_empty() ? 0.0 : player->get_current_animation_position();
	if (p_ctx.dry_run) {
		Dictionary result;
		result["node"] = scene_detail::scene_path(node);
		result["animation"] = playing_name;
		result["playing"] = player->is_playing();
		result["keep_state"] = keep_state;
		result["would_stop"] = true;
		return ToolOutcome::success(result);
	}
	player->stop(keep_state);
	Dictionary result;
	result["node"] = scene_detail::scene_path(node);
	result["animation"] = String(player->get_current_animation());
	result["playing"] = player->is_playing();
	result["position"] = keep_state ? position_before : 0.0;
	result["keep_state"] = keep_state;
	result["stopped"] = true;
	return ToolOutcome::success(result);
}

ToolOutcome _tool_animation_queue(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	AnimationPlayer *player = nullptr;
	Node *node = nullptr;
	ToolOutcome failure;
	if (!_resolve_player(p_ctx, args, player, node, failure)) {
		return failure;
	}
	const bool clear = args.has("clear") ? bool(args["clear"]) : false;
	String name;
	if (!clear) {
		if (!args.has("animation")) {
			Dictionary data;
			data["param"] = "animation";
			data["fix"] = String::utf8("排队要给 animation；清空队列传 clear=true");
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("缺少 animation（或传 clear=true 清空队列）"), data);
		}
		name = String(args["animation"]);
		if (!player->has_animation(StringName(name))) {
			Dictionary data;
			data["animation"] = name;
			data["available"] = _animation_summaries(player);
			return ToolOutcome::failure(rpc::ErrorCode::NotFound,
					vformat(String::utf8("AnimationPlayer 没有动画 \"%s\""), name), data);
		}
	}
	if (p_ctx.dry_run) {
		Dictionary result;
		result["node"] = scene_detail::scene_path(node);
		result["queue"] = _queue_array(player);
		if (clear) {
			result["would_clear"] = true;
		} else {
			result["animation"] = name;
			result["would_queue"] = true;
		}
		return ToolOutcome::success(result);
	}
	if (clear) {
		player->clear_queue();
	} else {
		player->queue(StringName(name));
	}
	Dictionary result;
	result["node"] = scene_detail::scene_path(node);
	result["queue"] = _queue_array(player);
	result["queued"] = clear ? 0 : 1;
	if (!clear) {
		result["animation"] = name;
	}
	return ToolOutcome::success(result);
}

ToolOutcome _tool_animation_blend(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	AnimationPlayer *player = nullptr;
	Node *node = nullptr;
	ToolOutcome failure;
	if (!_resolve_player(p_ctx, args, player, node, failure)) {
		return failure;
	}
	const double time = args["time"];
	if (time < 0.0 || time > 10.0) {
		Dictionary data;
		data["param"] = "time";
		data["min"] = 0.0;
		data["max"] = 10.0;
		data["got"] = time;
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("time 必须在 0..10 秒之间"), data);
	}
	const bool has_from = args.has("from");
	const bool has_to = args.has("to");
	if (has_from != has_to) {
		Dictionary data;
		data["param"] = has_from ? "to" : "from";
		data["fix"] = String::utf8("要么同时给 from/to 设一对动画的混合时间，要么都不给设默认值");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("from 与 to 必须成对出现"), data);
	}
	const bool pair = has_from && has_to;
	String from;
	String to;
	double old_time = 0.0;
	if (pair) {
		from = String(args["from"]);
		to = String(args["to"]);
		for (const String &name : { from, to }) {
			if (!player->has_animation(StringName(name))) {
				Dictionary data;
				data["animation"] = name;
				data["available"] = _animation_summaries(player);
				return ToolOutcome::failure(rpc::ErrorCode::NotFound,
						vformat(String::utf8("AnimationPlayer 没有动画 \"%s\""), name), data);
			}
		}
		old_time = player->get_blend_time(StringName(from), StringName(to));
	} else {
		old_time = player->get_default_blend_time();
	}
	if (p_ctx.dry_run) {
		Dictionary result;
		result["node"] = scene_detail::scene_path(node);
		result["old_time"] = old_time;
		result["new_time"] = time;
		if (pair) {
			result["from"] = from;
			result["to"] = to;
		}
		result["would_set"] = true;
		return ToolOutcome::success(result);
	}
	if (pair) {
		player->set_blend_time(StringName(from), StringName(to), time);
	} else {
		player->set_default_blend_time(time);
	}
	Dictionary result;
	result["node"] = scene_detail::scene_path(node);
	result["old_time"] = old_time;
	if (pair) {
		result["from"] = from;
		result["to"] = to;
		result["new_time"] = player->get_blend_time(StringName(from), StringName(to));
	} else {
		result["new_time"] = player->get_default_blend_time();
	}
	result["changed"] = !Math::is_equal_approx(old_time, time);
	return ToolOutcome::success(result);
}

const ParamSpec kAnimationListParams[] = {
	{ "node", "path", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"AnimationPlayer 的逻辑路径，如 /root/Main/Player" },
};

const ParamSpec kAnimationPlayParams[] = {
	{ "node", "path", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"AnimationPlayer 的逻辑路径" },
	{ "animation", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"要播放的动画名（animation.list 返回值里的 name）" },
};

const ParamSpec kAnimationSeekParams[] = {
	{ "node", "path", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"AnimationPlayer 的逻辑路径" },
	{ "position", "float", true, dv_none(), 0, INT64_MAX, false, nullptr,
			"目标时间（秒），必须在动画长度内" },
	{ "animation", "string", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"动画名；省略时用当前动画" },
};

const ParamSpec kAnimationStopParams[] = {
	{ "node", "path", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"AnimationPlayer 的逻辑路径" },
	{ "keep_state", "bool", false, dv_bool(false), INT64_MIN, INT64_MAX, false, nullptr,
			"true = 停止但保留当前姿态；false = 复位到初始姿态" },
};

const ParamSpec kAnimationQueueParams[] = {
	{ "node", "path", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"AnimationPlayer 的逻辑路径" },
	{ "animation", "string", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"要排到队尾的动画名；clear=true 时可省略" },
	{ "clear", "bool", false, dv_bool(false), INT64_MIN, INT64_MAX, false, nullptr,
			"true = 清空播放队列（忽略 animation）" },
};

const ParamSpec kAnimationBlendParams[] = {
	{ "node", "path", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"AnimationPlayer 的逻辑路径" },
	{ "time", "float", true, dv_none(), 0, 10, false, nullptr,
			"混合时间（秒），0..10" },
	{ "from", "string", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"源动画名；与 to 成对出现时设这一对的混合时间" },
	{ "to", "string", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"目标动画名；与 from 成对出现" },
};

const ToolDef kAnimationTools[] = {
	{ "animation.list", "animation", "scene.read",
			"列出一个 AnimationPlayer 的全部动画名、长度、循环标记，以及当前动画、播放状态与队列",
			"T1", false, false, false, kAnimationListParams, 1, &_tool_animation_list },
	{ "animation.play", "animation", "scene.write",
			"播放指定动画（运行状态，不进撤销栈）。失败时回可用动画名",
			"T2", false, true, false, kAnimationPlayParams, 2, &_tool_animation_play },
	{ "animation.seek", "animation", "scene.write",
			"把动画定位到指定秒数（会先切到该动画；运行状态，不进撤销栈）",
			"T2", false, true, false, kAnimationSeekParams, 3, &_tool_animation_seek },
	{ "animation.stop", "animation", "scene.write",
			"停止播放（可保留当前姿态；运行状态，不进撤销栈）",
			"T2", false, true, false, kAnimationStopParams, 2, &_tool_animation_stop },
	{ "animation.queue", "animation", "scene.write",
			"把动画排到播放队列尾部，或清空队列（运行状态，不进撤销栈）",
			"T2", false, true, false, kAnimationQueueParams, 3, &_tool_animation_queue },
	{ "animation.blend", "animation", "scene.write",
			"设置默认混合时间，或一对动画之间的混合时间（运行状态，不进撤销栈）",
			"T2", false, true, false, kAnimationBlendParams, 4, &_tool_animation_blend },
};

} // namespace

void register_animation_tools(ToolRegistry &r_registry) {
	for (const ToolDef &def : kAnimationTools) {
		r_registry.add(def);
	}
}

} // namespace agenthost
