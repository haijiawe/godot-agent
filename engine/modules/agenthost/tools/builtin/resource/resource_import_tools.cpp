/**************************************************************************/
/*  resource_import_tools.cpp                                             */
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

// resource_import_tools.cpp
// 资源重导入这一组工具：resource.reimport / resource.reimport_all。它们共享
// "把导入切成小片、交给 TaskQueue 分帧推进"的机制（_ReimportTaskState /
// _reimport_step / _reimport_state_free）与全工程收集可导入文件的走树 helper。
//
// 这一组依赖编辑器文件系统（EditorFileSystem / ResourceFormatImporter），所以
// 相关 helper 与实现分支都在 #ifdef TOOLS_ENABLED 里；template 构建下两个工具
// 返回 Unsupported。路径沙箱仍复用 resource_internal.h（template 也要校验路径）。
//
// 工具函数、ParamSpec、ToolDef 子表同处本文件匿名命名空间；子注册函数
// register_resource_import_tools 声明见 resource_internal.h。

#include "tools/builtin/resource/resource_internal.h"

#include "core/io/file_access.h"
#include "core/os/memory.h"
#include "core/variant/array.h"

#include "event/task_queue.h"

#ifdef TOOLS_ENABLED
#include "core/io/resource_importer.h"
#include "editor/file_system/editor_file_system.h"
#endif

namespace agenthost {

namespace {

using namespace resource_detail;

// resource.reimport 一次最多提交多少路径。
constexpr int kMaxReimportPaths = 256;

// 异步导入每片多少个文件。选 8 的理由：单片耗时要在 2000us 的任务预算内，
// 而单文件导入在冷缓存下就可能上百微秒；8 个是"大多数文件类型能一片过完"的量级。
static const int kReimportChunkSize = 8;

// 全工程重导入一次最多处理多少个文件。默认值刻意比上限低很多：默认场景是
// "导入缓存看起来坏了，刷一遍"，而一口气把两万个文件全排上队会让编辑器在
// 接下来的几分钟里一直有后台负担。要全量就显式把 limit 抬上去。
static const int64_t kReimportAllDefaultLimit = 2000;
static const int64_t kReimportAllMaxLimit = 20000;

// 异步导入的任务状态。由 TaskQueue 负责释放（见 event/task_queue.h 的
// TaskUserFreeFn）——提交方在一次 tools.call 里就返回了，活不到任务结束。
struct _ReimportTaskState {
	Vector<String> paths;
	int reimported = 0;
};

#ifdef TOOLS_ENABLED
bool _reimport_step(void *p_user, int p_index, String &r_error) {
	_ReimportTaskState *state = static_cast<_ReimportTaskState *>(p_user);
	if (state == nullptr) {
		r_error = String::utf8("任务状态丢失");
		return false;
	}

	EditorFileSystem *efs = EditorFileSystem::get_singleton();
	if (efs == nullptr) {
		// 编辑器文件系统在退出/切工程期间会短暂消失。这只是"现在不行"，
		// 但任务里没有重试机制，所以按失败结束并说清楚原因。
		r_error = String::utf8("编辑器文件系统还没就绪（首帧扫描未完成，或正在切换工程）");
		return false;
	}

	const int begin = p_index * kReimportChunkSize;
	const int end = MIN(begin + kReimportChunkSize, int(state->paths.size()));
	PackedStringArray chunk;
	for (int i = begin; i < end; i++) {
		chunk.push_back(state->paths[i]);
	}
	efs->reimport_files(chunk);
	state->reimported += int(chunk.size());
	return end < state->paths.size();
}

void _reimport_state_free(void *p_user) {
	memdelete(static_cast<_ReimportTaskState *>(p_user));
}

// 把整棵资源树里"真的被导入过"的文件收集起来。
//
// 为什么要自己走树：EditorFileSystem 只提供按目录查询，没有"列出全部可导入
// 文件"的接口。
//
// 判据是"有没有导入器认这个文件"，用 ResourceFormatImporter::get_importer_by_file()。
// 不要用 get_file_import_is_valid()：那个字段对 TextFile/OtherFile 也返回 true
// （见 editor_file_system.cpp:1315 与 :1535 的
// `(type == "TextFile" || type == "OtherFile") ? true : ...`），于是 .tscn/.log/.gd
// 这些根本不需要导入的文件也会被算进来——实测一个空工程收集到的是
// `res://main.tscn` 和 `res://engine.log`，重导入它们毫无意义。
//
// 也不要用"旁边有没有 .import 文件"：那个旁文件只有**导入过一次之后**才存在，
// 于是刚写进工程的资源永远进不了这个列表（实测写一个 .svg 进去，等 10 秒也没有
// .import），而"新资源还没导入过"恰恰是最需要 reimport 的场景。
static void _collect_importable_recursive(EditorFileSystemDirectory *p_dir, Vector<String> &r_out, int p_max) {
	if (p_dir == nullptr || int(r_out.size()) >= p_max) {
		return;
	}
	const int files = p_dir->get_file_count();
	for (int i = 0; i < files; i++) {
		if (int(r_out.size()) >= p_max) {
			return;
		}
		const String path = p_dir->get_file_path(i);
		ResourceFormatImporter *importer = ResourceFormatImporter::get_singleton();
		if (importer == nullptr) {
			continue;
		}
		if (importer->get_importer_by_file(path).is_null()) {
			continue;
		}
		r_out.push_back(path);
	}
	const int dirs = p_dir->get_subdir_count();
	for (int i = 0; i < dirs; i++) {
		if (int(r_out.size()) >= p_max) {
			return;
		}
		_collect_importable_recursive(p_dir->get_subdir(i), r_out, p_max);
	}
}
#endif // TOOLS_ENABLED

// ---------------------------------------------------------------------------
// resource.reimport
// ---------------------------------------------------------------------------

ToolOutcome _tool_resource_reimport(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	const Array paths = args["paths"];

	if (paths.is_empty()) {
		Dictionary data;
		data["param"] = "paths";
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("paths 不能是空数组"), data);
	}
	if (paths.size() > kMaxReimportPaths) {
		Dictionary data;
		data["count"] = paths.size();
		data["max"] = kMaxReimportPaths;
		return ToolOutcome::failure(rpc::ErrorCode::QuotaExceeded,
				String::utf8("单次最多重导入 256 个路径"), data);
	}

