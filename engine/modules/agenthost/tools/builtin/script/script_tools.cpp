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

// script.* —— 三个工具，一条链：create 落盘、patch 改文、test_run 当场跑。
//
// 设计要点（按重要性排序，读代码前先读这里）：
//
// 1. script.test_run 执行任意代码，所以它是 engine.script 能力位
//    （specs/capabilities.toml 的 [group.danger]），只申请了危险位的会话才看得见它。
//    它不进撤销栈（undo=false）：脚本可能改了场景、写了文件、起了线程，没有可靠的
//    撤销语义，与其假装能回滚，不如干脆不承诺。
//
//    script.create / script.patch 只改工程文件，不执行任何东西，能力位用 fs.write
//    （与 fs.write 同一档，写档可见）。它们也不进撤销栈，覆盖已有脚本要确认；
//    patch 靠"old 必须唯一匹配"与 dry_run 兜底，不另设确认门（见 docs/07）。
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
#include "core/math/expression.h"
#include "core/object/object.h"
#include "core/object/class_db.h"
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

#include "modules/modules_enabled.gen.h" // For MODULE_GDSCRIPT_ENABLED.
#ifdef MODULE_GDSCRIPT_ENABLED
#include "modules/gdscript/gdscript.h"
#include "modules/gdscript/gdscript_analyzer.h"
#include "modules/gdscript/gdscript_compiler.h"
#include "modules/gdscript/gdscript_parser.h"
#endif

#include <cstring>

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

// create / patch 的单文件上限。与 fs.write 的 4 MiB 对齐：协议帧上限是 8 MiB，
// 还要留 JSON 转义余量；一个 GDScript 源文件超过 4 MiB 已经是异常，不是常态。
constexpr int64_t kMaxScriptBytes = 4 * 1024 * 1024;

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
//   * 文件必须真实存在（p_require_exists=true 时；create 传 false）
// 返回简化后的可用路径；失败时把中文原因写进 r_reason，调用方据此报 -32007。
// ---------------------------------------------------------------------------
String _normalize_script_path(const String &p_input, String &r_reason, bool p_require_exists = true) {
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

	if (p_require_exists && !FileAccess::exists(normalized)) {
		r_reason = String::utf8("文件不存在（") + normalized + String::utf8("）");
		return String();
	}

	return normalized;
}

// 路径失败出口：script.create / script.patch / script.test_run 共用同一套语义
// （-32007 not_found，data.path 是调用方原样输入，data.reason 是中文原因）。
ToolOutcome _path_failure(const String &p_input, const String &p_reason) {
	Dictionary data;
	data["path"] = p_input;
	data["reason"] = p_reason;
	return ToolOutcome::failure(rpc::ErrorCode::NotFound,
			vformat(String::utf8("脚本路径不可用：%s"), p_reason), data);
}

// 读一个 .gd 的 UTF-8 文本。除了读失败，还挡两件事：
//   1. 超过 4 MiB（写回去会把协议帧撑爆）；
//   2. 不是合法 UTF-8（String::utf8 会把坏字节替换成 U+FFFD，patch 再写回就把文件
//      悄悄改了——所以先做一次 round-trip 比对，坏文件直接拒绝，不落盘）。
bool _read_script_text(const String &p_path, String &r_text, int64_t &r_bytes, String &r_reason, bool &r_too_large) {
	r_reason = String();
	r_too_large = false;
	Error open_error = OK;
	Ref<FileAccess> f = FileAccess::open(p_path, FileAccess::READ, &open_error);
	if (f.is_null()) {
		r_reason = vformat(String::utf8("打开失败（error=%d）"), int(open_error));
		return false;
	}
	const int64_t length = int64_t(f->get_length());
	r_bytes = length;
	if (length > kMaxScriptBytes) {
		r_reason = vformat(String::utf8("文件 %d 字节，超过 %d 字节上限"), length, kMaxScriptBytes);
		r_too_large = true;
		f->close();
		return false;
	}
	Vector<uint8_t> raw;
	if (length > 0) {
		const int size = int(length);
		raw.resize(size);
		if (int64_t(f->get_buffer(raw.ptrw(), uint64_t(size))) != length) {
			r_reason = String::utf8("读取不完整");
			f->close();
			return false;
		}
	}
	f->close();

	const String text = length > 0 ? String::utf8(reinterpret_cast<const char *>(raw.ptr()), int(length)) : String();
	const Vector<uint8_t> roundtrip = text.to_utf8_buffer();
	if (roundtrip.size() != raw.size() ||
			(raw.size() > 0 && memcmp(roundtrip.ptr(), raw.ptr(), size_t(raw.size())) != 0)) {
		r_reason = String::utf8("不是合法的 UTF-8 文本（拒绝改写，避免坏字节被替换后悄悄落盘）");
		return false;
	}

	r_text = text;
	return true;
}

