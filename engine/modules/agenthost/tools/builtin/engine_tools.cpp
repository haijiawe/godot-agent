#include "tools/builtin/register_builtin_tools.h"

#include "core/io/resource.h"
#include "core/object/class_db.h"
#include "core/object/method_info.h"
#include "core/object/object.h"
#include "core/object/property_info.h"
#include "core/object/ref_counted.h"
#include "core/os/memory.h"
#include "core/string/ustring.h"
#include "core/templates/vector.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"

#include "dispatch/tool_registry.h"
#include "handle/handle_table.h"
#include "protocol/errors.h"

namespace agenthost {

namespace {

// ---------------------------------------------------------------------------
// engine.classdb.describe
//
// 这个工具是整套设计的**杠杆点**：833 个类的 9,838 个方法不是手写出来的，
// 而是从 ClassDB 反射出来的（docs/06-tool-surface.md §4）。
// 只要它能用，agent 就不需要我们对每个类写一份工具描述。
//
// 返回的六个字段恒定存在，未请求的给空数组：
// 这样控制面不用写"这个键可能没有"的分支，agent 也不用猜。
// ---------------------------------------------------------------------------

Variant _describe_default(const StringName &p_class, const StringName &p_name) {
	bool valid = false;
	const Variant value = ClassDB::class_get_default_property_value(p_class, p_name, &valid);
	if (!valid) {
		return Variant();
	}
	// 默认值只可能是简单类型（Variant 的初始值），但 Object/Resource 也可能出现；
	// 统一收敛成字符串/路径，避免 JSON::stringify 报错。
	switch (value.get_type()) {
		case Variant::NIL:
		case Variant::BOOL:
		case Variant::INT:
		case Variant::FLOAT:
		case Variant::STRING:
		case Variant::ARRAY:
		case Variant::DICTIONARY:
			return value;
		default:
			return String(value);
	}
}

Dictionary _describe_property(const StringName &p_class, const PropertyInfo &p_info) {
	Dictionary prop;
	prop["name"] = String(p_info.name);
	prop["type"] = Variant::get_type_name(p_info.type);
	if (!p_info.class_name.is_empty()) {
		prop["class_name"] = String(p_info.class_name);
	}
	prop["hint"] = p_info.hint_string;
	prop["default"] = _describe_default(p_class, p_info.name);
	return prop;
}

Array _describe_method_arguments(const MethodInfo &p_method) {
	Array args;

	// default_arguments 只覆盖**最后 N 个**参数（Godot 的约定），
	// 所以对齐方式是 args.size() - defaults.size() 开始带默认值。
	// 用 int64_t 跟 Vector::size() 的类型对齐：Vector 的 Size 是 int64_t，
	// 收窄成 int 会触发 C4244，而且参数个数本来也不该有 21 亿个的上限假设。
	const int64_t arg_count = p_method.arguments.size();
	const int64_t default_count = p_method.default_arguments.size();
	const int64_t first_with_default = arg_count - default_count;

	for (int64_t i = 0; i < arg_count; i++) {
		const bool has_default = i >= first_with_default;
		const Variant default_value = has_default ? p_method.default_arguments[i - first_with_default] : Variant();

		Dictionary arg;
		arg["name"] = String(p_method.arguments[i].name);
		arg["type"] = Variant::get_type_name(p_method.arguments[i].type);
		if (has_default) {
			arg["default"] = default_value;
		}
		args.push_back(arg);
	}

	return args;
}

ToolOutcome _tool_classdb_describe(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	const String class_name = args["class"];
	const StringName cls(class_name);

	if (!ClassDB::class_exists(cls)) {
		Dictionary data;
		data["class"] = class_name;
		// 不在这里做"你是不是拼错了"的模糊匹配：ClassDB 有 833 个类，
		// 模糊匹配给出的建议大概率是错的，反而误导 agent。
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("ClassDB 里没有类 \"%s\""), class_name), data);
	}

	const String detail = args.has("detail") ? String(args["detail"]) : String("properties");
	const bool include_inherited = args.has("include_inherited") ? bool(args["include_inherited"]) : true;
	const bool no_inheritance = !include_inherited;

	const bool want_props = detail == "properties" || detail == "all";
	const bool want_methods = detail == "methods" || detail == "all";
	const bool want_signals = detail == "signals" || detail == "all";
	const bool want_constants = detail == "constants" || detail == "all";

