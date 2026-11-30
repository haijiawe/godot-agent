/**************************************************************************/
/*  animation_tools.cpp                                                   */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/

// animation.*：动画播放器的最小闭环——列、播、定位。
//
// 能力位复用 scene.read / scene.write，不新增能力位：这些工具读/改的是
// 当前场景里 AnimationPlayer 的状态。play/seek/stop/queue/blend 会拍一份
// before 快照登记 UndoRedo（P9 补）：agent 试播之后用户按 Ctrl+Z 能回到调用
// 前的动画/位置/播放状态。没有撤销栈的进程（游戏模式）自动降级为直接执行，
// 回包 undo_recorded=false、undo_seq=0。

#include "tools/builtin/scene/scene_internal.h"
#include "undo/undo_seam.h"

#include "scene/animation/animation_player.h"
#include "scene/resources/animation.h"
#include "scene/resources/animation_library.h"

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

// 播放状态撤销的前向声明；定义放在 undo 辅助函数区（文件中部）。
struct PlaybackState {
	String current;
	double position = 0.0;
	bool playing = false;
};

PlaybackState _capture_playback(AnimationPlayer *p_player);
bool _begin_playback_action(ToolContext &p_ctx, const String &p_action, bool &r_recorded, ToolOutcome &r_failure);
bool _stage_playback_do(ToolContext &p_ctx, bool p_recorded, AnimationPlayer *p_player,
		const StringName &p_method, const Vector<Variant> &p_args, ToolOutcome &r_failure);
bool _stage_playback_restore(ToolContext &p_ctx, AnimationPlayer *p_player,
		const PlaybackState &p_state, ToolOutcome &r_failure);
bool _commit_playback_action(ToolContext &p_ctx, bool p_recorded, ToolOutcome &r_failure);
String _anim_action(const String &p_what);
int64_t _animation_undo_seq(ToolContext &p_ctx);
bool _stage_animation_call(ToolContext &p_ctx, UndoOp p_side, Object *p_object,
		const StringName &p_method, const Vector<Variant> &p_args, ToolOutcome &r_failure);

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
		result["would_record_undo"] = p_ctx.undo != nullptr && p_ctx.undo->is_available();
		return ToolOutcome::success(result);
	}
	const PlaybackState before = _capture_playback(player);
	bool recorded = false;
	if (!_begin_playback_action(p_ctx, _anim_action(vformat(String::utf8("播放动画 %s"), name)),
			recorded, failure)) {
		return failure;
	}
	Vector<Variant> play_args;
	play_args.push_back(StringName(name));
	if (recorded) {
		if (!_stage_playback_do(p_ctx, recorded, player, SNAME("play"), play_args, failure) ||
				!_stage_playback_restore(p_ctx, player, before, failure) ||
				!_commit_playback_action(p_ctx, recorded, failure)) {
			if (recorded && p_ctx.undo->has_open_transaction()) {
				p_ctx.undo->abort();
			}
			return failure;
		}
	} else {
		player->play(StringName(name));
	}
	Dictionary result;
	result["node"] = scene_detail::scene_path(node);
	result["animation"] = name;
	result["length"] = length;
	result["played"] = true;
	result["playing"] = player->is_playing();
	result["undo_recorded"] = recorded;
	result["undo_seq"] = _animation_undo_seq(p_ctx);
	ToolOutcome outcome = ToolOutcome::success(result);
	outcome.undo_seq = _animation_undo_seq(p_ctx);
	return outcome;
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
		result["would_record_undo"] = p_ctx.undo != nullptr && p_ctx.undo->is_available();
		return ToolOutcome::success(result);
	}
	const PlaybackState before = _capture_playback(player);
	bool recorded = false;
	if (!_begin_playback_action(p_ctx, _anim_action(vformat(String::utf8("定位动画 %s"), name)),
			recorded, failure)) {
		return failure;
	}
	if (recorded) {
		Vector<Variant> play_args;
		play_args.push_back(StringName(name));
		Vector<Variant> seek_args;
		seek_args.push_back(position);
		seek_args.push_back(true);
		if (!_stage_playback_do(p_ctx, recorded, player, SNAME("play"), play_args, failure) ||
				!_stage_playback_do(p_ctx, recorded, player, SNAME("seek"), seek_args, failure) ||
				!_stage_playback_restore(p_ctx, player, before, failure) ||
				!_commit_playback_action(p_ctx, recorded, failure)) {
			if (p_ctx.undo->has_open_transaction()) {
				p_ctx.undo->abort();
			}
			return failure;
		}
	} else {
		player->play(StringName(name));
		player->seek(position, true);
	}
	Dictionary result;
	result["node"] = scene_detail::scene_path(node);
	result["animation"] = name;
	result["position"] = player->get_current_animation_position();
	result["length"] = length;
	result["playing"] = player->is_playing();
	result["seeked"] = true;
	result["undo_recorded"] = recorded;
	result["undo_seq"] = _animation_undo_seq(p_ctx);
	ToolOutcome outcome = ToolOutcome::success(result);
	outcome.undo_seq = _animation_undo_seq(p_ctx);
	return outcome;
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
		result["would_record_undo"] = p_ctx.undo != nullptr && p_ctx.undo->is_available();
		return ToolOutcome::success(result);
	}
	const PlaybackState before = _capture_playback(player);
	bool recorded = false;
	if (!_begin_playback_action(p_ctx, _anim_action(String::utf8("停止动画")), recorded, failure)) {
		return failure;
	}
	Vector<Variant> stop_args;
	stop_args.push_back(keep_state);
	if (recorded) {
		if (!_stage_playback_do(p_ctx, recorded, player, SNAME("stop"), stop_args, failure) ||
				!_stage_playback_restore(p_ctx, player, before, failure) ||
				!_commit_playback_action(p_ctx, recorded, failure)) {
			if (p_ctx.undo->has_open_transaction()) {
				p_ctx.undo->abort();
			}
			return failure;
		}
	} else {
		player->stop(keep_state);
	}
	Dictionary result;
	result["node"] = scene_detail::scene_path(node);
	result["animation"] = String(player->get_current_animation());
	result["playing"] = player->is_playing();
	result["position"] = keep_state ? position_before : 0.0;
	result["keep_state"] = keep_state;
	result["stopped"] = true;
	result["undo_recorded"] = recorded;
	result["undo_seq"] = _animation_undo_seq(p_ctx);
	ToolOutcome outcome = ToolOutcome::success(result);
	outcome.undo_seq = _animation_undo_seq(p_ctx);
	return outcome;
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
		result["would_record_undo"] = p_ctx.undo != nullptr && p_ctx.undo->is_available();
		return ToolOutcome::success(result);
	}
	const TypedArray<StringName> old_queue = player->get_queue();
	bool recorded = false;
	if (!_begin_playback_action(p_ctx, _anim_action(String::utf8("修改动画播放队列")), recorded, failure)) {
		return failure;
	}
	Vector<Variant> no_args;
	if (recorded) {
		if (clear) {
			if (!_stage_playback_do(p_ctx, recorded, player, SNAME("clear_queue"), no_args, failure)) {
				p_ctx.undo->abort();
				return failure;
			}
		} else {
			Vector<Variant> queue_args;
			queue_args.push_back(StringName(name));
			if (!_stage_playback_do(p_ctx, recorded, player, SNAME("queue"), queue_args, failure)) {
				p_ctx.undo->abort();
				return failure;
			}
		}
		if (!_stage_animation_call(p_ctx, UndoOp::Undo, player, SNAME("clear_queue"), no_args, failure)) {
			p_ctx.undo->abort();
			return failure;
		}
		for (int i = 0; i < old_queue.size(); i++) {
			Vector<Variant> queue_args;
			queue_args.push_back(old_queue[i]);
			if (!_stage_animation_call(p_ctx, UndoOp::Undo, player, SNAME("queue"), queue_args, failure)) {
				p_ctx.undo->abort();
				return failure;
			}
		}
		if (!_commit_playback_action(p_ctx, recorded, failure)) {
			return failure;
		}
	} else if (clear) {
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
	result["undo_recorded"] = recorded;
	result["undo_seq"] = _animation_undo_seq(p_ctx);
	ToolOutcome outcome = ToolOutcome::success(result);
	outcome.undo_seq = _animation_undo_seq(p_ctx);
	return outcome;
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
		result["would_record_undo"] = p_ctx.undo != nullptr && p_ctx.undo->is_available();
		return ToolOutcome::success(result);
	}
	bool recorded = false;
	if (!_begin_playback_action(p_ctx, _anim_action(String::utf8("设置动画混合时间")), recorded, failure)) {
		return failure;
	}
	Vector<Variant> set_args;
	if (pair) {
		set_args.push_back(StringName(from));
		set_args.push_back(StringName(to));
		set_args.push_back(time);
	} else {
		set_args.push_back(time);
	}
	const StringName method = pair ? SNAME("set_blend_time") : SNAME("set_default_blend_time");
	if (recorded) {
		if (!_stage_playback_do(p_ctx, recorded, player, method, set_args, failure)) {
			p_ctx.undo->abort();
			return failure;
		}
		Vector<Variant> undo_args;
		if (pair) {
			undo_args.push_back(StringName(from));
			undo_args.push_back(StringName(to));
			undo_args.push_back(old_time);
		} else {
			undo_args.push_back(old_time);
		}
		if (!_stage_animation_call(p_ctx, UndoOp::Undo, player, method, undo_args, failure)) {
			p_ctx.undo->abort();
			return failure;
		}
		if (!_commit_playback_action(p_ctx, recorded, failure)) {
			return failure;
		}
	} else if (pair) {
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
	result["undo_recorded"] = recorded;
	result["undo_seq"] = _animation_undo_seq(p_ctx);
	ToolOutcome outcome = ToolOutcome::success(result);
	outcome.undo_seq = _animation_undo_seq(p_ctx);
	return outcome;
}

