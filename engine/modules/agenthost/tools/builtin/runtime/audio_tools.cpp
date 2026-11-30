/**************************************************************************/
/*  audio_tools.cpp                                                       */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/

// audio.bus.* / audio.effect.*：音频总线与效果器的读写闭环。
//
// 能力位复用 engine.read / scene.write，不新增位：读 bus 是引擎元信息，改音量/
// 静音/建删 bus/挂效果器是"改运行中的可听状态"。全部不进 UndoRedo——撤销栈是
// 给场景文档用的，用户按 Ctrl+Z 不该把音量或总线表弹回去；因此 ToolDef.undo=false，
// 靠 dry_run 兜底。
//
// 所有改动只作用于运行中的 AudioServer，不写回 AudioBusLayout 资源文件：
// 重启后回到项目里的布局。要持久化请改 default_bus_layout.tres 并按项目的资源
// 流程保存——本组工具刻意不碰文件，避免一条音频请求隐式改项目配置。
//
// 删除总线拒绝 Master（index 0）；新建总线一律排在 Master 之后（追加），
// 避免把 Master 挤到非零索引导致所有路由含义变化。

#include "servers/audio/audio_server.h"

#include "tools/builtin/resource/resource_internal.h"

#include "core/config/project_settings.h"
#include "core/io/file_access.h"
#include "core/io/resource_loader.h"
#include "core/io/resource_saver.h"
#include "core/object/class_db.h"
#include "dispatch/tool_registry.h"
#include "servers/audio/audio_bus_layout.h"

namespace agenthost {
namespace {

ToolOutcome _tool_audio_bus_list(ToolContext &p_ctx) {
	AudioServer *server = AudioServer::get_singleton();
	if (server == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::Unsupported,
				String::utf8("这个进程没有 AudioServer（音频驱动未初始化）"));
	}
	Array buses;
	const int count = server->get_bus_count();
	for (int i = 0; i < count; i++) {
		Dictionary bus;
		bus["index"] = i;
		bus["name"] = server->get_bus_name(i);
		bus["volume_db"] = server->get_bus_volume_db(i);
		bus["mute"] = server->is_bus_mute(i);
		bus["solo"] = server->is_bus_solo(i);
		Array effects;
		const int effect_count = server->get_bus_effect_count(i);
		for (int j = 0; j < effect_count; j++) {
			Ref<AudioEffect> effect = server->get_bus_effect(i, j);
			Dictionary entry;
			entry["index"] = j;
			entry["type"] = effect.is_valid() ? effect->get_class() : String();
			entry["enabled"] = server->is_bus_effect_enabled(i, j);
			effects.push_back(entry);
		}
		bus["effects"] = effects;
		buses.push_back(bus);
	}
	Dictionary result;
	result["buses"] = buses;
	result["count"] = count;
	return ToolOutcome::success(result);
}

ToolOutcome _tool_audio_bus_set(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	AudioServer *server = AudioServer::get_singleton();
	if (server == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::Unsupported,
				String::utf8("这个进程没有 AudioServer（音频驱动未初始化）"));
	}
	const String bus_name = args["bus"];
	const int index = server->get_bus_index(StringName(bus_name));
	if (index < 0) {
		Dictionary data;
		data["bus"] = bus_name;
		Array available;
		for (int i = 0; i < server->get_bus_count(); i++) {
			available.push_back(server->get_bus_name(i));
		}
		data["available"] = available;
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("没有名为 \"%s\" 的音频总线"), bus_name), data);
	}
	const bool has_volume = args.has("volume_db");
	const bool has_mute = args.has("mute");
	if (!has_volume && !has_mute) {
		Dictionary data;
		data["param"] = "volume_db";
		data["fix"] = String::utf8("至少给 volume_db 或 mute 之一");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("volume_db 与 mute 至少给一个"), data);
	}
	const float old_volume = server->get_bus_volume_db(index);
	const bool old_mute = server->is_bus_mute(index);
	const float new_volume = has_volume ? float(double(args["volume_db"])) : old_volume;
	const bool new_mute = has_mute ? bool(args["mute"]) : old_mute;
	if (old_volume == new_volume && old_mute == new_mute) {
		Dictionary result;
		result["bus"] = bus_name;
		result["index"] = index;
		result["changed"] = false;
		result["volume_db"] = old_volume;
		result["mute"] = old_mute;
		return ToolOutcome::success(result);
	}
	if (p_ctx.dry_run) {
		Dictionary result;
		result["bus"] = bus_name;
		result["index"] = index;
		result["old_volume_db"] = old_volume;
		result["new_volume_db"] = new_volume;
		result["old_mute"] = old_mute;
		result["new_mute"] = new_mute;
		result["would_set"] = true;
		return ToolOutcome::success(result);
	}
	if (has_volume) {
		server->set_bus_volume_db(index, new_volume);
	}
	if (has_mute) {
		server->set_bus_mute(index, new_mute);
	}
	Dictionary result;
	result["bus"] = bus_name;
	result["index"] = index;
	result["old_volume_db"] = old_volume;
	result["new_volume_db"] = server->get_bus_volume_db(index);
	result["old_mute"] = old_mute;
	result["new_mute"] = server->is_bus_mute(index);
	result["changed"] = true;
	return ToolOutcome::success(result);
}