	// 先把全部路径过一遍沙箱再动手：不允许"前 3 个合法、第 4 个越界"
	// 这种部分成功——它会留下一个说不清的中间状态。
	Vector<String> localized;
	for (int i = 0; i < paths.size(); i++) {
		const Variant &item = paths[i];
		if (item.get_type() != Variant::STRING) {
			Dictionary data;
			data["param"] = "paths";
			data["index"] = i;
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("paths 的元素必须是字符串"), data);
		}
		const String raw = item;
		ResolvedPath rp;
		String reason;
		if (!_resolve_path(raw, false, rp, reason)) {
			return _path_failure(raw, reason);
		}
		if (!FileAccess::exists(rp.absolute)) {
			Dictionary data;
			data["path"] = rp.localized;
			data["index"] = i;
			return ToolOutcome::failure(rpc::ErrorCode::NotFound,
					vformat(String::utf8("路径不存在：%s"), rp.localized), data);
		}
		localized.push_back(rp.localized);
	}

	const bool async_requested = bool(args.get("async", false));

	// 计划阶段：dry_run 只报"会重导入哪些"，不碰文件系统。
	Array planned;
	for (const String &p : localized) {
		planned.push_back(p);
	}

	if (p_ctx.dry_run) {
		Dictionary result;
		// dry_run 刻意**没有** task_id / queued：预演不起任务，回一个 task_id
		// 会让 agent 去等一个永远不会来的 task.finished（specs/tools/scene.toml
		// 头部全局约定第 3 条：没有的字段就别出现）。
		result["would_reimport"] = planned;
		result["count"] = planned.size();
		return ToolOutcome::success(result);
	}

