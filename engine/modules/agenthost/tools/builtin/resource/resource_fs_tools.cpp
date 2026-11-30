/**************************************************************************/
/*  resource_fs_tools.cpp                                                 */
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

// resource_fs_tools.cpp
// 资源元信息 / 句柄属性 / 项目内文件读写这一组工具：resource.info / resource.list /
// resource.get / resource.set / fs.read / fs.write / fs.delete。它们的共同点是"对
// res:// 与 user:// 下的文件做只读查询、文本读写或删除"，或对资源句柄做属性读写，
// 共享路径沙箱（resource_internal.h）与文件元信息 helper。
//
// 工具函数、各自的 ParamSpec、以及这七个工具的 ToolDef 子表都放在本文件的匿名
// 命名空间里（子表引用同文件的函数指针，跨文件不可见的问题就不存在）；对外的
// 子注册函数 register_resource_fs_tools 在命名命名空间里，声明见 resource_internal.h。

#include "tools/builtin/resource/resource_internal.h"

#include "core/core_bind.h"
#include "core/io/config_file.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/resource.h"
#include "core/io/resource_loader.h"
#include "core/io/resource_saver.h"
#include "core/io/resource_uid.h"
#include "core/object/class_db.h"
#include "core/templates/list.h"
#include "core/variant/array.h"

#include "tools/builtin/scene/scene_internal.h"

namespace agenthost {

namespace {

using namespace resource_detail;

// ---------------------------------------------------------------------------
// 硬上限
//
// 这些数字的共同理由是同一个：工具在主线程上跑，而 agent 一次可能对着一棵
// 20 万节点的工程目录按 recursive=true 全量扫。任何"遍历"都必须有界，否则
// 一条请求就能把编辑器的帧率按到地板上（docs/08 §4）。
// ---------------------------------------------------------------------------

// 列目录时最多访问多少个文件条目。超过就置 truncated 并停下。
constexpr int kMaxListVisited = 20000;
// 列目录时最多递归多少层。spec 没有 depth 参数，所以这是实现侧的护栏：
// 真正的工程目录很少有超过 8 层的资源树，超过基本意味着有自引用。
constexpr int kMaxListDepth = 8;
// 最多访问多少个子目录（深度与条目数之外再加一道，防止"一万个空目录"）。
constexpr int kMaxListDirs = 512;
// fs.write 单次最大写入字节数。上限不是随便定的：JSON 帧上限 8MB
// （rpc::kMaxFrameBytes），content 原文进 JSON 还要转义，留一半余量。
constexpr int64_t kMaxWriteBytes = 4 * 1024 * 1024;
// fs.read 读**二进制**时的硬上限。数值与 kMaxWriteBytes 相同（4 MiB）但理由不同：
// 这里卡的是 base64 膨胀 4/3 之后还要装进 8 MiB 的协议帧。
// 关键点是"二进制绝不能截断"——截断的二进制等于损坏，返回它比返回错误更糟。
constexpr int64_t kMaxBinaryReadBytes = 4 * 1024 * 1024;
// 判定"文本还是二进制"时最多看文件头多少字节。
// 为什么不跟 max_bytes 走：max_bytes 是调用方给的读取预算，可能是 1；
// 用 1 个字节判断编码必然误判（半个汉字、PNG 魔数的前几个字节都看着像 ASCII）。
constexpr int64_t kBinaryProbeBytes = 4096;

// 严格 UTF-8 校验（按 RFC 3629 的完整规则）：拒绝过长编码（overlong）、
// UTF-16 代理区码点、超过 U+10FFFF 的码点，以及所有孤立的续字节。
//
// 为什么不用 String::utf8() 当判据：它遇到非法序列会**静默替换**成 U+FFFD
// 而不报错，于是"任何字节流都能被当成文本读出来"。拿它做二进制检测，
// PNG 会变成一串看似正常的乱码交给 agent，后者会基于幻觉继续推理。
//
// p_allow_trailing_incomplete：样本在文件中间被切开时，末尾可能正好落在
// 一个多字节字符的中段。那是"切的位置"而不是"坏数据"，必须容忍，
// 否则 max_bytes 取到 262144 这种非字符边界时，纯文本会被误判成二进制。
bool _is_valid_utf8(const uint8_t *p_data, int p_len, bool p_allow_trailing_incomplete) {
	int i = 0;
	while (i < p_len) {
		const uint8_t b = p_data[i];
		if (b < 0x80) {
			// ASCII 快路径。
			i++;
			continue;
		}
		int extra = 0;
		uint32_t cp = 0;
		uint32_t min_cp = 0;
		if ((b & 0xE0) == 0xC0) {
			extra = 1;
			cp = uint32_t(b & 0x1F);
			min_cp = 0x80;
		} else if ((b & 0xF0) == 0xE0) {
			extra = 2;
			cp = uint32_t(b & 0x0F);
			min_cp = 0x800;
		} else if ((b & 0xF8) == 0xF0) {
			extra = 3;
			cp = uint32_t(b & 0x07);
			min_cp = 0x10000;
		} else {
			// 0x80..0xBF：孤立的续字节；0xF8..0xFF：RFC 3629 已废弃的 5/6 字节序列。
			return false;
		}
		if (i + extra >= p_len) {
			// 末尾不完整。被预算切开时正常，否则就是坏数据。
			return p_allow_trailing_incomplete;
		}
		for (int k = 1; k <= extra; k++) {
			const uint8_t c = p_data[i + k];
			if ((c & 0xC0) != 0x80) {
				return false;
			}
			cp = (cp << 6) | uint32_t(c & 0x3F);
		}
		// 过长编码：例如 0xC0 0x80 表示 U+0000，必须拒绝。
		if (cp < min_cp || cp > 0x10FFFF) {
			return false;
		}
		if (cp >= 0xD800 && cp <= 0xDFFF) {
			return false;
		}
		i += extra + 1;
	}
	return true;
}

// 文件头样本看起来像二进制吗？判据两条：含 NUL 字节，或者不是合法 UTF-8。
//
// NUL 单独判的理由：在合法 UTF-8 里 NUL 只能是 U+0000，而二进制格式里它极常见
// （PNG 的 IHDR 长度、PE 的对齐填充、任何压缩流）。"编辑器能打开带 NUL 的文件"
// 不等于"它该被当文本返回"——agent 拿到一串看不见的 U+0000 只会浪费 token。
bool _looks_binary(const Vector<uint8_t> &p_probe, bool p_may_be_cut) {
	if (p_probe.is_empty()) {
		return false;
	}
	for (int i = 0; i < p_probe.size(); i++) {
		if (p_probe[i] == 0) {
			return true;
		}
	}
	return !_is_valid_utf8(p_probe.ptr(), int(p_probe.size()), p_may_be_cut);
}

// ---------------------------------------------------------------------------
// 文件元信息小工具
// ---------------------------------------------------------------------------

int64_t _file_size_bytes(const String &p_absolute) {
	Ref<FileAccess> f = FileAccess::open(p_absolute, FileAccess::READ);
	if (f.is_null()) {
		return -1;
	}
	return int64_t(f->get_length());
}

// 有没有 .import 侧车文件 = 这个资源是否被导入过。
//
// 为什么不用 EditorFileSystem 查：那个类只在编辑器构建里存在，而这个工具
// 在 template 构建里也要能回答"它导入过没有"。侧车文件是同一事实的磁盘形态，
// 两种构建里都能直接看，而且不依赖编辑器是否已经扫完文件系统。
bool _has_import_sidecar(const String &p_absolute) {
	return FileAccess::exists(p_absolute + ".import");
}

// .import 侧车文件里的导入设置。读不到就给空字典，不报错：
// "没有导入设置"对未导入的资源来说是正常状态，不是错误。
Dictionary _read_import_settings(const String &p_absolute) {
	Dictionary out;
	if (!_has_import_sidecar(p_absolute)) {
		return out;
	}
	Ref<ConfigFile> cfg;
	cfg.instantiate();
	if (cfg->load(p_absolute + ".import") != OK) {
		return out;
	}
	for (const String &section : { String("remap"), String("params"), String("deps") }) {
		if (!cfg->has_section(section)) {
			continue;
		}
		Dictionary part;
		for (const String &key : cfg->get_section_keys(section)) {
			part[key] = cfg->get_value(section, key);
		}
		out[section] = part;
	}
	return out;
}

// 资源类型。对 .tscn/.gd/.png 这类走 ResourceLoader 的类型识别；
// 对 .txt 之类 ResourceLoader 认不出的文件返回空字符串（不是错误）。
String _resource_type_of(const String &p_localized) {
	if (!ResourceLoader::exists(p_localized)) {
		return String();
	}
	return ResourceLoader::get_resource_type(p_localized);
}

// ---------------------------------------------------------------------------
// resource.info
// ---------------------------------------------------------------------------

ToolOutcome _tool_resource_info(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	const String input = args["path"];

	ResolvedPath rp;
	String reason;
	if (!_resolve_path(input, false, rp, reason)) {
		return _path_failure(input, reason);
	}

	// 存在性先查。这里刻意**不**用 ResourceLoader::load()：
	// 加载一个 PackedScene 会实例化依赖、触发 _init、可能跑脚本，
	// 而"读元信息"是个纯查询，不该有副作用。
	const int64_t size = _file_size_bytes(rp.absolute);
	if (size < 0) {
		Dictionary data;
		data["path"] = rp.localized;
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("文件不存在：%s"), rp.localized), data);
	}

