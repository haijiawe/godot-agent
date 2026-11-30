#include "tools/builtin/register_builtin_tools.h"

#include "core/io/json.h"
#include "core/io/resource.h"
#include "core/object/class_db.h"
#include "core/object/method_bind.h"
#include "core/object/method_info.h"
#include "core/object/object.h"
#include "core/object/property_info.h"
#include "core/object/ref_counted.h"
#include "core/os/memory.h"
#include "core/string/ustring.h"
#include "core/templates/vector.h"
#include "core/variant/array.h"
#include "core/variant/callable.h"
#include "core/variant/dictionary.h"
#include "scene/main/scene_tree.h"

#include "dispatch/tool_registry.h"
#include "handle/handle_table.h"
#include "protocol/errors.h"
#include "tools/builtin/scene/scene_internal.h"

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
// properties 是**属性包**，不是构造参数：ClassDB::instantiate 对原生类没有
// 可变构造函数。逐个 set() 的语义与 engine.classdb.set 相同，只是没有句柄
// 可写——对象还没发号。任一属性失败就释放刚造出来的对象并回 -32602，
// 不留下"半个对象"的句柄。v1 不做构造参数（docs/06 的 args? 留作未来）。
// ---------------------------------------------------------------------------
void _discard_instantiated(Object *p_object) {
	if (p_object == nullptr) {
		return;
	}
	RefCounted *rc = Object::cast_to<RefCounted>(p_object);
	if (rc != nullptr) {
		// Ref 构造走 init_ref() 接管 ClassDB::instantiate 留下的初始引用，
		// 出作用域 unref 到 0 自动释放。
		const Ref<RefCounted> discard(rc);
	} else {
		memdelete(p_object);
	}
}