	Array properties;
	if (want_props) {
		List<PropertyInfo> list;
		ClassDB::get_property_list(cls, &list, no_inheritance);
		for (const PropertyInfo &pi : list) {
			if (pi.usage & PROPERTY_USAGE_INTERNAL) {
				continue;
			}
			if (pi.usage & (PROPERTY_USAGE_GROUP | PROPERTY_USAGE_CATEGORY | PROPERTY_USAGE_SUBGROUP)) {
				continue;
			}
			properties.push_back(_describe_property(cls, pi));
		}
	}

	Array methods;
	if (want_methods) {
		List<MethodInfo> list;
		ClassDB::get_method_list(cls, &list, no_inheritance);
		for (const MethodInfo &mi : list) {
			// 虚函数是给 C++ 子类重写用的，GDScript 里调不到，agent 更调不到。
			if (mi.flags & METHOD_FLAG_VIRTUAL) {
				continue;
			}
			Dictionary method;
			method["name"] = String(mi.name);
			method["args"] = _describe_method_arguments(mi);
			method["return"] = Variant::get_type_name(mi.return_val.type);
			method["static"] = bool(mi.flags & METHOD_FLAG_STATIC);
			method["const"] = bool(mi.flags & METHOD_FLAG_CONST);
			method["vararg"] = bool(mi.flags & METHOD_FLAG_VARARG);
			methods.push_back(method);
		}
	}

	Array signals;
	if (want_signals) {
		List<MethodInfo> list;
		ClassDB::get_signal_list(cls, &list, no_inheritance);
		for (const MethodInfo &mi : list) {
			Dictionary signal;
			signal["name"] = String(mi.name);
			signal["args"] = _describe_method_arguments(mi);
			signals.push_back(signal);
		}
	}

	Array constants;
	if (want_constants) {
		List<String> names;
		ClassDB::get_integer_constant_list(cls, &names, no_inheritance);
		for (const String &name : names) {
			bool ok = false;
			const int64_t value = ClassDB::get_integer_constant(cls, StringName(name), &ok);
			if (!ok) {
				continue;
			}
			Dictionary item;
			item["name"] = name;
			item["value"] = value;
			constants.push_back(item);
		}
	}

	const StringName parent = ClassDB::get_parent_class(cls);