	// 异步分支：立刻返回 task_id，导入被切片、每帧推进一片。
	//
	// 注意它放在 dry_run 之后：dry_run 是"只看不动"，无论 async 与否都不该
	// 起任务——否则 dry_run 会留下一个真的在跑的任务，那是最糟的组合。
	if (async_requested) {
#ifndef TOOLS_ENABLED
		// 模板构建没有编辑器文件系统，也就没有"分帧导入"这回事。
		return ToolOutcome::failure(rpc::ErrorCode::Unsupported,
				String::utf8("resource.reimport 需要编辑器构建（template 构建没有导入器）"), Dictionary());
#else
		// 没有队列就没有异步。这时**必须**退回来，不能假装排上了队：
		// 调用方拿到 task_id 会去等 task.finished，而它永远不会来。
		if (p_ctx.tasks == nullptr) {
			return ToolOutcome::failure(rpc::ErrorCode::Unsupported,
					String::utf8("本进程没有异步任务队列（模板构建或未注入），请用 async=false 同步导入"),
					Dictionary());
		}

		_ReimportTaskState *state = memnew(_ReimportTaskState);
		state->paths = localized;

		const int chunks = (int(localized.size()) + kReimportChunkSize - 1) / kReimportChunkSize;
		String error;
		const String task_id = p_ctx.tasks->submit("resource.reimport", chunks, &_reimport_step,
				state, error, &_reimport_state_free);
		if (task_id.is_empty()) {
			// submit 失败时**不**接管 state（约定：失败返回空 id 且不释放 user），
			// 所以这里必须自己收——否则每被拒一次就漏一份路径数组。
			memdelete(state);
			Dictionary data;
			data["count"] = localized.size();
			data["fix"] = String::utf8("等已有任务结束后重试，或改用 async=false 同步导入");
			return ToolOutcome::failure(rpc::ErrorCode::QuotaExceeded, error, data);
		}

		Dictionary result;
		result["task_id"] = task_id;
		result["queued"] = true;
		result["count"] = localized.size();
		// chunks 与 task.progress 的 total 同源：agent 不必自己算"还有几帧"。
		result["chunks"] = chunks;
		return ToolOutcome::success(result);
#endif // TOOLS_ENABLED
	}

#ifdef TOOLS_ENABLED
	EditorFileSystem *efs = EditorFileSystem::get_singleton();
	if (efs == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("编辑器文件系统还没就绪（首帧扫描未完成）"), Dictionary());
	}

	// 同步阻塞。reimport_files() 返回时导入已经做完——这是实现事实，
	// 所以 spec 的 async 必须是 false（M1–M3 阶段不允许有假 async：
	// 声称异步却阻塞主线程，会让调用方按"稍后轮询"来设计，最后超时）。
	// 与其藏起来，不如把阻塞时长如实报出去：agent 可以据此决定
	// "这次调用值不值"，人也能看出卡顿是谁造成的。
	const uint64_t t0 = OS::get_singleton()->get_ticks_usec();
	efs->reimport_files(localized);
	const uint64_t t1 = OS::get_singleton()->get_ticks_usec();

	Dictionary result;
	result["reimported"] = localized.size();
	// 用小数表示：几十微秒的导入也是真阻塞，取整成 0 会让人以为没干活。
	result["blocked_ms"] = double(t1 - t0) / 1000.0;
	return ToolOutcome::success(result);
#else
	return ToolOutcome::failure(rpc::ErrorCode::Unsupported,
			String::utf8("resource.reimport 需要编辑器构建（template 构建没有导入器）"), Dictionary());
#endif
}

// ---------------------------------------------------------------------------
// resource.reimport_all
// ---------------------------------------------------------------------------

// 全工程强制重导入。
//
// 与 resource.reimport 的区别：那个要你先把路径凑齐，这个自己走资源树。
// 存在意义是"导入缓存看起来坏了"这种场景——比如 .godot 目录被删、换机器、
// 或者导入器升级之后，一条命令把所有带导入器的资源刷一遍，比让模型去猜
// 哪些文件需要重导入可靠得多。
//
// 为什么必须异步：真实工程动辄几千个可导入文件，同步跑会把编辑器卡死几十秒，
// 而主线程卡住时连 agent 自己的请求都进不来——调用方等不到返回，只能超时。
// 所以这里没有 async 开关，它**总是**分帧推进。
ToolOutcome _tool_resource_reimport_all(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	int64_t limit = kReimportAllDefaultLimit;
	if (args.has("limit")) {
		const Variant raw = args["limit"];
		if (raw.get_type() != Variant::INT && raw.get_type() != Variant::FLOAT) {
			Dictionary data;
			data["param"] = "limit";
			data["fix"] = String::utf8("limit 给整数，例如 2000");
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("limit 必须是整数"), data);
		}
		limit = int64_t(raw);
	}
	if (limit <= 0) {
		Dictionary data;
		data["param"] = "limit";
		data["fix"] = String::utf8("limit 给个正数；想全量就把 limit 设成上限 20000");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("limit 必须大于 0"), data);
	}
	const int cap = int(MIN<int64_t>(limit, kReimportAllMaxLimit));

#ifndef TOOLS_ENABLED
	return ToolOutcome::failure(rpc::ErrorCode::Unsupported,
			String::utf8("resource.reimport_all 需要编辑器构建（template 构建没有导入器）"), Dictionary());
