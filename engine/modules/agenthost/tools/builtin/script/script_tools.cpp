/**************************************************************************/
/*  script_tools.cpp                                                      */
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

// script.test_run —— 在**本进程**里跑一个项目里的 GDScript 测试脚本。
//
// 设计要点（按重要性排序，读代码前先读这里）：
//
// 1. 这个工具执行任意代码，所以它是 engine.script 能力位（specs/capabilities.toml
//    的 [group.danger]），只申请了危险位的会话才看得见它。它不进撤销栈
//    （undo=false）：脚本可能改了场景、写了文件、起了线程，没有可靠的撤销语义，
//    与其假装能回滚，不如干脆不承诺。
//
// 2. **超时不会中断已开始的脚本**。这是一个硬事实，不是一个还没做完的 TODO：
//    脚本跑在主线程上，GDScript 没有协作式中断点，引擎也没有"从外部杀掉一个正在
//    执行的函数"的手段。params.timeout_ms 因此只在**开始前**校验预算（范围
//    1..60000，越界报 invalid_params），不会被用作中断期限。我们不伪造中断、
//    不往 logs 里塞自己造的行；真实耗时如实放在结果的 ms 里，调用方据此判断。
//    如果确实需要"能被打断"的执行，那是另一个设计（子进程 / 独立线程 + 协作让出），
//    不是这个工具。
//
// 3. 捕获 print / push_error / push_warning 走的是引擎自己的日志通道：
//    print() → OS::print → Logger::logv，push_error() → OS::printerr → 同一个 logv
//    （见 core/os/os.cpp 与 core/string/print_string.cpp）。所以我们只要在运行期间
//    挂一个 Logger 子类当 sink，就能拿到脚本产生的全部输出行，不需要改 GDScript、
//    也不需要劫持 stdout。写法与 event/engine_logger.cpp 保持一致。
//
//    与 engine_logger.cpp 一样，**不要 memdelete 别人的对象**：Logger 的所有权在
//    OS 的 CompositeLogger 手里（core/io/logger.cpp 在引擎拆除时逐个 memdelete），
//    而 4.8 的 OS 只有 add_logger 没有 remove_logger。所以本文件的 sink 只监听一次、
//    常驻注册，运行期间用 active 标志开关，绝不注销、绝不删除。
//
// 4. 路径检查自己做，不复用 resource 目录的 _resolve_path：那个 helper 是为"读写
//    用户文件"写的（允许 user://、返回绝对路径），而这里只需要「res:// 下的 .gd」，
//    复用反而要把 user:// 之类的分支再关掉一次。少一个跨目录依赖，也少一处规则漂移。
//
// 5. 失败语义分两层：路径层面的问题（不存在、不是 .gd）是 not_found(-32007)；
//    能读到文件但跑不起来（语法错、抽象类、缺 run()、run() 调用失败）是
//    precondition_failed(-32011)，并且带 data.phase 说明失败发生在哪一步，
//    data.detail 带上原始错误文本（引擎解析错误或 Callable::CallError 的文字），
//    这样调用方不必去翻引擎日志才知道为什么没跑起来。

#include "script_tools.h"

#include "core/io/file_access.h"
#include "core/io/logger.h"
#include "core/io/resource_loader.h"
#include "core/object/object.h"
#include "core/object/ref_counted.h"
#include "core/object/script_language.h"
#include "core/os/memory.h"
#include "core/os/mutex.h"
#include "core/os/os.h"
#include "core/os/thread.h"
#include "core/string/ustring.h"
#include "core/templates/vector.h"
#include "core/variant/array.h"
#include "core/variant/callable.h"
#include "core/variant/dictionary.h"
#include "core/variant/variant.h"

#include "dispatch/tool_registry.h"
#include "protocol/errors.h"

