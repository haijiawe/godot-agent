#include "tools/builtin/register_builtin_tools.h"

#include "core/io/resource.h"
#include "core/math/color.h"
#include "core/math/math_funcs.h"
#include "core/math/rect2.h"
#include "core/math/rect2i.h"
#include "core/math/vector2.h"
#include "core/math/vector2i.h"
#include "core/math/vector3.h"
#include "core/math/vector3i.h"
#include "core/math/vector4.h"
#include "core/math/vector4i.h"
#include "core/object/class_db.h"
#include "core/object/object.h"
#include "core/os/os.h"
#include "core/string/node_path.h"
#include "core/string/ustring.h"
#include "core/templates/vector.h"
#include "core/variant/array.h"
#include "core/variant/callable.h"
#include "core/variant/dictionary.h"

#include "dispatch/tool_registry.h"
#include "handle/handle_table.h"
#include "protocol/errors.h"
#include "undo/undo_seam.h"
#include "tools/builtin/scene/scene_internal.h"

#include "core/config/engine.h"
#include "scene/main/node.h"
#include "scene/main/scene_tree.h"
// get_root() 返回 Window*，而 Window 在 scene_tree.h 里只有前向声明；
// 把 Window* 当 Node* 返回需要完整类型，否则 MSVC 报 C2440/C2139。
#include "scene/main/window.h"

