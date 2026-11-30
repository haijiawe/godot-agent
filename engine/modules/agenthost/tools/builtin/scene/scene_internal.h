#pragma once

// tools/builtin 下 scene 工具的共享内部面（只给 scene_tools.cpp / scene_write.cpp 用）。
//
// 为什么需要这个头：scene.node.set 要用 _jsonable()（把 Variant 收敛成 JSON 安全值），
// 而 scene.node.create 与全部写工具共用 _resolve_node()。这两个 helper 拆分前住在
// scene_tools.cpp 的匿名 namespace 里，拆成两个 .cpp 之后必须有**唯一**的定义处——
// 复制一份就是两份需要同步维护的代码，而它们出错的方式（Object 序列化成 null、
// STALE 与 UNKNOWN 混成一个错误码）都是静默的。
//
// 分层：tools/builtin 是 layer 3，dispatch/ 是 layer 2，依赖方向 3 → 2 正确。
// 这个头刻意不被 register_builtin_tools.h 引用，也不许被其它命名空间的工具 include。

#include "dispatch/tool_registry.h"

#include "core/io/json.h"
#include "core/object/object.h"
#include "core/string/ustring.h"
#include "core/variant/variant.h"

#include "handle/handle_table.h"

#include "scene_util/scene_path.h"

// Godot 的 Node 在全局命名空间。只能前向声明全局的 Node：
// 写进 namespace agenthost 会声明出 agenthost::Node 这个别的类型。
class Node;

