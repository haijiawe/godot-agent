/**************************************************************************/
/*  logs_tools.cpp                                                        */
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

// logs_tools.cpp
// 日志读取这一组：logs.list / logs.read。
//
// 为什么值得单独一组工具：日志是唯一一种"agent 自己出错之后最需要看"的数据。
// 它不写盘、不进撤销栈、不碰场景树——只读，所以四个标志位里 undo / dry_run /
// async 全是 false，能力位复用 engine.read，不新增能力。
//
// 两条硬约束，都是"别把只读工具做成会改环境的东西"：
//   1. 来源写死在 kLogSources 里，不做成可配路径。日志文件在哪是引擎自己的事实，
//      让参数决定等于允许把读能力指到任意文件上，那就成了 fs.read 的绕过口。
//   2. 文件不存在一律 exists=false + 空 lines，不报错、**绝不创建文件**。
//      替调用方建一个空的 agenthost.log，会让下一次的 exists 判断开始说假话。
//
// 回给 agent 的 path 一律是 user:// 形式：绝对路径是本机事实（用户名、盘符、
// 目录布局），不该进协议。与 resource 那组同一条铁律。

#include "tools/builtin/logs/logs_tools.h"

#include "core/io/file_access.h"
#include "core/os/os.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"

namespace agenthost {

namespace {

// ---------------------------------------------------------------------------
// 来源表
//
// 顺序 = logs.list 的返回顺序 = 规格里列举来源的顺序。加来源就改这张表
// （外加 specs/tools/logs.toml 的 values 与 tests/integration/test_logs.py 的名单）。
// ---------------------------------------------------------------------------

struct LogSourceSpec {
	const char *name; // 协议里的 source 取值，出现在 enum 的 values 里
	const char *file_name; // user://logs/ 下的文件名
};

const LogSourceSpec kLogSources[] = {
	{ "editor", "godot.log" },
	{ "agent", "agenthost.log" },
};
constexpr int kLogSourceCount = 2;

// 一次最多返回多少行，与 specs/tools/logs.toml 的 max 保持一致。
constexpr int kMaxLines = 5000;

// 统计总行数时的读块大小。只数 '\n' 字节、不解码，所以块边界切在多字节
// 字符中间也无害——这是"能对大文件数行数"的前提。
constexpr int kCountChunkBytes = 256 * 1024;

// 取尾部的窗口：从文件末尾往回找，命中行数不够就放大窗口，直到撞到文件头
// 或撞上 kMaxTailScanBytes。分块是为了不把整个 godot.log 一次性拉进内存
// （日志轮转之后它可能相当大）。
constexpr int64_t kTailWindowStart = 64 * 1024;
constexpr int64_t kMaxTailScanBytes = 4 * 1024 * 1024;

String _logs_dir() {
	return OS::get_singleton()->get_user_data_dir() + "/logs";
}

// 磁盘上的真实路径，只给 FileAccess 用，绝不回给 agent。
String _absolute_path(int p_source) {
	return _logs_dir() + "/" + String(kLogSources[p_source].file_name);
}

// 回给 agent 的路径：user:// 形式。
String _localized_path(int p_source) {
	return "user://logs/" + String(kLogSources[p_source].file_name);
}

// 找不到返回 -1。调用方负责把 -1 翻成 invalid_params。
int _find_source(const String &p_name) {
	for (int i = 0; i < kLogSourceCount; i++) {
		if (p_name == String(kLogSources[i].name)) {
			return i;
		}
	}
	return -1;
}

// level 是**按行文本匹配**，不是结构化解析：Godot 的日志行本来就长这样
// （"ERROR: ..." / "WARNING: ..."），没有任何结构化字段可以依。
// 代价是行内容里恰好出现这些词也会被算进去——这是文本匹配的已知代价，
// 规格的 description 里如实写了。
bool _line_matches_level(const String &p_line, const String &p_level) {
	if (p_level == "error") {
		return p_line.contains("ERROR");
	}
	if (p_level == "warning") {
		return p_line.contains("WARNING");
	}
	return true;
}

// 数整个文件的行数（是文件总行数，不是返回了几行——agent 要靠这两个数的
// 差别判断"我看到的是不是全部"）。行数 = '\n' 的个数，末尾若没有换行则
// 还要补一行（"a\nb" 是 2 行，"a\nb\n" 也是 2 行）。
int64_t _count_lines(Ref<FileAccess> p_file) {
	p_file->seek(0);
	int64_t lines = 0;
	int last_byte = -1;
	while (true) {
		Vector<uint8_t> chunk = p_file->get_buffer(kCountChunkBytes);
		if (chunk.size() == 0) {
			break;
		}
		for (int i = 0; i < chunk.size(); i++) {
			if (chunk[i] == '\n') {
				lines++;
			}
		}
		last_byte = int(chunk[chunk.size() - 1]);
	}
	if (last_byte >= 0 && last_byte != '\n') {
		lines++;
	}
	return lines;
}

struct TailScan {
	Vector<String> lines; // 最后 p_want 行（已过 level 过滤），按文件顺序
	bool truncated = false; // 上面还有没返回的行（被 lines 上限或大小窗口裁掉）
};

// 从文件末尾往回找 p_want 行。命中不够就放大窗口重来（简单、无状态，
// 比维护一个跨块的部分行缓冲可靠：后者要处理块边界上的半行与半个多字节
// 字符，错一次就是日志内容错位）。
TailScan _scan_tail(Ref<FileAccess> p_file, int64_t p_total_bytes, int p_want, const String &p_level) {
	TailScan out;
	int64_t window = kTailWindowStart;
	while (true) {
		const int64_t offset = p_total_bytes > window ? p_total_bytes - window : 0;
		const int64_t to_read = p_total_bytes - offset;

		Vector<uint8_t> buffer;
		if (to_read > 0) {
			p_file->seek(offset);
			buffer = p_file->get_buffer(to_read);
		}
		String text;
		if (buffer.size() > 0) {
			text = String::utf8((const char *)buffer.ptr(), int(buffer.size()));
		}

		// 窗口边界可能切在半个多字节字符或半行中间。起始偏移不为 0 时，
		// 第一个元素一定是半行，直接丢掉——它本来也不在"尾部"里。
		Vector<String> parts = text.split("\n", true);
		if (!parts.is_empty() && parts[parts.size() - 1].is_empty()) {
			// 末尾那个空元素是行终止符，不是一行。
			parts.remove_at(parts.size() - 1);
		}
		const int first = offset > 0 ? 1 : 0;

		Vector<String> matched;
		for (int i = first; i < parts.size(); i++) {
			if (_line_matches_level(parts[i], p_level)) {
				matched.push_back(parts[i]);
			}
		}

		const bool reached_head = offset == 0;
		if (matched.size() >= p_want || reached_head || window >= kMaxTailScanBytes) {
			const int from = int(MAX(int64_t(0), matched.size() - p_want));
			for (int i = from; i < matched.size(); i++) {
				out.lines.push_back(matched[i]);
			}
			// 撞到文件头：只有"匹配行比要的多"才算裁。没撞到文件头：
			// 更上面的行根本没看，一律算裁（宁可说真话，别让 agent 以为拿全了）。
			out.truncated = reached_head ? matched.size() > p_want : true;
			break;
		}
		window *= 2;
	}
	return out;
}

// ---------------------------------------------------------------------------
// logs.list
// ---------------------------------------------------------------------------

Dictionary _describe_source(int p_source) {
	Dictionary entry;
	entry["source"] = String(kLogSources[p_source].name);
	entry["path"] = _localized_path(p_source);

	int64_t size_bytes = 0;
	bool exists = false;
	Error open_error = OK;
	Ref<FileAccess> f = FileAccess::open(_absolute_path(p_source), FileAccess::READ, &open_error);
	if (f.is_valid()) {
		exists = true;
		size_bytes = int64_t(f->get_length());
		f->close();
	}
	entry["size_bytes"] = size_bytes;
	entry["exists"] = exists;
	return entry;
}

ToolOutcome _tool_logs_list(ToolContext &p_ctx) {
	(void)p_ctx;
	Array files;
	for (int i = 0; i < kLogSourceCount; i++) {
		files.push_back(_describe_source(i));
	}
	Dictionary result;
	// 不存在也照样列出来：agent 要能先问"有没有"，而不是靠 logs.read 报错去猜。
	result["files"] = files;
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// logs.read
// ---------------------------------------------------------------------------

ToolOutcome _tool_logs_read(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	const String source_name = args.has("source") ? String(args["source"]) : String("editor");
	const int source = _find_source(source_name);
	if (source < 0) {
		// enum 通常在 dispatcher 那层就被拒了；这里再判一次是因为工具的直接
		// 调用路径（内部复用、将来的批量入口）绕得过 dispatcher。
		Dictionary data;
		data["source"] = source_name;
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				vformat(String::utf8("source 只能是 editor 或 agent，收到 %s"), source_name), data);
	}

	int want = args.has("lines") ? int(args["lines"]) : 200;
	want = CLAMP(want, 1, kMaxLines);

	const String level = args.has("level") ? String(args["level"]) : String("all");
	if (level != "all" && level != "error" && level != "warning") {
		Dictionary data;
		data["level"] = level;
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				vformat(String::utf8("level 只能是 all / error / warning，收到 %s"), level), data);
	}

