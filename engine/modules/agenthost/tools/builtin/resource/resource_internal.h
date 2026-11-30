/**************************************************************************/
/*  resource_internal.h                                                   */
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

// resource_internal.h
// 资源/文件/引擎/截图工具的跨组共享 helper：base64 编码、路径沙箱（ResolvedPath /
// _resolve_path / _canonical_for_compare）、统一的路径失败错误。九个工具的实现按概念
// 分在 resource_fs_tools.cpp、resource_import_tools.cpp、engine_render_tools.cpp；
// 各组的 ParamSpec 与 ToolDef 子表就在各自文件里，子注册函数声明在本头末尾。
//
// 为什么拆出这个子目录：这九个工具原先与全部 helper 挤在同一个 1580 行的 TU 里，
// 超过 1500 行上限；而 tools/builtin 的直接子项已到布局规则 3 的宽度上限，不能再在那里
// 平铺新文件，所以按"分组"收进 resource/ 子目录（宽度换目录，不换文件数）。
//
// 只把真正被多个组文件用到的 helper 放进这里；只被一组用的 helper 留在那组的 .cpp 里。
// 这些 helper 在 template 构建里也要可用（fs.* 不依赖编辑器），所以本头**不**包
// #ifdef TOOLS_ENABLED——这一点与 input_internal.h（纯编辑器工具）不同。

#pragma once

#include "core/config/project_settings.h"
#include "core/os/os.h"
#include "core/string/ustring.h"
#include "core/templates/vector.h"
#include "core/variant/dictionary.h"

#include "dispatch/tool_registry.h"
#include "protocol/errors.h"