#else
	EditorFileSystem *efs = EditorFileSystem::get_singleton();
	if (efs == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("编辑器文件系统还没就绪（首帧扫描未完成，或正在切换工程）"),
				Dictionary());
	}

	Vector<String> collected;
	_collect_importable_recursive(efs->get_filesystem(), collected, cap);

	if (collected.is_empty()) {
		Dictionary result;
		result["count"] = 0;
		result["queued"] = false;
		result["note"] = String::utf8("这台工程的资源树里没有可导入的文件（.tscn/.gd 之类不需要导入）");
		return ToolOutcome::success(result);
	}

	if (p_ctx.dry_run) {
		Dictionary result;
		const int sample = MIN(20, int(collected.size()));
		Array preview;
		for (int i = 0; i < sample; i++) {
			preview.push_back(collected[i]);
		}
		result["count"] = collected.size();
		result["would_reimport"] = preview;
		result["truncated_preview"] = int(collected.size()) > sample;
		return ToolOutcome::success(result);
	}

	if (p_ctx.tasks == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::Unsupported,
				String::utf8("本进程没有异步任务队列（模板构建或未注入）"),
				Dictionary());
	}

	_ReimportTaskState *state = memnew(_ReimportTaskState);
	state->paths = collected;

	const int chunks = (int(collected.size()) + kReimportChunkSize - 1) / kReimportChunkSize;
	String error;
	const String task_id = p_ctx.tasks->submit("resource.reimport_all", chunks, &_reimport_step,
			state, error, &_reimport_state_free);
	if (task_id.is_empty()) {
		// submit 失败不接管 state（约定），自己收。
		memdelete(state);
		Dictionary data;
		data["count"] = collected.size();
		data["fix"] = String::utf8("等已有任务结束后重试，或先用 limit 调小批次");
		return ToolOutcome::failure(rpc::ErrorCode::QuotaExceeded, error, data);
	}

	Dictionary result;
	result["task_id"] = task_id;
	result["queued"] = true;
	result["count"] = collected.size();
	result["chunks"] = chunks;
	return ToolOutcome::success(result);
#endif // TOOLS_ENABLED
}

// ---------------------------------------------------------------------------
// 声明表（本组两个工具）
//
// 每个参数的 name/type/required/default/min/max 都必须与
// specs/tools/resource.toml 完全一致——这份表同时是 tools.schema 的来源，
// 改一边不改另一边，agent 看到的 schema 就开始骗它。
//
// 注意：dry_run 不在任何一张表里。它是**协议级**参数，由 dispatcher 统一
// 校验并填进 ToolContext::dry_run，工具不该自己再声明一遍。
// ---------------------------------------------------------------------------

const ParamSpec kResourceReimportParams[] = {
	// 原来的 force 是装饰性参数：EditorFileSystem::reimport_files()
	// 总是重新走导入器，"跳过未变化文件"由导入器自己按 .md5 判断，
	// 我们没有任何方式让它更强。留一个不起作用的参数等于骗调用方。
	{ "paths", "array", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"要重新导入的路径列表（res:// 下，元素为 string）" },
	// async 是**真的**异步：立刻返回 task_id，导入被切成小片、每帧推进一片，
	// 进度走 task.progress / task.finished 事件。默认 false = 老行为（同步阻塞）。
	// 之所以两者都留：同步路径有它的用处（脚本里"改完源文件立刻读回结果"），
	// 而大工程里一次导入几百毫秒，帧就掉下去了。
	{ "async", "bool", false, dv_bool(false), INT64_MIN, INT64_MAX, false, nullptr,
			"true = 立刻返回 task_id 并分帧推进（进度见 task.progress/task.finished）；false（默认）= 同步阻塞，返回时导入已完成" },
};


const ParamSpec kResourceReimportAllParams[] = {
	// 只留一个"这批最多干多少"的旋钮。没有 async 开关：这条命令本身就不可能
	// 同步跑完（见实现处的注释），给了开关反而会有人传 false 把编辑器卡死。
	{ "limit", "int", false, dv_int(2000), 1, 20000, false, nullptr,
			"一次最多处理多少个可导入文件（上限 20000）。默认 2000；工程比这个大就分批调" },
};

const ToolDef kResourceImportTools[] = {
	{ "resource.reimport", "resource", "resource.write",
			"重新导入资源（改了源文件后让引擎刷新）。默认同步阻塞，async=true 则返回 task_id 分帧推进",
			"T2", false, true, true, kResourceReimportParams, 2, &_tool_resource_reimport },
	{ "resource.reimport_all", "resource", "resource.write",
			"全工程强制重导入（自己走资源树，不需要给路径）。总是异步：立刻回 task_id，进度见 task.progress/task.finished",
			"T2", false, true, true, kResourceReimportAllParams, 1, &_tool_resource_reimport_all },
};

} // namespace

void register_resource_import_tools(ToolRegistry &r_registry) {
	for (const ToolDef &def : kResourceImportTools) {
		r_registry.add(def);
	}
}

} // namespace agenthost