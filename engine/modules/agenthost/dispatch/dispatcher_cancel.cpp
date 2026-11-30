/* 版权与许可头（与同目录其它 .cpp 一致，由构建系统统一处理） */

// $/cancel、$/progress 与协作式中断。
//
// 单独成文件的原因：这三条东西的失败模式与 RPC 主干不同——主干只有
// 成功/失败两档，而取消要分「还在队列里（能摘掉）」「已经在跑（摘不掉，
// 只能置中断标志）」「id 不存在（不属于本 peer / 已完成）」三档。混在
// dispatcher.cpp 里会把主干读成一棵长满分支的树。

#include "dispatcher.h"

#include "core/io/json.h"
#include "core/os/os.h"
#include "core/variant/array.h"

namespace agenthost {

// ---------------------------------------------------------------------------
Dispatcher::CallResult Dispatcher::_method_cancel(Session &r_session, const Dictionary &p_params) {
	CallResult cr;

	// params.id 必填。specs/protocol.toml [params] null_means_absent = true：
	// 显式写 null 与省略同义，一律按"没给"处理。
	const Variant *v_target = p_params.getptr("id");
	if (v_target == nullptr || v_target->get_type() == Variant::NIL) {
		cr.ok = false;
		cr.error = rpc::ErrorCode::InvalidParams;
		cr.message = String::utf8("缺少 id：$/cancel 必须指明要取消哪一条请求");
		cr.data["param"] = "id";
		return cr;
	}

	// 与 _check_frame 的 id 规则保持一致（String / Number / Null），并过同一个
	// 归一化函数：客户端发 {"id": 7} 到这里是 FLOAT 7.0，队列里存的也是客户端
	// 原始的 FLOAT，不归一化就永远匹配不上。
	const Variant::Type tt = v_target->get_type();
	if (tt != Variant::INT && tt != Variant::FLOAT && tt != Variant::STRING) {
		cr.ok = false;
		cr.error = rpc::ErrorCode::InvalidParams;
		cr.message = String::utf8("id 必须是字符串或数字");
		cr.data["param"] = "id";
		return cr;
	}
	const Variant target = normalize_json_integer(*v_target);

	// ---- 情形 2：正在执行 ----
	if (in_flight_active_ && in_flight_peer_ == r_session.peer_id && in_flight_id_ == target) {
		// M4 起"正在执行"也**可以**被影响：不能强行打断，但可以置一个标志，
		// 让工具在它自己的长循环里查到"该停了"，然后干净地返回。
		//
		// 这里必须诚实地分成两种结果，因为只有工具自己知道它查不查：
		//   - 它查了 → 会提前返回，客户端收到 -32004 cancelled（带部分结果）；
		//   - 它没查 → 照常跑完，客户端收到正常回包。
		// 所以回包里的 interruptible 说的是"这个请求所属的工具实现了中断"，
		// 而不是"我们已经强行停了它"。
		cancel_requested_.store(true, std::memory_order_relaxed);

		Dictionary r;
		r["canceled"] = false;
		r["reason"] = "already_running";
		// 置位成功 ≠ 立刻停下：真正的停止点由工具决定。
		r["interruptible"] = true;
		r["interrupt_requested"] = true;
		r["detail"] = vformat(String::utf8(
											"该请求正在同步执行，无法从外部强行打断；已置中断标志，"
											"实现了协作中断的工具会在下一个安全检查点返回 %d cancelled（带已完成的部分）。"
											"没有检查该标志的工具会照常跑完并正常回包。"),
				int(rpc::ErrorCode::Cancelled));
		cr.value = r;
		return cr;
	}

	// ---- 情形 1：还在队列里 ----
	for (int i = queue_head_; i < int(queue_.size()); i++) {
		const Queued &q = queue_[i];
		if (q.peer_id != r_session.peer_id) {
			continue; // 别的连接的同名 id 与本次请求无关（见上面"为什么必须校验 peer"）
		}
		if (!q.msg.has("id")) {
			continue; // 通知没有 id，不可能被"取消"
		}
		if (normalize_json_integer(q.msg["id"]) != target) {
			continue;
		}

		// remove_at 会让后面的元素整体前移，引用立刻失效——先把需要的值拷出来。
		// （Dictionary 是引用计数句柄，拷贝很便宜，不是深拷贝。）
		const int peer = q.peer_id;
		const Dictionary msg = q.msg;
		queue_.remove_at(i);

		// 入队时 on_message 做过 pending++，而这条请求永远不会进 _execute_inner，
		// 所以必须在**这里**把配额还回去，否则该 peer 的 pending 会永久泄漏，
		// 攒到 max_pending_requests_per_peer 之后它就一直收到 busy。
		Session &s = _session(peer);
		if (s.pending > 0) {
			s.pending--;
		}

		// 原请求必须收到一条终止响应，否则客户端会一直等它（docs/05 §6：
		// "被取消的请求最终回 -32004 cancelled"）。这条响应不经过 io/ 层——
		// io/ 只负责把 on_message 的**返回值**发出去，而被取消的那条请求早已
		// 返回空字典，所以这里直接经 sink 投递。
		if (sink_ != nullptr) {
			Dictionary data;
			data["effect"] = "not_executed"; // 工具一次都没跑：场景没有任何改动
			const Variant *pv = msg.getptr("params");
			if (pv != nullptr && pv->get_type() == Variant::DICTIONARY) {
				const Dictionary mp = *pv;
				if (mp.has("name")) {
					data["tool"] = mp["name"]; // 方便客户端把这条取消对上是哪个工具
				}
			}
			sink_->send_text(peer, JSON::stringify(_error(target, rpc::ErrorCode::Cancelled, String(), data)));
		}

		Dictionary r;
		r["canceled"] = true;
		r["id"] = target;
		r["effect"] = "not_executed";
		cr.value = r;
		return cr;
	}

	// ---- 情形 3：找不到 ----
	// 已经回过包（正常完成 / 出错 / 已被取消过一次）都落到这里。规范里"已完成则
	// 不生效"，所以这不是错误，只是一次没有效果的请求。
	Dictionary r;
	r["canceled"] = false;
	r["reason"] = "not_found";
	r["detail"] = String::utf8("该 id 的请求已经执行完、已被取消，或从未存在");
	cr.value = r;
	return cr;
}

// ---------------------------------------------------------------------------
// $/progress（服务端 → 客户端）
// ---------------------------------------------------------------------------

void Dispatcher::_send_progress(int p_peer_id, const Variant &p_request_id, int p_done, int p_total, const char *p_phase) {
	// 内联模式（模板构建/单测）没有"另一侧"，通知无处可投：静默丢弃。
	// 这不算撒谎：进度本来就是尽力而为的通知，谁也没订阅它。
	if (sink_ == nullptr) {
		return;
	}

	// 形状按 specs/protocol.toml 的 params = ["id", "done", "total", "phase"]：
	// 扁平字段，不是嵌套的 {"progress": {...}}（spec 与 docs/05 §6 的示例都是扁平的）。
	// 说明：docs/05 §6 的示例把第三字段写成 "note"，spec 写 "phase"——以 spec 为准。
	Dictionary params;
	params["id"] = p_request_id;
	params["done"] = p_done;
	if (p_total > 0) {
		// 总量未知（场景树遍历事先不知道有多少节点）时整键省略 total，
		// 而不是填 0 或 -1：填 0 会让客户端算出 done/total = ∞ 的进度条。
		params["total"] = p_total;
	}
	if (p_phase != nullptr && p_phase[0] != '\0') {
		params["phase"] = String::utf8(p_phase);
	}

	Dictionary note;
	note["jsonrpc"] = String::utf8(rpc::kWireVersion);
	note["method"] = String::utf8(rpc::kMethodProgress);
	note["params"] = params;
	// 通知帧**不带 id**（JSON-RPC 2.0 §4.1）。带上 id 会被当成一条响应：客户端会
	// 去匹配一个"它自己没发过的请求"，而这条请求真正的响应稍后才到，两个同 id 的
	// 帧会互相打架（严格的客户端会直接判定协议违规并断开）。
	sink_->send_text(p_peer_id, JSON::stringify(note));
}

void Dispatcher::_progress_trampoline(void *p_ctx, int p_done, int p_total, const char *p_phase) {
	ProgressRoute *route = static_cast<ProgressRoute *>(p_ctx);
	if (route == nullptr || route->dispatcher == nullptr) {
		return;
	}
	route->dispatcher->_send_progress(route->peer_id, route->request_id, p_done, p_total, p_phase);
}

// ---------------------------------------------------------------------------
// 中断信号
// ---------------------------------------------------------------------------

bool Dispatcher::_cancel_trampoline(void *p_ctx) {
	CancelCtx *ctx = static_cast<CancelCtx *>(p_ctx);
	if (ctx == nullptr || ctx->dispatcher == nullptr) {
		return false;
	}

	// 两个条件任一成立就算"该停了"。
	// 顺序上先查标志再查时钟：标志是一个 relaxed 原子读（~1ns），
	// 时钟是 vDSO 调用（~20ns），长循环里每 64 个元素问一次也才 0.3ns/元素。
	if (ctx->dispatcher->cancel_requested_.load(std::memory_order_relaxed)) {
		return true;
	}
	if (ctx->deadline_us != 0 && OS::get_singleton()->get_ticks_usec() >= ctx->deadline_us) {
		return true;
	}
	return false;
}

} // namespace agenthost