namespace agenthost {

// 两个 .cpp 共用的 helper 只有一处定义，放在 scene_detail（见 scene_internal.h）。
namespace scene_detail {

// ---------------------------------------------------------------------------
// Variant → JSON 安全值
//
// 为什么不能直接把属性值丢给 JSON::stringify：Object 类型（Node/Resource/
// Texture）进 stringify 会变成 "null" 或者直接报错，agent 看到的是空值，
// 会把"读不到"误判成"这个属性没设置"。所以先把非 JSON 类型收敛成字符串或
// 显式的引用字典，再交给 stringify。
// ---------------------------------------------------------------------------
Variant _jsonable(const Variant &p_value, bool p_expand_resources, int p_depth) {
	if (p_depth > 8) {
		return String::utf8("<层级过深，已截断>");
	}

	switch (p_value.get_type()) {
		case Variant::NIL:
		case Variant::BOOL:
		case Variant::INT:
		case Variant::FLOAT:
		case Variant::STRING:
			return p_value;

		case Variant::STRING_NAME:
		case Variant::NODE_PATH:
			// JSON 没有这两个类型，交给 stringify 会变成非法的值；先降到 String。
			return String(p_value);

		case Variant::ARRAY: {
			const Array src = p_value;
			Array out;
			for (int i = 0; i < src.size(); i++) {
				out.push_back(_jsonable(src[i], p_expand_resources, p_depth + 1));
			}
			return out;
		}

		case Variant::DICTIONARY: {
			const Dictionary src = p_value;
			Dictionary out;
			for (const KeyValue<Variant, Variant> &kv : src) {
				out[_jsonable(kv.key, p_expand_resources, p_depth + 1)] = _jsonable(kv.value, p_expand_resources, p_depth + 1);
			}
			return out;
		}

		case Variant::OBJECT: {
			Object *obj = p_value;
			if (obj == nullptr) {
				return Variant();
			}
			Resource *res = Object::cast_to<Resource>(obj);
			if (res != nullptr) {
				// deep=true 时展开成引用字典而不是路径字符串：agent 需要知道
				// "这里挂着一个 Resource"以及它是什么类，光有路径它无法判断要不要读。
				if (p_expand_resources) {
					Dictionary d;
					d["__resource"] = res->get_path();
					d["class"] = res->get_class();
					return d;
				}
				return res->get_path();
			}
			return vformat(String::utf8("<%s#%d>"), obj->get_class(), int64_t(obj->get_instance_id()));
		}

		case Variant::VECTOR2: {
			const Vector2 v = p_value;
			Dictionary d;
			d["x"] = v.x;
			d["y"] = v.y;
			return d;
		}

		case Variant::VECTOR2I: {
			const Vector2i v = p_value;
			Dictionary d;
			d["x"] = v.x;
			d["y"] = v.y;
			return d;
		}

		case Variant::VECTOR3: {
			const Vector3 v = p_value;
			Dictionary d;
			d["x"] = v.x;
			d["y"] = v.y;
			d["z"] = v.z;
			return d;
		}

		case Variant::VECTOR3I: {
			const Vector3i v = p_value;
			Dictionary d;
			d["x"] = v.x;
			d["y"] = v.y;
			d["z"] = v.z;
			return d;
		}

		case Variant::VECTOR4: {
			const Vector4 v = p_value;
			Dictionary d;
			d["x"] = v.x;
			d["y"] = v.y;
			d["z"] = v.z;
			d["w"] = v.w;
			return d;
		}

		case Variant::VECTOR4I: {
			const Vector4i v = p_value;
			Dictionary d;
			d["x"] = v.x;
			d["y"] = v.y;
			d["z"] = v.z;
			d["w"] = v.w;
			return d;
		}

		case Variant::COLOR: {
			// 契约 §3.3.2 规定 Color 的对外形式是 "#rrggbbaa"：它既能直接喂回
			// scene.node.set，也能在日志里一眼看出颜色，比 {r,g,b,a} 少三个键。
			const Color c = p_value;
			// 契约 §3.3.2 规定对外形式带前导 '#'（"#rrggbbaa"），
			// Color::to_html(true) 只给十六进制本体，必须自己补上；
			// 否则同一个值读出来喂回 set 时会被当成非法颜色。
			return String("#") + c.to_html(true);
		}

		case Variant::RECT2: {
			const Rect2 r = p_value;
			Dictionary d;
			d["x"] = r.position.x;
			d["y"] = r.position.y;
			d["w"] = r.size.x;
			d["h"] = r.size.y;
			return d;
		}

		case Variant::RECT2I: {
			const Rect2i r = p_value;
			Dictionary d;
			d["x"] = r.position.x;
			d["y"] = r.position.y;
			d["w"] = r.size.x;
			d["h"] = r.size.y;
			return d;
		}

		default:
			// 表外类型（Transform3D / Basis / Quaternion / PackedByteArray …）：
			// 字符串化是唯一不会骗人的形式——契约 §3.3.2 刻意不为它们定义
			// JSON 形状（表示不唯一，给形状反而诱导 agent 手算矩阵）。
			//
			// 注意：Vector/Color/Rect 这些**有**唯一 JSON 形状的类型必须走上面的
			// 分支。早期版本在这里统一 String(p_value)，于是 position 读回来是
			// "(0, 2, 0)" 这种字符串，agent 既改不了单个分量、也没法把读到的值
			// 原样写回去，"读-改-写"闭环直接断掉。
			return String(p_value);
	}
}

// ---------------------------------------------------------------------------
// 句柄解析
// ---------------------------------------------------------------------------
ResolveResult _resolve_node(HandleTable &r_handles, int p_handle, Node *&r_node, String &r_reason,
		int p_peer_id) {
	HandleStatus status = HandleStatus::UNKNOWN;
	Object *obj = r_handles.resolve(p_handle, p_peer_id, status);
	if (status == HandleStatus::STALE) {
		r_reason = String::utf8("句柄指向的对象已被释放（用户删了节点，或场景被重载）");
		return ResolveResult::STALE;
	}
	if (status == HandleStatus::UNKNOWN || obj == nullptr) {
		r_reason = String::utf8("句柄不存在（没有 acquire 过，或属于别的会话）");
		return ResolveResult::UNKNOWN;
	}
	Node *node = Object::cast_to<Node>(obj);
	if (node == nullptr) {
		r_reason = String::utf8("句柄指向的对象不是 Node");
		return ResolveResult::UNKNOWN;
	}
	r_node = node;
	return ResolveResult::OK;
}

// ---------------------------------------------------------------------------
// 逻辑场景路径（契约：docs/06-tool-surface.md §3.3.1）
//
// 实现**不在这里**了：它住在 scene_util/scene_path.cpp（layer 1），因为
// undo/（layer 2）生成 dry-run 计划的 target 时也要用它，而 undo 不能反向
// 依赖 tools/builtin（layer 3）。本文件通过 scene_internal.h 里的
// `using ::agenthost::scene_path;` 继续以 scene_detail::scene_path 调用它。
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// JSON → 引擎类型（契约：docs/06-tool-surface.md §3.3.2）
// ---------------------------------------------------------------------------
namespace {

// 只接受"本身就是数字"的值。注意 JSON 解析出的整数已经被 io/rpc_codec.cpp 的
// _normalize_json_numbers() 归一化成 INT 了，但这里仍然两种都认：工具也可能被
// 内部代码直接调用（不经过 JSON 解码器）。
bool _read_number(const Variant &p_value, double &r_number) {
	switch (p_value.get_type()) {
		case Variant::INT:
			r_number = double(int64_t(p_value));
			return true;
		case Variant::FLOAT:
			r_number = double(p_value);
			return true;
		default:
			return false;
	}
}

// 从"数组"或"同名对象"里读 p_count 个分量。p_min 允许"后几个分量可省略"的类型：
// Color 的 [r,g,b]（alpha 默认 1）与 [r,g,b,a] 都合法，其余类型 p_min == p_count。
// r_out 里超过 p_min 的分量由调用方预置默认值。
bool _read_components(const Variant &p_value, const char *const *p_keys, int p_min, int p_count, double *r_out) {
	if (p_value.get_type() == Variant::ARRAY) {
		const Array arr = p_value;
		if (int(arr.size()) < p_min || int(arr.size()) > p_count) {
			return false;
		}
		for (int i = 0; i < int(arr.size()); i++) {
			if (!_read_number(arr[i], r_out[i])) {
				return false;
			}
		}
		return true;
	}

	if (p_value.get_type() == Variant::DICTIONARY) {
		const Dictionary dict = p_value;
		for (int i = 0; i < p_count; i++) {
			const String key = String::utf8(p_keys[i]);
			const bool optional = i >= p_min;
			if (!dict.has(key)) {
				if (optional) {
					continue; // 可选分量缺省：保留预置的默认值
				}
				return false;
			}
			// core 的 Dictionary::get 需要两个参数（dictionary.h:77），单参数版本叫
			// get_valid；用 get_valid 语义正好是"没有就是 NIL"。
			const Variant component = dict.get_valid(key);
			if (component.get_type() == Variant::NIL && optional) {
				continue;
			}
			if (!_read_number(component, r_out[i])) {
				return false;
			}
		}
		return true;
	}

	return false;
}

} // namespace

bool coerce_to_type(const Variant &p_value, Variant::Type p_expected, Variant &r_out) {
	const Variant::Type got = p_value.get_type();
	if (got == p_expected) {
		r_out = p_value;
		return true;
	}
	if (got == Variant::NIL) {
		// 显式清空：交给 _value_compatible() 的 NIL 放行分支，不要在这里拦。
		r_out = p_value;
		return true;
	}

	switch (p_expected) {
		case Variant::FLOAT: {
			double n = 0.0;
			if (_read_number(p_value, n)) {
				r_out = Variant(n);
				return true;
			}
			return false;
		}

		case Variant::INT: {
			// 整数值的浮点也接受（docs/05 §10.1：JSON 数字解析成浮点后已归一化，
			// 但直接传 3.0 仍应可用）；1.5 这类必须拒掉，否则引擎会静默截成 1。
			double n = 0.0;
			if (_read_number(p_value, n) && Math::is_finite(n) && n == Math::floor(n)) {
				r_out = Variant(int64_t(n));
				return true;
			}
			return false;
		}

		case Variant::VECTOR2: {
			static const char *const keys[2] = { "x", "y" };
			double c[2] = { 0.0, 0.0 };
			if (!_read_components(p_value, keys, 2, 2, c)) {
				return false;
			}
			r_out = Variant(Vector2(real_t(c[0]), real_t(c[1])));
			return true;
		}

		case Variant::VECTOR2I: {
			static const char *const keys[2] = { "x", "y" };
			double c[2] = { 0.0, 0.0 };
			if (!_read_components(p_value, keys, 2, 2, c)) {
				return false;
			}
			r_out = Variant(Vector2i(int32_t(Math::round(c[0])), int32_t(Math::round(c[1]))));
			return true;
		}

		case Variant::VECTOR3: {
			static const char *const keys[3] = { "x", "y", "z" };
			double c[3] = { 0.0, 0.0, 0.0 };
			if (!_read_components(p_value, keys, 3, 3, c)) {
				return false;
			}
			r_out = Variant(Vector3(real_t(c[0]), real_t(c[1]), real_t(c[2])));
			return true;
		}

		case Variant::VECTOR3I: {
			static const char *const keys[3] = { "x", "y", "z" };
			double c[3] = { 0.0, 0.0, 0.0 };
			if (!_read_components(p_value, keys, 3, 3, c)) {
				return false;
			}
			r_out = Variant(Vector3i(int32_t(Math::round(c[0])), int32_t(Math::round(c[1])), int32_t(Math::round(c[2]))));
			return true;
		}

		case Variant::VECTOR4: {
			static const char *const keys[4] = { "x", "y", "z", "w" };
			double c[4] = { 0.0, 0.0, 0.0, 0.0 };
			if (!_read_components(p_value, keys, 4, 4, c)) {
				return false;
			}
			r_out = Variant(Vector4(real_t(c[0]), real_t(c[1]), real_t(c[2]), real_t(c[3])));
			return true;
		}

		case Variant::COLOR: {
			if (got == Variant::STRING) {
				// "#rrggbb" / "#rrggbbaa"。html_is_valid 额外接受 CSS 颜色名（"red"），
				// 比契约的表宽一点点——这是有意的：多认一种合法写法不会让 agent 写错，
				// 而少认一种会让它以为"Color 不能从字符串来"。
				const String text = p_value;
				if (Color::html_is_valid(text)) {
					r_out = Variant(Color::html(text));
					return true;
				}
				return false;
			}
			static const char *const keys[4] = { "r", "g", "b", "a" };
			double c[4] = { 0.0, 0.0, 0.0, 1.0 }; // alpha 默认 1
			if (!_read_components(p_value, keys, 3, 4, c)) {
				return false;
			}
			r_out = Variant(Color(real_t(c[0]), real_t(c[1]), real_t(c[2]), real_t(c[3])));
			return true;
		}

		case Variant::RECT2: {
			static const char *const keys[4] = { "x", "y", "w", "h" };
			double c[4] = { 0.0, 0.0, 0.0, 0.0 };
			if (!_read_components(p_value, keys, 4, 4, c)) {
				return false;
			}
			r_out = Variant(Rect2(real_t(c[0]), real_t(c[1]), real_t(c[2]), real_t(c[3])));
			return true;
		}

		case Variant::RECT2I: {
			static const char *const keys[4] = { "x", "y", "w", "h" };
			double c[4] = { 0.0, 0.0, 0.0, 0.0 };
			if (!_read_components(p_value, keys, 4, 4, c)) {
				return false;
			}
			r_out = Variant(Rect2i(int32_t(Math::round(c[0])), int32_t(Math::round(c[1])), int32_t(Math::round(c[2])), int32_t(Math::round(c[3]))));
			return true;
		}

		case Variant::NODE_PATH: {
			if (got == Variant::STRING || got == Variant::STRING_NAME) {
				r_out = Variant(NodePath(String(p_value)));
				return true;
			}
			return false;
		}

		case Variant::STRING_NAME: {
			if (got == Variant::STRING) {
				r_out = Variant(StringName(String(p_value)));
				return true;
			}
			return false;
		}

		default:
			// 表外类型一律不做隐式转换（docs/06 §3.3.2 明令）。
			return false;
	}
}

// ---------------------------------------------------------------------------
// 类型错误的"可执行提示"
//
// 为什么不能只回"需要 Vector3，收到 Array"：实测真模型在 8 轮里试了
// [x,y,z]、"(x,y,z)"、{"x":..} 三种写法，收到这句之后仍然重复同一个错，
// 因为这句话只说了"不对"，没说"对的是什么形状"。所以错误里必须同时给
//   accepts —— 该类型接受的**全部**形状（与 coerce_to_type() 的表一一对应）
//   example —— 一个能直接粘贴的完整属性字典
// 模型看到 example 之后基本上会照抄，比讲规则有效得多。
// ---------------------------------------------------------------------------
Array accepts_for(Variant::Type p_type) {
	Array out;
	switch (p_type) {
		case Variant::FLOAT:
			out.push_back(String::utf8("数字（整数或小数）"));
			break;
		case Variant::INT:
			out.push_back(String::utf8("整数"));
			break;
		case Variant::BOOL:
			out.push_back(String::utf8("true / false"));
			break;
		case Variant::STRING:
			out.push_back(String::utf8("字符串"));
			break;
		case Variant::VECTOR2:
		case Variant::VECTOR2I:
			out.push_back(String::utf8("[x, y] 数组"));
			out.push_back(String::utf8("{\"x\":..,\"y\":..} 对象"));
			break;
		case Variant::VECTOR3:
		case Variant::VECTOR3I:
			out.push_back(String::utf8("[x, y, z] 数组"));
			out.push_back(String::utf8("{\"x\":..,\"y\":..,\"z\":..} 对象"));
			break;
		case Variant::VECTOR4:
			out.push_back(String::utf8("[x, y, z, w] 数组"));
			out.push_back(String::utf8("{\"x\":..,\"y\":..,\"z\":..,\"w\":..} 对象"));
			break;
		case Variant::COLOR:
			out.push_back(String::utf8("[r, g, b] 数组"));
			out.push_back(String::utf8("[r, g, b, a] 数组"));
			out.push_back(String::utf8("{\"r\":..,\"g\":..,\"b\":..,\"a\":..} 对象"));
			out.push_back(String::utf8("\"#rrggbb\" 字符串"));
			out.push_back(String::utf8("\"#rrggbbaa\" 字符串"));
			break;
		case Variant::RECT2:
		case Variant::RECT2I:
			out.push_back(String::utf8("[x, y, w, h] 数组"));
			out.push_back(String::utf8("{\"x\":..,\"y\":..,\"w\":..,\"h\":..} 对象"));
			break;
		case Variant::NODE_PATH:
			out.push_back(String::utf8("节点路径字符串，如 \"Box/Child\""));
			break;
		case Variant::STRING_NAME:
			out.push_back(String::utf8("字符串"));
			break;
		default:
			// 表外类型：没有可推荐的形状，让调用方用通用提示。
			break;
	}
	return out;
}

Variant example_value_for(Variant::Type p_type) {
	switch (p_type) {
		case Variant::FLOAT:
			return Variant(1.0);
		case Variant::INT:
			return Variant(int64_t(1));
		case Variant::BOOL:
			return Variant(true);
		case Variant::STRING:
			return Variant(String::utf8("text"));
		case Variant::VECTOR2: {
			Array a;
			a.push_back(1.0);
			a.push_back(2.0);
			return Variant(a);
		}
		case Variant::VECTOR2I: {
			Array a;
			a.push_back(1);
			a.push_back(2);
			return Variant(a);
		}
		case Variant::VECTOR3: {
			Array a;
			a.push_back(2.5);
			a.push_back(1.0);
			a.push_back(0.0);
			return Variant(a);
		}
		case Variant::VECTOR3I: {
			Array a;
			a.push_back(1);
			a.push_back(2);
			a.push_back(3);
			return Variant(a);
		}
		case Variant::VECTOR4: {
			Array a;
			a.push_back(1.0);
			a.push_back(0.0);
			a.push_back(0.0);
			a.push_back(1.0);
			return Variant(a);
		}
		case Variant::COLOR: {
			Array a;
			a.push_back(1.0);
			a.push_back(0.0);
			a.push_back(0.0);
			a.push_back(1.0);
			return Variant(a);
		}
		case Variant::RECT2: {
			Array a;
			a.push_back(0.0);
			a.push_back(0.0);
			a.push_back(64.0);
			a.push_back(64.0);
			return Variant(a);
		}
		case Variant::RECT2I: {
			Array a;
			a.push_back(0);
			a.push_back(0);
			a.push_back(64);
			a.push_back(64);
			return Variant(a);
		}
		case Variant::NODE_PATH:
			return Variant(String::utf8("Box/Child"));
		case Variant::STRING_NAME:
			return Variant(String::utf8("name"));
		default:
			return Variant();
	}
}

Dictionary example_for(const String &p_prop, Variant::Type p_type) {
	Dictionary out;
	const Variant example = example_value_for(p_type);
	if (p_prop.is_empty() || example.get_type() == Variant::NIL) {
		// 构造不出来就别给半截例子——一个错的例子比没有例子更糟，
		// 模型会照抄它然后继续失败。
		return out;
	}
	out[p_prop] = example;
	return out;
}

} // namespace scene_detail

namespace {

// 只把共享 helper 的名字引进本 TU 的查找范围。用 using 声明而不是复制实现：
// 定义只有一处，改一边不会让两个文件的行为分叉。
using scene_detail::ResolveResult;
using scene_detail::_jsonable;
using scene_detail::_resolve_node;

// 遍历硬上限。即使调用方把 limit 给到 5000，一次遍历也不允许无限走：
// 一个 20 万节点的场景在被 agent 探测时不能把主线程卡住（docs/08 §4）。
constexpr int kMaxVisitedNodes = 5000;

// 取遍历起点：优先当前编辑场景根，其次 root window。
// 第二个分支不是"游戏模式"的语义，而是让 --headless 自检也能走通同一条代码路径。
Node *_traversal_root(String &r_error) {
	SceneTree *tree = SceneTree::get_singleton();
	if (tree == nullptr) {
		r_error = String::utf8("SceneTree 还没初始化（引擎仍在启动，或这不是主循环）");
		return nullptr;
	}
	Node *root = tree->get_edited_scene_root();
	if (root != nullptr) {
		return root;
	}
	Window *window = tree->get_root();
	if (window != nullptr) {
		return window;
	}
	r_error = String::utf8("没有可用的场景根节点");
	return nullptr;
}

// ---------------------------------------------------------------------------
// scene.tree.get
// ---------------------------------------------------------------------------

struct TreeWalk {
	Array nodes;
	int matched = 0;
	int visited = 0;
	bool truncated = false;
	bool quota_hit = false;
	int limit = 500;
	int depth = 2;
	String type_filter;
	String name_filter;
	HandleTable *handles = nullptr;
	int peer_id = 0;
};

bool _node_matches(Node *p_node, const TreeWalk &p_state) {
	if (!p_state.type_filter.is_empty() && !p_node->is_class(p_state.type_filter)) {
		return false;
	}
	if (!p_state.name_filter.is_empty()) {
		const String name = p_node->get_name();
		if (name.findn(p_state.name_filter) < 0) {
			return false;
		}
	}
	return true;
}

void _walk(Node *p_node, int p_level, TreeWalk &r_state) {
	if (p_node == nullptr || r_state.quota_hit) {
		return;
	}

	r_state.visited++;
	if (r_state.visited > kMaxVisitedNodes) {
		// 到这里必须停：继续走可能把一个 20 万节点的场景全部展开，
		// 而 agent 拿到 20 万条数据也没法用。
		r_state.truncated = true;
		return;
	}

	if (_node_matches(p_node, r_state)) {
		r_state.matched++;
		if (r_state.nodes.size() < r_state.limit) {
			const int handle = r_state.handles->acquire(p_node, r_state.peer_id);
			if (handle == 0) {
				// 租约表满：这是配额问题，不是"结果太多"。
				// 继续返回已有结果会让 agent 以为句柄有效而实际拿不到。
				r_state.quota_hit = true;
				return;
			}
			Dictionary item;
			item["handle"] = handle;
			item["type"] = p_node->get_class();
			item["name"] = String(p_node->get_name());
			bool path_is_logical = false;
			item["path"] = scene_detail::scene_path(p_node, &path_is_logical);
			if (!path_is_logical) {
				// 契约 §3.3.1：退回真实路径时必须明说，且**只在 false 时出现**这个键。
				// 真实路径里带 @EditorNode@<实例号> 这类每次启动都变的分量，agent
				// 看到 false 就知道"这串路径别拿去复用，这个节点只能用 handle 操作"。
				item["path_is_logical"] = false;
			}
			item["children_count"] = p_node->get_child_count(false);
			r_state.nodes.push_back(item);
		} else {
			// 已经填满 limit 但仍继续走：为了让 total_matched 是真实总数，
			// 而不是"到 limit 就停"的假数字。agent 靠它决定要不要缩小范围再查一次。
			r_state.truncated = true;
		}
	}

	if (p_level >= r_state.depth) {
		return;
	}

	const int count = p_node->get_child_count(false);
	for (int i = 0; i < count; i++) {
		_walk(p_node->get_child(i, false), p_level + 1, r_state);
	}
}

ToolOutcome _tool_scene_tree_get(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	HandleTable &handles = *p_ctx.handles;

	Node *root = nullptr;
	if (args.has("root")) {
		const int handle = args["root"];
		String reason;
		const ResolveResult rr = _resolve_node(handles, handle, root, reason, p_ctx.peer_id);
		if (rr == ResolveResult::STALE) {
			Dictionary data;
			data["handle"] = handle;
			return ToolOutcome::failure(rpc::ErrorCode::StaleHandle, reason, data);
		}
		if (rr == ResolveResult::UNKNOWN) {
			Dictionary data;
			data["handle"] = handle;
			return ToolOutcome::failure(rpc::ErrorCode::NotFound, reason, data);
		}
	} else {
		String error;
		root = _traversal_root(error);
		if (root == nullptr) {
			return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, error);
		}
	}