bool _resolve_bus(AudioServer *p_server, const String &p_name, int &r_index, ToolOutcome &r_failure) {
	r_index = p_server->get_bus_index(StringName(p_name));
	if (r_index < 0) {
		Dictionary data;
		data["bus"] = p_name;
		Array available;
		for (int i = 0; i < p_server->get_bus_count(); i++) {
			available.push_back(p_server->get_bus_name(i));
		}
		data["available"] = available;
		r_failure = ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("没有名为 \"%s\" 的音频总线"), p_name), data);
		return false;
	}
	return true;
}

ToolOutcome _tool_audio_bus_create(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	AudioServer *server = AudioServer::get_singleton();
	if (server == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::Unsupported,
				String::utf8("这个进程没有 AudioServer（音频驱动未初始化）"));
	}
	const String name = String(args["name"]).strip_edges();
	if (name.is_empty() || name.length() > 64) {
		Dictionary data;
		data["param"] = "name";
		data["fix"] = String::utf8("总线名 1..64 个字符，例如 Music / SFX");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("总线名不能为空且不能超过 64 字符"), data);
	}
	const int existing = server->get_bus_index(StringName(name));
	if (existing >= 0) {
		Dictionary data;
		data["bus"] = name;
		data["existing_index"] = existing;
		return ToolOutcome::failure(rpc::ErrorCode::Conflict,
				vformat(String::utf8("音频总线 \"%s\" 已存在"), name), data);
	}
	if (p_ctx.dry_run) {
		Dictionary result;
		result["name"] = name;
		result["would_index"] = server->get_bus_count();
		result["would_create"] = true;
		return ToolOutcome::success(result);
	}
	server->add_bus();
	const int index = server->get_bus_count() - 1;
	server->set_bus_name(index, name);
	Dictionary result;
	result["name"] = server->get_bus_name(index);
	result["index"] = index;
	result["count"] = server->get_bus_count();
	result["created"] = true;
	return ToolOutcome::success(result);
}

ToolOutcome _tool_audio_bus_delete(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	AudioServer *server = AudioServer::get_singleton();
	if (server == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::Unsupported,
				String::utf8("这个进程没有 AudioServer（音频驱动未初始化）"));
	}
	const String name = args["bus"];
	int index = -1;
	ToolOutcome failure;
	if (!_resolve_bus(server, name, index, failure)) {
		return failure;
	}
	if (index == 0) {
		Dictionary data;
		data["bus"] = name;
		data["fix"] = String::utf8("Master 是 AudioServer 的根总线，不能删除；改音量/静音用 audio.bus.set");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("不能删除 Master 总线"), data);
	}
	if (p_ctx.dry_run) {
		Dictionary result;
		result["bus"] = name;
		result["index"] = index;
		result["count"] = server->get_bus_count();
		result["would_delete"] = true;
		return ToolOutcome::success(result);
	}
	const int effect_count = server->get_bus_effect_count(index);
	server->remove_bus(index);
	Dictionary result;
	result["bus"] = name;
	result["index"] = index;
	result["removed_effects"] = effect_count;
	result["count"] = server->get_bus_count();
	result["deleted"] = true;
	return ToolOutcome::success(result);
}