	const bool imported = _has_import_sidecar(rp.absolute);
	const String type = _resource_type_of(rp.localized);

	// uid 只有导入过的资源才有。ResourceUID 是全局表，空注册表在极早期
	// （编辑器刚起、还没扫描完）可能拿不到单例，所以做了空指针判断。
	String uid_text;
	const ResourceUID::ID uid = imported ? ResourceLoader::get_resource_uid(rp.localized) : ResourceUID::INVALID_ID;
	if (uid != ResourceUID::INVALID_ID && ResourceUID::get_singleton() != nullptr) {
		uid_text = ResourceUID::get_singleton()->id_to_text(uid);
	}

	const bool want_deps = args.has("dependencies") ? bool(args["dependencies"]) : false;
	Array deps;
	if (want_deps) {
		// get_dependencies 要求资源已被识别；对未导入的原始文件它会打错误日志，
		// 所以先判 imported。空数组比一条误导性的引擎 ERROR 更诚实。
		if (imported) {
			List<String> list;
			ResourceLoader::get_dependencies(rp.localized, &list, false);
			for (const String &dep : list) {
				deps.push_back(dep);
			}
		}
	}

	Dictionary result;
	result["type"] = type;
	result["path"] = rp.localized;
	result["size_bytes"] = size;
	result["imported"] = imported;
	result["uid"] = uid_text;
	result["dependencies"] = deps;
	result["import_settings"] = _read_import_settings(rp.absolute);
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// resource.get / resource.set：资源句柄的实例级属性读写
//
// resource.info 读的是"磁盘上的文件元信息"，回答不了"这个句柄指向的对象现在
// 是什么颜色、材质里挂着哪张纹理"。而 engine.classdb.create 造出来的游离资源
// 没有路径，只能靠句柄访问——所以这两个工具补的是 handle → 属性 的最后一跳。
//
// 边界：只接受 Resource。场景节点句柄必须拒绝（它们的属性由 scene.node.get/set
// 管，混在一起会让 agent 以为资源句柄能读 Node3D.position）。resource.set 不进
// UndoRedo：它改的是游离资源/共享资源，不是场景树里的可撤销动作。
// ---------------------------------------------------------------------------

constexpr int kMaxResourceProperties = 256;

bool _resolve_resource(ToolContext &p_ctx, int p_handle, Resource *&r_res, ToolOutcome &r_failure) {
	HandleStatus status = HandleStatus::UNKNOWN;
	Object *obj = p_ctx.handles->resolve(p_handle, p_ctx.peer_id, status);
	if (status == HandleStatus::STALE) {
		Dictionary data;
		data["handle"] = p_handle;
		r_failure = ToolOutcome::failure(rpc::ErrorCode::StaleHandle,
				String::utf8("句柄指向的对象已被释放（资源被回收，或引擎重启过）"), data);
		return false;
	}
	if (status != HandleStatus::OK || obj == nullptr) {
		Dictionary data;
		data["handle"] = p_handle;
		r_failure = ToolOutcome::failure(rpc::ErrorCode::NotFound,
				String::utf8("句柄不存在（没有 acquire 过，或属于别的会话）"), data);
		return false;
	}
	Resource *res = Object::cast_to<Resource>(obj);
	if (res == nullptr) {
		Dictionary data;
		data["handle"] = p_handle;
		data["class"] = obj->get_class();
		data["expected"] = String("Resource");
		data["got"] = obj->get_class();
		data["fix"] = String::utf8("场景节点用 scene.node.get / scene.node.set；resource.* 只接受 engine.classdb.create 造出的资源句柄");
		r_failure = ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				vformat(String::utf8("句柄 %d 指向的是 %s，不是 Resource"), p_handle, obj->get_class()), data);
		return false;
	}
	r_res = res;
	return true;
}

