/**************************************************************************/
/*  engine_render_tools.cpp                                               */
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

// engine_render_tools.cpp
// 引擎身份/性能 + 截图这一组工具：engine.info / engine.stats / render.screenshot。
// 它们的共同点是"读取引擎与渲染器的运行时状态"，共享 AgentHost 统计 helper
// （_agent_stats，按名字取单例，避免反向依赖 layer 4 的 runtime/）。
//
// render.screenshot 复用 resource_internal.h 的 _base64_encode；截图的帧上限
// 常量（kScreenshotEnvelopeReserve / kMaxBase64Chars / kScreenshotMinWidth）
// 只被这一组用，留在本文件。
//
// 工具函数、ParamSpec、ToolDef 子表同处本文件匿名命名空间；子注册函数
// register_engine_render_tools 声明见 resource_internal.h。

#include "tools/builtin/resource/resource_internal.h"

#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/image.h"
#include "core/object/object.h"
#include "core/templates/hash_set.h"
#include "core/variant/array.h"

#include "main/main.h"
#include "main/performance.h"
#include "scene/main/scene_tree.h"
#include "scene/main/viewport.h"
#include "scene/main/window.h"
#include "servers/display/display_server.h"
#include "servers/rendering/rendering_server.h"

#ifdef RD_ENABLED
#include "servers/rendering/rendering_device.h"
#endif

#ifdef TOOLS_ENABLED
#include "editor/editor_interface.h"
#include "editor/scene/3d/node_3d_editor_plugin.h"
#include "editor/scene/3d/node_3d_editor_viewport.h"
#endif

namespace agenthost {

namespace {

using namespace resource_detail;

// 截图 base64 之外还要留给 JSON 信封（方法名、id、其它字段）的余量。
constexpr int64_t kScreenshotEnvelopeReserve = 8192;
// base64 会膨胀 4/3，最终一帧里 base64 字符串的长度上限就是这个值。
constexpr int64_t kMaxBase64Chars = int64_t(rpc::kMaxFrameBytes) - kScreenshotEnvelopeReserve;
// 截图缩小到小于这个宽度还不达标就放弃（再小也没有视觉价值了）。
constexpr int kScreenshotMinWidth = 64;

// ---------------------------------------------------------------------------
// AgentHost 的统计
//
// 为什么不 #include "runtime/agent_runtime.h"：runtime/ 是 layer 4，
// tools/builtin/ 是 layer 3，只能 3 → 2。为了拿一段统计数字把依赖方向
// 反过来，会让整个分层失去意义（check-layout.py 也会报）。
//
// 换成运行时按名字取单例：拿不到就返回空字典。副作用是这个工具在
// "AgentHost 不存在"的宿主里也能用，只是 agent 段为空——这正是想要的。
// ---------------------------------------------------------------------------

Dictionary _agent_stats() {
	Dictionary out;
	Engine *engine = Engine::get_singleton();
	if (engine == nullptr) {
		return out;
	}
	Object *host = engine->get_singleton_object(StringName("AgentHost"));
	if (host == nullptr || !host->has_method(StringName("get_stats"))) {
		return out;
	}
	const Variant stats = host->call(StringName("get_stats"));
	if (stats.get_type() == Variant::DICTIONARY) {
		out = stats;
	}
	return out;
}

// 清零 dispatch 的延迟直方图。返回是否真的清到了（没有 AgentHost 时 false）。
// engine.stats(reset=true) 专用：基准要先热身、再清零、再等窗口，才能把
// 引擎启动帧的残余从 max 里赶出去，否则 max 永远是启动那一帧。
bool _reset_agent_stats() {
	Engine *engine = Engine::get_singleton();
	if (engine == nullptr) {
		return false;
	}
	Object *host = engine->get_singleton_object(StringName("AgentHost"));
	if (host == nullptr || !host->has_method(StringName("reset_stats"))) {
		return false;
	}
	host->call(StringName("reset_stats"));
	return true;
}

// ---------------------------------------------------------------------------
// engine.info
// ---------------------------------------------------------------------------

Dictionary _agent_endpoint_summary() {
	Dictionary out;
	const Dictionary stats = _agent_stats();
	if (stats.is_empty()) {
		return out;
	}
	// 只挑"端口/协议/会话"这层，不把整份统计塞进来：
	// engine.info 是身份查询，细粒度性能数字在 engine.stats。
	const char *const keys[] = { "listening", "listen_port", "protocol_version", "sessions", "tools" };
	for (const char *key : keys) {
		if (stats.has(key)) {
			out[key] = stats[key];
		}
	}
	return out;
}

ToolOutcome _tool_engine_info(ToolContext &p_ctx) {
	Engine *engine = Engine::get_singleton();
	if (engine == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::InternalError,
				String::utf8("Engine 单例不可用"), Dictionary());
	}

