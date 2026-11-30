#pragma once

#include "core/string/string_name.h"
#include "core/string/ustring.h"
#include "core/templates/hash_map.h"
#include "core/templates/local_vector.h"
#include "core/variant/dictionary.h"
#include "core/variant/variant.h"

#include "protocol/errors.h"

#include <cstdint>

namespace agenthost {

class HandleTable;
class TaskQueue;
class UndoService;

// ---------------------------------------------------------------------------
// 参数声明的默认值。
//
// 为什么不用 Variant 当默认值：ToolDef 表是**静态**的，Variant 有非平凡构造，
// 用它会让整张表依赖动态初始化顺序。这里用一个 POD，既能 constexpr 构造，
// 又能在校验时转成 Variant。
// ---------------------------------------------------------------------------
struct DefaultValue {
	enum Kind : uint8_t {
		NONE,
		BOOL,
		INT,
		STRING,
	};

	Kind kind = NONE;
	bool b = false;
	int64_t i = 0;
	const char *s = nullptr;

	Variant to_variant() const;
};

constexpr DefaultValue dv_none() {
	return DefaultValue();
}

constexpr DefaultValue dv_bool(bool p_value) {
	DefaultValue v;
	v.kind = DefaultValue::BOOL;
	v.b = p_value;
	return v;
}

constexpr DefaultValue dv_int(int64_t p_value) {
	DefaultValue v;
	v.kind = DefaultValue::INT;
	v.i = p_value;
	return v;
}

constexpr DefaultValue dv_str(const char *p_value) {
	DefaultValue v;
	v.kind = DefaultValue::STRING;
	v.s = p_value;
	return v;
}

// ---------------------------------------------------------------------------
// 一个参数的声明。
//
// 这份数据同时被两处使用，所以不是"同一个决定写两遍"：
//   1. tools.call 的运行时校验与默认值填充 —— 唯一的校验点；
//   2. tools.list(detail=schema) / tools.schema 的 JSON Schema 生成。
// 改一处，另一处自动跟随。
// ---------------------------------------------------------------------------
struct ParamSpec {
	const char *name = nullptr;

	// "handle" | "int" | "bool" | "string" | "array" | "object" | "enum"
	// 这些名字与 specs/tools/*.toml 的 type 字段一一对应。
	const char *type = "string";

	bool required = false;

	DefaultValue def;

	// 只对 int / handle 生效。超出范围报 invalid_params（不做静默 clamp：
	// agent 传 999 想要 999，悄悄改成 5000 会让它以为设置成功了）。
	int64_t min_value = INT64_MIN;
	int64_t max_value = INT64_MAX;

	// 唯一的"超上限不报错"参数类型，只给 limit 用（specs/protocol.toml [params]：
	// out_of_range = "reject"，唯一例外是 limit）。
	// 超上限时夹到 max_value 并把"我夹过"这件事告诉工具实现，让它置 truncated=true——
	// 因为"结果太多"是有效信息，不是调用方的错误。
	bool clamp_high = false;

	// 只对 enum 生效，竖线分隔，例如 "properties|methods|signals|constants|all"。
	const char *enum_values = nullptr;