// ---------------------------------------------------------------------------
// 关键帧编辑（T2，进 UndoRedo）
//
// 为什么整段 Animation 复制后再替换，而不是逐条登记 track_insert_key：
// Animation 的关键帧是有序数组，插入/删除会移动后续下标；如果 undo 只记
// "删掉第 N 帧"，redo 时 N 已经指向别的帧，撤销链会把动画改坏。复制整段
// 资源（duplicate(true)）作为 before/after，Do 用 after、Undo 用 before，
// 一次替换就是原子的，keyframe/curve/track 的所有细节都原样恢复。
//
// 代价是资源实例被替换：正在播放的 AnimationPlayer 会重新取一次动画。
// 这在编辑器里是可接受的（用户按 Ctrl+Z 本来就会让画面回退），比"撤销后
// 关键帧错位"好得多。
// ---------------------------------------------------------------------------

constexpr const char *kAnimationActionPrefix = "[agent] ";

String _anim_action(const String &p_what) {
	return String(kAnimationActionPrefix) + p_what;
}

rpc::ErrorCode _anim_undo_code(Error p_error) {
	switch (p_error) {
		case ERR_UNAVAILABLE:
			return rpc::ErrorCode::CapabilityDenied;
		case ERR_UNCONFIGURED:
			return rpc::ErrorCode::PreconditionFailed;
		case ERR_BUSY:
			return rpc::ErrorCode::Busy;
		case ERR_INVALID_PARAMETER:
			return rpc::ErrorCode::InvalidParams;
		case ERR_DOES_NOT_EXIST:
			return rpc::ErrorCode::StaleHandle;
		default:
			return rpc::ErrorCode::InternalError;
	}
}

bool _begin_animation_action(ToolContext &p_ctx, const String &p_action, ToolOutcome &r_failure) {
	if (p_ctx.undo == nullptr || !p_ctx.undo->is_available()) {
		r_failure = ToolOutcome::failure(rpc::ErrorCode::CapabilityDenied,
				String::utf8("这个进程没有可用的撤销栈（模板构建或编辑器未初始化），动画编辑不可用"));
		return false;
	}
	if (p_ctx.undo->has_open_transaction()) {
		r_failure = ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("上一个写操作的事务还没结束（commit 或 abort），请稍后重试"));
		return false;
	}
	const UndoOutcome begin = p_ctx.undo->begin(p_action);
	if (!begin.ok()) {
		r_failure = ToolOutcome::failure(_anim_undo_code(begin.error), begin.detail);
		return false;
	}
	return true;
}