namespace agenthost {

namespace scene_detail {

// 句柄解析的三种结果。STALE 与 UNKNOWN 必须分开：前者是"句柄本来有效，但对象被
// 用户删了或场景被重载"，重试同一句柄永远不会成功；后者是"这个号码我没发过"，
// 多半是客户端把 handle 当成路径/下标用了。两者回不同错误码，agent 处置方式不同
// （换句柄重试 vs 重新 find 一次）。
enum class ResolveResult {
	OK,
	STALE,
	UNKNOWN,
};

// p_peer_id >= 0 时同时校验"这个句柄发过给该会话没有"（见 HandleTable::resolve）。
// 默认 -1 = 不做会话校验：只有不接触多会话语义的内部调用才该省略它。
ResolveResult _resolve_node(HandleTable &r_handles, int p_handle, Node *&r_node, String &r_reason,
		int p_peer_id = -1);

// 把任意 Variant 收敛成"能被 JSON::stringify 安全处理"的值。
// p_expand_resources=true 时 Resource 展开成 {__resource, class} 而不是一条路径。
Variant _jsonable(const Variant &p_value, bool p_expand_resources, int p_depth);

// ---------------------------------------------------------------------------
// 逻辑场景路径（契约：docs/06-tool-surface.md §3.3.1）
//
// 实现已经下移到 scene_util/（layer 1），因为 undo/（layer 2）也要用它算
// dry-run 计划的 target —— 实现若留在本目录（layer 3），undo 就得反向依赖
// layer 3，check-layout.py 会报依赖方向违规。
//
// 这里保留 scene_detail::scene_path 这个名字，只是转发：
// tools/builtin 下的 20 多个调用点因此一行都不用改。判据、边界与"为什么取
// 最高的 SubViewport 子节点"的完整说明见 scene_util/scene_path.h。
// ---------------------------------------------------------------------------
using ::agenthost::scene_path;

// ---------------------------------------------------------------------------
// JSON → 引擎类型的属性值转换（契约：docs/06-tool-surface.md §3.3.2）
//
// 为什么必须有这一层：JSON 里没有 Vector3。如果要求调用方直接给出引擎类型，
// 等于 agent 无法设置 position —— 而 position 是最常改的属性。
//
// 返回 false 表示"这张表不管这个类型"，调用方**原样保留**收到的值，交给
// _value_compatible() 去判（表外类型刻意不做隐式转换：Transform3D / Quaternion /
// Basis / PackedByteArray 的 JSON 表示要么不唯一要么极易写错，让 agent 手算矩阵
// 比报错危险得多）。
//
// 返回 true 时 r_out 是转换后的值，可以安全地交给 node->set()。
bool coerce_to_type(const Variant &p_value, Variant::Type p_expected, Variant &r_out);

// 该类型接受的**全部** JSON 形状（与 coerce_to_type() 的表一一对应）。
//
// 用途：类型转换失败时填进 error.data.accepts。只有"需要什么类型"不够——
// 实测真模型看到"需要 Vector3，收到 Array"之后仍然重复同一个错误写法，
// 因为这句话没说对的是什么形状。
Array accepts_for(Variant::Type p_type);

// 一个可以直接粘贴的示例值（JSON 形状，不是引擎值）。
Variant example_value_for(Variant::Type p_type);

// {"<属性名>": <示例值>}，能直接作为 properties 的一部分发回来。
// 属性名或类型构造不出示例时返回空字典（宁可没有例子，也不要给错例子）。
Dictionary example_for(const String &p_prop, Variant::Type p_type);

// ---------------------------------------------------------------------------
// OBJECT 属性的句柄赋值（修 docs/16-gotchas.md §7.58 的缺口）
//
// 为什么不并进 coerce_to_type()：那个函数是"JSON 形状 → 引擎标量"的纯转换，
// 签名里没有 HandleTable；而句柄必须先过表才能拿到 Object*，还要区分"从没
// acquire 过"（UNKNOWN，重试没意义）与"已经失效"（STALE，重读场景就能恢复）。
// 所以 OBJECT 是唯一绕过转换表、由写工具自己处理的类型。
//
// 输入只接受整数句柄（Variant::INT）；JSON null 与整数 0 都表示"清空属性"，
// 清空不做类型校验——否则"把材质摘下来"会被属性 hint 拦住。
// ---------------------------------------------------------------------------

// 属性名 → 完整 PropertyInfo。找不到返回 false（说明这个名字根本不是属性）。
// OBJECT 属性光有 type 不够：期望的资源类名在 hint / hint_string 里。
inline bool _find_property_info(Object *p_object, const StringName &p_name, PropertyInfo &r_info) {
	List<PropertyInfo> props;
	p_object->get_property_list(&props);
	for (const PropertyInfo &pi : props) {
		if (pi.name == p_name) {
			r_info = pi;
			return true;
		}
	}
	return false;
}

// 属性 hint 里的期望类名。PROPERTY_HINT_RESOURCE_TYPE 的 hint_string 是**逗号
// 分隔的多个**类名（material_override = "BaseMaterial3D,ShaderMaterial"，mesh
// 更长），原样透给 agent 比自己猜一个共同基类有用。
inline String _object_expected_class(const PropertyInfo &p_info) {
	return p_info.hint == PROPERTY_HINT_RESOURCE_TYPE ? p_info.hint_string : String(p_info.class_name);
}

// 对象是否满足 hint 里的任一类名。空 hint 只要求是个非空对象（调用方已保证）。
inline bool _object_matches_hint(Object *p_object, const String &p_hint) {
	if (p_hint.is_empty()) {
		return true;
	}
	for (const String &item : p_hint.split(",")) {
		const String cls = item.strip_edges();
		if (!cls.is_empty() && p_object->is_class(StringName(cls))) {
			return true;
		}
	}
	return false;
}

// OBJECT 属性的值解析结果。句柄不存在/过期沿用既有的 -32007 not_found /
// -32006 stale_handle，不新造错误码。
enum class ObjectValueResult {
	OK,
	STALE,
	UNKNOWN,
	NOT_INTEGER,
	CLASS_MISMATCH,
};

// 把一个 JSON 值收敛成能直接 node->set() 的 OBJECT 值。
// p_prop 只用于填 error.data；r_data / r_message 只在失败时有意义。
inline ObjectValueResult _object_property_value(HandleTable &r_handles, int p_peer_id, const String &p_prop,
		const PropertyInfo &p_info, const Variant &p_value, Variant &r_out, Dictionary &r_data,
		String &r_message) {
	const Variant::Type got = p_value.get_type();
	const String expected = _object_expected_class(p_info);
	if (got == Variant::NIL) {
		r_out = Variant(); // JSON null → 清空
		return ObjectValueResult::OK;
	}
	r_data["param"] = "properties";
	r_data["property"] = p_prop;
	if (got != Variant::INT) {
		r_data["expected"] = expected.is_empty() ? String("Object") : expected;
		r_data["got"] = Variant::get_type_name(got);
		Array accepts;
		accepts.push_back(String::utf8("资源句柄：整数（engine.classdb.create 返回的 handle）"));
		accepts.push_back(String::utf8("null 或 0：清空这个属性"));
		r_data["accepts"] = accepts;
		r_data["hint"] = String::utf8("先用 engine.classdb.create 拿到资源句柄，再把那个整数放进 properties");
		r_message = vformat(String::utf8("属性 \"%s\" 是对象属性，值必须是句柄整数或 null，收到 %s"),
				p_prop, Variant::get_type_name(got));
		return ObjectValueResult::NOT_INTEGER;
	}
	const int handle = int(int64_t(p_value));
	if (handle == 0) {
		r_out = Variant(); // 句柄 0 → 清空
		return ObjectValueResult::OK;
	}
	r_data["handle"] = handle;
	HandleStatus status = HandleStatus::UNKNOWN;
	Object *obj = r_handles.resolve(handle, p_peer_id, status);
	if (status == HandleStatus::STALE) {
		r_message = String::utf8("句柄指向的对象已被释放（资源被回收，或引擎重启过）");
		return ObjectValueResult::STALE;
	}
	if (status != HandleStatus::OK || obj == nullptr) {
		r_message = String::utf8("句柄不存在（没有 acquire 过，或属于别的会话）");
		return ObjectValueResult::UNKNOWN;
	}
	if (!_object_matches_hint(obj, expected)) {
		r_data["expected"] = expected;
		r_data["got"] = obj->get_class();
		r_message = vformat(String::utf8("属性 \"%s\" 需要 %s，句柄 %d 指向的是 %s"),
				p_prop, expected.is_empty() ? String("对象") : expected, handle, obj->get_class());
		return ObjectValueResult::CLASS_MISMATCH;
	}
	// Variant(const Object *) 对 RefCounted 会 init_ref()（core/variant/variant.cpp:2543），
	// 所以这个 Variant 自己就保活资源——撤销栈里存的正是它，不需要额外 Ref。
	r_out = Variant(obj);
	return ObjectValueResult::OK;
}

// 把 _object_property_value() 的失败结果翻成 ToolOutcome。OK 返回 true。
inline bool _object_failure(ObjectValueResult p_result, const String &p_message, const Dictionary &p_data,
		ToolOutcome &r_out) {
	switch (p_result) {
		case ObjectValueResult::OK:
			return true;
		case ObjectValueResult::STALE:
			r_out = ToolOutcome::failure(rpc::ErrorCode::StaleHandle, p_message, p_data);
			return false;
		case ObjectValueResult::UNKNOWN:
			r_out = ToolOutcome::failure(rpc::ErrorCode::NotFound, p_message, p_data);
			return false;
		default:
			r_out = ToolOutcome::failure(rpc::ErrorCode::InvalidParams, p_message, p_data);
			return false;
	}
}

// 属性是否可写。只读属性（PROPERTY_USAGE_READ_ONLY）在 set() 时会静默失败
// 或打印引擎错误，所以必须在写之前拒绝，并给出 property/expected/got。
inline bool _property_writable(const PropertyInfo &p_info) {
	return (p_info.usage & PROPERTY_USAGE_READ_ONLY) == 0;
}

// 把文本形式的 value 按 value_type 解析成 Variant。语义与 engine.classdb.set
// 的 auto/string/int/float/bool/json 完全一致（P1 契约）：auto 先判 null、
// 整数、浮点、true/false，最后落到字符串；json 走完整 JSON 解析。
// 返回 false 时 r_error 是可回给 agent 的原因。
inline bool parse_value_text(const String &p_text, const String &p_value_type, Variant &r_value, String &r_error) {
	if (p_value_type == "string") {
		r_value = p_text;
		return true;
	}
	if (p_value_type == "int") {
		r_value = p_text.to_int();
		return true;
	}
	if (p_value_type == "float") {
		r_value = p_text.to_float();
		return true;
	}
	if (p_value_type == "bool") {
		const String lowered = p_text.strip_edges().to_lower();
		if (lowered != "true" && lowered != "false") {
			r_error = String::utf8("value_type=bool 时 value 只能是 true/false");
			return false;
		}
		r_value = lowered == "true";
		return true;
	}
	if (p_value_type == "json") {
		JSON json;
		if (json.parse(p_text) != OK) {
			r_error = String::utf8("value_type=json 但 value 不是合法 JSON");
			return false;
		}
		r_value = json.get_data();
		return true;
	}
	if (p_value_type == "auto") {
		if (p_text == "null") {
			r_value = Variant();
		} else if (p_text.is_valid_int()) {
			r_value = p_text.to_int();
		} else if (p_text.is_valid_float()) {
			r_value = p_text.to_float();
		} else if (p_text == "true" || p_text == "false") {
			r_value = p_text == "true";
		} else {
			r_value = p_text;
		}
		return true;
	}
	r_error = String::utf8("value_type 只能是 auto/string/int/float/bool/json");
	return false;
}

// 把一个已经按 JSON/字面量解析好的值收敛到属性的引擎类型。
// OBJECT 走句柄表（scene_internal.h 上面的 _object_property_value），其余走
// coerce_to_type 的 JSON 形状表。失败时填好 r_failure，data 至少带
// property/expected/got；调用方可以再补 param/handle。
inline bool _coerce_property_value(ToolContext &p_ctx, const String &p_prop,
		const PropertyInfo &p_info, const Variant &p_value, Variant &r_value, ToolOutcome &r_failure) {
	if (!_property_writable(p_info)) {
		Dictionary data;
		data["property"] = p_prop;
		data["expected"] = String::utf8("可写属性");
		data["got"] = String::utf8("只读属性");
		r_failure = ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				vformat(String::utf8("属性 \"%s\" 是只读的，不能写入"), p_prop), data);
		return false;
	}
	if (p_info.type == Variant::OBJECT) {
		Dictionary data;
		data["property"] = p_prop;
		String message;
		const ObjectValueResult result = _object_property_value(*p_ctx.handles, p_ctx.peer_id, p_prop,
				p_info, p_value, r_value, data, message);
		if (!_object_failure(result, message, data, r_failure)) {
			return false;
		}
		return true;
	}
	if (coerce_to_type(p_value, p_info.type, r_value)) {
		return true;
	}
	Dictionary data;
	data["property"] = p_prop;
	data["expected"] = Variant::get_type_name(p_info.type);
	data["got"] = Variant::get_type_name(p_value.get_type());
	data["accepts"] = accepts_for(p_info.type);
	Dictionary example = example_for(p_prop, p_info.type);
	if (!example.is_empty()) {
		data["example"] = example;
	}
	r_failure = ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
			vformat(String::utf8("属性 \"%s\" 需要 %s，收到 %s"), p_prop,
					Variant::get_type_name(p_info.type), Variant::get_type_name(p_value.get_type())),
			data);
	return false;
}

