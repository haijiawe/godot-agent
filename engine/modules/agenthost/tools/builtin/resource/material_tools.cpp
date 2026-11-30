/**************************************************************************/
/*  material_tools.cpp                                                    */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/

// resource.material.*：材质树的最小读写闭环。
//
// 与 resource.get / resource.set 的区别只有两点：
//   1. 目标必须是 Material（不是任意 Resource）；
//   2. 可以按 res:// 路径加载，不必先 engine.classdb.create 拿句柄。
// 属性校验完全复用 P4 的 scene_detail::_coerce_property_value（只读、类型收敛、
// OBJECT 句柄），所以材质颜色/贴图的行为与 resource.set 一致。
//
// 写仍然不进 UndoRedo：改的是游离/共享资源，不是场景树里的可撤销动作；每次
// 真写入都要确认。要可撤销的"把材质挂到节点上"用 scene.node.set。

#include "tools/builtin/resource/resource_internal.h"
#include "tools/builtin/scene/scene_internal.h"

#include "core/io/resource_loader.h"
#include "core/io/resource_saver.h"
#include "scene/resources/material.h"
#include "scene/resources/texture.h"

namespace agenthost {
namespace {

constexpr int kMaxMaterialProperties = 256;

// 按路径打开的材质必须跨调用保活：ResourceLoader 的缓存只存弱引用，Ref 一析构
// 资源就从 ResourceCache 里被摘掉。若每次调用都重新 load，set 改的是第 N 次
// 载入的副本，下一次 get 载入的是第 N+1 个副本（磁盘上还是旧值），表现为
// "写入成功、读回来没变"。这里持有强引用，让同一进程里的 path 指向同一实例。
// 句柄分支不需要：句柄表自己持有对象。
static HashMap<String, Ref<Material>> g_material_cache;

bool _resolve_material(ToolContext &p_ctx, Ref<Material> &r_material, String &r_path, ToolOutcome &r_failure) {
	const Dictionary &args = *p_ctx.args;
	const bool has_handle = args.has("handle");
	const bool has_path = args.has("path");
	if (has_handle == has_path) {
		Dictionary data;
		data["param"] = has_handle ? "path" : "handle";
		data["fix"] = String::utf8("handle 与 path 必须二选一：已有句柄给 handle，磁盘资源给 path");
		r_failure = ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("必须且只能给 handle 或 path 之一"), data);
		return false;
	}

	Resource *res = nullptr;
	// path 分支的 Ref 必须活到函数末尾：ResourceLoader::load 返回的 Ref 一析构，
	// 若资源没有别的强引用（.tres 刚载入时就是这种状态），res 立刻变悬空指针，
	// 后面 Object::cast_to<Material> 读到的是已释放内存（实测 get_class()="Object"）。
	Ref<Resource> holding;
	if (has_handle) {
		const int handle = int(args["handle"]);
		HandleStatus status = HandleStatus::UNKNOWN;
		Object *obj = p_ctx.handles->resolve(handle, p_ctx.peer_id, status);
		if (status == HandleStatus::STALE) {
			Dictionary data;
			data["handle"] = handle;
			r_failure = ToolOutcome::failure(rpc::ErrorCode::StaleHandle,
					String::utf8("句柄指向的对象已被释放（资源被回收，或引擎重启过）"), data);
			return false;
		}
		if (status != HandleStatus::OK || obj == nullptr) {
			Dictionary data;
			data["handle"] = handle;
			r_failure = ToolOutcome::failure(rpc::ErrorCode::NotFound,
					String::utf8("句柄不存在（没有 acquire 过，或属于别的会话）"), data);
			return false;
		}
		res = Object::cast_to<Resource>(obj);
		if (res == nullptr) {
			Dictionary data;
			data["handle"] = handle;
			data["expected"] = String("Resource");
			data["got"] = obj->get_class();
			r_failure = ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("句柄 %d 指向的是 %s，不是 Resource"), handle, obj->get_class()), data);
			return false;
		}
		r_path = res->get_path();
	} else {
		const String path = args["path"];
		resource_detail::ResolvedPath resolved;
		String reason;
		if (!resource_detail::_resolve_path(path, true, resolved, reason)) {
			r_failure = resource_detail::_path_failure(path, reason);
			return false;
		}
		Ref<Resource> loaded;
		Ref<Material> cached;
		if (const Ref<Material> *found = g_material_cache.getptr(resolved.localized)) {
			cached = *found;
		}
		if (cached.is_valid()) {
			holding = cached;
			res = holding.ptr();
		} else {
			loaded = ResourceLoader::load(resolved.localized, "", ResourceLoader::CACHE_MODE_REUSE);
			if (loaded.is_null()) {
				Dictionary data;
				data["path"] = path;
				data["fix"] = String::utf8("确认路径存在且能被 ResourceLoader 导入（resource.list 可查）");
				r_failure = ToolOutcome::failure(rpc::ErrorCode::NotFound,
						vformat(String::utf8("加载不到资源 \"%s\""), path), data);
				return false;
			}
			res = loaded.ptr();
			holding = loaded;
		}
		r_path = resolved.localized;
	}

	Material *material = Object::cast_to<Material>(res);
	if (material == nullptr) {
		Dictionary data;
		data["path"] = r_path;
		data["expected"] = String("Material");
		data["got"] = res->get_class();
		data["fix"] = String::utf8("这个工具只处理材质；其它资源用 resource.get / resource.set");
		r_failure = ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				vformat(String::utf8("资源 %s 是 %s，不是 Material"), r_path, res->get_class()), data);
		return false;
	}
	r_material = material;
	if (has_path) {
		g_material_cache[r_path] = r_material;
	}
	return true;
}