	const Dictionary version_info = engine->get_version_info();

	// version 给一行可读串，build 给结构化的构建身份。
	// 分开的理由：agent 判断"能不能用某个 4.8 特性"要看 major/minor（结构化），
	// 而它写日志、回消息时要用一行串（可读）。两者都留，比让控制面拼字符串好。
	String version_string = version_info.has("string") ? String(version_info["string"]) : String();

	Dictionary build;
	const char *const build_keys[] = { "build", "hash", "timestamp", "hex", "status" };
	for (const char *key : build_keys) {
		if (version_info.has(key)) {
			build[key] = version_info[key];
		}
	}

	const bool is_editor = engine->is_editor_hint();

	Dictionary result;
	result["version"] = version_string;
	result["mode"] = is_editor ? String("editor") : String("runtime");
	result["platform"] = OS::get_singleton() != nullptr ? OS::get_singleton()->get_name() : String();
	result["arch"] = engine->get_architecture_name();
	result["editor"] = is_editor;
	result["project_path"] = ProjectSettings::get_singleton()->globalize_path("res://");
	result["agents"] = _agent_endpoint_summary();
	result["build"] = build;
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// engine.stats
// ---------------------------------------------------------------------------

Dictionary _stats_frame() {
	Dictionary out;
	Performance *perf = Performance::get_singleton();
	if (perf == nullptr) {
		return out;
	}
	// 单位写进键名：Performance 的 TIME_* 是秒，memory 是字节，
	// 不加单位的数字在 agent 手里一定被误读成毫秒。
	out["fps"] = perf->get_monitor(Performance::TIME_FPS);
	out["process_time_s"] = perf->get_monitor(Performance::TIME_PROCESS);
	out["physics_process_time_s"] = perf->get_monitor(Performance::TIME_PHYSICS_PROCESS);
	return out;
}

Dictionary _stats_memory() {
	Dictionary out;
	Performance *perf = Performance::get_singleton();
	if (perf == nullptr) {
		return out;
	}
	out["static_bytes"] = perf->get_monitor(Performance::MEMORY_STATIC);
	out["static_max_bytes"] = perf->get_monitor(Performance::MEMORY_STATIC_MAX);
	out["message_buffer_max_bytes"] = perf->get_monitor(Performance::MEMORY_MESSAGE_BUFFER_MAX);
	out["video_mem_bytes"] = perf->get_monitor(Performance::RENDER_VIDEO_MEM_USED);
	out["texture_mem_bytes"] = perf->get_monitor(Performance::RENDER_TEXTURE_MEM_USED);
	out["buffer_mem_bytes"] = perf->get_monitor(Performance::RENDER_BUFFER_MEM_USED);
	return out;
}

Dictionary _stats_objects() {
	Dictionary out;
	Performance *perf = Performance::get_singleton();
	if (perf == nullptr) {
		return out;
	}
	out["object_count"] = perf->get_monitor(Performance::OBJECT_COUNT);
	out["resource_count"] = perf->get_monitor(Performance::OBJECT_RESOURCE_COUNT);
	out["node_count"] = perf->get_monitor(Performance::OBJECT_NODE_COUNT);
	out["orphan_node_count"] = perf->get_monitor(Performance::OBJECT_ORPHAN_NODE_COUNT);
	return out;
}

ToolOutcome _tool_engine_stats(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	// include 是"只要这几段"。给空 = 全给；给了但不认识 = 报错。
	// 为什么不静默忽略：agent 传错了段名却收到空字典，会以为"这台机器没数据"。
	HashSet<String> wanted;
	bool all = true;
	if (args.has("include")) {
		const Array list = args["include"];
		if (list.size() > 0) {
			all = false;
			for (int i = 0; i < list.size(); i++) {
				const Variant &item = list[i];
				if (item.get_type() != Variant::STRING) {
					Dictionary data;
					data["param"] = "include";
					data["index"] = i;
					return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
							String::utf8("include 的元素必须是字符串"), data);
				}
				const String name = item;
				if (name != "frame" && name != "memory" && name != "objects" && name != "agent") {
					Dictionary data;
					data["param"] = "include";
					data["name"] = name;
					Array allowed;
					allowed.push_back(String("frame"));
					allowed.push_back(String("memory"));
					allowed.push_back(String("objects"));
					allowed.push_back(String("agent"));
					data["allowed"] = allowed;
					return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
							vformat(String::utf8("include 不认识段 \"%s\""), name), data);
				}
				wanted.insert(name);
			}
		}
	}