ToolOutcome _tool_audio_effect_add(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	AudioServer *server = AudioServer::get_singleton();
	if (server == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::Unsupported,
				String::utf8("这个进程没有 AudioServer（音频驱动未初始化）"));
	}
	const String bus_name = args["bus"];
	int bus_index = -1;
	ToolOutcome failure;
	if (!_resolve_bus(server, bus_name, bus_index, failure)) {
		return failure;
	}
	const String type = args["type"];
	if (!ClassDB::class_exists(StringName(type)) ||
			!ClassDB::is_parent_class(StringName(type), StringName("AudioEffect")) ||
			!ClassDB::can_instantiate(StringName(type))) {
		Dictionary data;
		data["param"] = "type";
		data["got"] = type;
		data["fix"] = String::utf8("传一个可实例化的 AudioEffect 子类，如 AudioEffectReverb / AudioEffectDelay / AudioEffectEQ6；audio.bus.list 能看到现有类型");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				vformat(String::utf8("\"%s\" 不是可实例化的 AudioEffect 类型"), type), data);
	}
	const bool enabled = args.has("enabled") ? bool(args["enabled"]) : true;
	const int expected_index = server->get_bus_effect_count(bus_index);
	if (p_ctx.dry_run) {
		Dictionary result;
		result["bus"] = bus_name;
		result["type"] = type;
		result["would_index"] = expected_index;
		result["enabled"] = enabled;
		result["would_add"] = true;
		return ToolOutcome::success(result);
	}
	Object *raw = ClassDB::instantiate(StringName(type));
	AudioEffect *raw_effect = Object::cast_to<AudioEffect>(raw);
	if (raw_effect == nullptr) {
		if (raw != nullptr) {
			memdelete(raw);
		}
		return ToolOutcome::failure(rpc::ErrorCode::InternalError,
				vformat(String::utf8("实例化 AudioEffect \"%s\" 失败"), type));
	}
	Ref<AudioEffect> effect = Ref<AudioEffect>(raw_effect);
	server->add_bus_effect(bus_index, effect);
	const int index = server->get_bus_effect_count(bus_index) - 1;
	if (!enabled) {
		server->set_bus_effect_enabled(bus_index, index, false);
	}
	Dictionary result;
	result["bus"] = bus_name;
	result["type"] = server->get_bus_effect(bus_index, index)->get_class();
	result["index"] = index;
	result["enabled"] = server->is_bus_effect_enabled(bus_index, index);
	result["effect_count"] = server->get_bus_effect_count(bus_index);
	result["added"] = true;
	return ToolOutcome::success(result);
}

ToolOutcome _tool_audio_effect_remove(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	AudioServer *server = AudioServer::get_singleton();
	if (server == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::Unsupported,
				String::utf8("这个进程没有 AudioServer（音频驱动未初始化）"));
	}
	const String bus_name = args["bus"];
	int bus_index = -1;
	ToolOutcome failure;
	if (!_resolve_bus(server, bus_name, bus_index, failure)) {
		return failure;
	}
	const int effect_index = args["effect"];
	const int count = server->get_bus_effect_count(bus_index);
	if (effect_index < 0 || effect_index >= count) {
		Dictionary data;
		data["param"] = "effect";
		data["min"] = 0;
		data["max"] = count - 1;
		data["got"] = effect_index;
		data["count"] = count;
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				vformat(String::utf8("effect 必须在 0..%d 之间（这条总线的效果器数）"), count - 1), data);
	}
	Ref<AudioEffect> effect = server->get_bus_effect(bus_index, effect_index);
	const String type = effect.is_valid() ? effect->get_class() : String();
	if (p_ctx.dry_run) {
		Dictionary result;
		result["bus"] = bus_name;
		result["index"] = effect_index;
		result["type"] = type;
		result["would_remove"] = true;
		return ToolOutcome::success(result);
	}
	server->remove_bus_effect(bus_index, effect_index);
	Dictionary result;
	result["bus"] = bus_name;
	result["index"] = effect_index;
	result["type"] = type;
	result["effect_count"] = server->get_bus_effect_count(bus_index);
	result["removed"] = true;
	return ToolOutcome::success(result);
}