namespace agenthost {

namespace {

// ---------------------------------------------------------------------------
// 硬上限
//
// logs 是给 agent 看的，不是给人看的完整日志。一次请求把几万行 print 拖进协议帧
// 只会把上下文预算烧光（kMaxFrameBytes 是 8MB，不代表应该用满）。200 行 × 500 字符
// 是"足够定位问题、又不至于让调用方后悔"的量级；超出就截断并把 truncated 置真，
// 让调用方知道"你看的不是全部"，而不是默默截断。
// ---------------------------------------------------------------------------
constexpr int kMaxLogLines = 200;
constexpr int kMaxLogLineChars = 500;

// timeout_ms 的默认值与范围（与 specs/tools/script.toml、ToolDef 的 ParamSpec 一致）。
// 再说一遍：它只用于开始前的预算校验，见文件头第 2 条。
constexpr int64_t kDefaultTimeoutMs = 5000;
constexpr int64_t kMinTimeoutMs = 1;
constexpr int64_t kMaxTimeoutMs = 60000;

// 失败时附带的原始错误文本最多取最后几行，避免把整段日志塞进 data.detail。
constexpr int kDetailTailLines = 2;

// ---------------------------------------------------------------------------
// printf 风格格式化
//
// 为什么不用 vformat：core 里只有模板版 vformat（接受可变参数包），没有 va_list
// 重载，而 Logger::logv 给我们的正是 va_list。所以这里自己 vsnprintf，写法与
// event/engine_logger.cpp 的 _format_printf 一致：先试栈缓冲，超长再按返回长度
// 走 Memory::alloc_static 重来一次——注意必须 va_copy，因为第一次 vsnprintf
// 已经把 p_list 消费掉了。
//
// 这里刻意**不**剥结尾的换行：拆分行的逻辑在调用方，由它区分"print('a')"产生的
// 一条行和"print('')"产生的一条空行。
// ---------------------------------------------------------------------------
String _format_va(const char *p_format, va_list p_list) {
	if (p_format == nullptr) {
		return String();
	}

	va_list copy;
	va_copy(copy, p_list);

	char stack_buf[512];
	int len = vsnprintf(stack_buf, sizeof(stack_buf), p_format, p_list);
	String out;
	if (len < 0) {
		// 格式化失败（编码问题之类）：丢掉这一行，不影响脚本执行。
	} else if (len < static_cast<int>(sizeof(stack_buf))) {
		out = String::utf8(stack_buf, len);
	} else {
		char *heap_buf = static_cast<char *>(Memory::alloc_static(static_cast<size_t>(len) + 1, false));
		vsnprintf(heap_buf, static_cast<size_t>(len) + 1, p_format, copy);
		out = String::utf8(heap_buf, len);
		Memory::free_static(heap_buf, false);
	}

	va_end(copy);
	return out;
}

// ---------------------------------------------------------------------------
// 日志捕获 sink
//
// 生命周期：进程内只 memnew 一次，注册到 OS 之后就再也不注销（理由见文件头第 3 条）。
// 采集窗口由 begin()/end() 控制，窗口外 logv 立刻返回，开销是一次 bool 读。
//
// 只捕获 owner 线程（= 发起本次调用的主线程）的输出：工具的脚本在主线程跑，
// 若脚本自己起了线程并 print，那些行会从子线程进来；把它们混进 logs 会让
// "哪些行是这次运行产生的"失去边界，而且会跟引擎其它线程的输出串味。
// ---------------------------------------------------------------------------
class ScriptTestLogger : public Logger {
	Mutex mutex;
	bool active = false;
	Thread::ID owner = 0;
	Vector<String> lines;
	bool truncated = false;

	void _append_lines_locked(const String &p_text) {
		int from = 0;
		while (true) {
			const int nl = p_text.find_char('\n', from);
			String line = (nl < 0) ? p_text.substr(from) : p_text.substr(from, nl - from);

			if (line.length() > kMaxLogLineChars) {
				line = line.substr(0, kMaxLogLineChars);
				truncated = true;
			}

			if (lines.size() >= kMaxLogLines) {
				// 行数超限之后既不再追加，也不必继续拆——后面的内容一律算截断。
				truncated = true;
				return;
			}
			lines.push_back(line);

			if (nl < 0) {
				return;
			}
			from = nl + 1;
			if (from >= p_text.length()) {
				// 结尾的换行不额外产生一条空行（print(x) 自带一个 "\n"）。
				return;
			}
		}
	}

public:
	void begin() {
		MutexLock<Mutex> lock(mutex);
		lines.clear();
		truncated = false;
		owner = Thread::get_caller_id();
		active = true;
	}

	// 结束采集并取走这一轮的行。调用之后 sink 立刻失效，取走的内容不再被改动。
	void end(Vector<String> &r_lines, bool &r_truncated) {
		MutexLock<Mutex> lock(mutex);
		active = false;
		owner = 0;
		r_lines = lines;
		r_truncated = truncated;
		lines.clear();
		truncated = false;
	}