	TreeWalk state;
	state.limit = args.has("limit") ? int(args["limit"]) : 500;
	state.depth = args.has("depth") ? int(args["depth"]) : 2;
	state.handles = &handles;
	state.peer_id = p_ctx.peer_id;

	if (args.has("filter")) {
		const Dictionary filter = args["filter"];
		for (const KeyValue<Variant, Variant> &kv : filter) {
			if (kv.key.get_type() != Variant::STRING) {
				Dictionary data;
				data["param"] = "filter";
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("filter 的键必须是字符串"), data);
			}
			const String key = kv.key;
			if (key == "type") {
				if (kv.value.get_type() != Variant::STRING) {
					Dictionary data;
					data["param"] = "filter.type";
					return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
							String::utf8("filter.type 必须是字符串"), data);
				}
				state.type_filter = kv.value;
			} else if (key == "name_contains") {
				if (kv.value.get_type() != Variant::STRING) {
					Dictionary data;
					data["param"] = "filter.name_contains";
					return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
							String::utf8("filter.name_contains 必须是字符串"), data);
				}
				state.name_filter = kv.value;
			} else {
				// 未知过滤键一律拒绝：静默忽略会让 agent 以为过滤生效了，
				// 然后在"全是结果"的返回里自己找目标，白烧 token。
				Dictionary data;
				data["param"] = "filter." + key;
				Array allowed;
				allowed.push_back(String("type"));
				allowed.push_back(String("name_contains"));
				data["allowed"] = allowed;
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						vformat(String::utf8("filter 不认识键 \"%s\""), key), data);
			}
		}
	}

	_walk(root, 0, state);

	if (state.quota_hit) {
		Dictionary data;
		data["limit"] = handles.max_leases();
		data["leases"] = handles.lease_count();
		return ToolOutcome::failure(rpc::ErrorCode::QuotaExceeded,
				String::utf8("句柄租约已满：请先对不再需要的会话断开，或减少返回节点数"), data);
	}

	// limit 被夹取过（specs/protocol.toml [params] 的唯一例外）也要算 truncated：
	// agent 请求了 99999 而我们只可能给 5000，相对它的意图这就是截断。
	bool truncated = state.truncated || p_ctx.args_clamped;

	Dictionary result;
	result["nodes"] = state.nodes;
	result["truncated"] = truncated;
	result["total_matched"] = state.matched;
	result["root_path"] = scene_detail::scene_path(root);
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// scene.node.get
// ---------------------------------------------------------------------------