ToolOutcome _tool_audio_effect_set(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	AudioServer *server = AudioServer::get_singleton();
	if (server == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::Unsupported,
				String::utf8("这个进程没有 AudioServer（音频驱动未初始化）"));
	}
	const String bus_name = args["bus"];
	int bus_index = -1;
	ToolOutcome failure;
	if (!_resolve_bus(server, bus_name, bus_index, failure)) {
		return failure;
	}
	const int effect_index = args["effect"];
	const int count = server->get_bus_effect_count(bus_index);
	if (effect_index < 0 || effect_index >= count) {
		Dictionary data;
		data["param"] = "effect";
		data["min"] = 0;
		data["max"] = count - 1;
		data["got"] = effect_index;
		data["count"] = count;
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				vformat(String::utf8("effect 必须在 0..%d 之间（这条总线的效果器数）"), count - 1), data);
	}
	const bool old_enabled = server->is_bus_effect_enabled(bus_index, effect_index);
	const bool enabled = bool(args["enabled"]);
	if (old_enabled == enabled) {
		Dictionary result;
		result["bus"] = bus_name;
		result["index"] = effect_index;
		result["enabled"] = old_enabled;
		result["changed"] = false;
		return ToolOutcome::success(result);
	}
	if (p_ctx.dry_run) {
		Dictionary result;
		result["bus"] = bus_name;
		result["index"] = effect_index;
		result["old_enabled"] = old_enabled;
		result["new_enabled"] = enabled;
		result["would_set"] = true;
		return ToolOutcome::success(result);
	}
	server->set_bus_effect_enabled(bus_index, effect_index, enabled);
	Dictionary result;
	result["bus"] = bus_name;
	result["index"] = effect_index;
	result["old_enabled"] = old_enabled;
	result["new_enabled"] = server->is_bus_effect_enabled(bus_index, effect_index);
	result["changed"] = true;
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// audio.layout.save / audio.layout.load
//
// 前 7 个 audio 工具只改运行中的 AudioServer；这里补上"布局落盘/从盘加载"。
// save 写 AudioBusLayout 资源（.tres/.res）；set_default=true 时再把
// ProjectSettings 的 audio/buses/default_bus_layout 指向该文件并保存 project.godot，
// 让下次启动自动加载同一布局。默认 false：工具不隐式改项目配置。
//
// 两个工具都要求确认：save 会覆盖磁盘文件，load 会替换当前总线表（包括用户
// 刚在运行时调过的音量/效果器）。dry_run 只报计划，不碰盘也不碰 AudioServer。
// ---------------------------------------------------------------------------
Array _audio_bus_names(AudioServer *p_server) {
	Array names;
	for (int i = 0; i < p_server->get_bus_count(); i++) {
		names.push_back(p_server->get_bus_name(i));
	}
	return names;
}

bool _audio_layout_path(const String &p_input, resource_detail::ResolvedPath &r_resolved,
		ToolOutcome &r_failure) {
	String reason;
	if (!resource_detail::_resolve_path(p_input, true, r_resolved, reason)) {
		r_failure = resource_detail::_path_failure(p_input, reason);
		return false;
	}
	const String extension = r_resolved.localized.get_extension().to_lower();
	if (extension != "tres" && extension != "res") {
		Dictionary data;
		data["param"] = "path";
		data["got"] = p_input;
		data["fix"] = String::utf8("布局文件用 .tres（文本）或 .res（二进制），例如 res://audio/default_bus_layout.tres");
		r_failure = ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("path 必须以 .tres 或 .res 结尾"), data);
		return false;
	}
	return true;
}