	Dictionary result;
	if (args.has("reset") && bool(args["reset"])) {
		result["reset"] = _reset_agent_stats();
	}
	if (all || wanted.has("frame")) {
		result["frame"] = _stats_frame();
	}
	if (all || wanted.has("memory")) {
		result["memory"] = _stats_memory();
	}
	if (all || wanted.has("objects")) {
		result["objects"] = _stats_objects();
	}
	if (all || wanted.has("agent")) {
		result["agent"] = _agent_stats();
	}
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// render.screenshot
//
// 这是"agent 能不能自己看见结果"的关键工具（docs/14 的硬规则：UX 写操作
// 必须回传截图或状态快照）。所以它的失败原因必须说清楚——agent 拿不到图
// 时最需要知道的是"是 headless 没有渲染，还是视口还没画第一帧"。
// ---------------------------------------------------------------------------

// 把图缩到不超过 p_max_width。返回是否真的缩过。
bool _fit_width(Ref<Image> &r_img, int p_max_width) {
	if (r_img.is_null() || r_img->get_width() <= p_max_width) {
		return false;
	}
	const int new_w = p_max_width;
	const int new_h = MAX(1, r_img->get_height() * new_w / r_img->get_width());
	r_img->resize(new_w, new_h, Image::INTERPOLATE_BILINEAR);
	return true;
}

Vector<uint8_t> _encode_image(const Ref<Image> &p_img, const String &p_format) {
	if (p_format == "jpeg") {
		// 0.85：视觉自查够用，体积大约是同图 PNG 的 1/3。
		return p_img->save_jpg_to_buffer(0.85f);
	}
	if (p_format == "webp") {
		// lossy=false 走无损；透明通道在截图场景里比体积重要。
		return p_img->save_webp_to_buffer(false, 0.85f);
	}
	return p_img->save_png_to_buffer();
}

// save_to 的落盘只有 PNG：截图是验收证据，不该被有损编码改变颜色。
// 返回 false 时 r_error 已经是给人看的中文原因，调用方直接填 precondition_failed。
bool _save_png_to(const Ref<Image> &p_img, const String &p_save_to, String &r_absolute, String &r_error, int64_t &r_bytes) {
	const String path = p_save_to.strip_edges();
	if (!path.begins_with("res://") && !path.begins_with("user://")) {
		r_error = String::utf8("save_to 必须是 res:// 或 user:// 下的路径");
		return false;
	}
	if (!path.to_lower().ends_with(".png")) {
		r_error = String::utf8("save_to 只写 PNG，路径必须以 .png 结尾");
		return false;
	}
	ProjectSettings *ps = ProjectSettings::get_singleton();
	if (ps == nullptr) {
		r_error = String::utf8("ProjectSettings 不可用，无法把逻辑路径转成绝对路径");
		return false;
	}
	const String absolute = ps->globalize_path(path);
	if (absolute.is_empty()) {
		r_error = String::utf8("save_to 逻辑路径无法落地（项目根未初始化？）");
		return false;
	}
	const String dir = absolute.get_base_dir();
	if (!dir.is_empty()) {
		const Error mk = DirAccess::make_dir_recursive_absolute(dir);
		if (mk != OK && mk != ERR_ALREADY_EXISTS) {
			r_error = String::utf8("save_to 的父目录无法创建（错误码 ") + itos(int(mk)) + String::utf8("）：") + dir;
			return false;
		}
	}
	const Error err = p_img->save_png(absolute);
	if (err != OK) {
		r_error = String::utf8("截图无法写入 save_to（错误码 ") + itos(int(err)) + String::utf8("）：") + path;
		return false;
	}
	Error read_err = OK;
	const Vector<uint8_t> written = FileAccess::get_file_as_bytes(absolute, &read_err);
	if (read_err != OK) {
		r_error = String::utf8("截图写入后回读失败（错误码 ") + itos(int(read_err)) + String::utf8("）：") + path;
		return false;
	}
	r_absolute = absolute;
	r_bytes = int64_t(written.size());
	return true;
}

#ifdef TOOLS_ENABLED
// 固定视角只动编辑器的轨道相机，不创建临时场景/相机：截图必须和用户
// 当前看到的场景完全一致（含 gizmo、选中框和环境），换一套渲染管线就
// 不再是"验收证据"了。set_state/get_state 是编辑器自己的相机入口
// （node_3d_editor_viewport.cpp:5329 / 5170）。
Node3DEditorViewport *_main_3d_viewport() {
	Node3DEditor *editor = Node3DEditor::get_singleton();
	return editor != nullptr ? editor->get_editor_viewport(0) : nullptr;
}

bool _view_rotation(const String &p_view, real_t &r_x, real_t &r_y) {
	if (p_view == "top") {
		// 俯视：forward = (0,-1,0)。x_rotation 为正时相机向下看（同一套
		// 欧拉角约定见 editor_ui_internal.h 的 _camera3d_to_dict）。
		r_x = 90.0f;
		r_y = 0.0f;
		return true;
	}
	if (p_view == "front") {
		r_x = 0.0f;
		r_y = 0.0f;
		return true;
	}
	if (p_view == "right") {
		r_x = 0.0f;
		r_y = 90.0f;
		return true;
	}
	if (p_view == "back") {
		r_x = 0.0f;
		r_y = 180.0f;
		return true;
	}
	return false;
}

bool _view_state_matches(const Dictionary &p_a, const Dictionary &p_b) {
	const Vector3 pa = p_a.get("position", Vector3());
	const Vector3 pb = p_b.get("position", Vector3());
	return pa.is_equal_approx(pb) &&
			Math::is_equal_approx(double(p_a.get("x_rotation", 0.0f)), double(p_b.get("x_rotation", 0.0f))) &&
			Math::is_equal_approx(double(p_a.get("y_rotation", 0.0f)), double(p_b.get("y_rotation", 0.0f))) &&
			Math::is_equal_approx(double(p_a.get("distance", 1.0f)), double(p_b.get("distance", 1.0f))) &&
			bool(p_a.get("orthogonal", false)) == bool(p_b.get("orthogonal", false));
}
#endif

ToolOutcome _tool_render_screenshot(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	const String viewport_kind = args.has("viewport") ? String(args["viewport"]) : String("editor");
	const String format = args.has("format") ? String(args["format"]) : String("png");
	const int max_width = args.has("max_width") ? int(args["max_width"]) : 1280;
	const String view = args.has("view") ? String(args["view"]).to_lower() : String("current");
	const String save_to = args.has("save_to") ? String(args["save_to"]).strip_edges() : String();

	if (view != "current" && view != "top" && view != "front" && view != "right" && view != "back") {
		Dictionary data;
		data["param"] = "view";
		Array allowed;
		allowed.push_back(String("current"));
		allowed.push_back(String("top"));
		allowed.push_back(String("front"));
		allowed.push_back(String("right"));
		allowed.push_back(String("back"));
		data["allowed"] = allowed;
		data["fix"] = String::utf8("view 取 current/top/front/right/back；只有编辑器 3D 主视口支持多视角");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				vformat(String::utf8("未知的 view：%s"), view), data);
	}
	if (!save_to.is_empty()) {
		if ((!save_to.begins_with("res://") && !save_to.begins_with("user://")) || !save_to.to_lower().ends_with(".png")) {
			Dictionary data;
			data["param"] = "save_to";
			data["fix"] = String::utf8("例如 user://shots/top.png；父目录会自动创建");
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("save_to 必须是 res:// 或 user:// 下的 .png 路径"), data);
		}
	}

	const bool is_editor = Engine::get_singleton()->is_editor_hint();

	Viewport *viewport = nullptr;