bool _stage_animation_call(ToolContext &p_ctx, UndoOp p_side, Object *p_object,
		const StringName &p_method, const Vector<Variant> &p_args, ToolOutcome &r_failure) {
	const UndoOutcome staged = p_ctx.undo->add_call(p_side, p_object, p_method, p_args);
	if (!staged.ok()) {
		r_failure = ToolOutcome::failure(_anim_undo_code(staged.error), staged.detail);
		return false;
	}
	return true;
}

int64_t _animation_undo_seq(ToolContext &p_ctx) {
	if (p_ctx.undo == nullptr || p_ctx.dry_run) {
		return 0;
	}
	return int64_t(p_ctx.undo->get_stats().get("commit", 0));
}

// ---------------------------------------------------------------------------
// 播放状态也可撤销（P9 补）
//
// 早先 play/seek/stop/queue/blend 全用 undo=false，理由是"播放位置不是场景
// 文档"。但 agent 在编辑器里调完一段动画后，用户按 Ctrl+Z 期望回到调用前的
// 那一帧；状态不能撤销会让"试播 → 不满意 → 撤销"断链。这里把 before 状态
// 拍成快照，Do 登记目标动作，Undo 登记恢复快照。
//
// 没有撤销栈（游戏进程、模板构建）时降级为"直接执行、undo_seq=0"，而不是
// 让这些工具在游戏里消失——它们本来就是运行期工具。
// ---------------------------------------------------------------------------
PlaybackState _capture_playback(AnimationPlayer *p_player) {
	PlaybackState state;
	state.current = String(p_player->get_current_animation());
	state.position = state.current.is_empty() ? 0.0 : p_player->get_current_animation_position();
	state.playing = p_player->is_playing();
	return state;
}

bool _stage_playback_restore(ToolContext &p_ctx, AnimationPlayer *p_player,
		const PlaybackState &p_state, ToolOutcome &r_failure) {
	Vector<Variant> no_args;
	Vector<Variant> stop_keep;
	stop_keep.push_back(true);
	if (p_state.current.is_empty()) {
		return _stage_animation_call(p_ctx, UndoOp::Undo, p_player, SNAME("stop"), no_args, r_failure);
	}
	Vector<Variant> play_args;
	play_args.push_back(StringName(p_state.current));
	if (!_stage_animation_call(p_ctx, UndoOp::Undo, p_player, SNAME("play"), play_args, r_failure)) {
		return false;
	}
	Vector<Variant> seek_args;
	seek_args.push_back(p_state.position);
	seek_args.push_back(true);
	if (!_stage_animation_call(p_ctx, UndoOp::Undo, p_player, SNAME("seek"), seek_args, r_failure)) {
		return false;
	}
	if (!p_state.playing) {
		if (!_stage_animation_call(p_ctx, UndoOp::Undo, p_player, SNAME("stop"), stop_keep, r_failure)) {
			return false;
		}
	}
	return true;
}

bool _begin_playback_action(ToolContext &p_ctx, const String &p_action,
		bool &r_recorded, ToolOutcome &r_failure) {
	r_recorded = false;
	if (p_ctx.undo == nullptr || !p_ctx.undo->is_available()) {
		return true; // 降级：直接执行，不记录撤销。
	}
	if (p_ctx.undo->has_open_transaction()) {
		r_failure = ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("上一个写操作的事务还没结束（commit 或 abort），请稍后重试"));
		return false;
	}
	const UndoOutcome begin = p_ctx.undo->begin(p_action);
	if (!begin.ok()) {
		r_failure = ToolOutcome::failure(_anim_undo_code(begin.error), begin.detail);
		return false;
	}
	r_recorded = true;
	return true;
}

bool _stage_playback_do(ToolContext &p_ctx, bool p_recorded, AnimationPlayer *p_player,
		const StringName &p_method, const Vector<Variant> &p_args, ToolOutcome &r_failure) {
	if (!p_recorded) {
		return true;
	}
	return _stage_animation_call(p_ctx, UndoOp::Do, p_player, p_method, p_args, r_failure);
}

bool _commit_playback_action(ToolContext &p_ctx, bool p_recorded, ToolOutcome &r_failure) {
	if (!p_recorded) {
		return true;
	}
	const UndoOutcome committed = p_ctx.undo->commit(true);
	if (!committed.ok()) {
		p_ctx.undo->abort();
		r_failure = ToolOutcome::failure(_anim_undo_code(committed.error), committed.detail);
		return false;
	}
	return true;
}

Ref<Animation> _duplicate_animation(const Ref<Animation> &p_animation) {
	if (p_animation.is_null()) {
		return Ref<Animation>();
	}
	const Ref<Resource> duplicated = p_animation->duplicate(true);
	return Ref<Animation>(Object::cast_to<Animation>(duplicated.ptr()));
}

// 用 before/after 两份动画做一次原子替换。p_before 为空 = 新建动画。
bool _apply_animation_replace(ToolContext &p_ctx, AnimationPlayer *p_player,
		const Ref<AnimationLibrary> &p_library, bool p_created_library, const String &p_name,
		const Ref<Animation> &p_before, const Ref<Animation> &p_after, const String &p_action,
		Dictionary &r_result, ToolOutcome &r_failure, int64_t &r_undo_seq) {
	if (!_begin_animation_action(p_ctx, p_action, r_failure)) {
		return false;
	}

	Vector<Variant> library_name;
	library_name.push_back(StringName());

	Vector<Variant> name_arg;
	name_arg.push_back(StringName(p_name));

	Vector<Variant> add_library_args;
	add_library_args.push_back(StringName());
	add_library_args.push_back(p_library);

	Vector<Variant> add_before_args;
	add_before_args.push_back(StringName(p_name));
	add_before_args.push_back(p_before);

	Vector<Variant> add_after_args;
	add_after_args.push_back(StringName(p_name));
	add_after_args.push_back(p_after);

	// Do：先把库挂上（如果本次新建），再替换成 after。
	if (p_created_library && !_stage_animation_call(p_ctx, UndoOp::Do, p_player,
			SNAME("add_animation_library"), add_library_args, r_failure)) {
		p_ctx.undo->abort();
		return false;
	}
	if (p_before.is_valid() && !_stage_animation_call(p_ctx, UndoOp::Do, p_library.ptr(),
			SNAME("remove_animation"), name_arg, r_failure)) {
		p_ctx.undo->abort();
		return false;
	}
	if (!_stage_animation_call(p_ctx, UndoOp::Do, p_library.ptr(),
			SNAME("add_animation"), add_after_args, r_failure)) {
		p_ctx.undo->abort();
		return false;
	}

	// Undo：反向——删掉 after、放回 before、最后摘掉本次新建的库。
	if (!_stage_animation_call(p_ctx, UndoOp::Undo, p_library.ptr(),
			SNAME("remove_animation"), name_arg, r_failure)) {
		p_ctx.undo->abort();
		return false;
	}
	if (p_before.is_valid() && !_stage_animation_call(p_ctx, UndoOp::Undo, p_library.ptr(),
			SNAME("add_animation"), add_before_args, r_failure)) {
		p_ctx.undo->abort();
		return false;
	}
	if (p_created_library && !_stage_animation_call(p_ctx, UndoOp::Undo, p_player,
			SNAME("remove_animation_library"), library_name, r_failure)) {
		p_ctx.undo->abort();
		return false;
	}

	const UndoOutcome committed = p_ctx.undo->commit(true);
	if (!committed.ok()) {
		p_ctx.undo->abort();
		r_failure = ToolOutcome::failure(_anim_undo_code(committed.error), committed.detail);
		return false;
	}
	r_result["undo_seq"] = _animation_undo_seq(p_ctx);
	r_undo_seq = _animation_undo_seq(p_ctx);
	return true;
}