ToolOutcome _tool_resource_get(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	const int handle = int(args["handle"]);

	Resource *res = nullptr;
	ToolOutcome failure;
	if (!_resolve_resource(p_ctx, handle, res, failure)) {
		return failure;
	}

	Vector<String> requested;
	if (args.has("properties")) {
		const Array list = args["properties"];
		if (list.size() > kMaxResourceProperties) {
			Dictionary data;
			data["param"] = "properties";
			data["max"] = kMaxResourceProperties;
			data["got"] = int(list.size());
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("properties 一次最多 %d 个"), kMaxResourceProperties), data);
		}
		for (int i = 0; i < list.size(); i++) {
			const Variant &item = list[i];
			if (item.get_type() != Variant::STRING) {
				Dictionary data;
				data["param"] = "properties";
				data["index"] = i;
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("properties 的元素必须是字符串"), data);
			}
			requested.push_back(item);
		}
	}

	List<PropertyInfo> all;
	res->get_property_list(&all);

	Dictionary props;
	Array missing;
	bool truncated = false;
	if (requested.is_empty()) {
		int count = 0;
		for (const PropertyInfo &pi : all) {
			if (pi.type == Variant::NIL ||
					(pi.usage & (PROPERTY_USAGE_CATEGORY | PROPERTY_USAGE_GROUP | PROPERTY_USAGE_SUBGROUP)) != 0) {
				continue;
			}
			if (count >= kMaxResourceProperties) {
				truncated = true;
				break;
			}
			props[String(pi.name)] = scene_detail::_jsonable(res->get(pi.name), false, 0);
			count++;
		}
	} else {
		for (const String &name : requested) {
			bool found = false;
			for (const PropertyInfo &pi : all) {
				if (pi.name == StringName(name)) {
					props[name] = scene_detail::_jsonable(res->get(pi.name), false, 0);
					found = true;
					break;
				}
			}
			if (!found) {
				missing.push_back(name);
			}
		}
	}

	Dictionary result;
	result["handle"] = handle;
	result["class"] = res->get_class();
	result["path"] = res->get_path();
	result["properties"] = props;
	result["missing_properties"] = missing;
	result["truncated"] = truncated;
	return ToolOutcome::success(result);
}

ToolOutcome _tool_resource_set(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	const int handle = int(args["handle"]);
	const String property = args["property"];
	const String value_text = args["value"];
	const String value_type = args.has("value_type") ? String(args["value_type"]) : String("auto");

	Resource *res = nullptr;
	ToolOutcome failure;
	if (!_resolve_resource(p_ctx, handle, res, failure)) {
		return failure;
	}

	PropertyInfo info;
	if (!scene_detail::_find_property_info(res, StringName(property), info)) {
		Dictionary data;
		data["handle"] = handle;
		data["property"] = property;
		data["class"] = res->get_class();
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("%s 没有属性 \"%s\""), res->get_class(), property), data);
	}

	Variant parsed;
	String parse_error;
	if (!scene_detail::parse_value_text(value_text, value_type, parsed, parse_error)) {
		Dictionary data;
		data["handle"] = handle;
		data["param"] = "value";
		data["property"] = property;
		data["expected"] = Variant::get_type_name(info.type);
		data["got"] = value_text;
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, parse_error, data);
	}

	Variant value;
	if (!scene_detail::_coerce_property_value(p_ctx, property, info, parsed, value, failure)) {
		failure.error_data["handle"] = handle;
		failure.error_data["param"] = "value";
		return failure;
	}

	const Variant old_value = res->get(StringName(property));

	if (p_ctx.dry_run) {
		Dictionary result;
		result["handle"] = handle;
		result["property"] = property;
		result["old_value"] = scene_detail::_jsonable(old_value, false, 0);
		result["new_value"] = scene_detail::_jsonable(value, false, 0);
		result["would_set"] = true;
		return ToolOutcome::success(result);
	}

	if (!p_ctx.confirmed) {
		Dictionary data;
		data["handle"] = handle;
		data["property"] = property;
		data["old_value"] = scene_detail::_jsonable(old_value, false, 0);
		data["new_value"] = scene_detail::_jsonable(value, false, 0);
		data["confirm_request"] = vformat(String::utf8("设置 %s.%s（直接改资源属性，不进撤销栈）"),
				res->get_class(), property);
		data["fix"] = String::utf8("确认要改，就按协议把 data.confirm_token 原样放进下一次 tools.call 的 params.confirm（30 秒内有效，参数不能改）");
		return ToolOutcome::failure(rpc::ErrorCode::ConfirmationRequired,
				vformat(String::utf8("设置 %s.%s 需要确认"), res->get_class(), property), data);
	}

	res->set(StringName(property), value);

	Dictionary result;
	result["handle"] = handle;
	result["property"] = property;
	result["old_value"] = scene_detail::_jsonable(old_value, false, 0);
	result["new_value"] = scene_detail::_jsonable(res->get(StringName(property)), false, 0);
	result["changed"] = true;
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// resource.load / resource.save：路径 ↔ 句柄的生命周期两端
//
// resource.get/set 只处理"已经有句柄"的资源；engine.classdb.create 能造新资源，
// 但打不开磁盘上已有的 .tres/.res/.tscn。这两个工具把最后一跳补上：
//   load(path) → handle；改完之后 save(handle, path) 落盘。
//
// load 用 ResourceLoader::load 的引用计数对象，必须通过 HandleTable::adopt_ref
// 接管，而不是 acquire_owned（后者假定初始引用=1，会 init_ref 失败并丢所有权）。
// save 是直接写盘、不进撤销栈，所以沿用 fs.write / resource.set 的确认门。
// ---------------------------------------------------------------------------

ToolOutcome _tool_resource_load(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	const String input = args["path"];
	const String type_hint = args.has("type") ? String(args["type"]) : String();

	ResolvedPath rp;
	String reason;
	if (!_resolve_path(input, true, rp, reason)) {
		return _path_failure(input, reason);
	}

	Ref<Resource> loaded = ResourceLoader::load(rp.localized, type_hint, ResourceLoader::CACHE_MODE_REUSE);
	if (loaded.is_null()) {
		Dictionary data;
		data["path"] = rp.localized;
		data["type"] = type_hint;
		data["fix"] = String::utf8("确认路径存在且能被 ResourceLoader 识别；resource.list 可查目录里有什么");
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("加载不到资源 \"%s\""), rp.localized), data);
	}
	if (!type_hint.is_empty() && !loaded->is_class(type_hint)) {
		Dictionary data;
		data["path"] = rp.localized;
		data["expected"] = type_hint;
		data["got"] = loaded->get_class();
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				vformat(String::utf8("资源 \"%s\" 是 %s，不是请求的 %s"), rp.localized, loaded->get_class(), type_hint), data);
	}

	const int handle = p_ctx.handles->adopt_ref(loaded, p_ctx.peer_id);
	if (handle == 0) {
		Dictionary data;
		data["path"] = rp.localized;
		data["limit"] = p_ctx.handles->max_leases();
		data["leases"] = p_ctx.handles->lease_count();
		data["fix"] = String::utf8("断开重连可释放本会话的租约，或减少同时持有的资源数量");
		return ToolOutcome::failure(rpc::ErrorCode::QuotaExceeded,
				String::utf8("句柄租约配额已满，无法登记加载到的资源"), data);
	}

	Dictionary result;
	result["handle"] = handle;
	result["class"] = loaded->get_class();
	result["path"] = loaded->get_path().is_empty() ? rp.localized : loaded->get_path();
	result["requested_path"] = rp.localized;
	result["is_resource"] = true;
	return ToolOutcome::success(result);
}