#ifdef TOOLS_ENABLED
	if (viewport_kind == "editor") {
		EditorInterface *ei = EditorInterface::get_singleton();
		if (ei != nullptr) {
			// 3D 主视口优先：编辑器默认视图是 3D，agent 十有八九想看它。
			// 拿不到（例如启动在 2D 主屏）再退到 2D。
			viewport = ei->get_editor_viewport_3d(0);
			if (viewport == nullptr) {
				viewport = ei->get_editor_viewport_2d();
			}
		}
	}
#endif

	if (viewport_kind == "game" && is_editor) {
		// 编辑器内嵌的游戏窗口不是这里的 root viewport（root 是编辑器本身），
		// 而 EditorInterface 没有对外暴露"正在运行的游戏视口"。
		// 与其返回一张"整个编辑器界面"冒充游戏画面，不如明确说做不到——
		// agent 拿到错的图会做出完全错误的判断。
		return ToolOutcome::failure(rpc::ErrorCode::Unsupported,
				String::utf8("编辑器里还没有独立游戏视口可截（内嵌游戏窗口未接入）；请在非编辑器运行模式截 game 视口"),
				Dictionary());
	}

	if (viewport == nullptr && !is_editor) {
		// 纯运行模式：root window 就是游戏视口。
		SceneTree *tree = SceneTree::get_singleton();
		if (tree != nullptr) {
			viewport = tree->get_root();
		}
	}

	if (viewport == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				is_editor
						? String::utf8("拿不到编辑器视口（编辑器还没建好主界面？）")
						: String::utf8("拿不到根视口（SceneTree 还没就绪？）"),
				Dictionary());
	}

