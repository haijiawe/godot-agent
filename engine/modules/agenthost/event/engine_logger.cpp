#include "engine_logger.h"

#include "core/os/memory.h"
#include "core/os/os.h"

namespace agenthost {

AgentLogger *AgentLogger::s_instance = nullptr;

namespace {

// 按 UTF-8 边界截断到 kMaxTextBytes 字节之内。
//
// 为什么要按字节而不是按字符：帧预算与协议里的长度上限都是字节。
// 为什么必须检查边界：Godot 内部是 UTF-32 的 String，转成 UTF-8 后一个汉字 3 字节，
// 直接从第 512 个字节砍下去有 2/3 的概率砍在多字节字符中间，
// 客户端拿到的是**非法 UTF-8**——JSON 解析直接失败，整条事件丢掉，
// 比截断更糟。这里用标准做法：如果被砍位置是续字节（10xxxxxx），就往前退到首字节之后。
String _truncate_utf8(const String &p_text, bool &r_truncated) {
	r_truncated = false;

	const CharString utf8 = p_text.utf8();
	const int length = utf8.length();
	if (length <= AgentLogger::kMaxTextBytes) {
		return p_text; // 绝大多数日志走这条：不重新构造字符串
	}

	const char *buffer = utf8.get_data();
	int cut = AgentLogger::kMaxTextBytes;
	while (cut > 0 && (static_cast<unsigned char>(buffer[cut]) & 0xC0) == 0x80) {
		cut--;
	}

	r_truncated = true;
	return String::utf8(buffer, cut);
}

// 把 printf 风格的可变参数格式化成 String。
//
// **为什么不是 vformat**：core 里只有
//   `template <typename... VarArgs> String vformat(const String &, VarArgs...)`
// （core/variant/variant.h:922），**没有 va_list 重载**。把 va_list 直接传进去会被
// 当成一个普通实参去构造 Variant，格式化结果是空的或乱码——这正是早期版本
// 日志事件 text 恒为空字符串的原因（探针实测 4 条 log 事件全是 {"text": ""}）。
//
// 上游 RotatedFileLogger::logv（core/io/logger.cpp:178-211）的做法就是 vsnprintf：
// 先试 512 字节栈缓冲，超长再按返回长度分配堆缓冲重来一次。va_copy 是必须的，
// 因为 vsnprintf 会消耗 va_list，而超长时要用同一份参数再格式化一遍。
String _format_printf(const char *p_format, va_list p_list) {
	const int static_buf_size = 512;
	char static_buf[static_buf_size];
	char *buf = static_buf;

	va_list list_copy;
	va_copy(list_copy, p_list);
	const int len = vsnprintf(buf, static_buf_size, p_format, p_list);
	if (len < 0) {
		// 格式化失败（非法格式串/编码问题）：宁可丢这条日志，也不要发一条空事件
		// ——空 text 的 log 事件对 agent 是纯噪声。
		va_end(list_copy);
		return String();
	}

	if (len >= static_buf_size) {
		buf = static_cast<char *>(Memory::alloc_static(len + 1));
		vsnprintf(buf, len + 1, p_format, list_copy);
	}
	va_end(list_copy);

	// 长度按 vsnprintf 的返回值的字节数取：堆路径下 buf 已完整；
	// 栈路径下 len < static_buf_size，一定装得下（含结尾 0）。
	String text = String::utf8(buf, len);

	if (len >= static_buf_size) {
		Memory::free_static(buf);
	}

	// 引擎日志正文普遍以 "\n" 结尾（logf_error("%s: %s\n", ...)）。
	// 事件里带着换行符会让客户端每行多一个空行，而且 JSON 里还多一个转义；
	// 只去掉**结尾**的换行，不 strip 前导空格 —— "   at: func (file:line)" 前的
	// 三个空格是上游有意对齐的，去掉就毁了可读性。
	while (text.ends_with("\n")) {
		text = text.substr(0, text.length() - 1);
	}
	return text;
}

// 重入标志。thread_local 而不是成员变量：
// 递归只可能发生在**同一条调用栈**上（我们的 sink 里又打了一条日志），
// 用全局标志会把"另一个线程正常打日志"也一起误杀。
// 用 thread_local 的开销是一次 TLS 访问，比任何锁都便宜。
thread_local bool t_in_log = false;

} // namespace

void AgentLogger::create() {
	if (s_instance != nullptr) {
		return; // 幂等：重复调用不产生第二个 logger
	}

	OS *os = OS::get_singleton();
	if (os == nullptr) {
		// OS 还没起来（理论上不会：AgentHost 在 SCENE 级初始化，
		// 那时 OS 早已存在）。宁可静默失败也不要在没有 OS 的情况下 memnew 一个
		// 永远挂不上去的对象——它会在退出时变成一条泄漏。
		return;
	}

	AgentLogger *logger = memnew(AgentLogger);
	// 所有权从这里开始归 CompositeLogger（见头文件）。**不要再 memdelete 它**。
	os->add_logger(logger);
	s_instance = logger;
}

void AgentLogger::destroy() {
	AgentLogger *logger = s_instance;
	if (logger == nullptr) {
		return; // 没装过（或已经断流）：幂等
	}

	// 先断流，再清指针。顺序反了会给"另一个线程此刻正在 logv"留一个窗口：
	// 它可能在 s_instance 已经变 null 之后仍然拿着非空 sink 去调 EventHub。
	logger->set_sink(nullptr, nullptr);
	s_instance = nullptr;

	// **刻意不 memdelete**：所有权在 CompositeLogger，它会在 OS 拆除时
	// memdelete 每一个注册的 logger（core/io/logger.cpp:261-265）。
	// 这里多删一次就是双重释放；而 `::OS` 没有 remove_logger 可用（见头文件）。
}

void AgentLogger::set_sink(AgentLogSinkFn p_fn, void *p_ctx) {
	// 先 ctx 后 fn（release）：读取端以"fn 非空"为总闸，
	// 保证任何看到非空 fn 的线程读到的 ctx 一定已经写好。
	sink_ctx_.store(p_ctx, std::memory_order_release);
	sink_fn_.store(p_fn, std::memory_order_release);

	// 断流时顺带把窗口清零：下次重新装上（理论上没有这条路，但代价是 0）
	// 不应该继承上一轮的限速状态。
	if (p_fn == nullptr) {
		window_count_.store(0, std::memory_order_relaxed);
		window_start_msec_.store(0, std::memory_order_relaxed);
	}
}

bool AgentLogger::_allow_one() {
	OS *os = OS::get_singleton();
	if (os == nullptr) {
		return false;
	}

	const uint64_t now = os->get_ticks_msec();
	const uint64_t start = window_start_msec_.load(std::memory_order_relaxed);

	// `now < start` 防的是计时源异常（get_ticks_msec 理论上单调，但换实现/平台时
	// 出现倒退会让窗口永远不重置，等于把日志永久关掉）。遇到就当作窗口过期。
	if (start == 0 || now < start || now - start >= 1000) {
		window_start_msec_.store(now, std::memory_order_relaxed);
		window_count_.store(0, std::memory_order_relaxed);
	}

	// fetch_add 的返回值是**加之前**的值，所以 used = old + 1。
	// 多线程同时进来时计数会略微超发（竞争窗口内两个线程各自看到旧值），
	// 但上限只是"防刷屏"，超发一两条没有任何实际影响，
	// 不值得为它引入一把锁（日志路径不能有调度点）。
	const int used = window_count_.fetch_add(1, std::memory_order_relaxed) + 1;
	if (used > kMaxPerSecond) {
		dropped_.fetch_add(1, std::memory_order_relaxed);
		return false;
	}
	return true;
}

void AgentLogger::_emit(const String &p_text, bool p_err) {
	attempts_.fetch_add(1, std::memory_order_relaxed);

	if (!_allow_one()) {
		return; // 限速挡下：记账已做，正文连截断都不必做
	}

	// 先截断再取 sink：截断是纯本地开销，而 sink 之后接的是事件队列。
	bool truncated = false;
	const String text = _truncate_utf8(p_text, truncated);

	const AgentLogSinkFn fn = sink_fn_.load(std::memory_order_acquire);
	if (fn == nullptr) {
		return; // 已经被 destroy() 断流
	}
	void *ctx = sink_ctx_.load(std::memory_order_acquire);

	// level 只分两档：specs/protocol.toml 的 log 事件 fields = ["level","source","text"]，
	// 而引擎的 ErrorType 有四档（ERROR/WARNING/SCRIPT/SHADER）。
	// 区分四档需要在 log_error 里拿 p_type，但那要 override 上游签名（见头文件），
	// 代价不值得：agent 关心的是"这是不是一条出错的日志"，细节在 text 里。
	fn(ctx, p_err ? String("error") : String("info"), text, truncated);
}

void AgentLogger::logv(const char *p_format, va_list p_list, bool p_err) {
	if (p_format == nullptr) {
		return;
	}

	// 快路径：断流状态下连 vsnprintf 都不做。
	// 这一条很重要——OS 会在很长时间里持续把日志喂给我们（从 create 到 destroy
	// 之间的一切），而 destroy 之后进程通常还会跑一段收尾流程。
	if (sink_fn_.load(std::memory_order_acquire) == nullptr) {
		return;
	}

	if (t_in_log) {
		// 重入：sink 里又打了一条日志。直接丢，且**不打任何警告**——
		// 在这里打警告就是递归本身。
		dropped_.fetch_add(1, std::memory_order_relaxed);
		return;
	}

	// 这里就置位（而不是在调用 sink 之前）：vsnprintf 本身如果因为格式化参数
	// 与格式串不匹配而触发引擎内部 ERR_FAIL，那条错误会再次进入 logv。
	t_in_log = true;

	// 这里拿到的是 CompositeLogger::logv（core/io/logger.cpp:239-244）为每个
	// logger 各自 va_copy 出来的一份副本，可以放心交给 vsnprintf 消耗。
	const String text = _format_printf(p_format, p_list);
	if (!text.is_empty()) {
		_emit(text, p_err);
	}

	t_in_log = false;
}

} // namespace agenthost