ToolOutcome _tool_resource_save(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	const int handle = int(args["handle"]);
	const bool overwrite = args.has("overwrite") ? bool(args["overwrite"]) : false;

	Resource *res = nullptr;
	ToolOutcome failure;
	if (!_resolve_resource(p_ctx, handle, res, failure)) {
		return failure;
	}

	const String input = args["path"];
	ResolvedPath rp;
	String reason;
	if (!_resolve_path(input, true, rp, reason)) {
		return _path_failure(input, reason);
	}

	const bool exists = FileAccess::exists(rp.absolute);
	if (exists && !overwrite) {
		Dictionary data;
		data["path"] = rp.localized;
		data["class"] = res->get_class();
		data["reason"] = "already_exists";
		data["fix"] = String::utf8("要覆盖就传 overwrite=true（仍需确认），或换一个目标路径");
		return ToolOutcome::failure(rpc::ErrorCode::Conflict,
				vformat(String::utf8("目标已存在：%s"), rp.localized), data);
	}

	if (p_ctx.dry_run) {
		Dictionary result;
		result["handle"] = handle;
		result["class"] = res->get_class();
		result["path"] = rp.localized;
		result["exists"] = exists;
		result["overwrite"] = overwrite;
		result["would_save"] = true;
		return ToolOutcome::success(result);
	}

	if (!p_ctx.confirmed) {
		Dictionary data;
		data["handle"] = handle;
		data["class"] = res->get_class();
		data["path"] = rp.localized;
		data["exists"] = exists;
		data["overwrite"] = overwrite;
		data["confirm_request"] = vformat(String::utf8("把 %s 保存到 %s（%s，直接写盘，不进撤销栈）"),
				res->get_class(), rp.localized, exists ? String::utf8("覆盖已有文件") : String::utf8("新建文件"));
		data["fix"] = String::utf8("确认要写盘，就按协议把 data.confirm_token 原样放进下一次 tools.call 的 params.confirm（30 秒内有效，参数不能改）");
		return ToolOutcome::failure(rpc::ErrorCode::ConfirmationRequired,
				vformat(String::utf8("保存资源到 %s 需要确认"), rp.localized), data);
	}

	const Error save_err = ResourceSaver::save(res, rp.localized);
	if (save_err != OK) {
		Dictionary data;
		data["handle"] = handle;
		data["class"] = res->get_class();
		data["path"] = rp.localized;
		data["save_error"] = int(save_err);
		data["fix"] = String::utf8("确认扩展名是 ResourceSaver 支持的（.tres/.res 等），且目标目录可写");
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				vformat(String::utf8("保存资源失败（错误码 %d）"), int(save_err)), data);
	}

	Dictionary result;
	result["handle"] = handle;
	result["class"] = res->get_class();
	result["path"] = rp.localized;
	result["saved"] = true;
	result["overwrote"] = exists;
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// resource.create / resource.release：新建与显式释放
//
// create 是 engine.classdb.create 的**受限期**版本：只允许 Resource 子类，
// 因此不需要危险档的反射创建能力位。它只运行引擎自己的 C++ 构造函数，
// 不执行方法/脚本；对象由句柄表 acquire_owned 接管，回收时一并释放。
//
// release 只释放当前会话的一份租约。最后一份租约且对象由表接管时，条目与
// 对象一起回收并留墓碑；树上节点不回收（撤销可能还要用同一个号）。
// ---------------------------------------------------------------------------

void _discard_resource_object(Object *p_object) {
	if (p_object == nullptr) {
		return;
	}
	RefCounted *rc = Object::cast_to<RefCounted>(p_object);
	if (rc != nullptr) {
		// Ref 构造消费 ClassDB::instantiate 留下的初始引用，出作用域自动释放。
		const Ref<RefCounted> discard(rc);
	} else {
		memdelete(p_object);
	}
}

ToolOutcome _tool_resource_create(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	const String class_name = args["type"];
	const StringName cls(class_name);

	if (!ClassDB::class_exists(cls)) {
		Dictionary data;
		data["type"] = class_name;
		data["fix"] = String::utf8("用 engine.classdb.describe 查可实例化的 Resource 子类（如 StandardMaterial3D、GradientTexture2D）");
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("ClassDB 里没有类 \"%s\""), class_name), data);
	}
	if (cls != StringName("Resource") && !ClassDB::is_parent_class(cls, StringName("Resource"))) {
		Dictionary data;
		data["type"] = class_name;
		data["expected"] = String("Resource");
		data["got"] = class_name;
		data["fix"] = String::utf8("resource.create 只造 Resource 子类；场景节点用 scene.node.create");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				vformat(String::utf8("类 \"%s\" 不是 Resource"), class_name), data);
	}
	if (!ClassDB::can_instantiate(cls)) {
		Dictionary data;
		data["type"] = class_name;
		data["fix"] = String::utf8("该类不可实例化（抽象类或引擎内部类）；换一个具体的 Resource 子类");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				vformat(String::utf8("类 \"%s\" 不可实例化"), class_name), data);
	}

	const StringName parent = ClassDB::get_parent_class(cls);
	const String inherits = parent.is_empty() ? String() : String(parent);

	if (p_ctx.dry_run) {
		Dictionary result;
		result["type"] = class_name;
		result["inherits"] = inherits;
		result["would_create"] = true;
		result["dry_run"] = true;
		return ToolOutcome::success(result);
	}

	Object *obj = ClassDB::instantiate(cls);
	if (obj == nullptr) {
		Dictionary data;
		data["type"] = class_name;
		data["fix"] = String::utf8("这通常是引擎内部错误；重试，或换一个可实例化的 Resource 子类");
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				vformat(String::utf8("实例化类 \"%s\" 失败：ClassDB 标记可实例化，但构造返回空"), class_name), data);
	}

	Resource *res = Object::cast_to<Resource>(obj);
	if (res == nullptr) {
		_discard_resource_object(obj);
		Dictionary data;
		data["type"] = class_name;
		data["expected"] = String("Resource");
		data["got"] = class_name;
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				vformat(String::utf8("类 \"%s\" 构造出来的对象不是 Resource"), class_name), data);
	}

	const int handle = p_ctx.handles->acquire_owned(obj, p_ctx.peer_id);
	if (handle == 0) {
		_discard_resource_object(obj);
		Dictionary data;
		data["type"] = class_name;
		data["limit"] = p_ctx.handles->max_leases();
		data["leases"] = p_ctx.handles->lease_count();
		data["fix"] = String::utf8("断开重连可释放本会话的租约，或先 release 不再用的资源句柄");
		return ToolOutcome::failure(rpc::ErrorCode::QuotaExceeded,
				String::utf8("句柄租约配额已满，无法登记新资源"), data);
	}

	Dictionary result;
	result["handle"] = handle;
	result["class"] = res->get_class();
	result["inherits"] = inherits;
	result["is_resource"] = true;
	return ToolOutcome::success(result);
}