#ifdef TOOLS_ENABLED
	Node3DEditorViewport *camera_vp = nullptr;
	Dictionary saved_camera_state;
	bool camera_moved = false;
	if (view != "current") {
		if (!is_editor) {
			Dictionary data;
			data["reason"] = String::utf8("editor_camera_unavailable");
			return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
					String::utf8("view 多视角只在编辑器的 3D 主视口可用；游戏进程没有编辑器轨道相机"), data);
		}
		if (viewport_kind == "game") {
			Dictionary data;
			data["reason"] = String::utf8("game_viewport_unavailable");
			return ToolOutcome::failure(rpc::ErrorCode::Unsupported,
					String::utf8("viewport=game 不支持 view 多视角：内嵌游戏窗口的相机不归编辑器管"), data);
		}
		camera_vp = _main_3d_viewport();
		if (camera_vp == nullptr) {
			return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
					String::utf8("拿不到编辑器 3D 主视口，无法切换固定视角"),
					Dictionary());
		}
		// 多视角必须截 EditorInterface 暴露的 3D 主视口。不要用
		// Node3DEditorViewport::get_viewport_node()：它拿到的是编辑器内部的
		// 另一个 SubViewport，RenderingServer::draw 后纹理不跟着更新，四个
		// 视角会截出同一张旧图（2026-11-30 真机踩过）。原路径在固定视角下
		// 能正确按新相机渲染。
		EditorInterface *ei = EditorInterface::get_singleton();
		viewport = ei != nullptr ? ei->get_editor_viewport_3d(0) : nullptr;
		if (viewport == nullptr) {
			return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
					String::utf8("拿不到编辑器 3D 主视口，无法截固定视角"),
					Dictionary());
		}
		real_t rx = 0.0f;
		real_t ry = 0.0f;
		if (!_view_rotation(view, rx, ry)) {
			Dictionary data;
			data["param"] = "view";
			data["fix"] = String::utf8("view 取 current/top/front/right/back");
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("未知的 view：%s"), view), data);
		}
		saved_camera_state = camera_vp->get_state();
		Dictionary patch;
		patch["x_rotation"] = rx;
		patch["y_rotation"] = ry;
		// 固定视角用正交投影：这是编辑器里 top/front/right/back 的默认语义，
		// 也避免透视距离把远处物体缩成看不清的小点。
		patch["orthogonal"] = true;
		camera_vp->set_state(patch);
		// set_state 只改 cursor（期望值），真正写 Camera3D 的是 update_camera()。
		// 不在这里同步一次，draw() 会按旧 transform 渲染：连续四个视角里后
		// 三个拿到同一张图（2026-11-30 真机踩过）。
		Ref<View3DController> controller = camera_vp->get_controller();
		if (controller.is_valid()) {
			controller->update_camera(0);
		}
		camera_moved = true;
		// ViewportTexture::get_image() 读的是**上一帧已经画完**的纹理；只调
		// RenderingServer::draw()/sync() 不够，相机换了但纹理还是旧的。
		// 编辑器自己的预览截图（editor_interface.cpp:326-329）也是推两帧再取图。
		// 这里必须让相机在“被截的那一帧”仍然生效，所以推帧放在 restore 之前。
		DisplayServer::get_singleton()->process_events();
		Main::iteration();
		Main::iteration();
	}