	virtual void logv(const char *p_format, va_list p_list, bool p_err) override _PRINTF_FORMAT_ATTRIBUTE_2_0 {
		MutexLock<Mutex> lock(mutex);
		if (!active || Thread::get_caller_id() != owner) {
			return;
		}
		// p_err 不用：ERROR/WARNING 前缀已经由 OS 层写进格式化文本里了，
		// 这里再按 p_err 加前缀会重复一遍。
		const String text = _format_va(p_format, p_list);
		if (text.is_empty()) {
			return;
		}
		_append_lines_locked(text);
	}
};

ScriptTestLogger *s_capture_logger = nullptr;

// 幂等安装：第一次调用时 memnew 并注册，之后只返回同一个指针。
// 注册之后永不注销、永不删除（所有权在 OS 的 CompositeLogger）。
ScriptTestLogger *_ensure_capture_logger() {
	if (s_capture_logger == nullptr) {
		s_capture_logger = memnew(ScriptTestLogger);
		OS::get_singleton()->add_logger(s_capture_logger);
	}
	return s_capture_logger;
}

// 采集窗口的 RAII 守卫：不管中途从哪个分支 return，sink 都会被关掉，
// 不会出现"工具提前返回了，sink 还开着把后续引擎日志收进下一次调用的 logs"。
class CaptureScope {
	ScriptTestLogger *logger = nullptr;
	bool stopped = false;

public:
	explicit CaptureScope(ScriptTestLogger *p_logger) :
			logger(p_logger) {
		logger->begin();
	}

	~CaptureScope() {
		release();
	}

	void release() {
		if (!stopped) {
			// 行数据在这里丢弃即可：需要它的分支自己会先 stop() 取走。
			Vector<String> ignored_lines;
			bool ignored_truncated = false;
			logger->end(ignored_lines, ignored_truncated);
			stopped = true;
		}
	}