bool _resolve_animation(AnimationPlayer *p_player, const String &p_name,
		Ref<Animation> &r_animation, Ref<AnimationLibrary> &r_library, ToolOutcome &r_failure) {
	if (!p_player->has_animation(StringName(p_name))) {
		Dictionary data;
		data["animation"] = p_name;
		data["available"] = _animation_summaries(p_player);
		r_failure = ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("AnimationPlayer 没有动画 \"%s\""), p_name), data);
		return false;
	}
	r_animation = p_player->get_animation(StringName(p_name));
	if (r_animation.is_null()) {
		r_failure = ToolOutcome::failure(rpc::ErrorCode::InternalError,
				vformat(String::utf8("动画 \"%s\" 存在但取不到资源"), p_name));
		return false;
	}
	r_library = p_player->get_animation_library(StringName());
	if (r_library.is_null()) {
		r_failure = ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("这个 AnimationPlayer 没有默认动画库（空名字库），无法替换动画"));
		return false;
	}
	return true;
}

const char *_track_type_name(Animation::TrackType p_type) {
	switch (p_type) {
		case Animation::TYPE_VALUE:
			return "value";
		case Animation::TYPE_POSITION_3D:
			return "position_3d";
		case Animation::TYPE_ROTATION_3D:
			return "rotation_3d";
		case Animation::TYPE_SCALE_3D:
			return "scale_3d";
		case Animation::TYPE_BLEND_SHAPE:
			return "blend_shape";
		case Animation::TYPE_METHOD:
			return "method";
		case Animation::TYPE_BEZIER:
			return "bezier";
		case Animation::TYPE_AUDIO:
			return "audio";
		case Animation::TYPE_ANIMATION:
			return "animation";
	}
	return "value";
}

bool _track_type_from_string(const String &p_type, Animation::TrackType &r_type) {
	const String type = p_type.strip_edges().to_lower();
	if (type == "value") {
		r_type = Animation::TYPE_VALUE;
	} else if (type == "position_3d" || type == "position") {
		r_type = Animation::TYPE_POSITION_3D;
	} else if (type == "rotation_3d" || type == "rotation") {
		r_type = Animation::TYPE_ROTATION_3D;
	} else if (type == "scale_3d" || type == "scale") {
		r_type = Animation::TYPE_SCALE_3D;
	} else if (type == "blend_shape") {
		r_type = Animation::TYPE_BLEND_SHAPE;
	} else if (type == "method") {
		r_type = Animation::TYPE_METHOD;
	} else if (type == "bezier") {
		r_type = Animation::TYPE_BEZIER;
	} else if (type == "audio") {
		r_type = Animation::TYPE_AUDIO;
	} else if (type == "animation") {
		r_type = Animation::TYPE_ANIMATION;
	} else {
		return false;
	}
	return true;
}

bool _interpolation_from_string(const String &p_name, Animation::InterpolationType &r_type) {
	const String name = p_name.strip_edges().to_lower();
	if (name == "nearest") {
		r_type = Animation::INTERPOLATION_NEAREST;
	} else if (name == "linear") {
		r_type = Animation::INTERPOLATION_LINEAR;
	} else if (name == "cubic") {
		r_type = Animation::INTERPOLATION_CUBIC;
	} else {
		return false;
	}
	return true;
}

bool _parse_float_list(const String &p_text, int p_count, Vector<double> &r_values, String &r_error) {
	String normalized = p_text.strip_edges();
	normalized = normalized.replace("(", "").replace(")", "").replace("[", "").replace("]", "");
	normalized = normalized.replace(" ", "");
	const Vector<String> parts = normalized.split(",");
	if (parts.size() != p_count) {
		r_error = vformat(String::utf8("需要 %d 个用逗号分隔的数字，收到 %d 个"), p_count, int(parts.size()));
		return false;
	}
	r_values.clear();
	for (const String &part : parts) {
		if (!part.is_valid_float()) {
			r_error = vformat(String::utf8("\"%s\" 不是数字"), part);
			return false;
		}
		r_values.push_back(part.to_float());
	}
	return true;
}

