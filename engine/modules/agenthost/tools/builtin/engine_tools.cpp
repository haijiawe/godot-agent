#include "tools/builtin/register_builtin_tools.h"

#include "core/object/class_db.h"
#include "core/object/method_info.h"
#include "core/object/object.h"
#include "core/object/property_info.h"
#include "core/string/ustring.h"
#include "core/templates/vector.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"

#include "dispatch/tool_registry.h"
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
};

} // namespace

void register_engine_tools(ToolRegistry &r_registry) {
	for (const ToolDef &def : kEngineTools) {
		r_registry.add(def);
	}
}

} // namespace agenthost