ToolOutcome _tool_resource_release(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	const int handle = int(args["handle"]);

	Resource *res = nullptr;
	ToolOutcome failure;
	if (!_resolve_resource(p_ctx, handle, res, failure)) {
		return failure;
	}
	const String cls = res->get_class();

	if (!p_ctx.handles->release_lease(handle, p_ctx.peer_id)) {
		Dictionary data;
		data["handle"] = handle;
		data["class"] = cls;
		data["reason"] = "not_leased";
		data["fix"] = String::utf8("这个句柄本来就没有当前会话的租约；直接重新 resource.load 即可");
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("句柄 %d 没有当前会话的租约"), handle), data);
	}

	Dictionary result;
	result["handle"] = handle;
	result["class"] = cls;
	result["released"] = true;
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// resource.list
// ---------------------------------------------------------------------------

struct ListState {
	Array entries;
	int visited = 0;
	int dirs = 0;
	int matched = 0;
	bool truncated = false;
};

void _scan_dir(const String &p_dir_abs, const String &p_dir_res, int p_depth,
		bool p_recursive, const String &p_type_filter, int p_limit, ListState &r_state) {
	if (r_state.truncated) {
		return;
	}
	if (p_depth > kMaxListDepth || r_state.dirs >= kMaxListDirs) {
		r_state.truncated = true;
		return;
	}

	Error open_error = OK;
	Ref<DirAccess> da = DirAccess::open(p_dir_abs, &open_error);
	if (da.is_null()) {
		return;
	}
	r_state.dirs++;

	// get_files() 返回的是"当前目录下的名字"，不是完整路径。拼路径时
	// 一律用 path_join：Windows 上它会用本机分隔符，而 res:// 形式必须用正斜杠。
	for (const String &name : da->get_files()) {
		if (r_state.truncated) {
			return;
		}
		// .import / .uid 是引擎自己生成的元数据，不是资源。
		// 列出来只会让 agent 以为它们是可读的资源文件。
		if (name.ends_with(".import") || name.ends_with(".uid")) {
			continue;
		}

		r_state.visited++;
		if (r_state.visited > kMaxListVisited) {
			r_state.truncated = true;
			return;
		}

		const String abs = p_dir_abs.path_join(name);
		const String res = p_dir_res.path_join(name);
		const String type = _resource_type_of(res);

		if (!p_type_filter.is_empty() && type != p_type_filter) {
			continue;
		}

		r_state.matched++;
		if (r_state.entries.size() >= p_limit) {
			// 继续数 matched 而不是立刻返回：只有知道"还有更多"才能置 truncated。
			// 但也不再往深处走，避免为了数数把整棵树扫完。
			r_state.truncated = true;
			return;
		}

		Dictionary entry;
		entry["path"] = res;
		entry["type"] = type;
		entry["size_bytes"] = _file_size_bytes(abs);
		entry["imported"] = _has_import_sidecar(abs);
		r_state.entries.push_back(entry);
	}

	if (!p_recursive) {
		return;
	}

	for (const String &name : da->get_directories()) {
		if (r_state.truncated) {
			return;
		}
		// .godot 是引擎的缓存目录，不包含用户资源；递归进去纯属浪费预算。
		if (name == ".godot") {
			continue;
		}
		_scan_dir(p_dir_abs.path_join(name), p_dir_res.path_join(name), p_depth + 1,
				true, p_type_filter, p_limit, r_state);
	}
}

ToolOutcome _tool_resource_list(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	const String input = args.has("path") ? String(args["path"]) : String("res://");

	ResolvedPath rp;
	String reason;
	if (!_resolve_path(input, false, rp, reason)) {
		return _path_failure(input, reason);
	}

	Error dir_error = OK;
	Ref<DirAccess> probe = DirAccess::open(rp.absolute, &dir_error);
	if (probe.is_null()) {
		Dictionary data;
		data["path"] = rp.localized;
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("目录不存在：%s"), rp.localized), data);
	}

	const String type_filter = args.has("type") ? String(args["type"]) : String();
	const bool recursive = args.has("recursive") ? bool(args["recursive"]) : false;
	const int limit = args.has("limit") ? int(args["limit"]) : 200;

	ListState state;
	_scan_dir(rp.absolute, rp.localized, 0, recursive, type_filter, limit, state);

	// limit 被 dispatch 夹取过也要算截断：agent 请求了 99999 而我们只可能给 5000，
	// 相对它的意图这就是截断（与 scene.tree.get 的判据保持一致）。
	Dictionary result;
	result["entries"] = state.entries;
	result["count"] = state.entries.size();
	result["truncated"] = state.truncated || p_ctx.args_clamped;
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// fs.read
// ---------------------------------------------------------------------------