// 深层属性路径：`next_pass.albedo_color`、`next_pass.next_pass.roughness`。
//
// 为什么用点号而不是 `/`：Godot 的 shader uniform 属性名本身就叫
// `shader_parameter/color`，把 `/` 当嵌套分隔符会把一个合法属性名拆坏。
// 点号在 Godot 属性名里不是保留分隔符，冲突面小；如果真遇到带点号的属性，
// 调用方仍可以用顶层 `property` 原样访问（不拆分）。
//
// 每一段都要求是 Object 派生（Resource/Material），最后一段才允许是普通值。
// 中间段为空、不是 Object、属性不存在都单独报错，不把 null 当"继续往下走"。
bool _resolve_deep_property(Object *p_root, const String &p_path, Object *&r_owner,
		StringName &r_final, PropertyInfo &r_info, const String &p_material_path, ToolOutcome &r_failure) {
	const Vector<String> segments = p_path.split(".");
	if (segments.is_empty()) {
		r_failure = ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("property 不能为空"));
		return false;
	}
	Object *current = p_root;
	String walked;
	for (int i = 0; i < int(segments.size()); i++) {
		const String segment = segments[i].strip_edges();
		if (segment.is_empty()) {
			Dictionary data;
			data["path"] = p_material_path;
			data["property"] = p_path;
			data["segment"] = i;
			data["fix"] = String::utf8("点号分隔的每一段都不能为空，例如 next_pass.albedo_color");
			r_failure = ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("property 里有空路径段"), data);
			return false;
		}
		if (i == int(segments.size()) - 1) {
			if (!scene_detail::_find_property_info(current, StringName(segment), r_info)) {
				Dictionary data;
				data["path"] = p_material_path;
				data["property"] = p_path;
				data["class"] = current->get_class();
				data["at"] = walked.is_empty() ? String(".") : walked;
				data["fix"] = String::utf8("先用 resource.material.get 不传 property 看这个对象的属性名");
				r_failure = ToolOutcome::failure(rpc::ErrorCode::NotFound,
						vformat(String::utf8("%s 没有属性 \"%s\""), current->get_class(), segment), data);
				return false;
			}
			r_owner = current;
			r_final = StringName(segment);
			return true;
		}

		PropertyInfo info;
		if (!scene_detail::_find_property_info(current, StringName(segment), info)) {
			Dictionary data;
			data["path"] = p_material_path;
			data["property"] = p_path;
			data["class"] = current->get_class();
			data["at"] = walked.is_empty() ? String(".") : walked;
			data["fix"] = String::utf8("中间段必须是对象属性；先用 resource.material.get 看顶层属性");
			r_failure = ToolOutcome::failure(rpc::ErrorCode::NotFound,
					vformat(String::utf8("%s 没有属性 \"%s\""), current->get_class(), segment), data);
			return false;
		}
		const Variant value = current->get(StringName(segment));
		if (value.get_type() != Variant::OBJECT) {
			Dictionary data;
			data["path"] = p_material_path;
			data["property"] = p_path;
			data["class"] = current->get_class();
			data["at"] = walked.is_empty() ? String(segment) : walked + "." + segment;
			data["expected"] = String("Object");
			data["got"] = Variant::get_type_name(value.get_type());
			data["fix"] = String::utf8("只有对象属性（如 next_pass）后面还能继续点；标量/向量就是最后一段");
			r_failure = ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("属性 \"%s\" 不是对象，不能继续往下走"), segment), data);
			return false;
		}
		Object *next = value;
		if (next == nullptr) {
			Dictionary data;
			data["path"] = p_material_path;
			data["property"] = p_path;
			data["at"] = walked.is_empty() ? String(segment) : walked + "." + segment;
			data["fix"] = String::utf8("中间资源是 null；先给这个属性赋一个资源，再改它的子属性");
			r_failure = ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
					vformat(String::utf8("中间对象 \"%s\" 为空"), segment), data);
			return false;
		}
		walked = walked.is_empty() ? segment : walked + "." + segment;
		current = next;
	}
	return false;
}