	const char *description = nullptr;
};

// ---------------------------------------------------------------------------
// 进度回调（$/progress 的引擎侧入口）。
//
// 为什么是"裸函数指针 + void*"而不是 std::function<void(const Dictionary&)>：
//   1. ToolContext 是**每条请求在栈上构造**的热路径对象。带捕获的 std::function
//      要堆分配一次，而进度回调在长任务里被调用成百上千次——每次调用都摊上一次
//      间接跳转可以接受，但每条请求先做一次分配纯属浪费；
//   2. 本目录已有的同类注入（Dispatcher::UndoAvailabilityFn）就是这个形状，
//      两种回调长得不一样只会让 dispatch 多写一层转换；
//   3. tool_registry.h 因此不必 include <functional>，工具实现也不必认识 dispatch
//      的类型——分层仍然是单向的（layer 3 提供工具 → layer 2 调用）。
//
// 参数语义：p_done 已完成量；**p_total <= 0 表示总量未知**（例如 scene.node.find
// 的树遍历，事先不知道要访问多少个节点），dispatch 在线上会整键省略 total，
// 按 MCP progress notification 的"indeterminate"语义处理；p_phase 是可空的阶段名。
// ---------------------------------------------------------------------------
using ProgressFn = void (*)(void *p_ctx, int p_done, int p_total, const char *p_phase);

// ---------------------------------------------------------------------------
// 协作式中断的问询函数（tools.call 的 timeout_ms 与 $/cancel 共用的唯一信号）。
//
// 为什么是"问询"而不是"强行终止线程"：主线程上跑的是引擎的 C++ 栈，
// 任何不可恢复的终止手段（TerminateThread / 栈展开）都会留下半改的 Node、
// 半进撤销栈的 action，比"停不下来"糟得多。所以只有一种中断方式：
// 工具自己在长循环里主动问一句"我该不该停"，然后干净地 return。
//
// 为什么用裸函数指针 + void*：与 ProgressFn / UndoAvailabilityFn 同形状，
// 不引入 <functional>、不需要堆分配、也不需要让 tool_registry.h 认识 dispatch。
// ---------------------------------------------------------------------------
using CancelFn = bool (*)(void *p_ctx);

// ---------------------------------------------------------------------------
// 一次工具调用的输入。指针由 dispatcher 持有，工具实现只读。
// ---------------------------------------------------------------------------
struct ToolContext {
	int peer_id = 0;
	const Dictionary *args = nullptr;
	HandleTable *handles = nullptr;
	bool dry_run = false;

	// 参数校验时是否发生过 limit 夹取（specs/protocol.toml [params] 的唯一例外）。
	// 工具实现必须把它并进自己的 truncated 判断，否则 agent 会以为拿到了全量结果。
	bool args_clamped = false;

	// 本次调用是否**已经过确认门**（dispatcher 校验并消耗了一个有效 token）。
	//
	// 为什么必须有这个字段：确认门在 dispatcher 里，可判断"要不要确认"的知识在
	// 工具里。缺了它，两边会互相踢皮球——工具看到危险动作就返回
	// ConfirmationRequired，dispatcher 签发 token；客户端带 token 重发，
	// dispatcher 校验通过、消耗 token、再调工具；工具**仍然**看到危险动作，
	// 于是又返回 ConfirmationRequired —— 客户端永远等不到执行，而且每轮还
	// 白白消耗一个 token。
	//
	// 所以契约是：工具只在 `!confirmed` 时要求确认；`confirmed == true` 表示
	// "用户已经就这件事点过确认了，直接做"。注意它绑定的是**这一次参数**——
	// dispatcher 的指纹覆盖整个 args，参数变了 token 就失效，工具不需要自己再比。
	bool confirmed = false;

	// 撤销通道。可能为空（模板构建、或 runtime 没注入），也可能非空但
	// is_available() == false（无编辑器）——两种都必须让写工具返回
	// capability_denied，而不是"改完了才发现撤不掉"。
	//
	// 为什么放在 ToolContext 而不是让工具自己去 create_undo_service()：
	// 撤销服务是**进程级单例**（同一个编辑器只有一个撤销栈），
	// 每个工具各建一个的话，agent 建的节点和它撤的动作会落在两个栈上。
	// dispatch 从 runtime 拿到那一个实例，逐调用传进来。
	UndoService *undo = nullptr;

	// 异步任务队列（task.progress / task.finished 的源）。可能为空
	// （模板构建、单测、内联模式），也可能非空但队列已满——两种情况
	// 提交方都必须能退回到同步执行，而不是"以为排上了队"。
	//
	// 为什么工具只拿到队列、不自己发事件：事件名与字段是协议层的东西，
	// 工具只负责"我要干的活怎么切片"，把切片推成什么事件由 event/ 决定。
	// 这样加一条事件不需要改任何工具。
	TaskQueue *tasks = nullptr;

	// 进度通道（见上面 ProgressFn 的说明）。默认全空 = "没人要进度"，
	// 工具实现不需要为单测/内联模式写额外的分支。
	ProgressFn progress = nullptr;
	void *progress_ctx = nullptr;

	// 发一条进度。没有注入回调时是空操作。
	//
	// 语义是**尽力而为的通知**，不是日志也不是同步点：它不改返回值、不保证送达
	// （对端过滤掉、连接断了都正常），工具实现绝不能把关键信息只放进进度里。
	// 频率由工具自己控制——每 N 个元素一次，而不是每个元素一次，否则长任务里
	// 通知帧会把真正有用的回包挤在带宽后面。
	void report_progress(int p_done, int p_total = 0, const char *p_phase = nullptr) const {
		if (progress != nullptr) {
			progress(progress_ctx, p_done, p_total, p_phase);
		}
	}