ToolOutcome _tool_fs_read(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	const String input = args["path"];

	ResolvedPath rp;
	String reason;
	if (!_resolve_path(input, true, rp, reason)) {
		return _path_failure(input, reason);
	}

	Error open_error = OK;
	Ref<FileAccess> f = FileAccess::open(rp.absolute, FileAccess::READ, &open_error);
	if (f.is_null()) {
		Dictionary data;
		data["path"] = rp.localized;
		data["error"] = int(open_error);
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("读不到文件：%s"), rp.localized), data);
	}

	const int64_t total = int64_t(f->get_length());
	const int max_bytes = args.has("max_bytes") ? int(args["max_bytes"]) : 262144;

	// 第一步：判文本还是二进制。用固定的文件头样本，而不是"按 max_bytes 读到的那段"。
	// max_bytes 是调用方的预算，可能小到 1 字节；拿 1 个字节判编码必然误判。
	const int64_t probe_len = MIN(total, kBinaryProbeBytes);
	Vector<uint8_t> probe;
	if (probe_len > 0) {
		probe = f->get_buffer(probe_len);
	}
	// 样本被切开时允许末尾有不完整的多字节序列（见 _is_valid_utf8 的说明）。
	const bool binary = _looks_binary(probe, total > probe_len);

	if (binary) {
		// 二进制走 base64 完整返回。三条边界，顺序有讲究：
		//   1. 先卡 4 MiB 硬上限（受 base64 膨胀 + 8 MiB 帧约束），超了没救；
		//   2. 再卡调用方的 max_bytes 预算——二进制不能截断，所以只能让它提高预算；
		//   3. 最后才读全量。
		// 为什么 2 要报错而不是"偷偷读全量"：max_bytes 的语义就是上限，
		// 悄悄越过它会让 agent 以为自己控制住了返回体积。
		if (total > kMaxBinaryReadBytes) {
			Dictionary data;
			data["path"] = rp.localized;
			data["size_bytes"] = total;
			data["max_bytes"] = kMaxBinaryReadBytes;
			return ToolOutcome::failure(rpc::ErrorCode::QuotaExceeded,
					String::utf8("二进制文件超过 4 MiB 上限，无法完整返回（截断的二进制等于损坏）"), data);
		}
		if (total > int64_t(max_bytes)) {
			Dictionary data;
			data["path"] = rp.localized;
			data["size_bytes"] = total;
			data["max_bytes_param"] = int64_t(max_bytes);
			data["required_max_bytes"] = total;
			data["hint"] = String::utf8("二进制必须整体返回；把 max_bytes 提高到不小于 size_bytes 再试");
			return ToolOutcome::failure(rpc::ErrorCode::QuotaExceeded,
					vformat(String::utf8("二进制文件 %d 字节，超过本次 max_bytes=%d；请提高 max_bytes"),
							total, int64_t(max_bytes)),
					data);
		}

		f->seek(0);
		Vector<uint8_t> all;
		if (total > 0) {
			all = f->get_buffer(total);
		}
		f->close();
		if (int64_t(all.size()) != total) {
			// 读的时候文件被改小 / 读失败。不能把短的那段当完整数据发出去。
			Dictionary data;
			data["path"] = rp.localized;
			data["size_bytes"] = total;
			data["read_bytes"] = int64_t(all.size());
			return ToolOutcome::failure(rpc::ErrorCode::InternalError,
					String::utf8("读取过程中文件长度变化，未能完整读取"), data);
		}

		Dictionary result;
		result["content"] = _base64_encode(all);
		result["bytes"] = total;
		// 二进制永远不是"截断的成功"：要么完整，要么上面已经报错。
		result["truncated"] = false;
		result["encoding"] = String("base64");
		return ToolOutcome::success(result);
	}

	// 文本：按 max_bytes 截断是安全的（前 N 字节仍然可读），
	// 与二进制截断的后果完全不同，所以这里允许 truncated=true。
	int64_t to_read = total;
	if (int64_t(max_bytes) < to_read) {
		to_read = int64_t(max_bytes);
	}

	Vector<uint8_t> buffer;
	if (to_read > 0) {
		f->seek(0);
		buffer = f->get_buffer(to_read);
	}
	f->close();

	const bool truncated = total > int64_t(buffer.size());

	int64_t offset = 0;
	// UTF-8 BOM 剥掉：留着的话 agent 看到的第一个字符是不可见的 U+FEFF，
	// 它写回去时会变成双重 BOM。
	if (buffer.size() >= 3 && buffer[0] == 0xEF && buffer[1] == 0xBB && buffer[2] == 0xBF) {
		offset = 3;
	}

	String content;
	if (buffer.size() > offset) {
		content = String::utf8(reinterpret_cast<const char *>(buffer.ptr() + offset), int(buffer.size() - offset));
	}

	Dictionary result;
	result["content"] = content;
	result["bytes"] = int64_t(buffer.size());
	result["truncated"] = truncated;
	// 这里写 utf8 而不是 utf-8：与 encoding=base64 同一套取值风格，
	// 且 spec 的 returns 与假服务端都用这个拼法，避免客户端做两套比较。
	result["encoding"] = String("utf8");
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// fs.write
// ---------------------------------------------------------------------------

ToolOutcome _tool_fs_write(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	const String input = args["path"];
	const String content = args["content"];

	ResolvedPath rp;
	String reason;
	if (!_resolve_path(input, true, rp, reason)) {
		return _path_failure(input, reason);
	}

	const Vector<uint8_t> bytes = content.to_utf8_buffer();
	if (int64_t(bytes.size()) > kMaxWriteBytes) {
		Dictionary data;
		data["path"] = rp.localized;
		data["bytes"] = int64_t(bytes.size());
		data["max_bytes"] = kMaxWriteBytes;
		return ToolOutcome::failure(rpc::ErrorCode::QuotaExceeded,
				String::utf8("单次写入超过 4 MiB 上限（协议帧上限 8 MiB，还要留转义余量）"), data);
	}

	const bool existed = FileAccess::exists(rp.absolute);

	// 覆盖已有文件要用户签字。令牌由 dispatcher 签发并校验（docs/07 §6 确认门），
	// 工具这一侧只回答"这次要覆盖哪个文件"——回 -32012 时必须给出
	// data.confirm_request，否则 dispatcher 判工具实现错误（-32603）。
	//
	// dry_run 不拦：预演不落盘，拦住反而让 agent 没法先问风险。
	if (existed && !p_ctx.dry_run && !p_ctx.confirmed) {
		Dictionary data;
		data["path"] = rp.localized;
		data["existed"] = true;
		data["bytes"] = int64_t(bytes.size());
		data["confirm_request"] = vformat(String::utf8("覆盖已存在的文件 %s（原有内容会被整份替换，且这一步不进撤销栈）"),
				rp.localized);
		data["fix"] = String::utf8("确认要覆盖，就按协议把 data.confirm_token 原样放进下一次 tools.call 的 params.confirm（30 秒内有效，参数不能改）");
		return ToolOutcome::failure(rpc::ErrorCode::ConfirmationRequired,
				vformat(String::utf8("文件 %s 已存在，覆盖需要确认"), rp.localized), data);
	}

	if (p_ctx.dry_run) {
		// dry_run 的语义是"只回答会发生什么"，所以一个字节都不许落盘。
		Dictionary result;
		result["bytes_written"] = int64_t(0);
		result["would_write_bytes"] = int64_t(bytes.size());
		result["path"] = rp.localized;
		result["created"] = !existed;
		return ToolOutcome::success(result);
	}

	Error open_error = OK;
	Ref<FileAccess> f = FileAccess::open(rp.absolute, FileAccess::WRITE, &open_error);
	if (f.is_null()) {
		// 最常见的原因不是权限而是父目录不存在（FileAccess 只建文件不建目录）。
		Dictionary data;
		data["path"] = rp.localized;
		data["error"] = int(open_error);
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("无法写入 %s（父目录不存在或没有写权限）"), rp.localized), data);
	}
	f->store_buffer(bytes);
	f->close();

	Dictionary result;
	result["bytes_written"] = int64_t(bytes.size());
	result["path"] = rp.localized;
	result["created"] = !existed;
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// fs.delete
// ---------------------------------------------------------------------------