ToolOutcome _tool_classdb_create(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	const String class_name = args["class"];
	const StringName cls(class_name);
	const Dictionary properties = args.has("properties") ? Dictionary(args["properties"]) : Dictionary();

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
		Array property_names;
		for (const KeyValue<Variant, Variant> &kv : properties) {
			property_names.push_back(String(kv.key));
		}
		Dictionary result;
		result["class"] = class_name;
		result["inherits"] = inherits;
		result["would_create"] = true;
		result["dry_run"] = true;
		result["properties"] = property_names;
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

	// 属性包在发句柄之前应用：失败时对象还没有号，直接释放即可，不会留下
	// 一个"半成品句柄"让 agent 以为创建成功了。
	Array applied;
	for (const KeyValue<Variant, Variant> &kv : properties) {
		const String prop = String(kv.key);
		PropertyInfo info;
		if (!scene_detail::_find_property_info(obj, StringName(prop), info)) {
			_discard_instantiated(obj);
			Dictionary data;
			data["class"] = class_name;
			data["param"] = "properties";
			data["property"] = prop;
			data["expected"] = String::utf8("该类已有的可写属性");
			data["got"] = String::utf8("不存在的属性");
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("%s 没有属性 \"%s\""), class_name, prop), data);
		}
		Variant value;
		ToolOutcome failure;
		if (!scene_detail::_coerce_property_value(p_ctx, prop, info, kv.value, value, failure)) {
			_discard_instantiated(obj);
			return failure;
		}
		obj->set(StringName(prop), value);
		applied.push_back(prop);
	}

	RefCounted *rc = Object::cast_to<RefCounted>(obj);
	const bool is_refcounted = rc != nullptr;
	const bool is_resource = Object::cast_to<Resource>(obj) != nullptr;

	const int handle = p_ctx.handles->acquire_owned(obj, p_ctx.peer_id);
	if (handle == 0) {
		// 配额满：释放刚造出来的对象。游离对象没有句柄对 agent 毫无用处，
		// 留着就是纯泄漏——这一点与 scene.node.create 不同（节点已在树上，
		// 没句柄也还能用，所以那边降级成 warning）。
		_discard_instantiated(obj);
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
	result["properties_applied"] = applied;
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// engine.quit
//
// 退出进程是最后手段：它不进撤销栈、没有回滚，且会把未保存的编辑器状态一起带走。
// 所以与 engine.settings.set 同级，每次都要确认。
// ---------------------------------------------------------------------------
ToolOutcome _tool_engine_quit(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	const int exit_code = args.has("exit_code") ? int(args["exit_code"]) : 0;

	if (p_ctx.dry_run) {
		Dictionary result;
		result["would_quit"] = true;
		result["exit_code"] = exit_code;
		return ToolOutcome::success(result);
	}

	if (!p_ctx.confirmed) {
		Dictionary data;
		data["exit_code"] = exit_code;
		data["confirm_request"] = String::utf8("退出当前引擎进程（未保存的编辑器状态会丢失）");
		data["fix"] = String::utf8("确认要退出，就按协议把 data.confirm_token 原样放进下一次 tools.call 的 params.confirm（30 秒内有效，参数不能改）");
		return ToolOutcome::failure(rpc::ErrorCode::ConfirmationRequired,
				String::utf8("退出引擎需要确认"), data);
	}

	SceneTree *tree = SceneTree::get_singleton();
	if (tree == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("SceneTree 不可用，无法退出"));
	}

	// quit() 只是把退出排进主循环；本次回包通常还能发出去，但不要依赖这一点。
	tree->quit(exit_code);

	Dictionary result;
	result["quitting"] = true;
	result["exit_code"] = exit_code;
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// engine.classdb.call / engine.classdb.set
//
// 这是 full 档才可见的两个"反射执行"工具。它们与 engine.classdb.create 的边界：
// create 只跑构造函数（有界），call/set 会执行任意方法/setter（无界），所以
// 工具实现上必须把"未知方法/未知属性/参数个数/对象类型"在调用前全部挡掉，
// 并且每次调用都走确认门。写入不进 UndoRedo —— 这里不是场景写工具。
// ---------------------------------------------------------------------------

bool _resolve_reflect_object(ToolContext &p_ctx, int p_handle, Object *&r_object, ToolOutcome &r_failure) {
	HandleStatus status = HandleStatus::UNKNOWN;
	Object *obj = p_ctx.handles->resolve(p_handle, p_ctx.peer_id, status);
	if (status == HandleStatus::STALE) {
		Dictionary data;
		data["handle"] = p_handle;
		r_failure = ToolOutcome::failure(rpc::ErrorCode::StaleHandle,
				String::utf8("句柄指向的对象已被释放（引擎重启或对象被回收）"), data);
		return false;
	}
	if (status != HandleStatus::OK || obj == nullptr) {
		Dictionary data;
		data["handle"] = p_handle;
		r_failure = ToolOutcome::failure(rpc::ErrorCode::NotFound,
				String::utf8("句柄不存在（没有 acquire 过，或属于别的会话）"), data);
		return false;
	}
	r_object = obj;
	return true;
}

bool _find_method_info(Object *p_object, const StringName &p_method, MethodInfo &r_info, bool &r_found) {
	List<MethodInfo> methods;
	ClassDB::get_method_list(p_object->get_class(), &methods, false);
	for (const MethodInfo &mi : methods) {
		if (mi.name == p_method) {
			r_info = mi;
			r_found = true;
			return true;
		}
	}
	r_found = false;
	return true;
}

ToolOutcome _tool_classdb_call(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	const int handle = int(args["handle"]);
	const String method = args["method"];

	Object *obj = nullptr;
	ToolOutcome failure;
	if (!_resolve_reflect_object(p_ctx, handle, obj, failure)) {
		return failure;
	}

	if (!obj->has_method(method)) {
		Dictionary data;
		data["handle"] = handle;
		data["method"] = method;
		data["class"] = obj->get_class();
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("对象 %s 没有方法 \"%s\""), obj->get_class(), method), data);
	}

	MethodInfo mi;
	bool has_info = false;
	_find_method_info(obj, StringName(method), mi, has_info);

	const MethodBind *mb = ClassDB::get_method(obj->get_class(), StringName(method));
	if (mb != nullptr && !mb->is_vararg()) {
		const int expected = mb->get_argument_count();
		const int min_args = expected - mb->get_default_argument_count();
		Array raw_args = args.has("args") ? Array(args["args"]) : Array();
		if (raw_args.size() < min_args || raw_args.size() > expected) {
			Dictionary data;
			data["handle"] = handle;
			data["method"] = method;
			data["min_args"] = min_args;
			data["max_args"] = expected;
			data["got"] = raw_args.size();
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("方法 \"%s\" 需要 %d..%d 个参数，收到 %d 个"),
							method, min_args, expected, raw_args.size()), data);
		}
	}

	Array raw_args = args.has("args") ? Array(args["args"]) : Array();
	Vector<Variant> values;
	values.resize(raw_args.size());
	for (int i = 0; i < raw_args.size(); i++) {
		values.write[i] = raw_args[i];
	}

	// 按方法签名把参数收敛到 Variant 的真实类型：JSON 数字默认是 FLOAT，
	// 而 MethodBind 的严格转换不会把 1.0 静默当成 int 1。
	if (has_info) {
		for (int index = 0; index < values.size() && index < mi.arguments.size(); index++) {
			const PropertyInfo &pi = mi.arguments[index];
			if (pi.type == Variant::OBJECT) {
				Dictionary data;
				String message;
				Variant converted;
				const scene_detail::ObjectValueResult result = scene_detail::_object_property_value(
						*p_ctx.handles, p_ctx.peer_id, method, pi, values[index], converted, data, message);
				if (!scene_detail::_object_failure(result, message, data, failure)) {
					return failure;
				}
				values.write[index] = converted;
			} else {
				Variant coerced;
				if (scene_detail::coerce_to_type(values[index], pi.type, coerced)) {
					values.write[index] = coerced;
				}
			}
		}
	}

	Vector<const Variant *> arg_ptrs;
	arg_ptrs.resize(values.size());
	for (int i = 0; i < values.size(); i++) {
		arg_ptrs.write[i] = &values[i];
	}

	if (p_ctx.dry_run) {
		Dictionary result;
		result["handle"] = handle;
		result["method"] = method;
		result["argc"] = values.size();
		result["would_call"] = true;
		return ToolOutcome::success(result);
	}

	if (!p_ctx.confirmed) {
		Dictionary data;
		data["handle"] = handle;
		data["method"] = method;
		data["argc"] = values.size();
		data["confirm_request"] = vformat(String::utf8("在 %s 上调用方法 %s（会执行引擎/脚本代码，结果不保证可回滚）"),
				obj->get_class(), method);
		data["fix"] = String::utf8("确认要调用，就按协议把 data.confirm_token 原样放进下一次 tools.call 的 params.confirm（30 秒内有效，参数不能改）");
		return ToolOutcome::failure(rpc::ErrorCode::ConfirmationRequired,
				vformat(String::utf8("调用 %s.%s 需要确认"), obj->get_class(), method), data);
	}

	Callable::CallError ce;
	const Variant ret = obj->callp(StringName(method), (const Variant **)arg_ptrs.ptr(), arg_ptrs.size(), ce);
	if (ce.error != Callable::CallError::CALL_OK) {
		Dictionary data;
		data["handle"] = handle;
		data["method"] = method;
		data["call_error"] = int(ce.error);
		data["argument"] = ce.argument;
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				vformat(String::utf8("调用 %s.%s 失败（CallError=%d，参数索引 %d）"),
						obj->get_class(), method, int(ce.error), ce.argument), data);
	}

	Dictionary result;
	result["handle"] = handle;
	result["method"] = method;
	result["argc"] = values.size();
	result["return_type"] = Variant::get_type_name(ret.get_type());
	result["value"] = scene_detail::_jsonable(ret, false, 0);
	return ToolOutcome::success(result);
}