ToolOutcome _tool_material_get(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	Ref<Material> material;
	String path;
	ToolOutcome failure;
	if (!_resolve_material(p_ctx, material, path, failure)) {
		return failure;
	}

	Dictionary props;
	Array missing;
	List<PropertyInfo> all;
	material->get_property_list(&all);
	if (args.has("property")) {
		const String property = args["property"];
		if (property.contains(".")) {
			Object *owner = nullptr;
			StringName final_name;
			PropertyInfo info;
			if (!_resolve_deep_property(material.ptr(), property, owner, final_name, info, path, failure)) {
				return failure;
			}
			props[property] = scene_detail::_jsonable(owner->get(final_name), false, 0);
			Dictionary deep_result;
			deep_result["path"] = path;
			deep_result["class"] = material->get_class();
			deep_result["target_class"] = owner->get_class();
			deep_result["property"] = property;
			deep_result["properties"] = props;
			deep_result["missing_properties"] = missing;
			deep_result["truncated"] = false;
			return ToolOutcome::success(deep_result);
		}
		bool found = false;
		for (const PropertyInfo &pi : all) {
			if (pi.name == StringName(property)) {
				props[property] = scene_detail::_jsonable(material->get(pi.name), false, 0);
				found = true;
				break;
			}
		}
		if (!found) {
			missing.push_back(property);
		}
	} else {
		int count = 0;
		bool truncated = false;
		for (const PropertyInfo &pi : all) {
			if (pi.type == Variant::NIL ||
					(pi.usage & (PROPERTY_USAGE_CATEGORY | PROPERTY_USAGE_GROUP | PROPERTY_USAGE_SUBGROUP)) != 0) {
				continue;
			}
			if (count >= kMaxMaterialProperties) {
				truncated = true;
				break;
			}
			props[String(pi.name)] = scene_detail::_jsonable(material->get(pi.name), false, 0);
			count++;
		}
		Dictionary result;
		result["path"] = path;
		result["class"] = material->get_class();
		result["properties"] = props;
		result["missing_properties"] = missing;
		result["truncated"] = truncated;
		return ToolOutcome::success(result);
	}
	Dictionary result;
	result["path"] = path;
	result["class"] = material->get_class();
	result["properties"] = props;
	result["missing_properties"] = missing;
	result["truncated"] = false;
	return ToolOutcome::success(result);
}