ToolOutcome _tool_audio_layout_save(ToolContext &p_ctx) {
	AudioServer *server = AudioServer::get_singleton();
	if (server == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::Unsupported,
				String::utf8("这个进程没有 AudioServer（音频驱动未初始化）"));
	}
	const Dictionary &args = *p_ctx.args;
	const String path = args["path"];
	resource_detail::ResolvedPath resolved;
	ToolOutcome failure;
	if (!_audio_layout_path(path, resolved, failure)) {
		return failure;
	}
	const bool overwrite = args.has("overwrite") ? bool(args["overwrite"]) : false;
	const bool set_default = args.has("set_default") ? bool(args["set_default"]) : false;
	const bool exists = FileAccess::exists(resolved.absolute);
	if (exists && !overwrite) {
		Dictionary data;
		data["path"] = resolved.localized;
		data["fix"] = String::utf8("换一个路径，或显式给 overwrite=true 覆盖已有布局文件");
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				vformat(String::utf8("布局文件已存在：%s"), resolved.localized), data);
	}
	const Ref<AudioBusLayout> layout = server->generate_bus_layout();
	if (layout.is_null()) {
		return ToolOutcome::failure(rpc::ErrorCode::InternalError,
				String::utf8("AudioServer 生成了空的 AudioBusLayout"));
	}
	const Array buses = _audio_bus_names(server);

	if (p_ctx.dry_run) {
		Dictionary result;
		result["path"] = resolved.localized;
		result["bus_count"] = int(buses.size());
		result["buses"] = buses;
		result["overwrite"] = overwrite;
		result["would_save"] = true;
		result["would_set_default"] = set_default;
		return ToolOutcome::success(result);
	}
	if (!p_ctx.confirmed) {
		Dictionary data;
		data["path"] = resolved.localized;
		data["bus_count"] = int(buses.size());
		data["overwrite"] = overwrite;
		data["set_default"] = set_default;
		data["confirm_request"] = vformat(String::utf8("把当前 %d 条总线的布局保存到 %s%s"),
				int(buses.size()), resolved.localized,
				set_default ? String::utf8("，并设为项目默认布局（会写 project.godot）") : String());
		data["fix"] = String::utf8("确认要写盘，就按协议把 data.confirm_token 原样放进下一次 tools.call 的 params.confirm（30 秒内有效，参数不能改）");
		return ToolOutcome::failure(rpc::ErrorCode::ConfirmationRequired,
				vformat(String::utf8("保存音频布局到 %s 需要确认"), resolved.localized), data);
	}
	const Error err = ResourceSaver::save(layout, resolved.localized);
	if (err != OK) {
		Dictionary data;
		data["path"] = resolved.localized;
		data["error_code"] = int(err);
		data["fix"] = String::utf8("确认目录可写、路径没有被 .gitignore/资源导入规则挡住");
		return ToolOutcome::failure(rpc::ErrorCode::InternalError,
				vformat(String::utf8("保存 AudioBusLayout 失败（错误码 %d）"), int(err)), data);
	}
	Dictionary result;
	result["path"] = resolved.localized;
	result["bus_count"] = int(buses.size());
	result["buses"] = buses;
	result["overwrite"] = overwrite;
	result["bytes"] = int64_t(FileAccess::get_size(resolved.absolute));
	result["saved"] = true;
	result["default_updated"] = false;
	if (set_default) {
		const String key = "audio/buses/default_bus_layout";
		ProjectSettings *settings = ProjectSettings::get_singleton();
		const Variant old_default = settings->get_setting(key);
		settings->set_setting(key, resolved.localized);
		const Error settings_err = settings->save();
		if (settings_err != OK) {
			settings->set_setting(key, old_default);
			Dictionary data = result;
			data["default_error"] = int(settings_err);
			data["fix"] = String::utf8("布局文件已保存，但 project.godot 写失败；确认工程目录可写，或改用 set_default=false");
			return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
					vformat(String::utf8("布局已保存，但设置项目默认布局失败（错误码 %d）"), int(settings_err)), data);
		}
		result["default_updated"] = true;
	}
	result["default_layout"] = String(ProjectSettings::get_singleton()->get_setting("audio/buses/default_bus_layout"));
	return ToolOutcome::success(result);
}

