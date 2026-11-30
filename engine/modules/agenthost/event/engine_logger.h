#pragma once

// 日志旁听器（M4 补齐）：把引擎自己的日志变成 `log` 事件，推给订阅了它的 agent。
//
// 为什么需要它：
//   agent 出问题时的第一现场往往在引擎日志里——"资源导入失败"、"脚本解析错误"、
//   "某个 ERR_FAIL 触发"。这些既不是工具调用的回包，也没有任何信号可连；
//   在 event/ 之前，agent 唯一的办法是"猜"，或者等人去看控制台。
//
// 为什么不是"拦截"，只是"旁听"：
//   本类通过 ::OS::add_logger() 挂进 CompositeLogger 的链尾，**排在
//   StdLogger / RotatedFileLogger 之后**。也就是说：控制台照常打印、日志文件照常写，
//   我们只是多看一遍。任何"改输出、抢 stdout、覆盖日志行为"的做法都被排除——
//   一个会把用户控制台搞坏的调试设施，没人愿意开着。
//
// 生命周期（**这里与任务书的预设不同，务必读完再改**）：
//   任务书假设存在 `::OS::remove_logger(Logger *)` 配套。**4.8 里没有**：
//     * `core/os/os.h:395` 只有 `void add_logger(Logger *p_logger);`；
//     * `remove_logger` 只存在于脚本绑定层 `CoreBind::OS`（core/core_bind.h:319，
//       实现 core_bind.cpp:737），它只是从 `LoggerBind` 自己的列表里摘，而那个
//       `LoggerBind` 仍然挂在 `::OS` 的 CompositeLogger 上——对 C++ 模块不可用。
//     * `CompositeLogger::~CompositeLogger()`（core/io/logger.cpp:261-265）
//       会 `memdelete` **每一个** 注册进来的 logger。
//   结论：一旦 `add_logger` 成功，**所有权就转移给 CompositeLogger**，
//   我们自己 memdelete 它是双重释放；也永远摘不掉。
//
//   所以这里采用"所有权移交 + 只断流、不删除"：
//     create()  : memnew 一个，add_logger 进去，记进 s_instance；
//     destroy() : 只 set_sink(nullptr) + s_instance = nullptr，**不 memdelete**。
//                 之后任何 logv 在第一行就因为 sink 为空返回（成本是一次 load），
//                 而对象本身活到 OS 拆除 CompositeLogger 时被 memdelete——
//                 那时本模块早已 uninitialize，没人再碰它，是安全的。
//   **必须在 AgentHost 拆掉 EventHub 之前调用 destroy()**：sink 的 ctx 指向 EventHub
//   （或持有它指针的 AgentHost），断流晚一步就是 use-after-free。
//
// 三条硬约束（都是踩过才知道的）：
//   1. **防递归**：sink 里如果又打了一条日志（EventHub 内部、或引擎里别的东西），
//      会无限递归直到爆栈。用 thread_local 重入标志，重入的日志直接丢。
//   2. **限速**：日志可以在任何线程、任何频率产生（脚本死循环里每帧几百条）。
//      固定 20 条/秒，超出的记进 dropped，绝不让事件通道被日志淹没。
//   3. **不进 ClassDB、不碰 OS 其它行为**：不做 GDScript 绑定，不改 _stdout_enabled
//      之类的开关。纯旁听。

#include "core/io/logger.h"
#include "core/string/ustring.h"

#include <atomic>

namespace agenthost {

// 日志出站口。**刻意不用 EventHub 指针，也不定义纯虚基类**：
//   * 持裸 EventHub* 会把"logger 比 hub 活得久"这个事实藏进一个可能被忘记断开的指针里；
//   * 定义 `class LogSink { virtual ... }` 会逼 EventHub 多重继承（它已经是 Object），
//     而且 engine_logger.h 就得 include event_hub.h —— 反过来把日志层和事件层焊死。
// 用"函数指针 + 不透明 ctx"，与 dispatch 里 TransportStatsFn / UndoAvailabilityFn
// 的接法一致：这里的头文件只知道有个回调，不知道事件层存在。
typedef void (*AgentLogSinkFn)(void *p_ctx, const String &p_level, const String &p_text, bool p_truncated);

class AgentLogger : public Logger {
public:
	// 单条日志正文的字节上限（UTF-8）。512 而不是 4KB：
	// 一条 log 事件序列化后还要进 8MB 的帧预算，而日志的价值在"有",不在"全"；
	// 真正需要全文的用例应该去看日志文件，那是 RotatedFileLogger 的职责。
	static constexpr int kMaxTextBytes = 512;

	// 每秒最多外发多少条。20 是按"人读得过来的速率"定的：
	// 正常运行的引擎每秒远少于 1 条，只有出错刷屏时才需要限速。
	static constexpr int kMaxPerSecond = 20;

	// 安装 / 断流。见文件头的生命周期说明。
	// create() 幂等；OS 还没起来时什么都不做（返回后 is_active() 为 false）。
	static void create();
	static void destroy();

	static AgentLogger *get_singleton() { return s_instance; }
	static bool is_active() { return s_instance != nullptr; }

	// 注入出站口。set_sink(nullptr) = 断流（destroy 内部就是这么做的）。
	// 先写 ctx 再写 fn，读取端先读 fn 再读 ctx：保证"看到非空 fn 时 ctx 一定已就绪"。
	void set_sink(AgentLogSinkFn p_fn, void *p_ctx = nullptr);
	bool has_sink() const { return sink_fn_.load(std::memory_order_acquire) != nullptr; }

	// Logger 的唯一入口。**不 override log_error**：引擎默认实现（logger.cpp:55-77）
	// 会把它拆成"正文"与"   at: 函数 (文件:行)"两次 logf_error 调用，
	// 也就是一条错误会产生**两条** log 事件。这是刻意接受的代价——
	// 去 override 就得钉死 log_error 的完整签名（含 Vector<Ref<ScriptBacktrace>>），
	// 上游一改签名就是编不过；而多一条事件最多让人多看一眼。
	void logv(const char *p_format, va_list p_list, bool p_err) override _PRINTF_FORMAT_ATTRIBUTE_2_0;

	// 自检用：进到"投递阶段"（_emit）的次数，与其中被限速/重入丢掉的条数。
	// 注意：sink 为空时 logv 在第一行就返回，**不计入** attempts——那不是"试图投递"，
	// 是"本模块已经断流"。
	uint64_t get_attempts() const { return attempts_.load(std::memory_order_relaxed); }
	uint64_t get_dropped() const { return dropped_.load(std::memory_order_relaxed); }

	~AgentLogger() override {}

private:
	void _emit(const String &p_text, bool p_err);
	// 滑动窗口限速。允许返回 true 时才真的去截断与投递。
	bool _allow_one();

	static AgentLogger *s_instance;

	// 全部用原子量：logv 可能从任意线程被调用（引擎在多处从 worker 线程打印），
	// 而 sink 的注入/断开只在主线程。不加锁（日志路径不能引入调度点）。
	std::atomic<AgentLogSinkFn> sink_fn_{ nullptr };
	std::atomic<void *> sink_ctx_{ nullptr };

	std::atomic<uint64_t> window_start_msec_{ 0 };
	std::atomic<int> window_count_{ 0 };
	std::atomic<uint64_t> dropped_{ 0 };
	std::atomic<uint64_t> attempts_{ 0 };
};

} // namespace agenthost