// 把文本按 value_type 解析成关键帧值，并按轨道类型做最后一道类型校验。
// value_type=auto 时按轨道类型推断：位置/缩放=vector3、旋转=quaternion、
// 混合形状/bezier=float、method=json、animation=string，其余走通用 auto。
bool _parse_keyframe_value(const String &p_text, const String &p_value_type,
		Animation::TrackType p_track_type, Variant &r_value, String &r_error) {
	String type = p_value_type.strip_edges().to_lower();
	if (type == "auto") {
		switch (p_track_type) {
			case Animation::TYPE_POSITION_3D:
			case Animation::TYPE_SCALE_3D:
				type = "vector3";
				break;
			case Animation::TYPE_ROTATION_3D:
				type = "quaternion";
				break;
			case Animation::TYPE_BLEND_SHAPE:
			case Animation::TYPE_BEZIER:
				type = "float";
				break;
			case Animation::TYPE_METHOD:
				type = "json";
				break;
			case Animation::TYPE_ANIMATION:
				type = "string";
				break;
			case Animation::TYPE_AUDIO:
				r_error = String::utf8("audio 轨道的关键帧值是资源，当前不支持用文本写入");
				return false;
			default:
				type = "auto";
				break;
		}
	}

	if (type == "vector2" || type == "vector3" || type == "color" || type == "quaternion") {
		Vector<double> values;
		const int count = type == "vector2" ? 2 : (type == "vector3" ? 3 : 4);
		if (!_parse_float_list(p_text, count, values, r_error)) {
			return false;
		}
		if (type == "vector2") {
			r_value = Vector2(values[0], values[1]);
		} else if (type == "vector3") {
			r_value = Vector3(values[0], values[1], values[2]);
		} else if (type == "color") {
			r_value = Color(values[0], values[1], values[2], values[3]);
		} else {
			r_value = Quaternion(values[0], values[1], values[2], values[3]);
		}
	} else {
		if (!scene_detail::parse_value_text(p_text, type, r_value, r_error)) {
			return false;
		}
	}

	switch (p_track_type) {
		case Animation::TYPE_POSITION_3D:
		case Animation::TYPE_SCALE_3D:
			if (r_value.get_type() != Variant::VECTOR3) {
				r_error = String::utf8("position_3d/scale_3d 轨道需要 Vector3（如 \"1,2,3\" 或 value_type=vector3）");
				return false;
			}
			break;
		case Animation::TYPE_ROTATION_3D:
			if (r_value.get_type() != Variant::QUATERNION) {
				r_error = String::utf8("rotation_3d 轨道需要 Quaternion（x,y,z,w 或 value_type=quaternion）");
				return false;
			}
			break;
		case Animation::TYPE_BLEND_SHAPE:
		case Animation::TYPE_BEZIER:
			if (r_value.get_type() != Variant::FLOAT && r_value.get_type() != Variant::INT) {
				r_error = String::utf8("blend_shape/bezier 轨道需要数字");
				return false;
			}
			r_value = double(r_value);
			break;
		case Animation::TYPE_METHOD:
			if (r_value.get_type() != Variant::DICTIONARY) {
				r_error = String::utf8("method 轨道需要 JSON 对象，形如 {\"method\":\"foo\",\"args\":[]}");
				return false;
			}
			break;
		case Animation::TYPE_ANIMATION:
			if (r_value.get_type() != Variant::STRING && r_value.get_type() != Variant::STRING_NAME) {
				r_error = String::utf8("animation 轨道需要动画名字符串");
				return false;
			}
			r_value = StringName(String(r_value));
			break;
		default:
			break;
	}
	return true;
}

ToolOutcome _tool_animation_clip_create(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	AnimationPlayer *player = nullptr;
	Node *node = nullptr;
	ToolOutcome failure;
	if (!_resolve_player(p_ctx, args, player, node, failure)) {
		return failure;
	}
	const String name = String(args["name"]).strip_edges();
	if (name.is_empty()) {
		Dictionary data;
		data["param"] = "name";
		data["fix"] = String::utf8("name 是新动画名，例如 \"Idle\" 或 \"MoveLeft\"");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("name 不能为空"), data);
	}
	const double length = args.has("length") ? double(args["length"]) : 1.0;
	if (length <= 0.0 || length > 3600.0) {
		Dictionary data;
		data["param"] = "length";
		data["min"] = 0.001;
		data["max"] = 3600.0;
		data["got"] = length;
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("length 必须在 0..3600 秒之间"), data);
	}
	const bool overwrite = args.has("overwrite") ? bool(args["overwrite"]) : false;
	const bool loop = args.has("loop") ? bool(args["loop"]) : false;
	const bool exists = player->has_animation(StringName(name));
	if (exists && !overwrite) {
		Dictionary data;
		data["animation"] = name;
		data["fix"] = String::utf8("换一个名字，或显式给 overwrite=true 覆盖已有动画");
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				vformat(String::utf8("AnimationPlayer 已经有动画 \"%s\""), name), data);
	}

	if (p_ctx.dry_run) {
		Dictionary result;
		result["node"] = scene_detail::scene_path(node);
		result["animation"] = name;
		result["length"] = length;
		result["loop"] = loop;
		result["overwritten"] = exists;
		result["would_create"] = true;
		return ToolOutcome::success(result);
	}

	Ref<Animation> before = exists ? player->get_animation(StringName(name)) : Ref<Animation>();
	Ref<Animation> after;
	after.instantiate();
	after->set_length(length);
	after->set_loop_mode(loop ? Animation::LOOP_LINEAR : Animation::LOOP_NONE);

	bool created_library = false;
	Ref<AnimationLibrary> library = player->get_animation_library(StringName());
	if (library.is_null()) {
		library.instantiate();
		created_library = true;
	}

	Dictionary result;
	result["node"] = scene_detail::scene_path(node);
	result["animation"] = name;
	result["length"] = length;
	result["loop"] = loop;
	result["overwritten"] = exists;
	result["created_library"] = created_library;
	const String action = _anim_action(vformat(String::utf8("%s动画 %s"), exists ? String::utf8("覆盖") : String::utf8("新建"), name));
	int64_t undo_seq = 0;
	if (!_apply_animation_replace(p_ctx, player, library, created_library, name, before, after, action, result, failure, undo_seq)) {
		return failure;
	}
	result["created"] = true;
	ToolOutcome outcome = ToolOutcome::success(result);
	outcome.undo_seq = undo_seq;
	return outcome;
}