	// 中断通道（协作式，见上面 CancelFn 的说明）。默认全空 = "没人会要求我停"，
	// 单测与内联模式不需要额外分支。
	CancelFn cancelled_fn = nullptr;
	void *cancel_ctx = nullptr;

	// 我该不该停？
	//
	// 长循环里必须**每 N 个元素问一次**（N 取 64~1024，取决于单个元素的成本），
	// 然后在返回 true 时立刻收尾并返回
	// `ToolOutcome::failure(rpc::ErrorCode::Cancelled, "...")`。
	//
	// 三条纪律：
	// 1) 只有这个查询是真信号。超时/取消本身不会从外面打断你（主线程不能被杀），
	//    不问就一直跑，dispatcher 只能在事后报"超时且工具未响应中断"。
	// 2) 停下来之前把已经做的部分落成"一致的中间态"：已经改了的节点保持改完的
	//    样子，不要把半改的对象留在树上。写工具尤其要注意——dispatcher 不会替你回滚。
	// 3) 不要缓存这个结果（问一次之后就永远认为要停）：它是实时状态，
	//    缓存会让"取消后紧接的新调用"立刻自杀。
	bool cancelled() const {
		return cancelled_fn != nullptr && cancelled_fn(cancel_ctx);
	}
};

// 一次工具调用的输出。
//
// 为什么不直接用 Dictionary 表达错误：错误码是强类型的，散成 ["code"] = -32007
// 这样的字面量之后，check-layout.py 会拒绝（错误码只许出现在生成物里），
// 而且 dispatch 需要在最后一步统一补 message/hint/name。
struct ToolOutcome {
	bool ok = true;
	rpc::ErrorCode error = rpc::ErrorCode::InternalError;
	String message; // ok=false 时覆盖默认 message；为空则用生成物里的默认值
	Dictionary error_data; // 进 error.data，例如 {name: "depth", got: 999}
	Variant value; // ok=true 时的 result

	// 本次调用在撤销栈里留下的序号；0 表示"没有产生可撤销的步骤"
	// （只读工具、dry_run、或 undo 不可用）。dispatch 把它填进
	// tools.call 的 result.undo_seq，空值序列化成 null。
	//
	// 为什么是 int64_t 而不是 Variant：工具实现只该做一件事——把 service
	// 给它的序号原样传出来；让它构造 Variant 只会多一处可能出错的地方。
	int64_t undo_seq = 0;

	static ToolOutcome success(const Variant &p_value);
	static ToolOutcome failure(rpc::ErrorCode p_error, const String &p_message = String(), const Dictionary &p_data = Dictionary());
};

// 工具实现的函数签名。用裸函数指针而不是 std::function：
// 工具是编译期固定的，不需要闭包，也避免每条请求多一次间接分配。
using ToolFn = ToolOutcome (*)(ToolContext &);

// ---------------------------------------------------------------------------
// 一个工具的完整声明。字段与 specs/tools/*.toml 的 [[tool]] 一一对应。
//
// 全部成员都是平凡可构造的（const char* + POD），所以工具表可以是静态数组，
// 没有初始化顺序问题。
// ---------------------------------------------------------------------------
struct ToolDef {
	const char *name = nullptr; // "scene.tree.get"
	const char *tool_namespace = nullptr; // "scene"
	const char *capability = nullptr; // "scene.read"，见 specs/capabilities.toml
	const char *summary = nullptr;
	// 工具层级，来自 specs/tools/*.toml 的 tier 字段："T1" | "T2" | "T3"。
	// 为什么代码里也要有一份：tools.list 必须把它报给 agent（spec 规定每个工具
	// 都有 tier），而 tier 是"这个工具敢不敢给 LLM 用"的关键信息。
	// 保持 nullptr 时 tools.list 输出空字符串，而不是编一个假层级。
	const char *tier = nullptr;
	bool undo = false;
	bool dry_run = false;
	bool async = false;
	const ParamSpec *params = nullptr;
	int param_count = 0;
	ToolFn fn = nullptr;
	// undo=true 但"没有撤销栈也能干活"：可见性门槛不隐藏它，工具自己降级
	// （例如游戏进程里的 animation.play）。普通写工具保持 false。
	bool undo_optional = false;
};

// 工具注册表。
//
// dispatch/ 拥有它，但**不认识任何具体工具**：具体工具由 tools/builtin/ 提供，
// 由 runtime/ 在初始化时调用 register_builtin_tools(registry) 灌进来。
// 这条依赖方向是单向的（layer 3 提供 → layer 2 使用），也是 SCsub 能只加一行的原因。
class ToolRegistry {
public:
	// 重复注册同名工具直接覆盖：M1 这么做是为了让"热替换工具实现"在开发期可行；
	// 生产期如果出现覆盖，说明有人重复注册，应该由启动自检报出来。
	void add(const ToolDef &p_def);