ToolOutcome _tool_classdb_set(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	const int handle = int(args["handle"]);
	const String property = args["property"];
	const String value_text = args["value"];
	const String value_type = args.has("value_type") ? String(args["value_type"]) : String("auto");

	Object *obj = nullptr;
	ToolOutcome failure;
	if (!_resolve_reflect_object(p_ctx, handle, obj, failure)) {
		return failure;
	}

	PropertyInfo info;
	if (!scene_detail::_find_property_info(obj, StringName(property), info)) {
		Dictionary data;
		data["handle"] = handle;
		data["property"] = property;
		data["class"] = obj->get_class();
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("%s 没有属性 \"%s\""), obj->get_class(), property), data);
	}

	Variant parsed;
	if (value_type == "string") {
		parsed = value_text;
	} else if (value_type == "int") {
		parsed = value_text.to_int();
	} else if (value_type == "float") {
		parsed = value_text.to_float();
	} else if (value_type == "bool") {
		const String lowered = value_text.strip_edges().to_lower();
		if (lowered != "true" && lowered != "false") {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("value_type=bool 时 value 只能是 true/false"));
		}
		parsed = lowered == "true";
	} else if (value_type == "json") {
		JSON json;
		const Error err = json.parse(value_text);
		if (err != OK) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("value_type=json 但 value 不是合法 JSON"));
		}
		parsed = json.get_data();
	} else if (value_type == "auto") {
		if (value_text == "null") {
			parsed = Variant();
		} else if (value_text.is_valid_int()) {
			parsed = value_text.to_int();
		} else if (value_text.is_valid_float()) {
			parsed = value_text.to_float();
		} else if (value_text == "true" || value_text == "false") {
			parsed = value_text == "true";
		} else {
			parsed = value_text;
		}
	} else {
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("value_type 只能是 auto/string/int/float/bool/json"));
	}

	Variant value;
	if (info.type == Variant::OBJECT) {
		Dictionary data;
		String message;
		const scene_detail::ObjectValueResult result = scene_detail::_object_property_value(
				*p_ctx.handles, p_ctx.peer_id, property, info, parsed, value, data, message);
		if (!scene_detail::_object_failure(result, message, data, failure)) {
			return failure;
		}
	} else if (!scene_detail::coerce_to_type(parsed, info.type, value)) {
		Dictionary data;
		data["handle"] = handle;
		data["property"] = property;
		data["expected"] = Variant::get_type_name(info.type);
		data["got"] = Variant::get_type_name(parsed.get_type());
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				vformat(String::utf8("属性 \"%s\" 需要 %s，收到 %s"),
						property, Variant::get_type_name(info.type), Variant::get_type_name(parsed.get_type())), data);
	}

	const Variant old_value = obj->get(StringName(property));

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
		data["confirm_request"] = vformat(String::utf8("设置 %s.%s（直接改对象属性，不进撤销栈）"),
				obj->get_class(), property);
		data["fix"] = String::utf8("确认要改，就按协议把 data.confirm_token 原样放进下一次 tools.call 的 params.confirm（30 秒内有效，参数不能改）");
		return ToolOutcome::failure(rpc::ErrorCode::ConfirmationRequired,
				vformat(String::utf8("设置 %s.%s 需要确认"), obj->get_class(), property), data);
	}

	obj->set(StringName(property), value);

	Dictionary result;
	result["handle"] = handle;
	result["property"] = property;
	result["old_value"] = scene_detail::_jsonable(old_value, false, 0);
	result["new_value"] = scene_detail::_jsonable(obj->get(StringName(property)), false, 0);
	result["changed"] = true;
	return ToolOutcome::success(result);
}