	void stop(Vector<String> &r_lines, bool &r_truncated) {
		if (!stopped) {
			logger->end(r_lines, r_truncated);
			stopped = true;
		}
	}
};

// ---------------------------------------------------------------------------
// 小工具
// ---------------------------------------------------------------------------

String _call_error_text(Callable::CallError::Error p_error) {
	switch (p_error) {
		case Callable::CallError::CALL_OK:
			return String::utf8("调用成功");
		case Callable::CallError::CALL_ERROR_INVALID_METHOD:
			return String::utf8("方法不存在或调用方式不合法（CALL_ERROR_INVALID_METHOD）");
		case Callable::CallError::CALL_ERROR_INVALID_ARGUMENT:
			return String::utf8("参数类型不匹配（CALL_ERROR_INVALID_ARGUMENT）");
		case Callable::CallError::CALL_ERROR_TOO_MANY_ARGUMENTS:
			return String::utf8("参数过多（CALL_ERROR_TOO_MANY_ARGUMENTS）");
		case Callable::CallError::CALL_ERROR_TOO_FEW_ARGUMENTS:
			return String::utf8("参数过少（CALL_ERROR_TOO_FEW_ARGUMENTS）");
		case Callable::CallError::CALL_ERROR_INSTANCE_IS_NULL:
			return String::utf8("实例为空（CALL_ERROR_INSTANCE_IS_NULL）");
		case Callable::CallError::CALL_ERROR_METHOD_NOT_CONST:
			return String::utf8("在常量对象上调用了非 const 方法（CALL_ERROR_METHOD_NOT_CONST）");
	}
	return String::utf8("未知的调用错误");
}

// 取日志末尾若干条非空行，拼进 data.detail。GDScript 的解析错误、运行时错误都是
// 先往日志里打一行 ERROR，再让调用失败；把那几行带上，调用方就不用再单独去拉日志。
String _tail_detail(const Vector<String> &p_lines) {
	String out;
	const int count = static_cast<int>(p_lines.size());
	int taken = 0;
	for (int i = count - 1; i >= 0 && taken < kDetailTailLines; i--) {
		if (p_lines[i].strip_edges().is_empty()) {
			continue;
		}
		if (out.is_empty()) {
			out = p_lines[i];
		} else {
			out = p_lines[i] + "\n" + out;
		}
		taken++;
	}
	return out;
}

Array _to_log_array(const Vector<String> &p_lines) {
	Array out;
	const int count = static_cast<int>(p_lines.size());
	out.resize(count);
	for (int i = 0; i < count; i++) {
		out[i] = p_lines[i];
	}
	return out;
}

// ---------------------------------------------------------------------------
// 路径校验
//
// ParamSpec 的 "path" 类型只保证"是非空字符串"（dispatch/tool_registry.cpp 里写明
// res:// 前缀这类语义检查不归它管），所以规则在这里一次讲清：
//   * 只接受 res:// 前缀——user:// 下的脚本不跑（那是用户数据区，不是本项目代码）
//   * 反斜杠统一成正斜杠（Windows 上客户端很容易写成 res://a\b.gd）
//   * 不允许 ".." 段穿越
//   * 后缀必须是 .gd（大小写不敏感：Windows 上 .GD 也是同一个文件，不该因此失败）
//   * 文件必须真实存在
// 返回简化后的可用路径；失败时把中文原因写进 r_reason，调用方据此报 -32007。
// ---------------------------------------------------------------------------
String _normalize_script_path(const String &p_input, String &r_reason) {
	r_reason = String();

	if (p_input.strip_edges().is_empty()) {
		r_reason = String::utf8("path 为空");
		return String();
	}

	const String normalized = p_input.strip_edges().replace("\\", "/");

	if (!normalized.begins_with("res://")) {
		r_reason = String::utf8("只接受 res:// 下的脚本（收到：") + normalized + String::utf8("）");
		return String();
	}
	// "res://a://b" 这类嵌套协议前缀不是合法路径；simplify_path 也不会替它报错。
	if (normalized.find("://", 6) >= 0) {
		r_reason = String::utf8("路径里出现了嵌套的 ://（收到：") + normalized + String::utf8("）");
		return String();
	}

	const PackedStringArray parts = normalized.split("/", false);
	for (int i = 0; i < parts.size(); i++) {
		if (parts[i] == "..") {
			r_reason = String::utf8("路径不能包含 .. 穿越（收到：") + normalized + String::utf8("）");
			return String();
		}
	}

	if (normalized.get_extension().to_lower() != "gd") {
		r_reason = String::utf8("只支持 .gd 脚本（收到：") + normalized + String::utf8("）");
		return String();
	}

	if (!FileAccess::exists(normalized)) {
		r_reason = String::utf8("文件不存在（") + normalized + String::utf8("）");
		return String();
	}

	return normalized;
}

// 实例回收：脚本对象的生命周期由谁管，取决于它是不是 RefCounted。
//   * RefCounted（含 RefCounted 派生的测试类）：Variant 里的引用计数负责释放。
//   * 其它（Node 派生脚本最常见）：new() 出来的是裸 Object*，没人管，必须 memdelete，
//     否则每调一次泄漏一个对象。
//   * 例外：run() 把 self 当返回值交了出来。这时删掉实例会让结果里的指针悬垂，
//     而"结果里带着一个已释放对象"比一次性泄漏危险得多——所以放过它，宁可漏一个。
void _dispose_instance(Object *p_instance, const Variant &p_run_result) {
	if (p_instance == nullptr) {
		return;
	}
	if (Object::cast_to<RefCounted>(p_instance) != nullptr) {
		return;
	}
	if (p_run_result.get_type() == Variant::OBJECT && static_cast<Object *>(p_run_result) == p_instance) {
		return;
	}
	memdelete(p_instance);
}

// 失败出口：把 path / phase / detail 与这一轮已经收到的日志一起交出去。
// phase 只有三个取值：load（读不到/解析不过）、instantiate（new() 失败、抽象类、
// 缺 run()）、call（run() 调用本身失败）。
ToolOutcome _fail(rpc::ErrorCode p_code, const String &p_message, const String &p_path, const String &p_phase, const String &p_detail, const Vector<String> &p_logs, bool p_truncated, int64_t p_ms) {
	Dictionary data;
	data["path"] = p_path;
	data["phase"] = p_phase;
	data["detail"] = p_detail;
	data["logs"] = _to_log_array(p_logs);
	data["truncated"] = p_truncated;
	data["ms"] = p_ms;
	return ToolOutcome::failure(p_code, p_message, data);
}

// ---------------------------------------------------------------------------
// script.test_run
// ---------------------------------------------------------------------------
ToolOutcome _tool_script_test_run(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	const String input = args.get("path", Variant());

	// ---- 第一步：路径校验（-32007）----
	String reason;
	const String path = _normalize_script_path(input, reason);
	if (path.is_empty()) {
		Dictionary data;
		data["path"] = input;
		data["reason"] = reason;
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("脚本不存在或不可运行：%s"), reason), data);
	}

