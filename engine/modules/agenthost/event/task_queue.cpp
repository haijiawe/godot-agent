#include "event/task_queue.h"

#include "core/config/engine.h"

#include "event/event_hub.h"
#include "protocol/errors.gen.h"

namespace agenthost {

TaskQueue::TaskQueue(EventHub *p_hub) :
		hub_(p_hub) {
}

TaskQueue::~TaskQueue() {
	// 析构时还在跑的任务直接丢弃：它们往往持有指向场景/编辑器的指针，
	// 而本对象总是在 AgentHost 析构里被删——那时编辑器单例的寿命状态不确定。
	// 不在这里发 task.finished：出站口（ws）在 AgentHost 析构里已经先关了，
	// 发也只会在队列里待到没人取。丢掉的条数在 get_stats 里能看出来
	// （submitted - finished - failed > 0）。
	for (Task &t : tasks_) {
		_release(t);
	}
	tasks_.clear();
}

void TaskQueue::_release(Task &r_task) {
	// 只释放一次，并把指针清掉：任务被 remove_at 搬走后若还有人调 _release，
	// 二次释放是这里最容易犯的错。
	if (r_task.free_user != nullptr && r_task.user != nullptr) {
		r_task.free_user(r_task.user);
	}
	r_task.user = nullptr;
	r_task.free_user = nullptr;
}

String TaskQueue::submit(const String &p_kind, int p_total, TaskStepFn p_step, void *p_user, String &r_error,
		TaskUserFreeFn p_free) {
	if (p_step == nullptr) {
		r_error = String::utf8("任务没有步骤函数");
		return String();
	}
	if (p_total < 1) {
		// 0 片的任务不是"立刻完成"，而是"提交方算错了片数"。
		// 静默接受会让调用方拿到一个永远不会有 task.finished 的 task_id。
		r_error = String::utf8("任务的片数必须 >= 1");
		return String();
	}
	if (int(tasks_.size()) >= kMaxTasks) {
		r_error = vformat(String::utf8("当前已有 %d 个任务在跑（上限 %d），请等它们结束"), int(tasks_.size()), kMaxTasks);
		return String();
	}

	Task task;
	task.id = vformat("t%d", int(next_id_++));
	task.kind = p_kind;
	task.total = p_total;
	task.done = 0;
	task.step = p_step;
	task.user = p_user;
	task.free_user = p_free;
	task.started_usec = OS::get_singleton()->get_ticks_usec();
	tasks_.push_back(task);
	submitted_total_++;

	// 首帧之前先发一条 done=0 的 progress：调用方拿到 task_id 之后可能立刻
	// 等不到任何事件就超时退出，这条让它确认"任务真的被接收了"。
	// 也正因为如此，"收到 done=0" 不等于"已经干了一点活"。
	Task &stored = tasks_[tasks_.size() - 1];
	_emit_progress(stored);

	return stored.id;
}

String TaskQueue::submit_frames(const String &p_kind, int p_frames, String &r_error) {
	if (p_frames < 1) {
		r_error = String::utf8("等帧任务的帧数必须 >= 1");
		return String();
	}
	if (int(tasks_.size()) >= kMaxTasks) {
		r_error = vformat(String::utf8("当前已有 %d 个任务在跑（上限 %d），请等它们结束"), int(tasks_.size()), kMaxTasks);
		return String();
	}
	const Engine *engine = Engine::get_singleton();
	if (engine == nullptr) {
		r_error = String::utf8("Engine 单例不可用，无法建立帧门控任务");
		return String();
	}

	Task task;
	task.id = vformat("t%d", int(next_id_++));
	task.kind = p_kind;
	task.total = p_frames;
	task.done = 0;
	task.step = nullptr;
	task.user = nullptr;
	task.free_user = nullptr;
	task.frame_gated = true;
	task.last_frame = uint64_t(engine->get_process_frames());
	task.started_usec = OS::get_singleton()->get_ticks_usec();
	tasks_.push_back(task);
	submitted_total_++;

	Task &stored = tasks_[tasks_.size() - 1];
	_emit_progress(stored);
	return stored.id;
}

void TaskQueue::tick() {
	if (tasks_.is_empty()) {
		return;
	}

	const uint64_t t_begin = OS::get_singleton()->get_ticks_usec();

	// 从前往后、每个任务推一片：这样多个任务能"轮流"前进，而不是先到的
	// 独占所有帧预算直到跑完（后者会让第二个任务看起来像卡住了）。
	int i = 0;
	while (i < int(tasks_.size())) {
		Task &task = tasks_[i];

		// 帧门控任务：只有进程帧号真的前进了才记账。同一帧里 tick 被调多次
		// （或队列在同一帧里又轮到这个任务）时什么都不做，否则 5 帧的任务
		// 会在第一帧里被数完——那正是 runtime.step 必须避免的假完成。
		if (task.frame_gated) {
			const Engine *engine = Engine::get_singleton();
			const uint64_t frame = engine != nullptr ? uint64_t(engine->get_process_frames()) : 0;
			if (frame <= task.last_frame) {
				i++;
				continue;
			}
			task.last_frame = frame;
			task.done++;
			if (task.done >= task.total) {
				task.done = task.total;
				finished_total_++;
				_emit_progress(task);
				_finish(task, true, String());
				_release(task);
				tasks_.remove_at(i);
				continue;
			}
			_emit_progress(task);
			i++;
			continue;
		}

		String error;
		const bool more = task.step(task.user, task.done, error);

		if (!error.is_empty()) {
			// 失败：整个任务作废（不做"跳到下一片继续"——那等于把错误当成瞬态，
			// 而这里的错误几乎都是"文件没了""编辑器文件系统没就绪"这类持久状态）。
			failed_total_++;
			_finish(task, false, error);
			_release(task);
			tasks_.remove_at(i);
			continue;
		}

		task.done++;
		if (!more || task.done >= task.total) {
			// 片数用尽也算完成：步骤函数说"还有"但已经超出声明片数时，
			// 相信 declared total（调用方给的契约），不发多余的 progress。
			task.done = task.total;
			finished_total_++;
			_emit_progress(task);
			_finish(task, true, String());
			_release(task);
			tasks_.remove_at(i);
			continue;
		}

		_emit_progress(task);
		i++;

		const uint64_t elapsed = OS::get_singleton()->get_ticks_usec() - t_begin;
		if (int64_t(elapsed) >= kFrameBudgetUsec) {
			// 预算用完：剩下的任务留到下一帧。这是"异步"与"不卡帧"的唯一边界，
			// 也是为什么单片不能太大——单片超预算时这一帧一定会超。
			break;
		}
	}
}

void TaskQueue::_emit_progress(const Task &p_task) {
	if (hub_ == nullptr) {
		return;
	}
	Dictionary data;
	data["id"] = p_task.id;
	data["done"] = p_task.done;
	data["total"] = p_task.total;
	// phase 用任务种类名，不另造一套词表：agent 已经知道 kind 是什么意思
	// （它就是从返回值的 kind / 工具名里看到的），再造一份会漂移。
	data["phase"] = p_task.kind;
	hub_->emit_event(StringName(rpc::kEventTaskProgress), data);
}

void TaskQueue::_finish(const Task &p_task, bool p_ok, const String &p_error) {
	if (hub_ == nullptr) {
		return;
	}
	Dictionary data;
	data["id"] = p_task.id;
	data["ok"] = p_ok;
	// error 只在失败时出现：恒为空的字符串会让 agent 以为"有错误信息但没填"。
	if (!p_error.is_empty()) {
		data["error"] = p_error;
	}
	const uint64_t usec = OS::get_singleton()->get_ticks_usec() - p_task.started_usec;
	data["ms"] = double(usec) / 1000.0;
	hub_->emit_event(StringName(rpc::kEventTaskFinished), data);
}

Dictionary TaskQueue::get_stats() const {
	Dictionary r;
	r["active"] = int(tasks_.size());
	r["submitted"] = int64_t(submitted_total_);
	r["finished"] = int64_t(finished_total_);
	r["failed"] = int64_t(failed_total_);
	r["next_id"] = int64_t(next_id_);
	r["budget_usec"] = int64_t(kFrameBudgetUsec);
	r["max_tasks"] = kMaxTasks;

	// 在跑的任务清单（只给 id/kind/done/total）：出问题时第一个要问的是
	// "谁还卡在那儿"，而这个答案在事件流里已经流过去了、翻不回来。
	Array active;
	for (const Task &t : tasks_) {
		Dictionary item;
		item["id"] = t.id;
		item["kind"] = t.kind;
		item["done"] = t.done;
		item["total"] = t.total;
		active.push_back(item);
	}
	r["items"] = active;
	return r;
}

} // namespace agenthost