const ParamSpec kClassdbCreateParams[] = {
	{ "class", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"要实例化的类名，如 StandardMaterial3D / BoxMesh / RefCounted" },
	{ "properties", "object", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"属性包（不是构造参数）：{属性名: 值}，实例化后逐个 set。值按属性类型收敛；对象属性用句柄整数，null/0 清空。任一失败则释放对象并回 invalid_params" },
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

const ParamSpec kClassdbCallParams[] = {
	{ "handle", "handle", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"目标对象句柄（engine.classdb.create / scene.* 返回的 handle）" },
	{ "method", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"要调用的方法名（必须存在）" },
	{ "args", "array", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"位置参数数组；对象参数用句柄整数表示，null/0 表示空对象" },
};

const ParamSpec kClassdbSetParams[] = {
	{ "handle", "handle", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"目标对象句柄" },
	{ "property", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"属性名（必须存在）" },
	{ "value", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"新值的文本形式；按 value_type 解释" },
	{ "value_type", "enum", false, dv_str("auto"), INT64_MIN, INT64_MAX, false,
			"auto|string|int|float|bool|json",
			"auto = 按字面量猜类型；对象属性用句柄整数或 null" },
};

const ParamSpec kEngineQuitParams[] = {
	{ "exit_code", "int", false, dv_int(0), 0, 255, false, nullptr,
			"进程退出码（0..255）" },
};

const ToolDef kEngineTools[] = {
	{ "engine.classdb.describe", "engine", "engine.read",
			"从 ClassDB 反射一个类的属性/方法/信号/常量。agent 了解引擎 API 的唯一入口",
			"T1", false, false, false, kClassdbDescribeParams, 3, &_tool_classdb_describe },
	{ "engine.classdb.create", "engine", "engine.reflect.create",
			"通过 ClassDB 反射实例化任意可实例化的类（材质/网格等子资源），可选属性包，返回句柄。只构造对象并 set 属性，不调用任何方法",
			"T3", false, true, false, kClassdbCreateParams, 2, &_tool_classdb_create },
	{ "engine.classdb.call", "engine", "engine.reflect.call",
			"在已知句柄上调用一个已存在的方法（反射执行）。每次调用都要确认；结果不进撤销栈",
			"T3", false, true, false, kClassdbCallParams, 3, &_tool_classdb_call },
	{ "engine.classdb.set", "engine", "engine.reflect.write",
			"设置已知句柄的一个已存在属性（反射写入）。每次写入都要确认；不进撤销栈",
			"T3", false, true, false, kClassdbSetParams, 4, &_tool_classdb_set },
	{ "engine.quit", "engine", "engine.control",
			"退出当前引擎进程。不可逆且会丢失未保存状态，必须确认",
			"T3", false, true, false, kEngineQuitParams, 1, &_tool_engine_quit },
};

} // namespace

void register_engine_tools(ToolRegistry &r_registry) {
	for (const ToolDef &def : kEngineTools) {
		r_registry.add(def);
	}
}

} // namespace agenthost