// 自底向上删除一棵目录。Godot 的 DirAccess::remove() 只删空目录，所以递归必须
// 自己走一遍；顺序反过来会留下"父目录非空"的半成品。
//
// 不跟随链接：Windows 的 junction / 符号链接一旦被 DirAccess::open() 跟进去，
// 删除就会落到链接目标上（可能在项目外）。这里遇到链接直接报错，让人先决定。
static bool _delete_tree(const String &p_abs, int &r_files, int &r_dirs, String &r_error) {
	Ref<DirAccess> dir = DirAccess::open(p_abs);
	if (dir.is_null()) {
		r_error = vformat(String::utf8("无法打开目录 %s"), p_abs);
		return false;
	}

	const PackedStringArray files = dir->get_files();
	for (int i = 0; i < files.size(); i++) {
		const String name = files[i];
		if (dir->is_link(name)) {
			r_error = vformat(String::utf8("目录内存在符号链接/junction：%s（本工具不跟随链接删除）"), name);
			return false;
		}
		const Error err = dir->remove(name);
		if (err != OK) {
			r_error = vformat(String::utf8("删除文件 %s 失败（错误码 %d）"), name, int(err));
			return false;
		}
		r_files++;
	}

	const PackedStringArray dirs = dir->get_directories();
	for (int i = 0; i < dirs.size(); i++) {
		const String name = dirs[i];
		if (dir->is_link(name)) {
			r_error = vformat(String::utf8("目录内存在符号链接/junction：%s（本工具不跟随链接删除）"), name);
			return false;
		}
		String child_error;
		if (!_delete_tree(p_abs.path_join(name), r_files, r_dirs, child_error)) {
			r_error = child_error;
			return false;
		}
		r_dirs++;
	}

	// 目录句柄本身会占住目录（Windows 上尤其明显）；删除前先放掉。
	dir = Ref<DirAccess>();
	const Error err = DirAccess::remove_absolute(p_abs);
	if (err != OK) {
		r_error = vformat(String::utf8("删除目录 %s 失败（错误码 %d）"), p_abs, int(err));
		return false;
	}
	return true;
}

ToolOutcome _tool_fs_delete(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	const String input = args["path"];
	const bool recursive = args.has("recursive") ? bool(args["recursive"]) : false;

	ResolvedPath rp;
	String reason;
	if (!_resolve_path(input, true, rp, reason)) {
		return _path_failure(input, reason);
	}

	// 删根目录不是"危险操作"，是直接把项目/用户数据目录端掉；无论递归与否都拒绝。
	if (rp.localized == "res://" || rp.localized == "user://") {
		Dictionary data;
		data["path"] = rp.localized;
		data["reason"] = "refuse_root";
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("不能删除项目根目录或用户数据根目录"), data);
	}

	const bool is_dir = DirAccess::dir_exists_absolute(rp.absolute);
	const bool is_file = FileAccess::exists(rp.absolute);
	if (!is_dir && !is_file) {
		Dictionary data;
		data["path"] = rp.localized;
		data["reason"] = "not_found";
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("路径不存在：%s"), rp.localized), data);
	}

	// 根路径本身的链接检查：open() 会跟随链接，必须在打开之前用父目录判。
	const String parent = rp.absolute.get_base_dir();
	const String base = rp.absolute.get_file();
	if (!base.is_empty()) {
		Ref<DirAccess> parent_dir = DirAccess::open(parent);
		if (parent_dir.is_valid() && parent_dir->is_link(base)) {
			Dictionary data;
			data["path"] = rp.localized;
			data["reason"] = "symlink";
			return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
					String::utf8("目标是符号链接/junction；本工具不跟随链接删除"), data);
		}
	}

	if (is_dir && !recursive) {
		Dictionary data;
		data["path"] = rp.localized;
		data["reason"] = "directory_requires_recursive";
		data["fix"] = String::utf8("删目录需要显式传 recursive=true（空目录也一样，避免误删整棵资源树）");
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				vformat(String::utf8("%s 是目录；删目录需要 recursive=true"), rp.localized), data);
	}

	// 删除落盘且不进撤销栈，属于不可逆动作：dry_run 之外一律先要签字。
	// 与 fs.write 的覆盖确认同一套模板（docs/07 §6）。
	if (!p_ctx.dry_run && !p_ctx.confirmed) {
		Dictionary data;
		data["path"] = rp.localized;
		data["is_dir"] = is_dir;
		data["recursive"] = recursive;
		data["confirm_request"] = is_dir
				? vformat(String::utf8("递归删除目录 %s 及其全部内容（不进撤销栈，无法恢复）"), rp.localized)
				: vformat(String::utf8("删除文件 %s（不进撤销栈，无法恢复）"), rp.localized);
		data["fix"] = String::utf8("确认要删除，就按协议把 data.confirm_token 原样放进下一次 tools.call 的 params.confirm（30 秒内有效，参数不能改）");
		return ToolOutcome::failure(rpc::ErrorCode::ConfirmationRequired,
				vformat(String::utf8("删除 %s 需要确认"), rp.localized), data);
	}

	if (p_ctx.dry_run) {
		Dictionary result;
		result["path"] = rp.localized;
		result["would_delete"] = true;
		result["is_dir"] = is_dir;
		result["recursive"] = recursive;
		return ToolOutcome::success(result);
	}

	int deleted_files = 0;
	int deleted_dirs = 0;
	if (is_dir) {
		String error;
		if (!_delete_tree(rp.absolute, deleted_files, deleted_dirs, error)) {
			Dictionary data;
			data["path"] = rp.localized;
			data["deleted_files"] = deleted_files;
			data["deleted_dirs"] = deleted_dirs;
			return ToolOutcome::failure(rpc::ErrorCode::InternalError,
					vformat(String::utf8("删除目录失败：%s（已删除 %d 个文件、%d 个目录）"), error, deleted_files, deleted_dirs),
					data);
		}
		// _delete_tree 只数后代目录；目标目录本身也要算进去。
		deleted_dirs++;
	} else {
		const Error err = DirAccess::remove_absolute(rp.absolute);
		if (err != OK) {
			Dictionary data;
			data["path"] = rp.localized;
			data["error"] = int(err);
			return ToolOutcome::failure(rpc::ErrorCode::InternalError,
					vformat(String::utf8("删除文件 %s 失败（错误码 %d）"), rp.localized, int(err)), data);
		}
		deleted_files = 1;
	}

	Dictionary result;
	result["path"] = rp.localized;
	result["deleted"] = true;
	result["is_dir"] = is_dir;
	result["recursive"] = recursive;
	result["deleted_files"] = deleted_files;
	result["deleted_dirs"] = deleted_dirs;
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// 声明表（本组五个工具）
//
// 每个参数的 name/type/required/default/min/max 都必须与
// specs/tools/resource.toml 完全一致——这份表同时是 tools.schema 的来源，
// 改一边不改另一边，agent 看到的 schema 就开始骗它。
//
// 注意：dry_run 不在任何一张表里。它是**协议级**参数，由 dispatcher 统一
// 校验并填进 ToolContext::dry_run，工具不该自己再声明一遍。
// ---------------------------------------------------------------------------