	Dictionary result;
	result["source"] = String(kLogSources[source].name);
	result["path"] = _localized_path(source);

	Error open_error = OK;
	Ref<FileAccess> f = FileAccess::open(_absolute_path(source), FileAccess::READ, &open_error);
	if (f.is_null()) {
		// 不存在不是错误：全新的项目可能一次都还没写过日志。对着不存在的文件
		// 回 -32007 会逼 agent 每次都先 try 一遍，而事实就是 exists=false。
		result["lines"] = Array();
		result["total_lines"] = int64_t(0);
		result["truncated"] = false;
		result["size_bytes"] = int64_t(0);
		result["exists"] = false;
		return ToolOutcome::success(result);
	}

	const int64_t size_bytes = int64_t(f->get_length());
	const int64_t total_lines = _count_lines(f);
	const TailScan scan = _scan_tail(f, size_bytes, want, level);
	f->close();

	Array lines;
	for (const String &line : scan.lines) {
		lines.push_back(line);
	}

	result["lines"] = lines;
	result["total_lines"] = total_lines;
	result["truncated"] = scan.truncated;
	result["size_bytes"] = size_bytes;
	// 文件在的时候也带上 exists=true：两个工具的形状一致，调用方不必分情况。
	result["exists"] = true;
	return ToolOutcome::success(result);
}

} // namespace