#else
	if (view != "current") {
		return ToolOutcome::failure(rpc::ErrorCode::Unsupported,
				String::utf8("这个构建没有编辑器（TOOLS_ENABLED=0），不支持 view 多视角"),
				Dictionary());
	}
#endif

	String capture_error;
	Ref<ViewportTexture> texture = viewport->get_texture();
	Ref<Image> image;
	if (texture.is_null()) {
		capture_error = String::utf8("视口还没有可读的纹理：headless 运行（--headless）没有渲染输出，截不了图");
	} else {
		image = texture->get_image();
		if (image.is_null() || image->is_empty()) {
			capture_error = String::utf8("视口纹理是空的：可能还没画过第一帧");
		}
	}

#ifdef TOOLS_ENABLED
	if (camera_moved) {
		camera_vp->set_state(saved_camera_state);
		Ref<View3DController> controller = camera_vp->get_controller();
		if (controller.is_valid()) {
			controller->update_camera(0);
		}
		const Dictionary after = camera_vp->get_state();
		if (!_view_state_matches(saved_camera_state, after)) {
			Dictionary data;
			data["reason"] = String::utf8("camera_restore_failed");
			data["view"] = view;
			data["before"] = saved_camera_state;
			data["after"] = after;
			return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
					String::utf8("固定视角截图后相机状态没能恢复原样；已停止返回图片，请检查编辑器视口"),
					data);
		}
	}
#endif

	if (!capture_error.is_empty()) {
		Dictionary data;
		data["reason"] = String::utf8("no_render_output");
		data["view"] = view;
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, capture_error, data);
	}

	// HDR 2D 的视口纹理会是线性空间，直接存盘会偏暗。编辑器自己的截图
	// （editor_node.cpp:4153-4158）也是这么处理的。
#ifdef RD_ENABLED
	{
		RenderingDevice *rd = RD::get_singleton();
		if (rd != nullptr && RenderingServer::get_singleton()->viewport_is_using_hdr_2d(viewport->get_viewport_rid())) {
			image->linear_to_srgb();
		}
	}