ToolOutcome _tool_animation_track_add(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	AnimationPlayer *player = nullptr;
	Node *node = nullptr;
	ToolOutcome failure;
	if (!_resolve_player(p_ctx, args, player, node, failure)) {
		return failure;
	}
	const String animation_name = args["animation"];
	Ref<Animation> animation;
	Ref<AnimationLibrary> library;
	if (!_resolve_animation(player, animation_name, animation, library, failure)) {
		return failure;
	}
	Animation::TrackType track_type;
	if (!_track_type_from_string(args["type"], track_type)) {
		Dictionary data;
		data["param"] = "type";
		data["got"] = args["type"];
		data["fix"] = String::utf8("type 取 value/position_3d/rotation_3d/scale_3d/blend_shape/method/bezier/animation");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				vformat(String::utf8("未知的轨道类型 \"%s\""), String(args["type"])), data);
	}
	const int at_position = args.has("at_position") ? int(args["at_position"]) : -1;
	if (at_position < -1 || at_position > animation->get_track_count()) {
		Dictionary data;
		data["param"] = "at_position";
		data["min"] = -1;
		data["max"] = animation->get_track_count();
		data["got"] = at_position;
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("at_position 必须在 -1..track_count 之间"), data);
	}
	const String path = args.has("path") ? String(args["path"]) : String();
	Animation::InterpolationType interpolation = Animation::INTERPOLATION_LINEAR;
	if (args.has("interpolation") && !_interpolation_from_string(args["interpolation"], interpolation)) {
		Dictionary data;
		data["param"] = "interpolation";
		data["fix"] = String::utf8("interpolation 取 \"nearest\"/\"linear\"/\"cubic\"");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("interpolation 只能是 nearest/linear/cubic"), data);
	}

	if (p_ctx.dry_run) {
		Dictionary result;
		result["node"] = scene_detail::scene_path(node);
		result["animation"] = animation_name;
		result["track"] = at_position == -1 ? animation->get_track_count() : at_position;
		result["type"] = _track_type_name(track_type);
		result["path"] = path;
		result["would_add"] = true;
		return ToolOutcome::success(result);
	}

	const Ref<Animation> before = _duplicate_animation(animation);
	Ref<Animation> after = _duplicate_animation(animation);
	const int track = after->add_track(track_type, at_position);
	if (!path.is_empty()) {
		after->track_set_path(track, NodePath(path));
	}
	after->track_set_interpolation_type(track, interpolation);

	Dictionary result;
	result["node"] = scene_detail::scene_path(node);
	result["animation"] = animation_name;
	result["track"] = track;
	result["type"] = _track_type_name(track_type);
	result["path"] = path;
	const String action = _anim_action(vformat(String::utf8("给动画 %s 加轨道"), animation_name));
	int64_t undo_seq = 0;
	if (!_apply_animation_replace(p_ctx, player, library, false, animation_name, before, after, action, result, failure, undo_seq)) {
		return failure;
	}
	result["added"] = true;
	ToolOutcome outcome = ToolOutcome::success(result);
	outcome.undo_seq = undo_seq;
	return outcome;
}

ToolOutcome _tool_animation_keyframe_list(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	AnimationPlayer *player = nullptr;
	Node *node = nullptr;
	ToolOutcome failure;
	if (!_resolve_player(p_ctx, args, player, node, failure)) {
		return failure;
	}
	const String animation_name = args["animation"];
	Ref<Animation> animation;
	Ref<AnimationLibrary> library;
	if (!_resolve_animation(player, animation_name, animation, library, failure)) {
		return failure;
	}
	const int only_track = args.has("track") ? int(args["track"]) : -1;
	if (only_track < -1 || only_track >= animation->get_track_count()) {
		Dictionary data;
		data["param"] = "track";
		data["min"] = -1;
		data["max"] = animation->get_track_count() - 1;
		data["got"] = only_track;
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("track 超出范围"), data);
	}
	const int limit = args.has("limit") ? int(args["limit"]) : 512;
	Array tracks;
	int total_keys = 0;
	bool truncated = false;
	for (int t = 0; t < animation->get_track_count(); t++) {
		if (only_track >= 0 && t != only_track) {
			continue;
		}
		Dictionary track;
		track["index"] = t;
		track["type"] = _track_type_name(animation->track_get_type(t));
		track["path"] = String(animation->track_get_path(t));
		const int key_count = animation->track_get_key_count(t);
		total_keys += key_count;
		Array keys;
		for (int k = 0; k < key_count; k++) {
			if (int(keys.size()) >= limit) {
				truncated = true;
				break;
			}
			Dictionary key;
			key["index"] = k;
			key["time"] = animation->track_get_key_time(t, k);
			const Variant value = animation->track_get_key_value(t, k);
			key["value"] = scene_detail::_jsonable(value, false, 0);
			key["value_type"] = Variant::get_type_name(value.get_type());
			key["transition"] = animation->track_get_key_transition(t, k);
			keys.push_back(key);
		}
		track["key_count"] = key_count;
		track["keys"] = keys;
		tracks.push_back(track);
	}
	Dictionary result;
	result["node"] = scene_detail::scene_path(node);
	result["animation"] = animation_name;
	result["length"] = animation->get_length();
	result["track_count"] = animation->get_track_count();
	result["tracks"] = tracks;
	result["total_keys"] = total_keys;
	result["truncated"] = truncated || p_ctx.args_clamped;
	return ToolOutcome::success(result);
}