// 写回并**读回来核对**。不核对的话，"store_buffer 返回 true"只能证明调用没报错，
// 不能证明磁盘上就是这份内容；patch 的语义要求它必须证明。
bool _write_script_text(const String &p_path, const String &p_text, String &r_reason) {
	r_reason = String();
	Error open_error = OK;
	Ref<FileAccess> f = FileAccess::open(p_path, FileAccess::WRITE, &open_error);
	if (f.is_null()) {
		r_reason = vformat(String::utf8("打开写入失败（error=%d）"), int(open_error));
		return false;
	}
	const Vector<uint8_t> bytes = p_text.to_utf8_buffer();
	const bool stored = f->store_buffer(bytes);
	const Error write_error = f->get_error();
	f->close();
	if (!stored || write_error != OK) {
		r_reason = vformat(String::utf8("写入失败（error=%d）"), int(write_error));
		return false;
	}

	Error verify_error = OK;
	const String verify = FileAccess::get_file_as_string(p_path, &verify_error);
	if (verify_error != OK || verify != p_text) {
		r_reason = vformat(String::utf8("写后回读不一致（error=%d）"), int(verify_error));
		return false;
	}
	return true;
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
// script.create
//
// 只做三件事：校验路径、决定能不能写、写下去并回读核对。**不解析语法**：
// 语法错误由 script.test_run 的 load 相位如实回报（见该工具），这里不假装自己
// 会做 GDScript 类型检查——在 agenthost 里 include modules/gdscript 的 parser
// 会把一个"写文件"工具变成对脚本模块的编译期依赖，代价不值。
//
// 已存在时的两种走法：
//   * overwrite=false（默认）→ -32014 conflict，让 agent 明确选择"改"还是"覆盖"；
//   * overwrite=true           → 覆盖要确认（-32012），与 fs.write 同一套确认门。
// dry_run 不拦确认：预演不落盘，拦住反而让 agent 没法先问风险。
// ---------------------------------------------------------------------------
ToolOutcome _tool_script_create(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	const String input = args.get("path", Variant());
	const String content = args.get("content", Variant());
	const bool overwrite = args.get("overwrite", false);

	String reason;
	const String path = _normalize_script_path(input, reason, false);
	if (path.is_empty()) {
		return _path_failure(input, reason);
	}

	const Vector<uint8_t> bytes = content.to_utf8_buffer();
	if (int64_t(bytes.size()) > kMaxScriptBytes) {
		Dictionary data;
		data["path"] = path;
		data["bytes"] = int64_t(bytes.size());
		data["max_bytes"] = kMaxScriptBytes;
		return ToolOutcome::failure(rpc::ErrorCode::QuotaExceeded,
				String::utf8("单个脚本超过 4 MiB 上限"), data);
	}

	const bool existed = FileAccess::exists(path);
	if (existed && !overwrite) {
		Dictionary data;
		data["path"] = path;
		data["existed"] = true;
		data["reason"] = "already_exists";
		data["conflict"] = path;
		data["fix"] = String::utf8("要改已有脚本用 script.patch；确实要整份替换，就带 overwrite=true 重发，确认后才会落盘");
		return ToolOutcome::failure(rpc::ErrorCode::Conflict,
				vformat(String::utf8("脚本已存在：%s"), path), data);
	}

	if (existed && overwrite && !p_ctx.dry_run && !p_ctx.confirmed) {
		Dictionary data;
		data["path"] = path;
		data["existed"] = true;
		data["bytes"] = int64_t(bytes.size());
		data["confirm_request"] = vformat(String::utf8("覆盖已存在的脚本 %s（原有内容会被整份替换，且这一步不进撤销栈）"), path);
		data["fix"] = String::utf8("确认要覆盖，就按协议把 data.confirm_token 原样放进下一次 tools.call 的 params.confirm（30 秒内有效，参数不能改）");
		return ToolOutcome::failure(rpc::ErrorCode::ConfirmationRequired,
				vformat(String::utf8("脚本 %s 已存在，覆盖需要确认"), path), data);
	}

	const String sha256 = content.sha256_text();
	if (p_ctx.dry_run) {
		Dictionary result;
		result["path"] = path;
		result["created"] = !existed;
		result["overwritten"] = existed;
		result["bytes_written"] = int64_t(0);
		result["would_write_bytes"] = int64_t(bytes.size());
		result["sha256"] = sha256;
		return ToolOutcome::success(result);
	}

	String write_reason;
	if (!_write_script_text(path, content, write_reason)) {
		Dictionary data;
		data["path"] = path;
		data["reason"] = write_reason;
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				vformat(String::utf8("写入脚本失败：%s"), write_reason), data);
	}

	Dictionary result;
	result["path"] = path;
	result["created"] = !existed;
	result["overwritten"] = existed;
	result["bytes_written"] = int64_t(bytes.size());
	result["sha256"] = sha256;
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// script.patch
//
// 语义刻意定成"按原文精确替换"，不是整文重写、也不是行号区间：
//   * old 必须非空，且在文件里**恰好出现一次**（replace_all=true 时才允许多次）；
//   * 0 次 → -32011（precondition_failed，带 count=0），让 agent 先读再改；
//   * 多次且没开 replace_all → -32014 conflict（带 count），拒绝"猜一处改"。
// old 等于整份文件时也拒绝：那是整文替换，应该走 fs.write / script.create 的
// 覆盖确认门，而不是用 patch 绕过它。
//
// 不设确认门：old 的唯一匹配就是"改哪一段"的证明，dry_run 又能先预演。
// 写后回读核对（_write_script_text）保证落盘内容与结果里的哈希一致。
// ---------------------------------------------------------------------------
ToolOutcome _tool_script_patch(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	const String input = args.get("path", Variant());
	const String old_text = args.get("old", Variant());
	const String new_text = args.get("new", Variant());
	const bool replace_all = args.get("replace_all", false);

	if (old_text.is_empty()) {
		Dictionary data;
		data["param"] = "old";
		data["fix"] = String::utf8("old 不能为空；它是要被替换的原文片段（含空白与换行）");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("old 不能为空"), data);
	}

	String reason;
	const String path = _normalize_script_path(input, reason);
	if (path.is_empty()) {
		return _path_failure(input, reason);
	}

	String before;
	int64_t bytes_before = 0;
	bool too_large = false;
	if (!_read_script_text(path, before, bytes_before, reason, too_large)) {
		Dictionary data;
		data["path"] = path;
		data["reason"] = reason;
		if (too_large) {
			data["bytes"] = bytes_before;
			data["max_bytes"] = kMaxScriptBytes;
			return ToolOutcome::failure(rpc::ErrorCode::QuotaExceeded,
					String::utf8("脚本超过 4 MiB 上限，patch 不处理"), data);
		}
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				vformat(String::utf8("读取脚本失败：%s"), reason), data);
	}

	const int count = before.count(old_text);
	if (count == 0) {
		Dictionary data;
		data["path"] = path;
		data["count"] = 0;
		data["fix"] = String::utf8("old 没有匹配到任何内容；先用 fs.read 看当前文本，再按原文（含缩进）重试");
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				vformat(String::utf8("old 在 %s 中没有匹配"), path), data);
	}
	if (!replace_all && count > 1) {
		Dictionary data;
		data["path"] = path;
		data["count"] = count;
		data["reason"] = "ambiguous_match";
		data["conflict"] = path;
		data["fix"] = String::utf8("old 出现了多次；加长 old 让上下文唯一，或明确传 replace_all=true");
		return ToolOutcome::failure(rpc::ErrorCode::Conflict,
				vformat(String::utf8("old 在 %s 中出现了 %d 次，不能确定改哪一处"), path, count), data);
	}
	if (old_text == before) {
		Dictionary data;
		data["path"] = path;
		data["reason"] = "whole_file_replace";
		data["fix"] = String::utf8("整份替换请走 fs.write 或 script.create(overwrite=true)（两者都有确认门），不要用 patch 绕过");
		return ToolOutcome::failure(rpc::ErrorCode::Conflict,
				String::utf8("old 等于整份文件内容；整文替换不走 script.patch"), data);
	}

	const String after = before.replace(old_text, new_text);
	const Vector<uint8_t> after_bytes = after.to_utf8_buffer();
	if (int64_t(after_bytes.size()) > kMaxScriptBytes) {
		Dictionary data;
		data["path"] = path;
		data["bytes"] = int64_t(after_bytes.size());
		data["max_bytes"] = kMaxScriptBytes;
		return ToolOutcome::failure(rpc::ErrorCode::QuotaExceeded,
				String::utf8("替换后的脚本超过 4 MiB 上限"), data);
	}

	const String sha_before = before.sha256_text();
	const String sha_after = after.sha256_text();
	if (p_ctx.dry_run) {
		Dictionary result;
		result["path"] = path;
		result["replacements"] = count;
		result["bytes_before"] = bytes_before;
		result["bytes_after"] = int64_t(after_bytes.size());
		result["sha256_before"] = sha_before;
		result["sha256_after"] = sha_after;
		return ToolOutcome::success(result);
	}

	if (!_write_script_text(path, after, reason)) {
		Dictionary data;
		data["path"] = path;
		data["reason"] = reason;
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				vformat(String::utf8("写回脚本失败：%s"), reason), data);
	}

	Dictionary result;
	result["path"] = path;
	result["replacements"] = count;
	result["bytes_before"] = bytes_before;
	result["bytes_after"] = int64_t(after_bytes.size());
	result["sha256_before"] = sha_before;
	result["sha256_after"] = sha_after;
	return ToolOutcome::success(result);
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

	// 3a. 加载。ResourceLoader 的 CACHE_MODE_REUSE 会**无条件**返回缓存里的
	// Resource（见 core/io/resource_loader.cpp 的 existing.is_valid() 分支），
	// 不按 mtime 失效。所以 create/patch 刚写完的脚本，下一次 test_run 仍可能拿到
	// 旧编译产物（实测：patch 成功但 run() 还返回旧值）。这里先读磁盘源文本比对，
	// 不一致就 CACHE_MODE_IGNORE 重新加载——GDScriptCache 的 p_update_from_disk
	// 会重新 load_source_code + reload，能看见刚写进去的内容。
	Ref<Resource> res = ResourceLoader::load(path, "Script");
	Ref<Script> script = Ref<Script>(Object::cast_to<Script>(res.ptr()));
	Error disk_error = OK;
	const String disk_source = FileAccess::get_file_as_string(path, &disk_error);
	// script 为空也可能是"缓存里那份是坏的、磁盘上已经修好"：所以 null 也要重试一次，
	// 不能只在 script 有效时才比对源文本。
	if (disk_error == OK && (script.is_null() || script->get_source_code() != disk_source)) {
		res = ResourceLoader::load(path, "Script", ResourceLoader::CACHE_MODE_IGNORE);
		script = Ref<Script>(Object::cast_to<Script>(res.ptr()));
	}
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
// engine.script.eval
//
// 只做**表达式**求值，不引入 GDScript 解析器：Expression 是引擎 core/math 里的
// 小求值器，支持算术、比较、布尔、数组/字典下标与少量内建函数，但没有语句、
// 循环、函数定义。这样"算一个数/拼一个字符串"不需要起一个完整脚本，
// 也避免把 engine.script 变成任意代码执行（script.test_run 才是那个工具）。
// ---------------------------------------------------------------------------
ToolOutcome _tool_engine_script_eval(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	const String expression_text = args["expression"];

	if (int64_t(expression_text.to_utf8_buffer().size()) > 65536) {
		return ToolOutcome::failure(rpc::ErrorCode::QuotaExceeded,
				String::utf8("表达式超过 64 KiB 上限"));
	}

	Vector<String> input_names;
	Array input_values;
	if (args.has("inputs")) {
		const Dictionary inputs = args["inputs"];
		for (const KeyValue<Variant, Variant> &kv : inputs) {
			input_names.push_back(String(kv.key));
			input_values.push_back(kv.value);
		}
	}

	Expression expr;
	const Error parse_error = expr.parse(expression_text, input_names);
	if (parse_error != OK) {
		Dictionary data;
		data["expression"] = expression_text;
		data["parse_error"] = expr.get_error_text();
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("表达式解析失败"), data);
	}

	if (p_ctx.dry_run) {
		Dictionary result;
		result["expression"] = expression_text;
		result["input_names"] = input_names;
		result["would_eval"] = true;
		return ToolOutcome::success(result);
	}

	if (!p_ctx.confirmed) {
		Dictionary data;
		data["expression"] = expression_text;
		data["input_names"] = input_names;
		data["confirm_request"] = String::utf8("执行表达式求值（只求值，不落盘、不改场景）");
		data["fix"] = String::utf8("确认要算，就按协议把 data.confirm_token 原样放进下一次 tools.call 的 params.confirm（30 秒内有效，参数不能改）");
		return ToolOutcome::failure(rpc::ErrorCode::ConfirmationRequired,
				String::utf8("表达式求值需要确认"), data);
	}

	const Variant value = expr.execute(input_values);
	if (expr.has_execute_failed()) {
		Dictionary data;
		data["expression"] = expression_text;
		data["execute_error"] = expr.get_error_text();
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("表达式执行失败"), data);
	}

	Dictionary result;
	result["expression"] = expression_text;
	result["input_names"] = input_names;
	result["value"] = value;
	result["return_type"] = Variant::get_type_name(value.get_type());
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// 工具表
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// T1：script.check
//
// 只解析/分析，不执行。做法是拿一份全新的 GDScript 实例，set_source_code()
// 后调 Script::reload()：GDScript::reload 内部就是 parse → analyze → compile
// （modules/gdscript/gdscript.cpp:737），所以语法错、类型错、linter 错都会让它
// 返回非 OK。为什么不用 ResourceLoader::load(path)：加载失败时它只回 null，
// 错误码被吞掉；而我们要把 error_code 原样回报。
//
// 已知边界：compile 阶段的极少数错误仍只有 error_code/error_name；parse/analyze
// 的逐条错误现在能通过 GDScriptParser::get_errors() 收进 result.errors[]（P9 补）。
// ---------------------------------------------------------------------------
const char *_gdscript_error_name(Error p_error) {
	switch (p_error) {
		case OK:
			return "ok";
		case ERR_PARSE_ERROR:
			return "parse_error";
		case ERR_COMPILATION_FAILED:
			return "compilation_failed";
		case ERR_ALREADY_IN_USE:
			return "already_in_use";
		case ERR_FILE_NOT_FOUND:
			return "file_not_found";
		case ERR_FILE_CANT_OPEN:
			return "file_cant_open";
		case ERR_OUT_OF_MEMORY:
			return "out_of_memory";
		default:
			return "error";
	}
}