namespace agenthost {
namespace resource_detail {

// ---------------------------------------------------------------------------
// 硬上限（共享设计说明）
//
// 这些数字的共同理由是同一个：工具在主线程上跑，而 agent 一次可能对着一棵
// 20 万节点的工程目录按 recursive=true 全量扫。任何"遍历"都必须有界，否则
// 一条请求就能把编辑器的帧率按到地板上（docs/08 §4）。
//
// 具体的上限常量按"谁用谁持有"分散在各组 .cpp 里：列目录/读写/二进制探测的上限在
// resource_fs_tools.cpp，重导入的在 resource_import_tools.cpp，截图的在
// engine_render_tools.cpp。这里只留这条共同理由，避免每组各抄一遍。
// ---------------------------------------------------------------------------

// 自己实现 base64，而不是用 Marshalls 单例。
//
// 理由不是"重复造轮子"，而是两点具体收益：
//   1. 少一个全局单例依赖：Marshalls 是 Object 单例，在极早期/导出包里
//      取不到时会让截图工具整条失败，而这个编码是纯函数，不该有这种失败模式；
//   2. 可以在 test 里直接比对照表，不必起引擎。
// 代价是 30 行代码，且必须自己保证正确性——下面每 3 字节出 4 字符，
// 末组按 RFC 4648 用 '=' 补齐。
// 先把 ASCII 码点攒进字节缓冲，最后一次性转成 String。
// 不逐字符 out += ... 的理由：那是 O(n) 次 String 追加，1MB 的图会变成
// 百万次堆操作；这里只有一次分配 + 一次 utf8 转换。
static String _base64_encode(const Vector<uint8_t> &p_data) {
	static const char tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	const int64_t len = p_data.size();
	if (len <= 0) {
		return String();
	}
	Vector<uint8_t> ascii;
	// 4/3 膨胀后的长度一定塞得进 int（真正进到这里的数据受帧上限约束）。
	ascii.resize(int(((len + 2) / 3) * 4));
	const uint8_t *src = p_data.ptr();
	uint8_t *dst = ascii.ptrw();
	int64_t i = 0;
	int64_t o = 0;
	while (i + 3 <= len) {
		const uint32_t n = (uint32_t(src[i]) << 16) | (uint32_t(src[i + 1]) << 8) | uint32_t(src[i + 2]);
		dst[o++] = uint8_t(tbl[(n >> 18) & 0x3F]);
		dst[o++] = uint8_t(tbl[(n >> 12) & 0x3F]);
		dst[o++] = uint8_t(tbl[(n >> 6) & 0x3F]);
		dst[o++] = uint8_t(tbl[n & 0x3F]);
		i += 3;
	}
	const int64_t rem = len - i;
	if (rem == 1) {
		const uint32_t n = uint32_t(src[i]) << 16;
		dst[o++] = uint8_t(tbl[(n >> 18) & 0x3F]);
		dst[o++] = uint8_t(tbl[(n >> 12) & 0x3F]);
		dst[o++] = uint8_t('=');
		dst[o++] = uint8_t('=');
	} else if (rem == 2) {
		const uint32_t n = (uint32_t(src[i]) << 16) | (uint32_t(src[i + 1]) << 8);
		dst[o++] = uint8_t(tbl[(n >> 18) & 0x3F]);
		dst[o++] = uint8_t(tbl[(n >> 12) & 0x3F]);
		dst[o++] = uint8_t(tbl[(n >> 6) & 0x3F]);
		dst[o++] = uint8_t('=');
	}
	return String::utf8(reinterpret_cast<const char *>(ascii.ptr()), int(ascii.size()));
}

// ---------------------------------------------------------------------------
// 路径沙箱
//
// agent 给的路径**必须**被收敛到一个已知根目录之内。这里的威胁模型不是
// "agent 恶意"——而是"agent 幻觉出一个路径"。它会把系统根目录、任意盘符路径、
// ../../ 之类的东西当真，然后我们拿它去开文件。所以拒绝要发生在开文件之前，
// 且拒绝理由要能让人看懂（agent 会读到这条消息并据此改）。
//
// 两层检查，故意冗余：
//   1. 语法层：只认 res:// 与 user://；剥掉前缀后不许有盘符、不许有 ..
//      （用 simplify_path 折叠 a/../b 这类伪装）；
//   2. 落地层：globalize_path 之后再比对绝对路径前缀。第 1 层但凡因为
//      Godot 的路径处理有意外而漏了，第 2 层还能兜住。
// ---------------------------------------------------------------------------

struct ResolvedPath {
	// 回给 agent 看的规范化形式，例如 "res://art/player.png"。
	// 一定回这个而不是绝对路径：绝对路径是本机事实，不该进协议。
	String localized;
	// 磁盘上的绝对路径，只在本进程内用来开文件。
	String absolute;
	bool is_user = false;
};

// 把路径规整成"可比较的绝对形式"：统一分隔符、去尾斜杠、转小写。
// Windows 文件系统大小写不敏感，不做小写化的话 res://Art 与 res://art
// 会被判成两个不同的根，前缀检查就会误拒。
static String _canonical_for_compare(const String &p_path) {
	String s = p_path.replace("\\", "/");
	while (s.length() > 1 && s.ends_with("/")) {
		s = s.substr(0, s.length() - 1);
	}
	return s.to_lower();
}

static bool _resolve_path(const String &p_input, bool p_allow_user, ResolvedPath &r_out, String &r_reason) {
	const String input = p_input.strip_edges();
	if (input.is_empty()) {
		r_reason = String::utf8("path 不能为空");
		return false;
	}

	// 前缀判断走小写副本，但切分用原文的长度：String::substr 的索引是按字符算的，
	// 而 ASCII 前缀的小写化不改变长度。
	const String lower = input.to_lower();
	String root_scheme;
	String relative;
	bool is_user = false;

	if (lower.begins_with("res://")) {
		root_scheme = "res://";
		relative = input.substr(6);
	} else if (lower.begins_with("user://")) {
		if (!p_allow_user) {
			r_reason = String::utf8("这个工具只接受 res:// 路径（写用户数据请用 fs.* 工具）");
			return false;
		}
		root_scheme = "user://";
		relative = input.substr(7);
		is_user = true;
	} else {
		// 绝对路径与裸相对路径一律拒绝。理由：裸相对路径的基准是"当前工作目录"，
		// 而引擎的工作目录在编辑器里、导出包里、我们的测试里各不相同——
		// 允许它等于允许 agent 在三种环境下改到三个不同的文件。
		r_reason = String::utf8("只接受 res:// 或 user:// 开头的路径；绝对路径与相对路径都不接受");
		return false;
	}

	// 反斜杠先统一：否则 "a\..\..\etc" 在 simplify_path 眼里只是一个长文件名。
	relative = relative.replace("\\", "/");

	// 盘符 / URI 逃逸。"协议前缀 + 盘符"与"协议前缀 + 嵌套 URI"都属于
	// 同一类攻击：在 res:// 里再写一次绝对路径。
	if (relative.contains(":")) {
		r_reason = String::utf8("路径里不允许出现冒号（疑似盘符或 URI）");
		return false;
	}

	// simplify_path 把 "a/../b" 折成 "b"、把 "//" 折成一个，这样 "res://a/../../x"
	// 折叠后必然以 ".." 开头，一次检查就能拦住所有层级混用。
	String simplified = relative.simplify_path();

	if (simplified == ".." || simplified.begins_with("../")) {
		r_reason = String::utf8("路径逃出根目录（含 ..）");
		return false;
	}
	if (simplified.begins_with("/")) {
		// "res:///absolute" 这类：前缀之后多了一个斜杠，等价于写了绝对路径。
		simplified = simplified.substr(1);
	}
	if (simplified == ".") {
		simplified = "";
	}
	// 折叠之后又冒出 scheme，说明 simplify_path 把前缀吃进了正文。
	if (simplified.to_lower().contains("://")) {
		r_reason = String::utf8("路径不合法（含嵌套的协议前缀）");
		return false;
	}

	const String localized = root_scheme + simplified;
	const String absolute = ProjectSettings::get_singleton()->globalize_path(localized);

	if (absolute.is_empty()) {
		r_reason = String::utf8("无法把路径映射到磁盘（项目还没打开？）");
		return false;
	}

	// 第二层：落地后必须仍在根目录之内。
	const String root_abs = is_user
			? OS::get_singleton()->get_user_data_dir()
			: ProjectSettings::get_singleton()->globalize_path("res://");
	const String root_cmp = _canonical_for_compare(root_abs);
	const String abs_cmp = _canonical_for_compare(absolute);
	// 用 root_cmp + "/" 比较，避免"工程 A"被"工程 AB"前缀命中。
	if (abs_cmp != root_cmp && !abs_cmp.begins_with(root_cmp + "/")) {
		r_reason = String::utf8("路径落在项目目录之外");
		return false;
	}

	r_out.localized = localized;
	r_out.absolute = absolute;
	r_out.is_user = is_user;
	return true;
}

// 统一的"路径解析失败 → 错误结果"。
static ToolOutcome _path_failure(const String &p_input, const String &p_reason) {
	Dictionary data;
	data["path"] = p_input;
	data["reason"] = p_reason;
	return ToolOutcome::failure(rpc::ErrorCode::PathDenied, p_reason, data);
}

} // namespace resource_detail

// ---------------------------------------------------------------------------
// 子注册函数。定义分散在三个组文件（工具函数 + ParamSpec + 子表同处一个文件），
// 由本目录的 resource_tools.cpp 里的 register_resource_tools 按原表顺序汇总调用。
// 对外的 register_resource_tools(ToolRegistry&) 签名与语义不变。
// ---------------------------------------------------------------------------

void register_resource_fs_tools(ToolRegistry &r_registry);
void register_resource_import_tools(ToolRegistry &r_registry);
void register_engine_render_tools(ToolRegistry &r_registry);
void register_resource_material_tools(ToolRegistry &r_registry);

} // namespace agenthost