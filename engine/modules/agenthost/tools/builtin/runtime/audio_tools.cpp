/**************************************************************************/
/*  audio_tools.cpp                                                       */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/

// audio.bus.*：音频总线的最小读写闭环。
//
// 能力位复用 engine.read / scene.write，不新增位：读 bus 是引擎元信息，改音量/
// 静音是"改运行中的可听状态"。它不进 UndoRedo——撤销栈是给场景文档用的，
// 用户按 Ctrl+Z 不该把音量弹回去；因此 ToolDef.undo=false，靠 dry_run 兜底。
//
// 为什么不做"创建/删除 bus"：那是 AudioBusLayout 资源的改动，属于资源/文件
// 工具的范围；这一组只回答"现在有哪些 bus、各自多大声"。

#include "servers/audio/audio_server.h"

#include "dispatch/tool_registry.h"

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

const ParamSpec kAudioBusSetParams[] = {
	{ "bus", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"音频总线名，如 Master / Music / SFX" },
	{ "volume_db", "float", false, dv_none(), -80, 24, false, nullptr,
			"音量（dB），-80..24；省略则不改" },
	{ "mute", "bool", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"是否静音；省略则不改" },
};

const ToolDef kAudioTools[] = {
	{ "audio.bus.list", "audio", "engine.read",
			"列出音频总线：名称、索引、音量 dB、是否静音/独奏",
			"T1", false, false, false, nullptr, 0, &_tool_audio_bus_list },
	{ "audio.bus.set", "audio", "scene.write",
			"设置一条音频总线的音量/静音（运行状态，不进撤销栈），支持 dry_run",
			"T2", false, true, false, kAudioBusSetParams, 3, &_tool_audio_bus_set },
};

} // namespace

void register_audio_tools(ToolRegistry &r_registry) {
	for (const ToolDef &def : kAudioTools) {
		r_registry.add(def);
	}
}

} // namespace agenthost