#ifdef MODULE_GDSCRIPT_ENABLED
// parser / analyzer / compiler 的逐条错误。GDScript::reload() 只把第一条 parse 错误打到日志，
// 但 parser.get_errors() 有完整的 (行, 列, 消息) 列表；analyzer 会继续把类型错误
// 追加进同一张表。compiler 的错误不在那张表里，单独跑一遍 compile 取 get_error()
// / get_error_line() / get_error_column()。这里独立 parse/analyze/compile，不影响
// reload 得到的 valid/error_code。
Array _gdscript_error_array(const String &p_source, const String &p_path) {
	Array errors;
	GDScriptParser parser;
	const Error parse_err = parser.parse(p_source, p_path, false);
	if (parse_err == OK) {
		GDScriptAnalyzer analyzer(&parser);
		analyzer.analyze();
	}
	for (const GDScriptParser::ParserError &e : parser.get_errors()) {
		Dictionary item;
		item["message"] = e.message;
		item["line"] = e.start_line;
		item["column"] = e.start_column;
		item["end_line"] = e.end_line;
		item["end_column"] = e.end_column;
		errors.push_back(item);
	}
	// 只有 parser/analyzer 都没报错时才可能走到 compiler；compiler 的错误同样带行号，
	// 不能因为 errors[] 为空就把它漏掉。
	if (errors.is_empty() && parse_err == OK) {
		GDScriptCompiler compiler;
		Ref<GDScript> compiled;
		compiled.instantiate();
		const Error compile_err = compiler.compile(&parser, compiled.ptr(), false);
		if (compile_err != OK) {
			Dictionary item;
			const String message = compiler.get_error();
			item["message"] = message.is_empty() ? String("Compile error.") : message;
			item["line"] = compiler.get_error_line();
			item["column"] = compiler.get_error_column();
			item["end_line"] = compiler.get_error_line();
			item["end_column"] = compiler.get_error_column();
			item["stage"] = "compile";
			errors.push_back(item);
		}
	}
	return errors;
}
#endif