#endif

	bool downscaled = _fit_width(image, max_width);
	Vector<uint8_t> bytes = _encode_image(image, format);

	// base64 会膨胀 4/3，再加上 JSON 信封的余量。超了就把图缩小再编一次：
	// 宁可给 agent 一张小图，也不要让它收到一条"帧太大"的错误——
	// 后者它没法自己解决，而小图它照样能看懂场景。
	while (int64_t(bytes.size()) * 4 / 3 + kScreenshotEnvelopeReserve > int64_t(rpc::kMaxFrameBytes) &&
			image->get_width() > kScreenshotMinWidth) {
		const int next_width = MAX(kScreenshotMinWidth, image->get_width() * 7 / 10);
		const int next_height = MAX(1, image->get_height() * next_width / image->get_width());
		image->resize(next_width, next_height, Image::INTERPOLATE_BILINEAR);
		bytes = _encode_image(image, format);
		downscaled = true;
	}

	// 上限判定放在编码之前估值（bytes * 4/3），编完再精确校验一次：
	// 估算是为了少做一次几十毫秒的编码，精校验是为了不把超限帧发出去。
	if (int64_t(bytes.size()) * 4 / 3 + kScreenshotEnvelopeReserve > int64_t(rpc::kMaxFrameBytes)) {
		Dictionary data;
		data["bytes"] = int64_t(bytes.size());
		data["max_frame_bytes"] = int64_t(rpc::kMaxFrameBytes);
		return ToolOutcome::failure(rpc::ErrorCode::QuotaExceeded,
				String::utf8("缩到最小宽度后仍超过单帧上限；请指定更小的 max_width 或换 jpeg"), data);
	}

	const String base64 = _base64_encode(bytes);

	if (int64_t(base64.length()) > kMaxBase64Chars) {
		Dictionary data;
		data["bytes"] = int64_t(bytes.size());
		data["max_frame_bytes"] = int64_t(rpc::kMaxFrameBytes);
		return ToolOutcome::failure(rpc::ErrorCode::QuotaExceeded,
				String::utf8("缩到最小宽度后仍超过单帧上限；请指定更小的 max_width 或换 jpeg"), data);
	}

	String saved_absolute;
	int64_t saved_bytes = 0;
	if (!save_to.is_empty()) {
		String save_error;
		if (!_save_png_to(image, save_to, saved_absolute, save_error, saved_bytes)) {
			Dictionary data;
			data["reason"] = String::utf8("save_to_unwritable");
			data["save_to"] = save_to;
			return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, save_error, data);
		}
	}

	Dictionary result;
	// __bin__ 由 dispatcher 统一填：只有请求带 blob=true 且解码后超过阈值才会出现。
	// 工具本身只回 base64，避免"工具承诺了旁路、传输层却没接"的两套真相。
	result["base64"] = base64;
	result["width"] = image->get_width();
	result["height"] = image->get_height();
	result["format"] = format;
	result["bytes"] = int64_t(bytes.size());
	result["downscaled"] = downscaled;
	result["view"] = view;
	if (!saved_absolute.is_empty()) {
		result["saved_to"] = save_to;
		result["saved_bytes"] = saved_bytes;
	}
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// 声明表（本组三个工具）
//
// 每个参数的 name/type/required/default/min/max 都必须与
// specs/tools/resource.toml 完全一致——这份表同时是 tools.schema 的来源，
// 改一边不改另一边，agent 看到的 schema 就开始骗它。
//
// 注意：dry_run 不在任何一张表里。它是**协议级**参数，由 dispatcher 统一
// 校验并填进 ToolContext::dry_run，工具不该自己再声明一遍。
// ---------------------------------------------------------------------------

const ParamSpec kEngineStatsParams[] = {
	{ "include", "array", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"只取这些段：frame, memory, objects, agent。省略则全给" },
	{ "reset", "bool", false, dv_bool(false), INT64_MIN, INT64_MAX, false, nullptr,
			"true = 先把 dispatch 的延迟直方图清零再读（计数不动）。基准取干净窗口用" },
};

const ParamSpec kScreenshotParams[] = {
	{ "viewport", "enum", false, dv_str("editor"), INT64_MIN, INT64_MAX, false,
			"editor|game",
			"截编辑器视口还是运行中的游戏视口" },
	{ "view", "enum", false, dv_str("current"), INT64_MIN, INT64_MAX, false,
			"current|top|front|right|back",
			"固定视角；top/front/right/back 只在编辑器 3D 主视口可用，截完会恢复原相机" },
	{ "format", "enum", false, dv_str("png"), INT64_MIN, INT64_MAX, false,
			"png|jpeg|webp",
			"编码格式。jpeg 最小，png 无损，webp 两者兼顾" },
	{ "max_width", "int", false, dv_int(1280), 64, 3840, false, nullptr,
			"超过就等比缩小（省 token 也省传输）" },
	{ "save_to", "string", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"可选：res:// 或 user:// 下的 .png 路径；写盘后仍会回 base64" },
};

const ToolDef kEngineRenderTools[] = {
	{ "engine.info", "engine", "engine.read",
			"引擎版本、运行模式、平台、启动参数、agent 监听端口",
			"T1", false, false, false, nullptr, 0, &_tool_engine_info },
	{ "engine.stats", "engine", "engine.read",
			"性能统计：帧时间、内存、对象数、agent 请求统计",
			"T1", false, false, false, kEngineStatsParams, 2, &_tool_engine_stats },
	{ "render.screenshot", "render", "render.read",
			"截当前视口。返回 base64 图片；tools.call 带 blob=true 时大图改走 __bin__ 二进制旁路。用于 agent 视觉自查",
			"T2", false, false, true, kScreenshotParams, 5, &_tool_render_screenshot },
};

} // namespace

void register_engine_render_tools(ToolRegistry &r_registry) {
	for (const ToolDef &def : kEngineRenderTools) {
		r_registry.add(def);
	}
}

} // namespace agenthost