	// ---- 第二步：预算校验（只在开始前，见文件头第 2 条）----
	// ParamSpec 的 min/max 已经把越界挡在 validate_args 里了，这里再挡一次是为了
	// 让"直接构造 ToolContext 调本函数"的内部路径也不会拿到离谱的值。
	int64_t timeout_ms = kDefaultTimeoutMs;
	const Variant timeout_arg = args.get("timeout_ms", Variant());
	if (timeout_arg.get_type() == Variant::INT) {
		timeout_ms = (int64_t)timeout_arg;
	} else if (timeout_arg.get_type() == Variant::FLOAT) {
		timeout_ms = (int64_t)(double)timeout_arg;
	} else if (timeout_arg.get_type() != Variant::NIL) {
		Dictionary data;
		data["param"] = "timeout_ms";
		data["got"] = timeout_arg;
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("timeout_ms 必须是整数毫秒"), data);
	}
	if (timeout_ms < kMinTimeoutMs || timeout_ms > kMaxTimeoutMs) {
		Dictionary data;
		data["param"] = "timeout_ms";
		data["min"] = kMinTimeoutMs;
		data["max"] = kMaxTimeoutMs;
		data["got"] = timeout_ms;
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				vformat(String::utf8("timeout_ms 超出范围 %d..%d"), kMinTimeoutMs, kMaxTimeoutMs), data);
	}
	// 到这里 timeout_ms 的使命就结束了：它是预算，不是期限。脚本一旦开始跑，
	// 主线程无法抢占、GDScript 没有协作中断点，所以这里不会启动任何定时器去"杀"它。
	(void)timeout_ms;

	// ---- 第三步：装 sink，跑脚本 ----
	ScriptTestLogger *capture = _ensure_capture_logger();
	CaptureScope scope(capture);

	const uint64_t start_usec = OS::get_singleton()->get_ticks_usec();

	Vector<String> logs;
	bool truncated = false;
	Variant run_result;
	String phase = "load";

	// 3a. 加载。用 ResourceLoader 而不是自己读文件再 parse：缓存、.gd 的编译产物、
	// 依赖解析都由它处理，脚本改了以后 CACHE_MODE_REUSE 也会按 mtime 重新加载。
	Ref<Resource> res = ResourceLoader::load(path, "Script");
	Ref<Script> script = Ref<Script>(Object::cast_to<Script>(res.ptr()));
	if (script.is_null() || !script->is_script_valid()) {
		scope.stop(logs, truncated);
		const int64_t ms = static_cast<int64_t>((OS::get_singleton()->get_ticks_usec() - start_usec) / 1000);
		String detail = script.is_null() ? String::utf8("加载失败：文件不是可用的 GDScript（解析错误或类型不符）") : String::utf8("脚本未通过校验（is_script_valid() == false）");
		const String tail = _tail_detail(logs);
		if (!tail.is_empty()) {
			detail += String::utf8("；引擎输出：") + tail;
		}
		return _fail(rpc::ErrorCode::PreconditionFailed,
				vformat(String::utf8("无法加载脚本 %s"), path), path, phase, detail, logs, truncated, ms);
	}

	// 3b. 实例化。契约要求脚本能被 new() 出来；GDScript 把 "new" 绑成了 vararg 方法
	// （modules/gdscript/gdscript.cpp 的 bind_vararg_method），所以通用的 callp 就能用，
	// 不必引入 gdscript 模块的头文件。
	phase = "instantiate";
	if (script->is_abstract()) {
		scope.stop(logs, truncated);
		const int64_t ms = static_cast<int64_t>((OS::get_singleton()->get_ticks_usec() - start_usec) / 1000);
		return _fail(rpc::ErrorCode::PreconditionFailed,
				vformat(String::utf8("脚本是抽象类，无法实例化：%s"), path), path, phase,
				String::utf8("is_abstract() == true；测试脚本必须是可实例化的具体类"), logs, truncated, ms);
	}

	Callable::CallError ce;
	Variant instance = script->callp(StringName("new"), nullptr, 0, ce);
	if (ce.error != Callable::CallError::CALL_OK || instance.get_type() == Variant::NIL) {
		scope.stop(logs, truncated);
		const int64_t ms = static_cast<int64_t>((OS::get_singleton()->get_ticks_usec() - start_usec) / 1000);
		String detail = String::utf8("new() 失败：") + _call_error_text(ce.error);
		if (instance.get_type() == Variant::NIL) {
			detail += String::utf8("；返回值为空");
		}
		const String tail = _tail_detail(logs);
		if (!tail.is_empty()) {
			detail += String::utf8("；引擎输出：") + tail;
		}
		return _fail(rpc::ErrorCode::PreconditionFailed,
				vformat(String::utf8("无法实例化脚本：%s"), path), path, phase, detail, logs, truncated, ms);
	}

	Object *obj = static_cast<Object *>(instance);
	if (obj == nullptr) {
		scope.stop(logs, truncated);
		const int64_t ms = static_cast<int64_t>((OS::get_singleton()->get_ticks_usec() - start_usec) / 1000);
		return _fail(rpc::ErrorCode::PreconditionFailed,
				vformat(String::utf8("实例化脚本得到空对象：%s"), path), path, phase,
				String::utf8("new() 返回的 Variant 无法转成 Object*"), logs, truncated, ms);
	}

	// 缺 run()：语义上属于"这个脚本不满足运行前提"，归在 instantiate 这一步，
	// 因为失败原因与 new() 失败同类（脚本结构不符合契约），而不是 run() 内部出错。
	if (!obj->has_method(StringName("run"))) {
		scope.stop(logs, truncated);
		const int64_t ms = static_cast<int64_t>((OS::get_singleton()->get_ticks_usec() - start_usec) / 1000);
		_dispose_instance(obj, Variant());
		return _fail(rpc::ErrorCode::PreconditionFailed,
				vformat(String::utf8("脚本缺少 run() 方法：%s"), path), path, phase,
				String::utf8("已实例化但找不到 run()；测试脚本必须实现 func run() -> Variant"), logs, truncated, ms);
	}

	// 3c. 调用 run()。注意 GDScript 的运行时错误（数组越界、除零……）多半是
	// "打一行 ERROR 然后返回 null"，不会置 CallError；所以这里只把 CallError
	// 当失败，日志里的 ERROR 行原样交给调用方自己判断——push_error 是脚本的
	// 正常输出手段，不该让整个调用失败。
	phase = "call";
	Callable::CallError run_ce;
	run_result = obj->callp(StringName("run"), nullptr, 0, run_ce);

	const int64_t ms = static_cast<int64_t>((OS::get_singleton()->get_ticks_usec() - start_usec) / 1000);

	// 先关 sink，再动实例：实例析构时打的日志不属于"脚本运行期间产生的输出"。
	scope.stop(logs, truncated);

	const bool call_failed = (run_ce.error != Callable::CallError::CALL_OK);

	if (call_failed) {
		String detail = String::utf8("run() 调用失败：") + _call_error_text(run_ce.error);
		const String tail = _tail_detail(logs);
		if (!tail.is_empty()) {
			detail += String::utf8("；引擎输出：") + tail;
		}
		_dispose_instance(obj, run_result);
		return _fail(rpc::ErrorCode::PreconditionFailed,
				vformat(String::utf8("run() 执行失败：%s"), path), path, phase, detail, logs, truncated, ms);
	}

	// ---- 第四步：成功。返回值原样放进 result，脚本自己的成败由调用方解释。----
	_dispose_instance(obj, run_result);

	Dictionary result;
	result["path"] = path;
	result["ok"] = true;
	result["result"] = run_result;
	result["logs"] = _to_log_array(logs);
	result["truncated"] = truncated;
	result["ms"] = ms;
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// 工具表
// ---------------------------------------------------------------------------
const ParamSpec kScriptTestRunParams[] = {
	{ "path", "path", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"要运行的 GDScript 路径，必须是 res:// 下的 .gd 文件；脚本需能被 new() 实例化并实现 func run() -> Variant" },
	{ "timeout_ms", "int", false, dv_int(kDefaultTimeoutMs), kMinTimeoutMs, kMaxTimeoutMs, false, nullptr,
			"执行预算（毫秒），默认 5000，范围 1..60000。注意：只在开始前校验，脚本一旦开始执行无法中断，真实耗时见返回的 ms" },
};

const ToolDef kScriptTools[] = {
	{ "script.test_run", "script", "engine.script",
			"在引擎进程内跑 GDScript 测试脚本，返回 run() 结果与输出行",
			"T2", false, false, false, kScriptTestRunParams, 2, &_tool_script_test_run },
};

} // namespace

void register_script_tools(ToolRegistry &r_registry) {
	for (const ToolDef &def : kScriptTools) {
		r_registry.add(def);
	}
}

} // namespace agenthost