ToolOutcome _tool_script_check(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	const String input = args["path"];
	String reason;
	const String path = _normalize_script_path(input, reason, true);
	if (path.is_empty()) {
		return _path_failure(input, reason);
	}
	String text;
	int64_t bytes = 0;
	bool too_large = false;
	if (!_read_script_text(path, text, bytes, reason, too_large)) {
		Dictionary data;
		data["path"] = path;
		data["reason"] = reason;
		data["fix"] = too_large ? String::utf8("文件超过 4 MiB；拆小后再检查") : String::utf8("确认文件是 UTF-8 文本且可读");
		return ToolOutcome::failure(too_large ? rpc::ErrorCode::InvalidParams : rpc::ErrorCode::PreconditionFailed,
				vformat(String::utf8("读不到脚本：%s"), reason), data);
	}
	if (!ClassDB::can_instantiate(StringName("GDScript"))) {
		return ToolOutcome::failure(rpc::ErrorCode::Unsupported,
				String::utf8("这个构建没有可实例化的 GDScript（模块被裁掉了），无法做语法检查"));
	}
	Object *raw = ClassDB::instantiate(StringName("GDScript"));
	Script *script = Object::cast_to<Script>(raw);
	if (script == nullptr) {
		if (raw != nullptr) {
			memdelete(raw);
		}
		return ToolOutcome::failure(rpc::ErrorCode::InternalError,
				String::utf8("GDScript 实例不是 Script（引擎构建异常）"));
	}
	script->set_source_code(text);
	const Error err = script->reload(false);
	const bool valid = script->is_script_valid();
	memdelete(raw);

	Dictionary result;
	result["path"] = path;
	result["valid"] = valid;
	result["error_code"] = int(err);
	result["error_name"] = String(_gdscript_error_name(err));
	result["checked_bytes"] = bytes;
	result["lines"] = text.is_empty() ? 0 : text.count("\n") + 1;
#ifdef MODULE_GDSCRIPT_ENABLED
	const Array structured = _gdscript_error_array(text, path);
	result["structured_errors"] = true;
	result["errors"] = structured;
	result["error_count"] = structured.size();
#else
	result["structured_errors"] = false;
#endif
	if (!valid || err != OK) {
		result["detail"] = String::utf8("引擎解析/分析/编译失败；structured_errors=true 时逐条看 errors[]，否则看编辑器输出面板或引擎日志");
	}
	return ToolOutcome::success(result);
}