ToolOutcome _tool_animation_keyframe_set(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	AnimationPlayer *player = nullptr;
	Node *node = nullptr;
	ToolOutcome failure;
	if (!_resolve_player(p_ctx, args, player, node, failure)) {
		return failure;
	}
	const String animation_name = args["animation"];
	Ref<Animation> animation;
	Ref<AnimationLibrary> library;
	if (!_resolve_animation(player, animation_name, animation, library, failure)) {
		return failure;
	}
	const int track = int(args["track"]);
	if (track < 0 || track >= animation->get_track_count()) {
		Dictionary data;
		data["param"] = "track";
		data["min"] = 0;
		data["max"] = animation->get_track_count() - 1;
		data["got"] = track;
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("track 超出范围"), data);
	}
	const int key_index = args.has("key_index") ? int(args["key_index"]) : -1;
	const int key_count = animation->track_get_key_count(track);
	if (key_index >= key_count) {
		Dictionary data;
		data["param"] = "key_index";
		data["min"] = -1;
		data["max"] = key_count - 1;
		data["got"] = key_index;
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("key_index 超出范围"), data);
	}
	const bool update = key_index >= 0;
	const double time = args.has("time") ? double(args["time"]) : -1.0;
	if (!update && time < 0.0) {
		Dictionary data;
		data["param"] = "time";
		data["fix"] = String::utf8("time 是插入位置（秒），0..animation.length；改已有帧时省略 time 表示保留原时间");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("插入关键帧必须给 time"), data);
	}
	if (time > animation->get_length()) {
		Dictionary data;
		data["param"] = "time";
		data["min"] = 0.0;
		data["max"] = animation->get_length();
		data["got"] = time;
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("time 超过动画长度"), data);
	}
	const double transition = args.has("transition") ? double(args["transition"]) : 1.0;
	if (transition < 0.0 || transition > 1.0) {
		Dictionary data;
		data["param"] = "transition";
		data["min"] = 0.0;
		data["max"] = 1.0;
		data["got"] = transition;
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("transition 必须在 0..1 之间"), data);
	}
	const String value_text = args["value"];
	const String value_type = args.has("value_type") ? String(args["value_type"]) : String("auto");
	Variant value;
	String parse_error;
	if (!_parse_keyframe_value(value_text, value_type, animation->track_get_type(track), value, parse_error)) {
		Dictionary data;
		data["param"] = "value";
		data["track_type"] = _track_type_name(animation->track_get_type(track));
		data["got"] = value_text;
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, parse_error, data);
	}

	if (p_ctx.dry_run) {
		Dictionary result;
		result["node"] = scene_detail::scene_path(node);
		result["animation"] = animation_name;
		result["track"] = track;
		result["key_index"] = update ? key_index : key_count;
		result["time"] = update && time < 0.0 ? animation->track_get_key_time(track, key_index) : time;
		result["value"] = scene_detail::_jsonable(value, false, 0);
		result["would_set"] = true;
		return ToolOutcome::success(result);
	}

	const Ref<Animation> before = _duplicate_animation(animation);
	Ref<Animation> after = _duplicate_animation(animation);
	int final_index = key_index;
	if (update) {
		after->track_set_key_value(track, key_index, value);
		if (time >= 0.0) {
			after->track_set_key_time(track, key_index, time);
		}
		after->track_set_key_transition(track, key_index, transition);
	} else {
		final_index = after->track_insert_key(track, time, value, transition);
	}

	Dictionary result;
	result["node"] = scene_detail::scene_path(node);
	result["animation"] = animation_name;
	result["track"] = track;
	result["key_index"] = final_index;
	result["time"] = after->track_get_key_time(track, final_index);
	result["value"] = scene_detail::_jsonable(after->track_get_key_value(track, final_index), false, 0);
	result["updated"] = update;
	const String action = _anim_action(vformat(String::utf8("%s动画 %s 关键帧"), update ? String::utf8("修改") : String::utf8("插入"), animation_name));
	int64_t undo_seq = 0;
	if (!_apply_animation_replace(p_ctx, player, library, false, animation_name, before, after, action, result, failure, undo_seq)) {
		return failure;
	}
	result["changed"] = true;
	ToolOutcome outcome = ToolOutcome::success(result);
	outcome.undo_seq = undo_seq;
	return outcome;
}

ToolOutcome _tool_animation_keyframe_remove(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	AnimationPlayer *player = nullptr;
	Node *node = nullptr;
	ToolOutcome failure;
	if (!_resolve_player(p_ctx, args, player, node, failure)) {
		return failure;
	}
	const String animation_name = args["animation"];
	Ref<Animation> animation;
	Ref<AnimationLibrary> library;
	if (!_resolve_animation(player, animation_name, animation, library, failure)) {
		return failure;
	}
	const int track = int(args["track"]);
	if (track < 0 || track >= animation->get_track_count()) {
		Dictionary data;
		data["param"] = "track";
		data["min"] = 0;
		data["max"] = animation->get_track_count() - 1;
		data["got"] = track;
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("track 超出范围"), data);
	}
	const bool has_key = args.has("key_index");
	const bool has_time = args.has("time");
	if (has_key == has_time) {
		Dictionary data;
		data["param"] = "key_index";
		data["fix"] = String::utf8("给 key_index（0 起）或 time（精确秒数）之一");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("key_index 与 time 必须二选一"), data);
	}
	const int key_count = animation->track_get_key_count(track);
	int key_index = -1;
	if (has_key) {
		key_index = int(args["key_index"]);
	} else {
		const double time = double(args["time"]);
		key_index = animation->track_find_key(track, time, Animation::FIND_MODE_EXACT);
		if (key_index < 0) {
			Array times;
			for (int k = 0; k < key_count && k < 64; k++) {
				times.push_back(animation->track_get_key_time(track, k));
			}
			Dictionary data;
			data["param"] = "time";
			data["got"] = time;
			data["key_times"] = times;
			return ToolOutcome::failure(rpc::ErrorCode::NotFound,
					String::utf8("这条轨道上没有精确等于 time 的关键帧"), data);
		}
	}
	if (key_index < 0 || key_index >= key_count) {
		Dictionary data;
		data["param"] = "key_index";
		data["min"] = 0;
		data["max"] = key_count - 1;
		data["got"] = key_index;
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("key_index 超出范围"), data);
	}
	const double removed_time = animation->track_get_key_time(track, key_index);
	const Variant removed_value = animation->track_get_key_value(track, key_index);

	if (p_ctx.dry_run) {
		Dictionary result;
		result["node"] = scene_detail::scene_path(node);
		result["animation"] = animation_name;
		result["track"] = track;
		result["key_index"] = key_index;
		result["time"] = removed_time;
		result["value"] = scene_detail::_jsonable(removed_value, false, 0);
		result["would_remove"] = true;
		return ToolOutcome::success(result);
	}

	const Ref<Animation> before = _duplicate_animation(animation);
	Ref<Animation> after = _duplicate_animation(animation);
	after->track_remove_key(track, key_index);

	Dictionary result;
	result["node"] = scene_detail::scene_path(node);
	result["animation"] = animation_name;
	result["track"] = track;
	result["key_index"] = key_index;
	result["time"] = removed_time;
	result["value"] = scene_detail::_jsonable(removed_value, false, 0);
	result["key_count"] = after->track_get_key_count(track);
	const String action = _anim_action(vformat(String::utf8("删除动画 %s 的关键帧"), animation_name));
	int64_t undo_seq = 0;
	if (!_apply_animation_replace(p_ctx, player, library, false, animation_name, before, after, action, result, failure, undo_seq)) {
		return failure;
	}
	result["removed"] = true;
	ToolOutcome outcome = ToolOutcome::success(result);
	outcome.undo_seq = undo_seq;
	return outcome;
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