const ParamSpec kResourceInfoParams[] = {
	{ "path", "path", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"res:// 下的资源路径，如 res://art/player.png" },
	{ "dependencies", "bool", false, dv_bool(false), INT64_MIN, INT64_MAX, false, nullptr,
			"true = 列出该资源引用的其它资源" },
};

const ParamSpec kResourceListParams[] = {
	{ "path", "path", false, dv_str("res://"), INT64_MIN, INT64_MAX, false, nullptr,
			"起始目录" },
	{ "type", "string", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"只列这种类型，如 Texture2D、PackedScene" },
	{ "recursive", "bool", false, dv_bool(false), INT64_MIN, INT64_MAX, false, nullptr,
			"是否递归子目录" },
	{ "limit", "int", false, dv_int(200), 1, 5000, true, nullptr,
			"最多返回条数。超出则 truncated=true（唯一不报错的超界参数）" },
};

const ParamSpec kResourceGetParams[] = {
	{ "handle", "handle", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"资源句柄（engine.classdb.create 返回的 handle）" },
	{ "properties", "array", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"要读的属性名数组；省略则读全部属性。单次最多 256 个" },
};

const ParamSpec kResourceSetParams[] = {
	{ "handle", "handle", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"资源句柄（engine.classdb.create 返回的 handle）" },
	{ "property", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"属性名（必须存在且可写）" },
	{ "value", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"新值的文本形式；按 value_type 解释（对象属性用句柄整数或 null）" },
	{ "value_type", "enum", false, dv_str("auto"), INT64_MIN, INT64_MAX, false,
			"auto|string|int|float|bool|json",
			"auto = 按字面量猜类型；json = 按 JSON 字面量解析（数组/对象）" },
};

const ParamSpec kResourceLoadParams[] = {
	{ "path", "path", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"要加载的资源路径（res:// 或 user://，如 res://art/player.png）" },
	{ "type", "string", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"可选的类型提示/校验（如 Texture2D、Material）；不匹配回 invalid_params" },
};

const ParamSpec kResourceSaveParams[] = {
	{ "handle", "handle", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"要保存的资源句柄（resource.load 或 engine.classdb.create 返回）" },
	{ "path", "path", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"目标路径（res:// 或 user://），扩展名要能被 ResourceSaver 识别" },
	{ "overwrite", "bool", false, dv_bool(false), INT64_MIN, INT64_MAX, false, nullptr,
			"目标已存在时必须为 true；仍会经过确认门" },
};

const ParamSpec kResourceCreateParams[] = {
	{ "type", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"要创建的 Resource 子类名（如 StandardMaterial3D、GradientTexture2D）" },
};

const ParamSpec kResourceReleaseParams[] = {
	{ "handle", "handle", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"要释放的资源句柄（resource.load / resource.create 返回）" },
};

const ParamSpec kFsReadParams[] = {
	{ "path", "path", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"res:// 或 user:// 下的路径" },
	{ "max_bytes", "int", false, dv_int(262144), 1, 4194304, false, nullptr,
			"读取上限。文本超出则截断（truncated=true）；二进制必须完整返回，超出则报 quota_exceeded" },
};

const ParamSpec kFsWriteParams[] = {
	{ "path", "path", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"目标路径（res:// 或 user://）" },
	{ "content", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"要写入的完整文本（UTF-8）" },
};

const ParamSpec kFsDeleteParams[] = {
	{ "path", "path", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"要删除的文件或目录（res:// 或 user://）" },
	{ "recursive", "bool", false, dv_bool(false), INT64_MIN, INT64_MAX, false, nullptr,
			"删除目录时必须为 true；文件忽略此参数" },
};

const ToolDef kResourceFsTools[] = {
	{ "resource.info", "resource", "resource.read",
			"读资源元信息：类型、大小、依赖、是否已导入、导入设置。不返回内容本身",
			"T1", false, false, false, kResourceInfoParams, 2, &_tool_resource_info },
	{ "resource.list", "resource", "resource.read",
			"列目录下的资源。可按类型过滤，返回路径与类型（不含内容）",
			"T1", false, false, false, kResourceListParams, 4, &_tool_resource_list },
	{ "resource.get", "resource", "resource.read",
			"按句柄读资源实例的属性（材质颜色/网格尺寸等）。省略 properties 读全部，最多 256 个",
			"T1", false, false, false, kResourceGetParams, 2, &_tool_resource_get },
	{ "resource.set", "resource", "resource.write",
			"按句柄设置资源实例的一个可写属性。直接改资源、不进撤销栈；每次写入都要确认",
			"T2", false, true, false, kResourceSetParams, 4, &_tool_resource_set },
	{ "resource.load", "resource", "resource.read",
			"从磁盘加载资源并返回句柄。资源由句柄表强引用保活，可接着用 resource.get/set 改属性",
			"T1", false, false, false, kResourceLoadParams, 2, &_tool_resource_load },
	{ "resource.save", "resource", "resource.write",
			"把资源句柄保存到磁盘。直接写盘、不进撤销栈；覆盖已有文件需确认",
			"T2", false, true, false, kResourceSaveParams, 3, &_tool_resource_save },
	{ "resource.create", "resource", "resource.write",
			"新建一个 Resource 子类实例并返回句柄。只允许 Resource；可接 resource.set / resource.save",
			"T2", false, true, false, kResourceCreateParams, 1, &_tool_resource_create },
	{ "resource.release", "resource", "resource.read",
			"释放当前会话的资源句柄租约。最后一份租约会回收由句柄表接管的游离资源",
			"T1", false, false, false, kResourceReleaseParams, 1, &_tool_resource_release },
	{ "fs.read", "resource", "fs.read",
			"读项目内文件。文本返回原文（encoding=utf8），二进制返回 base64（encoding=base64，完整返回不截断）",
			"T1", false, false, false, kFsReadParams, 2, &_tool_fs_read },
	{ "fs.write", "resource", "fs.write",
			"写文本文件。危险：不进 undo 栈，覆盖已有文件需确认。优先用 resource.* 工具",
			"T2", false, true, false, kFsWriteParams, 2, &_tool_fs_write },
	{ "fs.delete", "resource", "fs.write",
			"删除文件或目录。不可逆、不进 undo 栈；删除已存在路径必须确认，删目录必须 recursive=true",
			"T2", false, true, false, kFsDeleteParams, 2, &_tool_fs_delete },
};

} // namespace

void register_resource_fs_tools(ToolRegistry &r_registry) {
	for (const ToolDef &def : kResourceFsTools) {
		r_registry.add(def);
	}
}

} // namespace agenthost