ToolOutcome _tool_material_set(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	Ref<Material> material;
	String path;
	ToolOutcome failure;
	if (!_resolve_material(p_ctx, material, path, failure)) {
		return failure;
	}
	const bool save = args.has("save") ? bool(args["save"]) : false;
	if (save && path.is_empty()) {
		Dictionary data;
		data["property"] = String(args["property"]);
		data["fix"] = String::utf8("句柄目标没有 res:// 或 user:// 路径，无法落盘；改用 path 指定磁盘材质");
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("save=true 需要材质有可写路径"), data);
	}
	const String property = args["property"];
	Object *target = material.ptr();
	StringName final_name = StringName(property);
	PropertyInfo info;
	if (property.contains(".")) {
		if (!_resolve_deep_property(material.ptr(), property, target, final_name, info, path, failure)) {
			return failure;
		}
	} else if (!scene_detail::_find_property_info(material.ptr(), StringName(property), info)) {
		Dictionary data;
		data["path"] = path;
		data["property"] = property;
		data["class"] = material->get_class();
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("%s 没有属性 \"%s\""), material->get_class(), property), data);
	}
	Variant parsed;
	String parse_error;
	const String value_type = args.has("value_type") ? String(args["value_type"]) : String("auto");
	if (!scene_detail::parse_value_text(args["value"], value_type, parsed, parse_error)) {
		Dictionary data;
		data["path"] = path;
		data["param"] = "value";
		data["property"] = property;
		data["expected"] = Variant::get_type_name(info.type);
		data["got"] = args["value"];
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, parse_error, data);
	}
	Variant value;
	if (!scene_detail::_coerce_property_value(p_ctx, property, info, parsed, value, failure)) {
		failure.error_data["path"] = path;
		failure.error_data["param"] = "value";
		return failure;
	}
	const Variant old_value = target->get(final_name);
	if (p_ctx.dry_run) {
		Dictionary result;
		result["path"] = path;
		result["property"] = property;
		if (target != material.ptr()) {
			result["target_class"] = target->get_class();
		}
		result["old_value"] = scene_detail::_jsonable(old_value, false, 0);
		result["new_value"] = scene_detail::_jsonable(value, false, 0);
		result["would_set"] = true;
		result["would_save"] = save;
		return ToolOutcome::success(result);
	}
	if (!p_ctx.confirmed) {
		Dictionary data;
		data["path"] = path;
		data["property"] = property;
		if (target != material.ptr()) {
			data["target_class"] = target->get_class();
		}
		data["old_value"] = scene_detail::_jsonable(old_value, false, 0);
		data["new_value"] = scene_detail::_jsonable(value, false, 0);
		data["confirm_request"] = vformat(String::utf8("设置材质 %s.%s 并%s（直接改资源属性，不进撤销栈）"),
				material->get_class(), property, save ? String::utf8("写回磁盘") : String::utf8("只改进程内实例"));
		data["fix"] = String::utf8("确认要改，就按协议把 data.confirm_token 原样放进下一次 tools.call 的 params.confirm（30 秒内有效，参数不能改）");
		return ToolOutcome::failure(rpc::ErrorCode::ConfirmationRequired,
				vformat(String::utf8("设置材质 %s.%s 需要确认"), material->get_class(), property), data);
	}
	target->set(final_name, value);
	Dictionary result;
	result["path"] = path;
	result["property"] = property;
	if (target != material.ptr()) {
		result["target_class"] = target->get_class();
	}
	result["old_value"] = scene_detail::_jsonable(old_value, false, 0);
	result["new_value"] = scene_detail::_jsonable(target->get(final_name), false, 0);
	result["changed"] = true;
	result["saved"] = false;
	if (save) {
		const Error save_err = ResourceSaver::save(material, path);
		if (save_err != OK) {
			Dictionary data = result;
			data["save_error"] = int(save_err);
			data["fix"] = String::utf8("属性已改进程内实例，但写盘失败；确认路径可写、扩展名是 .tres/.res");
			return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
					vformat(String::utf8("材质已改但保存失败（错误码 %d）"), int(save_err)), data);
		}
		result["saved"] = true;
	}
	return ToolOutcome::success(result);
}