// 判断这个属性该不该出现在"非默认值"结果里。
bool _is_default_value(Node *p_node, const StringName &p_name, const Variant &p_value) {
	bool valid = false;
	const Variant default_value = ClassDB::class_get_default_property_value(p_node->get_class(), p_name, &valid);
	if (!valid) {
		// 没有登记默认值（脚本属性、动态属性）：无法判断，保守地保留。
		return false;
	}
	return default_value == p_value;
}

ToolOutcome _tool_scene_node_get(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	const int handle = args["handle"];
	Node *node = nullptr;
	String reason;
	const ResolveResult rr = _resolve_node(*p_ctx.handles, handle, node, reason, p_ctx.peer_id);
	if (rr == ResolveResult::STALE) {
		Dictionary data;
		data["handle"] = handle;
		return ToolOutcome::failure(rpc::ErrorCode::StaleHandle, reason, data);
	}
	if (rr == ResolveResult::UNKNOWN) {
		Dictionary data;
		data["handle"] = handle;
		return ToolOutcome::failure(rpc::ErrorCode::NotFound, reason, data);
	}

	const bool include_defaults = args.has("include_defaults") ? bool(args["include_defaults"]) : false;
	const bool deep = args.has("deep") ? bool(args["deep"]) : false;

	// properties 给了就按给的取（顺序也按给的），没给就遍历节点自己的属性表。
	Vector<String> requested;
	if (args.has("properties")) {
		const Array list = args["properties"];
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

	Dictionary properties;

	if (!requested.is_empty()) {
		for (const String &name : requested) {
			// 用 get_property_list 校验存在性而不是直接 get：直接 get 一个不存在的
			// 属性只会返回 null，agent 无法区分"没这个属性"和"值是 null"。
			bool exists = false;
			List<PropertyInfo> own_props;
			node->get_property_list(&own_props);
			for (const PropertyInfo &pi : own_props) {
				if (pi.name == name) {
					exists = true;
					break;
				}
			}
			if (!exists) {
				Dictionary data;
				data["param"] = "properties";
				data["name"] = name;
				return ToolOutcome::failure(rpc::ErrorCode::NotFound,
						vformat(String::utf8("节点 %s 没有属性 \"%s\""), String(node->get_name()), name), data);
			}
			const Variant value = node->get(name);
			if (!include_defaults && _is_default_value(node, StringName(name), value)) {
				continue;
			}
			properties[name] = _jsonable(value, deep, 0);
		}
	} else {
		List<PropertyInfo> list;
		node->get_property_list(&list);
		for (const PropertyInfo &pi : list) {
			// 只保留真正可存取的数据属性：GROUP/CATEGORY 是编辑器分组用的伪属性，
			// INTERNAL 不该给 agent 看（改它会让节点进入不一致状态）。
			if (pi.usage & PROPERTY_USAGE_INTERNAL) {
				continue;
			}
			if (pi.usage & (PROPERTY_USAGE_GROUP | PROPERTY_USAGE_CATEGORY | PROPERTY_USAGE_SUBGROUP)) {
				continue;
			}
			if (!(pi.usage & (PROPERTY_USAGE_STORAGE | PROPERTY_USAGE_EDITOR))) {
				continue;
			}

			const Variant value = node->get(pi.name);
			if (!include_defaults && _is_default_value(node, pi.name, value)) {
				continue;
			}
			properties[String(pi.name)] = _jsonable(value, deep, 0);
		}
	}

	Array signals;
	{
		List<MethodInfo> signal_list;
		node->get_signal_list(&signal_list);
		for (const MethodInfo &mi : signal_list) {
			signals.push_back(String(mi.name));
		}
	}

	const Node *owner = node->get_owner();

	Dictionary result;
	result["type"] = node->get_class();
	result["name"] = String(node->get_name());
	bool path_is_logical = false;
	result["path"] = scene_detail::scene_path(node, &path_is_logical);
	if (!path_is_logical) {
		result["path_is_logical"] = false;
	}
	// owner_path 是字段而非"节点记录"，退回真实路径时不再单独加标志——
	// path_is_logical 已经说明这一整条记录里的路径都不保证可复用。
	result["owner_path"] = owner != nullptr ? scene_detail::scene_path(owner) : String();
	result["properties"] = properties;
	result["children_count"] = node->get_child_count(false);
	result["signals"] = signals;
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// scene.node.find
// ---------------------------------------------------------------------------

// 递归深度上限。kMaxVisitedNodes 管的是"总共看多少个节点"，管不住"一条链有多深"：
// 一条 10 万层的父子链（运行时 set_name 拼出来的，或脚本 add_child 拼出来的）
// 在 5000 次访问内就能把主线程栈打穿，那是崩溃而不是"返回慢一点"。
// 编辑器里真实场景很少有超过 64 层的，触到这个上限说明场景本身已经不正常。
constexpr int kMaxFindDepth = 64;

struct FindState {
	Array matches;
	int visited = 0;
	int limit = 20;
	bool truncated = false;
	bool quota_hit = false;
	bool has_name = false;
	bool has_type = false;
	String name;
	String type;
	HandleTable *handles = nullptr;
	int peer_id = 0;
};

// 条件之间是 AND：spec 把 name/type 并列成"条件"，同时给出时应当都满足。
// 大小写：name 用精确比较（spec 写的是"精确匹配"），type 走 is_class 的继承匹配。
bool _find_matches(Node *p_node, const FindState &p_state) {
	if (p_state.has_type && !p_node->is_class(p_state.type)) {
		return false;
	}
	if (p_state.has_name) {
		const String name = p_node->get_name();
		if (name != p_state.name) {
			return false;
		}
	}
	return true;
}

// 把"逻辑路径"（/root/Main/Box）解析回节点。
//
// 为什么不能用 Node::get_node_or_null() 直接吃这个字符串：逻辑路径里的
// /root/Main 在编辑器里**并不存在**于真实的树结构——真实路径是
// /root/@EditorNode@20502/.../@SubViewport@9892/Main。绝对 NodePath 一律从
// 场景树根解析，所以直接吃必然 NotFound。
//
// 反过来这也是闭环的必需项：agent 从 scene.tree.get 拿到的路径必须能原样
// 喂回 scene.node.find，否则它只能一直用句柄，跨轮次就断链。
//
// 接受三种写法：
//   1. 逻辑路径 "/root/Main/Box"（规范写法，首段必须是当前编辑场景根的名字）
//   2. 相对路径 "Box/Child"（相对当前编辑场景根）
//   3. 真实绝对路径 "/root/@EditorNode@.../Main/Box"（兼容：解析成功且确实在
//      当前场景内就接受，方便人排障时直接粘贴）
Node *_resolve_scene_path(Node *p_root, const String &p_path) {
	if (p_root == nullptr || p_path.is_empty()) {
		return nullptr;
	}

	if (p_path.begins_with("/root/")) {
		const String rest = p_path.substr(6);
		const int slash = rest.find("/");
		const String first = (slash < 0) ? rest : rest.substr(0, slash);
		if (first != String(p_root->get_name())) {
			// 指向别的场景或 autoload：find 的语义是"只查当前编辑场景"。
			return nullptr;
		}
		if (slash < 0) {
			return p_root; // 就是场景根本身
		}
		return p_root->get_node_or_null(NodePath(rest.substr(slash + 1)));
	}

	if (p_path.begins_with("/")) {
		// 绝对路径但不是 /root/ 开头的，或真实路径：按树根解析后确认在场景内。
		Node *absolute = p_root->get_node_or_null(NodePath(p_path));
		if (absolute != nullptr && (absolute == p_root || p_root->is_ancestor_of(absolute))) {
			return absolute;
		}
		return nullptr;
	}

	// 相对路径：从场景根往下找。
	return p_root->get_node_or_null(NodePath(p_path));
}

void _find_walk(Node *p_node, int p_level, FindState &r_state) {
	// truncated 一旦置位就说明"结果已经不完整"，继续走对 agent 没有增量价值
	// （count 只报 matches.size()），所以它同时充当遍历的提前终止标志。
	if (p_node == nullptr || r_state.truncated || r_state.quota_hit) {
		return;
	}

	// 与 scene.tree.get 共用同一个硬上限：两个工具加起来也不该让一次请求
	// 把一个 20 万节点的场景走穿。
	r_state.visited++;
	if (r_state.visited > kMaxVisitedNodes) {
		r_state.truncated = true;
		return;
	}

	if (_find_matches(p_node, r_state)) {
		if (r_state.matches.size() >= r_state.limit) {
			// 第 limit+1 个匹配：结果确实被 limit 截断了，不是"刚好 limit 个"。
			r_state.truncated = true;
			return;
		}
		const int handle = r_state.handles->acquire(p_node, r_state.peer_id);
		if (handle == 0) {
			// 租约表满：配额问题，不是结果太多。继续返回会让 agent 拿到
			// 半截句柄表并对后面那些 0 做无意义的重试。
			r_state.quota_hit = true;
			return;
		}
		Dictionary item;
		item["handle"] = handle;
		bool path_is_logical = false;
		item["path"] = scene_detail::scene_path(p_node, &path_is_logical);
		if (!path_is_logical) {
			item["path_is_logical"] = false;
		}
		item["type"] = p_node->get_class();
		item["name"] = String(p_node->get_name());
		r_state.matches.push_back(item);
	}

	if (p_level >= kMaxFindDepth) {
		// 只有"确实还有子节点却没走下去"才叫截断；叶子节点到底不是截断，
		// 否则每个正常场景都会莫名其妙 truncated=true。
		if (p_node->get_child_count(false) > 0) {
			r_state.truncated = true;
		}
		return;
	}

	const int count = p_node->get_child_count(false);
	for (int i = 0; i < count; i++) {
		// include_internal=false：internal 子节点（编辑器自己挂的）不是场景内容，
		// 给 agent 看到只会让它以为可以操作它们。
		_find_walk(p_node->get_child(i, false), p_level + 1, r_state);
	}
}

ToolOutcome _tool_scene_node_find(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	HandleTable &handles = *p_ctx.handles;

	Node *root = nullptr;
	String error;
	root = _traversal_root(error);
	if (root == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, error);
	}

	const int limit = args.has("limit") ? int(args["limit"]) : 20;

	// path 分支优先：spec 写死了"给了就忽略其它条件"，所以这里不看 name/type/under。
	if (args.has("path")) {
		const String path_text = args["path"];
		// 用逻辑路径解析器而不是 get_node_or_null(NodePath(path_text))：
		// 后者按场景树根解析，而 /root/Main/... 这种逻辑路径在编辑器里并不存在，
		// 直接吃会让"tree.get 拿到路径 → find 查它"这个闭环断掉。
		Node *node = _resolve_scene_path(root, path_text);
		if (node == nullptr) {
			Dictionary data;
			data["param"] = "path";
			data["path"] = path_text;
			return ToolOutcome::failure(rpc::ErrorCode::NotFound,
					vformat(String::utf8("当前场景里没有路径 \"%s\" 的节点"), path_text), data);
		}
		// get_node_or_null 对绝对路径是从整棵树的根往下走的，所以能走到别的
		// 编辑场景/autoload 里去。find 的语义是"在当前编辑场景里查"，越界一律
		// 当作查不到，而不是把场景外的东西递给 agent。
		if (node != root && !root->is_ancestor_of(node)) {
			Dictionary data;
			data["param"] = "path";
			data["path"] = path_text;
			return ToolOutcome::failure(rpc::ErrorCode::NotFound,
					vformat(String::utf8("路径 \"%s\" 指向的节点不在当前编辑场景里"), path_text), data);
		}

		const int handle = handles.acquire(node, p_ctx.peer_id);
		if (handle == 0) {
			Dictionary data;
			data["limit"] = handles.max_leases();
			data["leases"] = handles.lease_count();
			return ToolOutcome::failure(rpc::ErrorCode::QuotaExceeded,
					String::utf8("句柄租约已满：请先对不再需要的会话断开，或减少返回节点数"), data);
		}

		Dictionary item;
		item["handle"] = handle;
		bool path_is_logical = false;
		item["path"] = scene_detail::scene_path(node, &path_is_logical);
		if (!path_is_logical) {
			item["path_is_logical"] = false;
		}
		item["type"] = node->get_class();
		item["name"] = String(node->get_name());

		Array matches;
		matches.push_back(item);

		Dictionary result;
		result["matches"] = matches;
		result["count"] = 1;
		// limit 对单条路径查询没有约束力，但 limit 本身被夹取过这件事仍要照
		// README 硬规则 3 报出来——它说明调用方对"返回多少"的预期和实际不一致。
		result["truncated"] = p_ctx.args_clamped;
		return ToolOutcome::success(result);
	}

	Node *start = root;
	if (args.has("under")) {
		const int under = args["under"];
		String reason;
		const ResolveResult rr = _resolve_node(handles, under, start, reason, p_ctx.peer_id);
		if (rr == ResolveResult::STALE) {
			Dictionary data;
			data["handle"] = under;
			return ToolOutcome::failure(rpc::ErrorCode::StaleHandle, reason, data);
		}
		if (rr == ResolveResult::UNKNOWN) {
			Dictionary data;
			data["handle"] = under;
			return ToolOutcome::failure(rpc::ErrorCode::NotFound, reason, data);
		}
		// 同上：只在当前编辑场景里找。句柄可能来自另一个编辑场景或 autoload。
		if (start != root && !root->is_ancestor_of(start)) {
			Dictionary data;
			data["handle"] = under;
			return ToolOutcome::failure(rpc::ErrorCode::NotFound,
					String::utf8("under 指向的节点不在当前编辑场景里"), data);
		}
	}

	FindState state;
	state.limit = limit;
	state.handles = &handles;
	state.peer_id = p_ctx.peer_id;
	if (args.has("name")) {
		state.has_name = true;
		state.name = args["name"];
	}
	if (args.has("type")) {
		state.has_type = true;
		state.type = args["type"];
	}

	_find_walk(start, 0, state);

	if (state.quota_hit) {
		Dictionary data;
		data["limit"] = handles.max_leases();
		data["leases"] = handles.lease_count();
		return ToolOutcome::failure(rpc::ErrorCode::QuotaExceeded,
				String::utf8("句柄租约已满：请先对不再需要的会话断开，或减少返回节点数"), data);
	}

	Dictionary result;
	result["matches"] = state.matches;
	// count 是"这次真实返回了几条"，与 matches.size() 永远相等：
	// 本工具没有 total_matched 字段（specs/tools/scene.toml:162-164），
	// "还有更多"这件事只由 truncated 表达，不要在这里编一个总数。
	result["count"] = state.matches.size();
	result["truncated"] = state.truncated || p_ctx.args_clamped;
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// 声明表
//
// 每个参数的 name/type/required/default/min/max 都必须与
// specs/tools/scene.toml 完全一致。改一边不改另一边，tools.schema 就会开始骗 agent。
// ---------------------------------------------------------------------------

const ParamSpec kTreeGetParams[] = {
	{ "root", "handle", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"从这个节点开始遍历。省略则用当前编辑场景的根" },
	{ "depth", "int", false, dv_int(2), 0, 8, false, nullptr,
			"向下展开的层数。0 = 只有起点本身" },
	{ "limit", "int", false, dv_int(500), 1, 5000, true, nullptr,
			"最多返回节点数。超出则 truncated=true（唯一不报错的超界参数）" },
	{ "filter", "object", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"只返回匹配的节点：{type: \"Node3D\", name_contains: \"Enemy\"}。name_contains 是大小写不敏感的子串；用默认根时起点节点自身也参与匹配" },
};

const ParamSpec kNodeGetParams[] = {
	{ "handle", "handle", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"节点句柄（从 scene.tree.get / scene.node.find 得到）" },
	{ "properties", "array", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"只取这些属性。省略则返回全部非默认值。元素为 string" },
	{ "include_defaults", "bool", false, dv_bool(false), INT64_MIN, INT64_MAX, false, nullptr,
			"true = 返回全部属性（Node3D 有 100+，慎用）" },
	{ "deep", "bool", false, dv_bool(false), INT64_MIN, INT64_MAX, false, nullptr,
			"true = Resource 属性展开为引用字典而非只是一条路径" },
};

const ParamSpec kNodeFindParams[] = {
	{ "path", "string", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"节点绝对路径，如 /root/Main/Player。给了就忽略其它条件" },
	{ "name", "string", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"节点名（精确匹配）" },
	{ "type", "string", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"类名或基类名（含继承匹配），如 Node3D" },
	{ "under", "handle", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"只在这个子树里找" },
	{ "limit", "int", false, dv_int(20), 1, 1000, true, nullptr,
			"最多返回匹配数" },
};

} // namespace

namespace scene_detail {

Node *_current_scene_root(String &r_error) {
	SceneTree *tree = SceneTree::get_singleton();
	if (tree == nullptr) {
		r_error = String::utf8("SceneTree 还没初始化（引擎仍在启动，或这不是主循环）");
		return nullptr;
	}
	Node *root = nullptr;
	const Engine *engine = Engine::get_singleton();
	if (engine != nullptr && engine->is_editor_hint()) {
		root = tree->get_edited_scene_root();
	} else {
		root = tree->get_current_scene();
	}
	if (root == nullptr) {
		r_error = String::utf8("当前没有打开的场景。先打开一个场景（editor.scene.open）或让游戏跑起来");
		return nullptr;
	}
	return root;
}

Node *_resolve_scene_node(Node *p_root, const String &p_path) {
	return _resolve_scene_path(p_root, p_path);
}

// 读表：3 个只读工具。参数表与实现都在本文件，注册时与写表合并。
const ToolDef kSceneReadTools[] = {
	{ "scene.tree.get", "scene", "scene.read",
			"读取场景树结构。返回节点层级、类型、名称；默认不返回属性值（用 scene.node.get 取）",
			"T1", false, false, false, kTreeGetParams, 4, &_tool_scene_tree_get },
	{ "scene.node.get", "scene", "scene.read",
			"读取单个节点的属性。默认只返回非默认值（省 token）；要全部给 include_defaults=true",
			"T1", false, false, false, kNodeGetParams, 4, &_tool_scene_node_get },
	{ "scene.node.find", "scene", "scene.read",
			"按名称/类型/路径查节点，返回句柄。agent 拿句柄的标准方式",
			"T1", false, false, false, kNodeFindParams, 5, &_tool_scene_node_find },
};
const int kSceneReadToolCount = 3;

} // namespace scene_detail

void register_scene_tools(ToolRegistry &r_registry) {
// 读表与写表都在这里注册：对外只有一个 entry point（register_builtin_tools.h）。
// 用计数循环而不是 range-for：两张表是 extern 数组，本 TU 不知道写表的长度。
for (int i = 0; i < scene_detail::kSceneReadToolCount; i++) {
r_registry.add(scene_detail::kSceneReadTools[i]);
}
for (int i = 0; i < scene_detail::kSceneWriteToolCount; i++) {
r_registry.add(scene_detail::kSceneWriteTools[i]);
}
for (int i = 0; i < scene_detail::kSceneIdentityToolCount; i++) {
r_registry.add(scene_detail::kSceneIdentityTools[i]);
}
for (int i = 0; i < scene_detail::kSceneExtensionToolCount; i++) {
r_registry.add(scene_detail::kSceneExtensionTools[i]);
}
}

} // namespace agenthost