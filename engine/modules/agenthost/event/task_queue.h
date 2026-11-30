#pragma once

// 异步任务队列（M4 的最后一块）：给 task.progress / task.finished 两条事件
// 一个**真实存在的采集源**。
//
// 为什么需要它：这两条事件早就写在 specs/protocol.toml 里，但在此之前
// "没有异步任务队列、所有工具都是同步执行的"，event_hub 只能对它们返回
// SOURCE_FAILED，并让 agent.subscribe 回包的 unavailable 里出现它们。
// 那种状态是诚实的（比谎称可用好），但也是**未兑现的契约**：spec 里有、
// 实现里永远不发。这里把那条契约兑现，而不是继续挂着一个永不到来的事件。
//
// 为什么是"帧切片"而不是"起工作线程"：
//   本模块能做的事几乎全部要碰场景树/编辑器单例（Node*、EditorFileSystem、
//   撤销栈），这些对象只有主线程能安全访问（event_hub.h 开头那段线程模型
//   注释同样适用）。所以"异步"在这里的含义是**不阻塞单次调用的返回**：
//   调用立刻拿到 task_id，活被切成小片，每帧在预算内推进一片。
//   线程方案要先证明"这件事不在主线程也能做"，而现实里没有这样的事可做。
//
// 线程模型：只属于主线程（tick 由 AgentHost::_on_process_frame 驱动）。
// 不加锁——加了也挡不住主线程对象被别处改，只会让人误以为线程安全。
//
// 生命周期：由 AgentHost 唯一持有（裸指针 + new/delete，不是 Object，
// 不需要 ClassDB 绑定，也不需要引用计数）。

#include "core/os/os.h"
#include "core/string/ustring.h"
#include "core/templates/local_vector.h"
#include "core/variant/dictionary.h"

namespace agenthost {

class EventHub;

// 一步的返回值：
//   * 在 r_error 里写东西  → 任务失败，队列发 task.finished{ok:false} 并丢弃该任务；
//   * 返回 true            → 这一片做完了，还有下一片；
//   * 返回 false 且无错误  → 整个任务完成（这一片就是最后一片）。
// p_index 是**从 0 开始的片号**，由队列维护，任务实现不要自己数。
using TaskStepFn = bool (*)(void *p_user, int p_index, String &r_error);

// 任务状态由队列持有并负责释放。
//
// 为什么不让提交方自己管：任务是被**推迟**执行的，提交方（一次 tools.call）
// 在返回时就已经走完了它的栈帧，活着的只有这份状态。让提交方在某个回调里
// "记得释放"等于把生命周期赌在"任务一定会跑完"上——队列满、任务失败、
// 引擎退出都会打破这个假设。所以所有权在这里随任务走。
using TaskUserFreeFn = void (*)(void *p_user);

class TaskQueue {
public:
	// 同时存在的任务上限。8 是"够几个大操作并行推进、又不至于让每帧预算
	// 被摊薄到谁都推不动"的量级：每帧预算 4000us 摊到 8 个任务上还有 500us/个。
	static constexpr int kMaxTasks = 8;

	// 每帧最多花在推进任务上的时间（微秒）。与 [quotas] main_thread_budget_us_per_frame
	// 同量级：任务推进不能把 agent 自己的响应预算吃光，否则"异步"变成了
	// "拖慢所有同步调用"。
	static constexpr int64_t kFrameBudgetUsec = 2000;

	explicit TaskQueue(EventHub *p_hub);
	~TaskQueue();

	TaskQueue(const TaskQueue &) = delete;
	TaskQueue &operator=(const TaskQueue &) = delete;

	// 提交一个任务。成功返回 task_id（形如 "t1"），失败返回空串并在 r_error 里说明。
	//
	// p_total 是**片数**（不是元素数）：任务实现自己决定"一片多少元素"。
	// 之所以不按元素数报，是因为 progress 事件的 done/total 要与真实的
	// 主线程推进节奏一致——元素级进度会让 1000 个元素的任务在 3 帧里冲完，
	// 而实际上每帧只该推进 2000us 那么多。
	// p_free 可以为空（状态是静态/内嵌时）。非空时队列在任务结束、失败或
	// 自身析构时恰好调用一次。
	String submit(const String &p_kind, int p_total, TaskStepFn p_step, void *p_user, String &r_error,
			TaskUserFreeFn p_free = nullptr);

	// 提交一个"等 N 个进程帧"的任务：不切片、不做活，只在**每次真正过去一帧**
	// 之后把 done 加一。给 runtime.step 用——同步工具没法在主线程的一帧里等
	// N 帧（那等于卡死主线程），只能把"等"本身变成异步任务。
	//
	// 与 submit 的区别：submit 的 step 每被调用一次就记一片，队列一帧内可以
	// 连推多片；这里必须**一帧只记一次**，否则 5 帧的任务会在同一帧里假装
	// 完成。判定依据是 Engine::get_process_frames() 真的前进了。
	String submit_frames(const String &p_kind, int p_frames, String &r_error);

	// 主线程每帧一次。按 kFrameBudgetUsec 推进，失败/完成时发 task.finished。
	void tick();

	// 当前在跑的任务数（agent.stats 的 tasks.inflight 用它）。
	int active_count() const { return int(tasks_.size()); }

	// 自检用。键：active / submitted / finished / failed / next_id / budget_usec
	Dictionary get_stats() const;

	bool has_pending() const { return !tasks_.is_empty(); }

private:
	struct Task {
		String id;
		String kind;
		int total = 0;
		int done = 0;
		TaskStepFn step = nullptr;
		void *user = nullptr;
		TaskUserFreeFn free_user = nullptr;
		// true = 帧门控任务（submit_frames）：step 为空，done 只在进程帧号
		// 真正前进时加一；last_frame 是上一次记账时的帧号。
		bool frame_gated = false;
		uint64_t last_frame = 0;
		uint64_t started_usec = 0;
	};

	void _finish(const Task &p_task, bool p_ok, const String &p_error);
	void _release(Task &r_task);
	void _emit_progress(const Task &p_task);

	EventHub *hub_ = nullptr;

	LocalVector<Task> tasks_;

	uint64_t next_id_ = 1;
	uint64_t submitted_total_ = 0;
	uint64_t finished_total_ = 0;
	uint64_t failed_total_ = 0;
};

} // namespace agenthost