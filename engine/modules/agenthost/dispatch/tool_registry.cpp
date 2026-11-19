#include "tool_registry.h"

#include "core/math/math_funcs.h"
#include "core/string/ustring.h"
#include "core/templates/hash_set.h"
#include "core/variant/array.h"

namespace agenthost {

// ---------------------------------------------------------------------------
// 线上整数归一化
// ---------------------------------------------------------------------------

// double 能精确表示的整数上界。超过它，int64 转换就不再是"用户写的那个数"了。
// 取 2^53 而不是 2^63：JSON 数字的载体是 double（core/io/json.cpp:393）。
static constexpr double kMaxExactDoubleInteger = 9007199254740992.0;

bool coerce_int(const Variant &p_value, int64_t &r_out) {
	switch (p_value.get_type()) {
		case Variant::INT: {
			r_out = int64_t(p_value);
			return true;
		}
		case Variant::FLOAT: {
			const double d = double(p_value);
			// NaN / ±Inf 都不是整数；带小数部分的也不是。
			if (!Math::is_finite(d)) {
				return false;
			}
			if (d != Math::floor(d)) {
				return false;
			}
			if (d < -kMaxExactDoubleInteger || d > kMaxExactDoubleInteger) {
				return false;
			}
			r_out = int64_t(d);
			return true;
		}
		default:
			return false;
	}
}

bool coerce_double(const Variant &p_value, double &r_out) {
	switch (p_value.get_type()) {
		case Variant::INT:
			// JSON 里写 2 到这儿是 INT；float 参数收它完全合法（2 == 2.0）。
			r_out = double(int64_t(p_value));
			return true;
		case Variant::FLOAT: {
			const double d = double(p_value);
			// NaN / ±Inf 不是可用的数值参数：写进时间缩放会让 delta 变成 NaN，
			// 整棵场景树的变换都会染成 NaN 且不可恢复。
			if (!Math::is_finite(d)) {
				return false;
			}
			r_out = d;
			return true;
		}
		default:
			return false;
	}
}

Variant normalize_json_integer(const Variant &p_value) {
	if (p_value.get_type() != Variant::FLOAT) {
		return p_value;
	}
	int64_t iv = 0;
	if (coerce_int(p_value, iv)) {
		return iv;
	}
	return p_value;
}

// ---------------------------------------------------------------------------
// DefaultValue
// ---------------------------------------------------------------------------

Variant DefaultValue::to_variant() const {
	switch (kind) {
		case BOOL:
			return Variant(b);
		case INT:
			return Variant(i);
		case STRING:
			return Variant(s != nullptr ? String::utf8(s) : String());
		case NONE:
		default:
			return Variant();
	}
}

// ---------------------------------------------------------------------------
// ToolOutcome
// ---------------------------------------------------------------------------

ToolOutcome ToolOutcome::success(const Variant &p_value) {
	ToolOutcome out;
	out.ok = true;
	out.value = p_value;
	return out;
}

ToolOutcome ToolOutcome::failure(rpc::ErrorCode p_error, const String &p_message, const Dictionary &p_data) {
	ToolOutcome out;
	out.ok = false;
	out.error = p_error;
	out.message = p_message;
	out.error_data = p_data;
	return out;
}

// ---------------------------------------------------------------------------
// ToolRegistry
// ---------------------------------------------------------------------------

void ToolRegistry::add(const ToolDef &p_def) {
	if (p_def.name == nullptr || p_def.fn == nullptr || p_def.capability == nullptr) {
		// 注册期就把坏定义挡掉。比"运行到一半才发现工具没有实现"便宜得多。
		// 注意 String::utf8(...)：Godot 的 String(const char *) 把字节当 Latin-1 解码，
		// 源文件是 UTF-8，裸中文字面量会变成 "å·¥å·" 这种乱码再被 ERR_PRINT 原样打到控制台。
		ERR_PRINT(vformat(String::utf8("agenthost: 忽略不完整的工具定义（name=%s）"), p_def.name != nullptr ? String::utf8(p_def.name) : String("<null>")));
		return;
	}

	const StringName key(p_def.name);
	HashMap<StringName, int>::Iterator it = index_.find(key);
	if (it) {
		defs_[it->value] = p_def;
		return;
	}

	index_.insert(key, defs_.size());
	defs_.push_back(p_def);
}

const ToolDef *ToolRegistry::find(const StringName &p_name) const {
	HashMap<StringName, int>::ConstIterator it = index_.find(p_name);
	if (!it) {
		return nullptr;
	}
	return &defs_[it->value];
}

bool ToolRegistry::has(const StringName &p_name) const {
	return index_.has(p_name);
}

void ToolRegistry::list_sorted(LocalVector<const ToolDef *> &r_out) const {
	r_out.clear();
	r_out.reserve(defs_.size());

	// 插入排序而不是 sort_custom：工具数上限是 90（docs/06-tool-surface.md 的 T1 预算），
	// 插入排序在 n≤90 时比快排快，而且不需要为了传给模板再定义一个比较器类型。
	// 名字排序是 etag 与 tools.list 顺序稳定的前提：插入序会随条件编译与注册顺序变化。
	for (uint32_t i = 0; i < defs_.size(); i++) {
		const ToolDef *item = &defs_[i];
		const String item_name = String::utf8(item->name);

		int j = int(r_out.size()) - 1;
		while (j >= 0) {
			const String other = String::utf8(r_out[j]->name);
			// 只在 item < other 时继续左移；用 !(a < b) 而不是 a <= b，
			// 因为 String 只保证 < 与 ==，不依赖 <= 是否存在。
			if (!(item_name < other)) {
				break;
			}
			j--;
		}
		r_out.insert(j + 1, item);
	}
}

bool ToolRegistry::validate_args(
		const ToolDef &p_def,
		const Dictionary &p_args,
		Dictionary &r_out,
		String &r_error_param,
		String &r_error_reason,
		bool &r_clamped) const {
	r_error_param = String();
	r_error_reason = String();
	r_clamped = false;
	r_out = p_args.duplicate();

	HashSet<String> known;
	known.reserve(p_def.param_count);

	for (int i = 0; i < p_def.param_count; i++) {
		const ParamSpec &ps = p_def.params[i];
		const String name = String::utf8(ps.name);
		known.insert(name);

		// null_means_absent = true（specs/protocol.toml [params]）：
		// 显式传 null 与不传等价，一律走默认值。手写 JSON 的客户端很容易
		// 把"没想设置这个"写成 null，为此回 invalid_params 只会浪费一轮往返。
		bool present = p_args.has(name);
		if (present && p_args[name].get_type() == Variant::NIL) {
			present = false;
			r_out.erase(name);
		}

		if (!present) {
			if (ps.required) {
				r_error_param = name;
				r_error_reason = String::utf8("缺少必填参数");
				return false;
			}
			if (ps.def.kind != DefaultValue::NONE) {
				// 默认值在这里填，而不是让每个工具实现自己去 get("x", 默认)：
				// 那样 tools.schema 报的默认值和实际行为会慢慢分叉。
				r_out[name] = ps.def.to_variant();
			}
			continue;
		}

		const Variant v = p_args[name];
		const String type = String::utf8(ps.type);

		if (type == "int" || type == "handle") {
			// 必须走 coerce_int：JSON 数字到这里是 FLOAT（见 tool_registry.h 顶部说明），
			// 直接比 Variant::INT 会把每个合法整数都拒掉。
			int64_t iv = 0;
			if (!coerce_int(v, iv)) {
				r_error_param = name;
				r_error_reason = vformat(String::utf8("应为整数，实际是 %s"), Variant::get_type_name(v.get_type()));
				return false;
			}
			// handle 不查区间，只查非负。
			//
			// 为什么：ParamSpec 的 min_value/max_value 初值是 0，而句柄的合法取值
			// 由 HandleTable 在运行期分配、spec 里写不出上界。若让它走下面那段区间
			// 检查，任何 handle 都会撞上 [0, 0] 被拒——不是"句柄无效"，是"这个参数
			// 根本没法用"。句柄是否有效（unknown / stale）由工具查 HandleTable 决定，
			// 那才是唯一有权威的地方。
			if (type == "handle") {
				if (iv < 0) {
					r_error_param = name;
					r_error_reason = String::utf8("句柄不能是负数");
					return false;
				}
			} else if (iv < ps.min_value || iv > ps.max_value) {
				if (ps.clamp_high && iv > ps.max_value) {
					// 只有 limit 走这条：夹到上限并告诉工具"我夹过"，
					// 工具据此置 truncated=true。
					r_out[name] = ps.max_value;
					r_clamped = true;
				} else {
					r_error_param = name;
					// 不做 clamp：agent 传 999 是想要 999，静默改成上限会让它以为成功了
					// （specs/protocol.toml [params].out_of_range = "reject"）。
					r_error_reason = vformat(
							String::utf8("超出允许范围 [%d, %d]，实际是 %d"),
							ps.min_value, ps.max_value, iv);
					return false;
				}
			}
		} else if (type == "float") {
			double dv = 0.0;
			if (!coerce_double(v, dv)) {
				r_error_param = name;
				r_error_reason = vformat(String::utf8("应为数值，实际是 %s"), Variant::get_type_name(v.get_type()));
				return false;
			}
			// ParamSpec 的 min_value/max_value 是 int64（specs/tools/*.toml 只允许
			// 整数边界），但对 float 参数同样按数值比较：写 0 就是"不许小于 0"。
			// 不做 clamp：clamp_high 只留给 limit 这类"结果太多"的参数。
			if (dv < double(ps.min_value) || dv > double(ps.max_value)) {
				r_error_param = name;
				r_error_reason = vformat(String::utf8("超出允许范围 [%d, %d]，实际是 %f"),
						ps.min_value, ps.max_value, dv);
				return false;
			}
			r_out[name] = dv;
		} else if (type == "bool") {
			if (v.get_type() != Variant::BOOL) {
				r_error_param = name;
				r_error_reason = vformat(String::utf8("应为布尔值，实际是 %s"), Variant::get_type_name(v.get_type()));
				return false;
			}
		} else if (type == "string") {
			if (v.get_type() != Variant::STRING) {
				r_error_param = name;
				r_error_reason = vformat(String::utf8("应为字符串，实际是 %s"), Variant::get_type_name(v.get_type()));
				return false;
			}
		} else if (type == "path") {
			// res:// 与 user:// 路径。与 "string" 的区别只有一条：空串一定没意义，
			// 早拒比让工具自己在沙箱检查里报 not_found 更容易读懂
			// （"路径被沙箱拒绝" vs "应为非空路径字符串"）。
			// 不在这里检查 res:// 前缀：语法检查在沙箱那一层做，只做一次，
			// 免得两处规则慢慢分叉。
			if (v.get_type() != Variant::STRING) {
				r_error_param = name;
				r_error_reason = vformat(String::utf8("应为路径字符串，实际是 %s"), Variant::get_type_name(v.get_type()));
				return false;
			}
			if (String(v).strip_edges().is_empty()) {
				r_error_param = name;
				r_error_reason = String::utf8("路径不能是空字符串");
				return false;
			}
		} else if (type == "array") {
			if (v.get_type() != Variant::ARRAY) {
				r_error_param = name;
				r_error_reason = vformat(String::utf8("应为数组，实际是 %s"), Variant::get_type_name(v.get_type()));
				return false;
			}
		} else if (type == "object") {
			if (v.get_type() != Variant::DICTIONARY) {
				r_error_param = name;
				r_error_reason = vformat(String::utf8("应为对象，实际是 %s"), Variant::get_type_name(v.get_type()));
				return false;
			}
		} else if (type == "enum") {
			if (v.get_type() != Variant::STRING) {
				r_error_param = name;
				r_error_reason = vformat(String::utf8("应为字符串（枚举），实际是 %s"), Variant::get_type_name(v.get_type()));
				return false;
			}
			const String sv = v;
			const PackedStringArray allowed = String::utf8(ps.enum_values != nullptr ? ps.enum_values : "").split("|");
			if (!allowed.has(sv)) {
				r_error_param = name;
				r_error_reason = vformat(String::utf8("只允许 %s，实际是 \"%s\""), String::utf8(ps.enum_values != nullptr ? ps.enum_values : ""), sv);
				return false;
			}
		} else {
			// 声明里写了不认识的类型：这是工具定义写错，不是调用方写错。
			// 放行不校验，但要留痕，否则一个笔误会让参数永远不被检查。
			ERR_PRINT(vformat(String::utf8("agenthost: 工具 %s 的参数 %s 声明了未知类型 %s（本参数不校验）"),
					String::utf8(p_def.name), name, type));
		}
	}

	// 未知参数一律拒绝。理由：额外参数几乎总是 agent 拼错名字
	// （例如把 dry_run 写成 dryRun），静默忽略会让它以为 dry_run 生效了。
	for (const KeyValue<Variant, Variant> &kv : p_args) {
		if (kv.key.get_type() != Variant::STRING) {
			r_error_param = String::utf8("<非字符串键>");
			r_error_reason = String::utf8("参数名必须是字符串");
			return false;
		}
		const String k = kv.key;
		if (!known.has(k)) {
			r_error_param = k;
			r_error_reason = String::utf8("未知参数");
			return false;
		}
	}

	return true;
}

// ---------------------------------------------------------------------------
// JSON Schema
// ---------------------------------------------------------------------------

static String _json_type_of(const String &p_spec_type) {
	if (p_spec_type == "int" || p_spec_type == "handle") {
		return "integer";
	}
	if (p_spec_type == "float") {
		return "number";
	}
	if (p_spec_type == "bool") {
		return "boolean";
	}
	if (p_spec_type == "array") {
		return "array";
	}
	if (p_spec_type == "object") {
		return "object";
	}
	return "string";
}

Dictionary build_tool_schema(const ToolDef &p_def) {
	Dictionary schema;
	schema["name"] = String::utf8(p_def.name);
	schema["summary"] = String::utf8(p_def.summary != nullptr ? p_def.summary : "");
	schema["capability"] = String::utf8(p_def.capability);
	schema["undo"] = p_def.undo;
	schema["dry_run"] = p_def.dry_run;
	schema["async"] = p_def.async;

	Dictionary properties;
	Array required_list;

	for (int i = 0; i < p_def.param_count; i++) {
		const ParamSpec &ps = p_def.params[i];
		const String name = String::utf8(ps.name);
		const String spec_type = String::utf8(ps.type);

		Dictionary prop;
		prop["type"] = _json_type_of(spec_type);

		if (spec_type == "handle") {
			// 不用 "integer + format" 这类非标准扩展名糊过去，而是明确标注这是句柄：
			// agent 看到 x-kind=handle 就知道该从 scene.tree.get 拿号，而不是自己编一个。
			prop["x-kind"] = "handle";
		} else if (spec_type == "enum") {
			Array values;
			const PackedStringArray parts = String::utf8(ps.enum_values != nullptr ? ps.enum_values : "").split("|");
			for (const String &part : parts) {
				values.push_back(part);
			}
			prop["enum"] = values;
		} else if (spec_type == "array") {
			// specs/tools/*.toml 里所有 array 参数的元素都是 string（属性名列表等）。
			Dictionary items;
			items["type"] = "string";
			prop["items"] = items;
		}

		// 范围与 clamp 只对 int 报，规则与 _tool_entry()（detail=params 档）逐字一致。
		//
		// 必须加这个类型守卫：ParamSpec 里 min_value/max_value 的初值是 0（不是
		// INT64_MIN/INT64_MAX），非数值参数的声明通常不写 min/max，于是这里会输出
		// {"type":"string","minimum":0,"maximum":0}——一个字符串参数标着"最小 0 最大 0"。
		// 两档对同一个参数给出不同说法，正是 docs/08 里说的"双方都不报错，只是结果不对"。
		// handle 是引擎内部对象号，越界没有"合法区间"可言，同理不报。
		if (spec_type == "int" || spec_type == "float") {
			// float 的边界以 number 输出（int64 → double）：schema 说 type=number
			// 却给整数边界，客户端会按整数去校验。
			if (ps.min_value != INT64_MIN) {
				prop["minimum"] = spec_type == "float" ? Variant(double(ps.min_value)) : Variant(ps.min_value);
			}
			if (ps.max_value != INT64_MAX) {
				prop["maximum"] = spec_type == "float" ? Variant(double(ps.max_value)) : Variant(ps.max_value);
			}
			if (ps.clamp_high) {
				// 明说这条不会因为超上限而失败：agent 才不会为了"安全"把 limit 写成 500。
				prop["x-clamps-to-maximum"] = true;
			}
		}
		if (ps.def.kind != DefaultValue::NONE) {
			prop["default"] = ps.def.to_variant();
		}
		if (ps.description != nullptr) {
			prop["description"] = String::utf8(ps.description);
		}

		properties[name] = prop;
		if (ps.required) {
			required_list.push_back(name);
		}
	}

	Dictionary input;
	input["type"] = "object";
	input["properties"] = properties;
	input["required"] = required_list;
	// 与 validate_args 的"未知参数一律拒绝"保持一致：schema 说了不许，运行时也不许。
	input["additionalProperties"] = false;

	schema["input"] = input;
	return schema;
}

} // namespace agenthost