const ParamSpec kScriptCreateParams[] = {
	{ "path", "path", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"要创建的 GDScript 路径，必须是 res:// 下的 .gd 文件；不接受 user://、绝对路径、.. 穿越" },
	{ "content", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"完整的 GDScript 源文本（UTF-8，上限 4 MiB）；工具不解析语法，语法错误请用 script.test_run 验" },
	{ "overwrite", "bool", false, dv_bool(false), INT64_MIN, INT64_MAX, false, nullptr,
			"true = 已存在时整份覆盖（需要确认）；false（默认）= 已存在就回 conflict，让调用方明确选择" },
};

const ParamSpec kScriptPatchParams[] = {
	{ "path", "path", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"要修改的 GDScript 路径，必须是 res:// 下已存在的 .gd 文件" },
	{ "old", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"要被替换的原文片段（含空白与换行），必须非空；默认要求全文恰好匹配一次" },
	{ "new", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"替换后的文本；允许空串（等于删除这段原文）" },
	{ "replace_all", "bool", false, dv_bool(false), INT64_MIN, INT64_MAX, false, nullptr,
			"false（默认）= old 必须恰好出现一次，出现多次回 conflict；true = 替换全部出现" },
};

const ParamSpec kScriptTestRunParams[] = {
	{ "path", "path", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"要运行的 GDScript 路径，必须是 res:// 下的 .gd 文件；脚本需能被 new() 实例化并实现 func run() -> Variant" },
	{ "timeout_ms", "int", false, dv_int(kDefaultTimeoutMs), kMinTimeoutMs, kMaxTimeoutMs, false, nullptr,
			"执行预算（毫秒），默认 5000，范围 1..60000。注意：只在开始前校验，脚本一旦开始执行无法中断，真实耗时见返回的 ms" },
};