// ---------------------------------------------------------------------------
// 声明表（本组两个工具）
//
// 每个参数的 name/type/required/default/min/max/values 都必须与
// specs/tools/logs.toml 完全一致——这份表同时是 tools.schema 的来源，
// 改一边不改另一边，agent 看到的 schema 就开始骗它。
//
// dry_run 不在表里：它是协议级参数，由 dispatcher 统一校验并填进
// ToolContext::dry_run，工具不该自己再声明一遍（本组也不支持预演）。
// ---------------------------------------------------------------------------

const ParamSpec kLogsReadParams[] = {
	{ "source", "enum", false, dv_str("editor"), INT64_MIN, INT64_MAX, false, "editor|agent",
			"读哪一份日志：editor = 引擎/编辑器进程的 godot.log，agent = agenthost 模块的 agenthost.log" },
	{ "lines", "int", false, dv_int(200), 1, 5000, true, nullptr,
			"返回尾部多少行（文件总行数看 total_lines，不是这个数）" },
	{ "level", "enum", false, dv_str("all"), INT64_MIN, INT64_MAX, false, "all|error|warning",
			"按行**文本匹配**过滤：error 只留含 ERROR 的行，warning 只留含 WARNING 的行。"
			"这是文本匹配，不是结构化解析——行里恰好出现这些词也会被算进去" },
};

const ToolDef kLogsTools[] = {
	{ "logs.list", "logs", "engine.read",
			"列出可读的日志来源与文件状态（来源、路径、大小、是否存在）。不存在不报错，exists=false",
			"T1", false, false, false, nullptr, 0, &_tool_logs_list },
	{ "logs.read", "logs", "engine.read",
			"读日志尾部（默认 editor 的 godot.log 最近 200 行）。可按行文本过滤 ERROR/WARNING；文件不存在返回 exists=false 与空 lines，不报错",
			"T1", false, false, false, kLogsReadParams, 3, &_tool_logs_read },
};

const int kLogsToolCount = int(sizeof(kLogsTools) / sizeof(kLogsTools[0]));

void register_logs_tools(ToolRegistry &r_registry) {
	for (int i = 0; i < kLogsToolCount; i++) {
		r_registry.add(kLogsTools[i]);
	}
}

} // namespace agenthost