ToolOutcome _tool_material_texture(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	Ref<Material> material;
	String path;
	ToolOutcome failure;
	if (!_resolve_material(p_ctx, material, path, failure)) {
		return failure;
	}
	const bool save = args.has("save") ? bool(args["save"]) : false;
	if (save && path.is_empty()) {
		Dictionary data;
		data["property"] = args.has("property") ? String(args["property"]) : String("albedo_texture");
		data["fix"] = String::utf8("句柄目标没有 res:// 或 user:// 路径，无法落盘；改用 path 指定磁盘材质");
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("save=true 需要材质有可写路径"), data);
	}
	const String property = args.has("property") ? String(args["property"]) : String("albedo_texture");
	PropertyInfo info;
	if (!scene_detail::_find_property_info(material.ptr(), StringName(property), info)) {
		Dictionary data;
		data["path"] = path;
		data["property"] = property;
		data["class"] = material->get_class();
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("%s 没有属性 \"%s\""), material->get_class(), property), data);
	}
	if (info.type != Variant::OBJECT) {
		Dictionary data;
		data["path"] = path;
		data["property"] = property;
		data["expected"] = String("Texture2D");
		data["got"] = Variant::get_type_name(info.type);
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				vformat(String::utf8("%s.%s 不是贴图属性"), material->get_class(), property), data);
	}

	const String texture_path = String(args["texture"]).strip_edges();
	Ref<Texture2D> texture;
	String resolved_texture_path;
	if (!texture_path.is_empty()) {
		resource_detail::ResolvedPath resolved;
		String reason;
		if (!resource_detail::_resolve_path(texture_path, true, resolved, reason)) {
			return resource_detail::_path_failure(texture_path, reason);
		}
		Ref<Resource> loaded = ResourceLoader::load(resolved.localized, "", ResourceLoader::CACHE_MODE_REUSE);
		if (loaded.is_null()) {
			Dictionary data;
			data["path"] = texture_path;
			data["fix"] = String::utf8("确认贴图路径存在且已导入；resource.list 可查");
			return ToolOutcome::failure(rpc::ErrorCode::NotFound,
					vformat(String::utf8("加载不到贴图 \"%s\""), texture_path), data);
		}
		Texture2D *cast_texture = Object::cast_to<Texture2D>(loaded.ptr());
		if (cast_texture == nullptr) {
			Dictionary data;
			data["path"] = texture_path;
			data["expected"] = String("Texture2D");
			data["got"] = loaded->get_class();
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("资源 %s 是 %s，不是 Texture2D"), texture_path, loaded->get_class()), data);
		}
		if (!scene_detail::_object_matches_hint(cast_texture, scene_detail::_object_expected_class(info))) {
			Dictionary data;
			data["path"] = path;
			data["property"] = property;
			data["expected"] = scene_detail::_object_expected_class(info);
			data["got"] = loaded->get_class();
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("贴图 %s 不满足 %s 的类型要求"), texture_path, property), data);
		}
		texture = Ref<Texture2D>(cast_texture);
		resolved_texture_path = resolved.localized;
	}

	const Variant old_value = material->get(StringName(property));
	String old_texture_path;
	if (old_value.get_type() == Variant::OBJECT) {
		Object *old_obj = old_value;
		Resource *old_res = Object::cast_to<Resource>(old_obj);
		if (old_res != nullptr) {
			old_texture_path = old_res->get_path();
		}
	}
	if (p_ctx.dry_run) {
		Dictionary result;
		result["path"] = path;
		result["property"] = property;
		result["old_texture"] = old_texture_path;
		result["new_texture"] = resolved_texture_path;
		result["would_set"] = true;
		result["would_save"] = save;
		return ToolOutcome::success(result);
	}
	if (!p_ctx.confirmed) {
		Dictionary data;
		data["path"] = path;
		data["property"] = property;
		data["old_texture"] = old_texture_path;
		data["new_texture"] = resolved_texture_path;
		data["confirm_request"] = vformat(String::utf8("把 %s.%s 的贴图换成 %s 并%s（直接改资源属性，不进撤销栈）"),
				material->get_class(), property, resolved_texture_path.is_empty() ? String::utf8("空") : resolved_texture_path,
				save ? String::utf8("写回磁盘") : String::utf8("只改进程内实例"));
		data["fix"] = String::utf8("确认要改，就按协议把 data.confirm_token 原样放进下一次 tools.call 的 params.confirm（30 秒内有效，参数不能改）");
		return ToolOutcome::failure(rpc::ErrorCode::ConfirmationRequired,
				vformat(String::utf8("换 %s.%s 的贴图需要确认"), material->get_class(), property), data);
	}
	material->set(StringName(property), texture.is_valid() ? Variant(texture) : Variant());
	String new_texture_path;
	const Variant new_value = material->get(StringName(property));
	if (new_value.get_type() == Variant::OBJECT) {
		Object *new_obj = new_value;
		Resource *new_res = Object::cast_to<Resource>(new_obj);
		if (new_res != nullptr) {
			new_texture_path = new_res->get_path();
		}
	}
	Dictionary result;
	result["path"] = path;
	result["property"] = property;
	result["old_texture"] = old_texture_path;
	result["new_texture"] = new_texture_path;
	result["changed"] = true;
	result["saved"] = false;
	if (save) {
		const Error save_err = ResourceSaver::save(material, path);
		if (save_err != OK) {
			Dictionary data = result;
			data["save_error"] = int(save_err);
			data["fix"] = String::utf8("贴图已改进程内实例，但写盘失败；确认路径可写、扩展名是 .tres/.res");
			return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
					vformat(String::utf8("材质贴图已改但保存失败（错误码 %d）"), int(save_err)), data);
		}
		result["saved"] = true;
	}
	return ToolOutcome::success(result);
}