const ParamSpec kScriptEvalParams[] = {
	{ "expression", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"要计算的表达式（Expression 语法；支持算术/比较/布尔/下标/内建函数，不支持语句与自定义函数）" },
	{ "inputs", "object", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"可选的变量表：键是表达式里的变量名，值是变量值" },
};

const ParamSpec kScriptCheckParams[] = {
	{ "path", "path", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"要检查的 GDScript 路径，必须是 res:// 下已存在的 .gd 文件" },
};

const ToolDef kScriptTools[] = {
	{ "script.create", "script", "fs.write",
			"新建 res:// 下的 .gd 脚本；已存在时覆盖需确认",
			"T2", false, true, false, kScriptCreateParams, 3, &_tool_script_create },
	{ "script.check", "script", "script.read",
			"解析/分析一个 .gd 脚本（不执行），返回 ok/失败与引擎错误码；逐行错误在编辑器输出面板",
			"T1", false, false, false, kScriptCheckParams, 1, &_tool_script_check },
	{ "script.patch", "script", "fs.write",
			"按原文精确替换修改 .gd 脚本；默认要求唯一匹配",
			"T2", false, true, false, kScriptPatchParams, 4, &_tool_script_patch },
	{ "script.test_run", "script", "engine.script",
			"在引擎进程内跑 GDScript 测试脚本，返回 run() 结果与输出行",
			"T2", false, false, false, kScriptTestRunParams, 2, &_tool_script_test_run },
	{ "engine.script.eval", "engine", "engine.script",
			"只对表达式求值（不执行语句/脚本）。适合让 agent 算数值或拼字符串，必须确认",
			"T3", false, true, false, kScriptEvalParams, 2, &_tool_engine_script_eval },
};

} // namespace

void register_script_tools(ToolRegistry &r_registry) {
	for (const ToolDef &def : kScriptTools) {
		r_registry.add(def);
	}
}

} // namespace agenthost