const ParamSpec kAnimationClipCreateParams[] = {
	{ "node", "path", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"AnimationPlayer 的逻辑路径" },
	{ "name", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"新动画名，例如 Idle / MoveLeft" },
	{ "length", "float", false, dv_none(), 0.001, 3600.0, false, nullptr,
			"动画长度（秒），默认 1.0" },
	{ "loop", "bool", false, dv_bool(false), INT64_MIN, INT64_MAX, false, nullptr,
			"是否循环播放" },
	{ "overwrite", "bool", false, dv_bool(false), INT64_MIN, INT64_MAX, false, nullptr,
			"同名动画已存在时是否覆盖；默认 false 直接报错" },
};

const ParamSpec kAnimationTrackAddParams[] = {
	{ "node", "path", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"AnimationPlayer 的逻辑路径" },
	{ "animation", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"目标动画名" },
	{ "type", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"value/position_3d/rotation_3d/scale_3d/blend_shape/method/bezier/animation" },
	{ "path", "string", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"轨道绑定的节点属性路径，如 Node3D:position" },
	{ "at_position", "int", false, dv_int(-1), -1, 4096, false, nullptr,
			"插入位置；-1 = 追加到末尾" },
	{ "interpolation", "string", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"nearest/linear/cubic，默认 linear" },
};

const ParamSpec kAnimationKeyframeListParams[] = {
	{ "node", "path", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"AnimationPlayer 的逻辑路径" },
	{ "animation", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"动画名" },
	{ "track", "int", false, dv_none(), -1, 4096, false, nullptr,
			"只列这一条轨道；省略 = 全部轨道" },
	{ "limit", "int", false, dv_int(512), 1, 4096, true, nullptr,
			"每条轨道最多返回多少个关键帧" },
};

const ParamSpec kAnimationKeyframeSetParams[] = {
	{ "node", "path", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"AnimationPlayer 的逻辑路径" },
	{ "animation", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"动画名" },
	{ "track", "int", true, dv_none(), 0, 4096, false, nullptr,
			"轨道下标（keyframe.list 的 tracks[].index）" },
	{ "key_index", "int", false, dv_int(-1), -1, 100000, false, nullptr,
			"改已有帧时给下标（0 起）；省略或 -1 = 在 time 处插入新帧" },
	{ "time", "float", false, dv_none(), 0, 3600, false, nullptr,
			"插入时间（秒）；改已有帧时省略 = 保留原时间" },
	{ "value", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"关键帧值的文本形式；向量写 \"1,2,3\"" },
	{ "value_type", "string", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"auto/float/int/bool/string/vector2/vector3/color/quaternion/json；auto 按轨道类型推断" },
	{ "transition", "float", false, dv_none(), 0.0, 1.0, false, nullptr,
			"关键帧过渡曲线，0..1，默认 1.0" },
};

const ParamSpec kAnimationKeyframeRemoveParams[] = {
	{ "node", "path", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"AnimationPlayer 的逻辑路径" },
	{ "animation", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"动画名" },
	{ "track", "int", true, dv_none(), 0, 4096, false, nullptr,
			"轨道下标" },
	{ "key_index", "int", false, dv_none(), 0, 100000, false, nullptr,
			"要删的关键帧下标；与 time 二选一" },
	{ "time", "float", false, dv_none(), 0, 3600, false, nullptr,
			"要删的关键帧精确时间（秒）；与 key_index 二选一" },
};

const ToolDef kAnimationTools[] = {
	{ "animation.list", "animation", "scene.read",
			"列出一个 AnimationPlayer 的全部动画名、长度、循环标记，以及当前动画、播放状态与队列",
			"T1", false, false, false, kAnimationListParams, 1, &_tool_animation_list },
	{ "animation.play", "animation", "scene.write",
			"播放指定动画；进 UndoRedo（无撤销栈时降级），失败时回可用动画名",
			"T2", true, true, false, kAnimationPlayParams, 2, &_tool_animation_play, true },
	{ "animation.seek", "animation", "scene.write",
			"把动画定位到指定秒数（会先切到该动画）；进 UndoRedo（无撤销栈时降级）",
			"T2", true, true, false, kAnimationSeekParams, 3, &_tool_animation_seek, true },
	{ "animation.stop", "animation", "scene.write",
			"停止播放（可保留当前姿态）；进 UndoRedo（无撤销栈时降级）",
			"T2", true, true, false, kAnimationStopParams, 2, &_tool_animation_stop, true },
	{ "animation.queue", "animation", "scene.write",
			"把动画排到播放队列尾部，或清空队列；进 UndoRedo（无撤销栈时降级）",
			"T2", true, true, false, kAnimationQueueParams, 3, &_tool_animation_queue, true },
	{ "animation.blend", "animation", "scene.write",
			"设置默认混合时间，或一对动画之间的混合时间；进 UndoRedo（无撤销栈时降级）",
			"T2", true, true, false, kAnimationBlendParams, 4, &_tool_animation_blend, true },
	{ "animation.clip.create", "animation", "scene.write",
			"在 AnimationPlayer 的默认动画库里新建（或覆盖）一段动画；进 UndoRedo",
			"T2", true, true, false, kAnimationClipCreateParams, 5, &_tool_animation_clip_create },
	{ "animation.track.add", "animation", "scene.write",
			"给动画追加一条轨道（value/position_3d/rotation_3d/scale_3d/...），可设绑定路径与插值；进 UndoRedo",
			"T2", true, true, false, kAnimationTrackAddParams, 6, &_tool_animation_track_add },
	{ "animation.keyframe.list", "animation", "scene.read",
			"列出动画每条轨道的类型、绑定路径与全部关键帧（时间/值/过渡）",
			"T1", false, false, false, kAnimationKeyframeListParams, 4, &_tool_animation_keyframe_list },
	{ "animation.keyframe.set", "animation", "scene.write",
			"插入或修改关键帧（值按轨道类型校验）；整段动画原子替换，进 UndoRedo",
			"T2", true, true, false, kAnimationKeyframeSetParams, 8, &_tool_animation_keyframe_set },
	{ "animation.keyframe.remove", "animation", "scene.write",
			"按下标或精确时间删除关键帧；整段动画原子替换，进 UndoRedo",
			"T2", true, true, false, kAnimationKeyframeRemoveParams, 5, &_tool_animation_keyframe_remove },
};

} // namespace

void register_animation_tools(ToolRegistry &r_registry) {
	for (const ToolDef &def : kAnimationTools) {
		r_registry.add(def);
	}
}

} // namespace agenthost