const ParamSpec kMaterialGetParams[] = {
	{ "handle", "handle", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"材质句柄（engine.classdb.create 返回）；与 path 二选一" },
	{ "path", "path", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"res:// 或 user:// 下的材质路径；与 handle 二选一" },
	{ "property", "string", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"只读这个属性；省略则读全部（最多 256 个）" },
};

const ParamSpec kMaterialSetParams[] = {
	{ "handle", "handle", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"材质句柄；与 path 二选一" },
	{ "path", "path", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"材质路径；与 handle 二选一" },
	{ "property", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"材质属性名，如 albedo_color / metallic / albedo_texture" },
	{ "value", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"新值的文本形式；按 value_type 解释（对象属性用句柄整数或 null）" },
	{ "value_type", "enum", false, dv_str("auto"), INT64_MIN, INT64_MAX, false,
			"auto|string|int|float|bool|json",
			"auto = 按字面量猜类型；json = 按 JSON 字面量解析（数组/对象）" },
	{ "save", "bool", false, dv_bool(false), INT64_MIN, INT64_MAX, false, nullptr,
			"true = 改完立即 ResourceSaver 落盘；false = 只改进程内实例" },
};

const ParamSpec kMaterialTextureParams[] = {
	{ "handle", "handle", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"材质句柄；与 path 二选一" },
	{ "path", "path", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"材质路径；与 handle 二选一" },
	{ "property", "string", false, dv_str("albedo_texture"), INT64_MIN, INT64_MAX, false, nullptr,
			"贴图属性名，默认 albedo_texture（法线用 normal_texture 等）" },
	{ "texture", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"新贴图的 res:// 或 user:// 路径；空串 = 清除该贴图" },
	{ "save", "bool", false, dv_bool(false), INT64_MIN, INT64_MAX, false, nullptr,
			"true = 改完立即 ResourceSaver 落盘；false = 只改进程内实例" },
};

const ToolDef kMaterialTools[] = {
	{ "resource.material.get", "resource", "resource.read",
			"按句柄或路径读 Material 的属性（albedo_color/metallic/贴图等）",
			"T1", false, false, false, kMaterialGetParams, 3, &_tool_material_get },
	{ "resource.material.set", "resource", "resource.write",
			"按句柄或路径改 Material 的一个可写属性；不进撤销栈，每次写入都要确认",
			"T2", false, true, false, kMaterialSetParams, 6, &_tool_material_set },
	{ "resource.material.texture", "resource", "resource.write",
			"按路径给材质的贴图槽换图或清除；不进撤销栈，每次写入都要确认",
			"T2", false, true, false, kMaterialTextureParams, 5, &_tool_material_texture },
};

} // namespace

// 模块反初始化时由 register_types.cpp 调用：必须在引擎销毁 ResourceCache /
// ObjectDB 之前把强引用放掉，否则静态 HashMap 的析构会晚于引擎析构，
// Ref<Material> 去释放一个已经跟着引擎一起没了的对象——实测正常退出码
// 变成 0xC000013A（进程被控制台中断），而内容完全相同的另一次启动是 0。
void clear_material_cache() {
	g_material_cache.clear();
}

void register_resource_material_tools(ToolRegistry &r_registry) {
	for (const ToolDef &def : kMaterialTools) {
		r_registry.add(def);
	}
}

} // namespace agenthost