// 当前可编辑场景的根。编辑器取 edited_scene_root，游戏进程退回 current_scene。
// 为什么写工具不直接调：这句判断在 editor / game 两种进程里不一样，散在每组
// 新工具里迟早漂移。失败时 r_error 是给人看的原因。
Node *_current_scene_root(String &r_error);

// 逻辑路径（/root/Main/Box）→ 当前场景内节点。实现转发 scene_tools.cpp 的
// _resolve_scene_path；只查当前场景，不接受别的场景或 autoload。
Node *_resolve_scene_node(Node *p_root, const String &p_path);

// 工具表按"读 / 写"分两处定义，注册时合并。
//
// 分开的理由不只是文件行数：两张表的能力位不同（scene.read / scene.write），
// 撤销门槛（Dispatcher::is_undo_available()）也只对写表里的工具生效。让每张表
// 紧挨着自己的实现，改读工具就不会碰到写工具的行号。
extern const ToolDef kSceneReadTools[];
extern const int kSceneReadToolCount;

extern const ToolDef kSceneWriteTools[];
extern const int kSceneWriteToolCount;

// P13：场景身份与信号生命周期（rename / duplicate / disconnect）。
// 单独一张表，避免 scene_write.cpp 再长一截；registry 在 scene_tools.cpp 里统一注册。
extern const ToolDef kSceneIdentityTools[];
extern const int kSceneIdentityToolCount;

// P14：场景扩展（节点组 / PackedScene 实例化 / signal.emit）。
extern const ToolDef kSceneExtensionTools[];
extern const int kSceneExtensionToolCount;

} // namespace scene_detail

} // namespace agenthost