	const ToolDef *find(const StringName &p_name) const;

	bool has(const StringName &p_name) const;

	int size() const { return int(defs_.size()); }

	// 按名字字典序排序后的工具列表。工具名顺序稳定是 etag 稳定的前提。
	void list_sorted(LocalVector<const ToolDef *> &r_out) const;

	// 参数校验 + 默认值填充。成功时 r_out 含填充后的副本。
	// 失败时给出具体是哪个参数、为什么错，dispatch 把它塞进 error.data。
	// r_clamped 表示发生过 clamp_high 参数的夹取（见 ParamSpec::clamp_high）。
	bool validate_args(
			const ToolDef &p_def,
			const Dictionary &p_args,
			Dictionary &r_out,
			String &r_error_param,
			String &r_error_reason,
			bool &r_clamped) const;

private:
	LocalVector<ToolDef> defs_;
	HashMap<StringName, int> index_;
};

// 生成某个工具的 JSON Schema（tools.list(detail=schema) 与 tools.schema 共用）。
//
// 形如：
//   {"name": "scene.tree.get", "summary": "...", "capability": "scene.read",
//    "undo": false, "dry_run": false, "async": false,
//    "input": {"type":"object", "properties":{...}, "required":[...],
//              "additionalProperties": false}}
Dictionary build_tool_schema(const ToolDef &p_def);

// ---------------------------------------------------------------------------
// 线上整数归一化
//
// 为什么必须有这一层：Godot 的 JSON 解析器把**每一个** JSON 数字都存成 FLOAT
// ——core/io/json.cpp:393 用 String::to_float() 读出 double，:448-449 直接把
// 它塞进 Variant，全程没有"这个数字没有小数点，所以它是整数"的判断。
//
// 后果：客户端发 `"depth": 3`，到这里是 Variant::FLOAT 3.0。如果校验层写
// `v.get_type() != Variant::INT` 就拒绝，那么**每一个合法的整数参数都会被判成
// 类型错误**，包括 JSON-RPC 的 id 本身（那时连响应都发不回去，客户端只会看到
// 5 秒后连接被关）。
//
// 所以约定：凡语义是整数的入参，一律过 coerce_int()，不许直接比 Variant::INT。
// ---------------------------------------------------------------------------

// INT → 直接成功。FLOAT → 仅当值有限、是整数、且落在 double 能精确表示整数的
// 范围（|v| <= 2^53）内才成功。其余类型/值一律失败（调用方负责报 invalid_params）。
bool coerce_int(const Variant &p_value, int64_t &r_out);

// 线上浮点归一化：JSON 数字到这儿可能是 INT（`1` 被写成整数）或 FLOAT。
// 与 coerce_int 分开而不是"先试 int 再转 double"：float 参数接受 1.5，
// 而 int 参数接受 2 但拒绝 2.5——两条规则不能互相借用，否则 float 参数
// 会把 2.5 悄悄截成 2，而 agent 会以为它设的是 2.5。
bool coerce_double(const Variant &p_value, double &r_out);

// 回显用：把"看起来是整数的 FLOAT"归一化成 INT，让线上输出 `"id":1` 而不是
// `"id":1.0`。带小数部分的数字原样返回——JSON-RPC §4 允许 Number 型 id，
// 我们不该把它改写成别的值，只该去掉无意义的 `.0`。
Variant normalize_json_integer(const Variant &p_value);

} // namespace agenthost