ToolOutcome _tool_audio_layout_load(ToolContext &p_ctx) {
	AudioServer *server = AudioServer::get_singleton();
	if (server == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::Unsupported,
				String::utf8("这个进程没有 AudioServer（音频驱动未初始化）"));
	}
	const Dictionary &args = *p_ctx.args;
	const String path = args["path"];
	resource_detail::ResolvedPath resolved;
	ToolOutcome failure;
	if (!_audio_layout_path(path, resolved, failure)) {
		return failure;
	}
	if (!FileAccess::exists(resolved.absolute)) {
		Dictionary data;
		data["path"] = resolved.localized;
		data["fix"] = String::utf8("确认路径存在；可先用 audio.layout.save 保存一份当前布局");
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("布局文件不存在：%s"), resolved.localized), data);
	}
	const Ref<Resource> loaded = ResourceLoader::load(resolved.localized, "AudioBusLayout");
	if (loaded.is_null()) {
		Dictionary data;
		data["path"] = resolved.localized;
		data["fix"] = String::utf8("确认文件是 AudioBusLayout 资源（不是普通文本/场景）");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				vformat(String::utf8("加载不到 AudioBusLayout：%s"), resolved.localized), data);
	}
	const Ref<AudioBusLayout> layout = loaded;
	if (layout.is_null()) {
		Dictionary data;
		data["path"] = resolved.localized;
		data["expected"] = String("AudioBusLayout");
		data["got"] = loaded->get_class();
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("资源类型不是 AudioBusLayout"), data);
	}
	// AudioBusLayout 没有公开的 bus 列表读取 API；用一次 set 前的 server 状态
	// 只能报"替换后"的数量。加载成功后统一读 server，是唯一可信的来源。
	if (p_ctx.dry_run) {
		Dictionary result;
		result["path"] = resolved.localized;
		result["current_buses"] = _audio_bus_names(server);
		result["would_load"] = true;
		return ToolOutcome::success(result);
	}
	if (!p_ctx.confirmed) {
		Dictionary data;
		data["path"] = resolved.localized;
		data["current_buses"] = _audio_bus_names(server);
		data["confirm_request"] = vformat(String::utf8("用 %s 替换当前音频总线布局"), resolved.localized);
		data["fix"] = String::utf8("确认要替换，就按协议把 data.confirm_token 原样放进下一次 tools.call 的 params.confirm（30 秒内有效，参数不能改）");
		return ToolOutcome::failure(rpc::ErrorCode::ConfirmationRequired,
				vformat(String::utf8("加载音频布局 %s 需要确认"), resolved.localized), data);
	}
	server->set_bus_layout(layout);
	Dictionary result;
	result["path"] = resolved.localized;
	result["buses"] = _audio_bus_names(server);
	result["bus_count"] = server->get_bus_count();
	result["loaded"] = true;
	return ToolOutcome::success(result);
}

const ParamSpec kAudioBusSetParams[] = {
	{ "bus", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"音频总线名，如 Master / Music / SFX" },
	{ "volume_db", "float", false, dv_none(), -80, 24, false, nullptr,
			"音量（dB），-80..24；省略则不改" },
	{ "mute", "bool", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"是否静音；省略则不改" },
};

const ParamSpec kAudioBusCreateParams[] = {
	{ "name", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"新总线名（1..64 字符，必须唯一），例如 Music / SFX" },
};

const ParamSpec kAudioBusDeleteParams[] = {
	{ "bus", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"要删除的总线名；Master 不能删" },
};

const ParamSpec kAudioEffectAddParams[] = {
	{ "bus", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"目标总线名" },
	{ "type", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"AudioEffect 子类名，如 AudioEffectReverb" },
	{ "enabled", "bool", false, dv_bool(true), INT64_MIN, INT64_MAX, false, nullptr,
			"挂上后是否启用，默认 true" },
};

