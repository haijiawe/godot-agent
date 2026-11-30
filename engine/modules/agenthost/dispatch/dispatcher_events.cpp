#include "dispatcher.h"

#include "core/variant/array.h"

#include "event/event_hub.h"

// 本文件只放**事件订阅**那几条方法（agent.subscribe / agent.unsubscribe 与它们
// 共用的校验/回包 helper）。拆出来的理由不是行数好看，而是这三件事的失败模式
// 与 RPC 语义完全不同：
//
//   * 订阅是"登记意愿"，不搬数据——采集、同帧合并、限流、投递全在 event/EventHub。
//   * 它的错误分类有三档（名字不认识 / 订阅了但没有采集源 / 参数硬错误），
//     而 RPC 主干方法只有"成功 / 失败"两档。
//   * 它必须能被删掉而不影响主干：hub_ 没注入时整块退化成 -32009。
//
// 主干（握手、路由、tools.*、$/cancel、$/progress）留在 dispatcher.cpp。

namespace agenthost {

// ---------------------------------------------------------------------------
// 事件订阅（M4）：只登记意愿，不搬数据（采集/合并/限流/投递全在 event/EventHub）。
// 回包如实区分"已订阅 / 订阅了但本进程没有采集源 / 名字不认识"：agent 拿到
// unavailable 就不该干等那条通知，而不是把超时当成"引擎卡住"。
//
// unavailable 的判据是 EventHub::has_source()，所以这段代码**不需要为新增事件改动**：
// engine.ready / engine.shutting_down / log 把自己的源在 event_hub.cpp 的
// _source_state() 里报成 OK 之后，它们就自动从 unavailable 里消失了；
// 现在 specs 里的 9 条事件全部有源，unavailable 正常为空（task.* 由
// event/TaskQueue 提供，见 event/README.md）。
// ---------------------------------------------------------------------------

bool Dispatcher::_prepare_event_call(const Dictionary &p_params, Vector<String> &r_names, Vector<String> &r_invalid,
		int &r_min_interval_ms, CallResult &r_error) const {
	// 没注入中枢时保持 M1 行为（-32009）：假装成功会让 agent 以为订阅生效了，
	// 然后永远等不到通知，比直接报不支持更难排查。
	if (hub_ == nullptr) {
		r_error.ok = false;
		r_error.error = rpc::ErrorCode::Unsupported;
		r_error.message = String::utf8("事件中枢未注入：本进程的 agent.subscribe/unsubscribe 不可用");
		r_error.data["milestone"] = "M4";
		return false;
	}

	// null_means_absent（specs/protocol.toml）：显式 null 与省略同义。events 是这条
	// 方法的全部内容，所以缺失/类型错都算**硬**错误（元素级错误只进 ignored）。
	const Variant *v_events = p_params.getptr("events");
	if (v_events == nullptr || v_events->get_type() != Variant::ARRAY) {
		r_error.ok = false;
		r_error.error = rpc::ErrorCode::InvalidParams;
		r_error.message = String::utf8("events 必填，且必须是字符串数组");
		r_error.data["param"] = "events";
		return false;
	}

	const Array events = *v_events;
	HashSet<String> seen;
	for (int i = 0; i < int(events.size()); i++) {
		const Variant &item = events[i];
		if (item.get_type() != Variant::STRING && item.get_type() != Variant::STRING_NAME) {
			// 元素类型错不等于整条错：一个坏元素不该让另外 8 个正确名字一起作废。
			r_invalid.push_back(vformat(String::utf8("<非字符串元素 #%d>"), i));
			continue;
		}
		const String name = String(item);
		// 必须挡住未声明的名字：不挡的话 hub 照收，客户端却永远收不到该事件
		//（采集端只发 protocol.toml 里的 9 个真名），只能靠超时猜自己拼错了。
		if (!EventHub::is_known_event(name)) {
			r_invalid.push_back(name);
			continue;
		}
		if (!seen.has(name)) {
			seen.insert(name);
			r_names.push_back(name); // 去重：重复列同一个名字不该让订阅者计数涨两次
		}
	}

	r_min_interval_ms = 0;
	const Variant *v_interval = p_params.getptr("min_interval_ms");
	if (v_interval != nullptr && v_interval->get_type() != Variant::NIL) {
		const Variant::Type tt = v_interval->get_type();
		if (tt != Variant::INT && tt != Variant::FLOAT) {
			r_error.ok = false;
			r_error.error = rpc::ErrorCode::InvalidParams;
			r_error.message = String::utf8("min_interval_ms 必须是数字");
			r_error.data["param"] = "min_interval_ms";
			return false;
		}
		// 负数按 0（不限流）处理而不是报错："我不想要限流"很容易写成 -1。
		// 这里先夹到 hub 的上限，好让回包里的 min_interval_ms 就是**实际生效**的值。
		r_min_interval_ms = CLAMP(int(*v_interval), 0, EventHub::kMaxMinIntervalMs);
	}
	return true;
}

Dictionary Dispatcher::_event_reply(const Vector<String> &p_names, const Vector<String> &p_invalid,
		bool p_mark_sources, int p_min_interval_ms, bool p_with_interval) const {
	Array subscribed;
	Array unavailable;
	Array ignored;
	for (int i = 0; i < int(p_names.size()); i++) {
		subscribed.push_back(p_names[i]);
		// 订阅成功但本进程没有采集源 → 这条通知永远不会来。不拒绝订阅，是因为源是
		// **惰性安装**的（AgentHost 比编辑器先构造），现在没有不代表 250ms 后没有；
		// 拒绝只会逼客户端反复重试。当前 9 条事件都有源，这一档正常不会被触发。
		if (p_mark_sources && !hub_->has_source(StringName(p_names[i]))) {
			unavailable.push_back(p_names[i]);
		}
	}
	for (int i = 0; i < int(p_invalid.size()); i++) {
		ignored.push_back(p_invalid[i]);
	}

	// unavailable / ignored / min_interval_ms 三个键 spec 里没有，按"只加不改"补：
	// unavailable = 订阅了但这辈子不会来；ignored = 名字不认识；min_interval_ms = 实际生效值。
	Dictionary r;
	r["subscribed"] = subscribed;
	if (p_mark_sources) {
		r["unavailable"] = unavailable;
	}
	r["ignored"] = ignored;
	if (p_with_interval) {
		r["min_interval_ms"] = p_min_interval_ms;
	}
	return r;
}

Dispatcher::CallResult Dispatcher::_method_agent_subscribe(Session &r_session, const Dictionary &p_params) {
	CallResult cr;
	Vector<String> names;
	Vector<String> invalid;
	int min_interval_ms = 0;
	if (!_prepare_event_call(p_params, names, invalid, min_interval_ms, cr)) {
		return cr;
	}

	hub_->subscribe(r_session.peer_id, names, min_interval_ms);

	// 回包只列这次**确实登记了**的事件（幂等：重复订阅也算登记成功）。
	cr.value = _event_reply(names, invalid, true, min_interval_ms, true);
	return cr;
}

Dispatcher::CallResult Dispatcher::_method_agent_unsubscribe(Session &r_session, const Dictionary &p_params) {
	CallResult cr;
	Vector<String> names;
	Vector<String> invalid;
	int min_interval_ms = 0;
	if (!_prepare_event_call(p_params, names, invalid, min_interval_ms, cr)) {
		return cr;
	}

	hub_->unsubscribe(r_session.peer_id, names);

	// subscribed 在这里是"**从现在起**不再订阅的事件"，不是"本次改变了什么"：
	// 退订幂等，点名没订阅过的事件也返回成功——配合 agent 重连后"先盲退订再订阅"
	// 的常规动作，也让 hub 不必暴露"这条连接还剩哪些订阅"的查询接口。
	cr.value = _event_reply(names, invalid, false, 0, false);
	return cr;
}

} // namespace agenthost