	// 六个字段恒定存在（未请求的给空数组）：控制面不用写"可能没有这个键"的分支。
	Dictionary result;
	result["class"] = class_name;
	result["inherits"] = parent.is_empty() ? String() : String(parent);
	result["properties"] = properties;
	result["methods"] = methods;
	result["signals"] = signals;
	result["constants"] = constants;
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// engine.classdb.create
//
// describe 回答"这个类长什么样"，create 回答"给我一个"。两个工具合起来才是
// agent 使用子资源（材质/网格/脚本等 Resource/RefCounted）的最小闭环：
// 先 describe 确认类名与属性，再 create 拿句柄。
//
// 安全边界（docs/07-safety-undo.md §1）：**只实例化**。绝不调用任意方法、
// 不执行脚本——唯一运行的代码是引擎自己的 C++ 构造函数。这正是它能进危险档、
// 而 engine.reflect.call / engine.reflect.write（执行任意方法）仍只留给 full 档
// 的原因："造一个对象"是有界操作，"调任意方法"不是（刻意分级，见 dispatcher.cpp
// 的 kReflectCreateCapabilities 注释）。
//
// 生命周期：造出来的对象是"游离"的——不在树上、也不在撤销栈里。
// HandleTable::acquire_owned 接管所有权（RefCounted 用 Ref 保活，plain Object
// 回收时 memdelete），句柄条目回收时对象一并释放。详见 handle/handle_table.h。
//
// v1 只有 class 一个参数，不做构造参数（docs/06 的 args? 留作未来）：
// 未知参数（包括 args 键）由 ToolRegistry::validate_args 统一拒 -32602，
// 工具实现不重复检查（dispatch/README.md 的"唯一校验点"约定）。
// ---------------------------------------------------------------------------
ToolOutcome _tool_classdb_create(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	const String class_name = args["class"];
	const StringName cls(class_name);

	if (!ClassDB::class_exists(cls)) {
		Dictionary data;
		data["class"] = class_name;
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("ClassDB 里没有类 \"%s\""), class_name), data);
	}

	// can_instantiate 守卫是本工具安全边界的核心：抽象类（Material / Shape3D 等）
	// 与引擎内部类没有可用构造，硬 instantiate 只会拿到 nullptr 或半成品对象。
	if (!ClassDB::can_instantiate(cls)) {
		Dictionary data;
		data["class"] = class_name;
		data["fix"] = String::utf8("该类不可实例化（抽象类或引擎内部类）；用 engine.classdb.describe 查可实例化的子类");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				vformat(String::utf8("类 \"%s\" 不可实例化"), class_name), data);
	}

	const StringName parent = ClassDB::get_parent_class(cls);
	const String inherits = parent.is_empty() ? String() : String(parent);

	if (p_ctx.dry_run) {
		// dry_run 只回答"会不会造"，不碰 ClassDB::instantiate：
		// 不产生对象、不发句柄、不占配额。
		Dictionary result;
		result["class"] = class_name;
		result["inherits"] = inherits;
		result["would_create"] = true;
		result["dry_run"] = true;
		return ToolOutcome::success(result);
	}

	Object *obj = ClassDB::instantiate(cls);
	if (obj == nullptr) {
		Dictionary data;
		data["class"] = class_name;
		data["fix"] = String::utf8("这通常是引擎内部错误；重试，或用 engine.classdb.describe 检查该类并换一个可实例化的类");
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				vformat(String::utf8("实例化类 \"%s\" 失败：ClassDB 标记可实例化，但构造返回空"), class_name), data);
	}

	RefCounted *rc = Object::cast_to<RefCounted>(obj);
	const bool is_refcounted = rc != nullptr;
	const bool is_resource = Object::cast_to<Resource>(obj) != nullptr;

	const int handle = p_ctx.handles->acquire_owned(obj, p_ctx.peer_id);
	if (handle == 0) {
		// 配额满：释放刚造出来的对象。游离对象没有句柄对 agent 毫无用处，
		// 留着就是纯泄漏——这一点与 scene.node.create 不同（节点已在树上，
		// 没句柄也还能用，所以那边降级成 warning）。
		if (rc != nullptr) {
			// Ref 构造走 init_ref() 接管初始引用，出作用域 unref 到 0 自动释放。
			const Ref<RefCounted> discard(rc);
		} else {
			memdelete(obj);
		}
		Dictionary data;
		data["class"] = class_name;
		data["limit"] = p_ctx.handles->max_leases();
		data["leases"] = p_ctx.handles->lease_count();
		data["fix"] = String::utf8("断开重连可释放本会话的租约，或减少创建的对象数量");
		return ToolOutcome::failure(rpc::ErrorCode::QuotaExceeded,
				String::utf8("句柄租约配额已满，无法登记新对象"), data);
	}

	Dictionary result;
	result["handle"] = handle;
	result["class"] = class_name;
	result["inherits"] = inherits;
	result["is_resource"] = is_resource;
	result["is_refcounted"] = is_refcounted;
	return ToolOutcome::success(result);
}

const ParamSpec kClassdbCreateParams[] = {
	{ "class", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"要实例化的类名，如 StandardMaterial3D / BoxMesh / RefCounted" },
};

const ParamSpec kClassdbDescribeParams[] = {
	{ "class", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"类名，如 Node3D / Control / Resource" },
	{ "detail", "enum", false, dv_str("properties"), INT64_MIN, INT64_MAX, false,
			"properties|methods|signals|constants|all",
			"只取哪一类成员。枚举值拼写错误会被拒绝，不会静默退回默认值" },
	{ "include_inherited", "bool", false, dv_bool(true), INT64_MIN, INT64_MAX, false, nullptr,
			"true = 包含继承来的成员；false = 只看该类自己声明的" },
};

const ToolDef kEngineTools[] = {
	{ "engine.classdb.describe", "engine", "engine.read",
			"从 ClassDB 反射一个类的属性/方法/信号/常量。agent 了解引擎 API 的唯一入口",
			"T1", false, false, false, kClassdbDescribeParams, 3, &_tool_classdb_describe },
	{ "engine.classdb.create", "engine", "engine.reflect.create",
			"通过 ClassDB 反射动态实例化任意可实例化的类（材质/网格等子资源），返回句柄。只构造对象，不调用任何方法",
			"T3", false, true, false, kClassdbCreateParams, 1, &_tool_classdb_create },
};

} // namespace

void register_engine_tools(ToolRegistry &r_registry) {
	for (const ToolDef &def : kEngineTools) {
		r_registry.add(def);
	}
}

} // namespace agenthost