const ParamSpec kAudioEffectRemoveParams[] = {
	{ "bus", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"目标总线名" },
	{ "effect", "int", true, dv_none(), 0, 1024, false, nullptr,
			"效果器下标（0 起，audio.bus.list 可读）" },
};

const ParamSpec kAudioEffectSetParams[] = {
	{ "bus", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"目标总线名" },
	{ "effect", "int", true, dv_none(), 0, 1024, false, nullptr,
			"效果器下标（0 起）" },
	{ "enabled", "bool", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"是否启用该效果器" },
};

const ParamSpec kAudioLayoutSaveParams[] = {
	{ "path", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"保存路径，必须以 .tres 或 .res 结尾，如 res://audio/default_bus_layout.tres" },
	{ "overwrite", "bool", false, dv_bool(false), INT64_MIN, INT64_MAX, false, nullptr,
			"已存在时是否覆盖；默认 false 直接报错" },
	{ "set_default", "bool", false, dv_bool(false), INT64_MIN, INT64_MAX, false, nullptr,
			"true = 同时把 ProjectSettings 的 audio/buses/default_bus_layout 指向该文件并保存" },
};

const ParamSpec kAudioLayoutLoadParams[] = {
	{ "path", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"AudioBusLayout 资源路径，必须以 .tres 或 .res 结尾" },
};

const ToolDef kAudioTools[] = {
	{ "audio.bus.list", "audio", "engine.read",
			"列出音频总线：名称、索引、音量 dB、是否静音/独奏、效果器链",
			"T1", false, false, false, nullptr, 0, &_tool_audio_bus_list },
	{ "audio.bus.set", "audio", "scene.write",
			"设置一条音频总线的音量/静音（运行状态，不进撤销栈），支持 dry_run",
			"T2", false, true, false, kAudioBusSetParams, 3, &_tool_audio_bus_set },
	{ "audio.bus.create", "audio", "scene.write",
			"新建一条音频总线（追加在 Master 之后；运行状态，不写回布局文件）",
			"T2", false, true, false, kAudioBusCreateParams, 1, &_tool_audio_bus_create },
	{ "audio.bus.delete", "audio", "scene.write",
			"删除一条音频总线（Master 不能删；运行状态，不写回布局文件）",
			"T2", false, true, false, kAudioBusDeleteParams, 1, &_tool_audio_bus_delete },
	{ "audio.effect.add", "audio", "scene.write",
			"给总线追加一个 AudioEffect（运行状态，不进撤销栈），支持 dry_run",
			"T2", false, true, false, kAudioEffectAddParams, 3, &_tool_audio_effect_add },
	{ "audio.effect.remove", "audio", "scene.write",
			"移除总线上的一个效果器（运行状态，不进撤销栈），支持 dry_run",
			"T2", false, true, false, kAudioEffectRemoveParams, 2, &_tool_audio_effect_remove },
	{ "audio.effect.set", "audio", "scene.write",
			"启用/停用总线上的一个效果器（运行状态，不进撤销栈），支持 dry_run",
			"T2", false, true, false, kAudioEffectSetParams, 3, &_tool_audio_effect_set },
	{ "audio.layout.save", "audio", "resource.write",
			"把当前 AudioServer 的总线布局保存成 .tres/.res，可同步设为项目默认（写盘，需确认）",
			"T2", false, true, false, kAudioLayoutSaveParams, 3, &_tool_audio_layout_save },
	{ "audio.layout.load", "audio", "resource.write",
			"从 .tres/.res 加载 AudioBusLayout 并替换当前总线表（需确认）",
			"T2", false, true, false, kAudioLayoutLoadParams, 1, &_tool_audio_layout_load },
};

} // namespace

void register_audio_tools(ToolRegistry &r_registry) {
	for (const ToolDef &def : kAudioTools) {
		r_registry.add(def);
	}
}

} // namespace agenthost
