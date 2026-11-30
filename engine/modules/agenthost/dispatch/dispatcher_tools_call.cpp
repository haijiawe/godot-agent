/**************************************************************************/
/*  dispatcher_tools_call.cpp                                             */
/**************************************************************************/
/*                         Godot Agent Host                               */
/*                                                                        */
/*  tools.call 与确认门（error code ConfirmationRequired，见生成物）。     */
/*                                                                        */
/*  为什么确认门住在这个文件而不是 dispatcher.cpp：确认门只有一个消费点，   */
/*  就是 tools.call 的工具调用路径——token 由这条路径签发，也由这条路径校验、 */
/*  消耗。把它们分到两个文件，就会出现"签发了但没人校验"或"校验的规则与签发 */
/*  的不一致"这类只能靠读两个文件才能发现的 bug。                           */
/*                                                                        */
/*  搬到这里的判据（与 dispatcher_cancel.cpp / dispatcher_events.cpp 同）： */
/*  这段代码的失败模式与 RPC 主干不同。主干只有"成功/失败"两档；确认门多一档 */
/*  "现在不行，但带上这个 token 再来一次就行"——它要把一个临时凭据跨请求带过  */
/*  去，还要保证这个凭据只对同一个人、同一个工具、同一组参数有效。           */
/**************************************************************************/

#include "dispatcher.h"

#include "core/config/engine.h"
#include "core/core_bind.h"
#include "core/io/json.h"
#include "core/math/random_pcg.h"
#include "core/os/os.h"
#include "core/variant/array.h"

#include "dispatcher_internal.h"
#include "protocol/errors.h"

namespace agenthost {

using dispatcher_detail::hex8;
using dispatcher_detail::kConfirmTtlMs;
using dispatcher_detail::kMaxPendingConfirms;
using dispatcher_detail::fnv1a;

// ---------------------------------------------------------------------------
// tools.call
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// 确认门（-32012 confirmation_required）
// ---------------------------------------------------------------------------

void Dispatcher::_sweep_confirms(uint64_t p_now_ms) {
	// 先清过期。收集键再删：遍历 HashMap 的同时 erase 会让迭代器失效。
	LocalVector<String> dead;
	for (const KeyValue<String, PendingConfirm> &kv : pending_confirms_) {
		if (kv.value.expires_at_ms <= p_now_ms) {
			dead.push_back(kv.key);
		}
	}
	for (const String &token : dead) {
		pending_confirms_.erase(token);
	}

	// 再按上限丢最旧的。判据是单调递增的 seq，不是遍历顺序：
	// HashMap 的遍历顺序由哈希值与扩容历史决定，"第一个"未必是最旧的。
	while (pending_confirms_.size() > kMaxPendingConfirms) {
		uint64_t oldest_seq = UINT64_MAX;
		String oldest_token;
		for (const KeyValue<String, PendingConfirm> &kv : pending_confirms_) {
			if (kv.value.seq < oldest_seq) {
				oldest_seq = kv.value.seq;
				oldest_token = kv.key;
			}
		}
		if (oldest_token.is_empty()) {
			break;
		}
		pending_confirms_.erase(oldest_token);
	}
}

uint32_t Dispatcher::_args_hash(const Dictionary &p_args) const {
	// FNV-1a（同一个 _fnv1a）：这里只需要"参数变了指纹就变"，
	// 不需要抗碰撞强度——撞了的最坏后果是"改小的参数蒙过了确认门"，
	// 而攻击者本来就能直接签发 token。
	return fnv1a(2166136261u, JSON::stringify(p_args));
}

String Dispatcher::_issue_confirm(int p_peer_id, const String &p_tool, const Dictionary &p_args, const String &p_action) {
	const uint64_t now_ms = OS::get_singleton()->get_ticks_msec();
	_sweep_confirms(now_ms);

	// 随机源用引擎自带的 RandomPCG（core/math/random_pcg.h）：
	// 种子混了 (peer_id, 当前毫秒, 单调序号)，抽 4 个 uint32 拼成 32 个 hex。
	//
	// 为什么不用自己写的 LCG：本文件已经有 FNV-1a，但那是哈希不是随机源——
	// 拿"上一次的哈希"当种子，连续两次签发的输出只差几个比特，token 会变得可预测，
	// 等于把"必须看到上一条 -32012"退化成"猜一个相邻值"。
	//
	// 为什么这里的随机性不需要达到密码学强度：token 的用途是**证明客户端看过
	// 上一条确认请求**，不是鉴权凭据。能猜出 token 的前提是它已经握上这条连接、
	// 已经拿到工具能力位——那时它本来就能直接调用工具，绕过确认门也没有额外收益。
	// 换成 CSPRNG 要引入平台差异与额外依赖，代价与收益不成比例。
	RandomPCG rng;
	rng.seed(uint64_t(p_peer_id) * 2654435761u ^ now_ms * 6364136223846793005u ^ (++confirm_seq_));

	String token;
	for (int i = 0; i < 4; i++) {
		token += hex8(rng.rand());
	}

	PendingConfirm pc;
	pc.peer_id = p_peer_id;
	pc.tool = p_tool;
	pc.args_hash = _args_hash(p_args);
	pc.expires_at_ms = now_ms + uint64_t(kConfirmTtlMs);
	pc.seq = confirm_seq_;
	pc.action = p_action;
	pending_confirms_.insert(token, pc);

	// 插入之后才扫上限：判据是"插入后不超过 N"，插之前判会让表长期贴着上限。
	_sweep_confirms(now_ms);
	return token;
}

Dispatcher::CallResult Dispatcher::_confirm_required(const String &p_tool, const String &p_action,
		const String &p_token, const char *p_reason, const Dictionary &p_extra) const {
	CallResult cr;
	cr.ok = false;
	cr.error = rpc::ErrorCode::ConfirmationRequired;
	// message 给人看、data 给机器用：客户端按 data.confirm_token 重发，
	// 人按 message/action 判断"我到底要不要同意"。
	cr.message = vformat(String::utf8("%s 需要确认：%s"), p_tool, p_action);
	// 先铺工具给的内容（risk / risk_why / fix / destructive_reason …），
	// 再写 dispatcher 自己的 authoritative 键。顺序不能反：反了工具就能
	// 用一个同名的 "confirm_token" 覆盖掉刚签发的那个。
	for (const KeyValue<Variant, Variant> &kv : p_extra) {
		if (kv.key.get_type() == Variant::STRING) {
			const String k = kv.key;
			if (k == "tool" || k == "action" || k == "confirm_token" ||
					k == "expires_in_ms" || k == "reason") {
				continue;
			}
			cr.data[k] = kv.value;
		}
	}
	cr.data["tool"] = p_tool;
	cr.data["action"] = p_action;
	cr.data["confirm_token"] = p_token;
	cr.data["expires_in_ms"] = int64_t(kConfirmTtlMs);
	if (p_reason != nullptr) {
		// reason 只在"重发时校验失败"这一种情况下出现（首次签发没有失败可言）。
		// 取值域是契约固定的一小组：expired / unknown / peer_mismatch /
		// args_changed / tool_changed。客户端按它决定"原样重发"还是"重新规划动作"。
		cr.data["reason"] = String::utf8(p_reason);
	}
	return cr;
}

Dispatcher::CallResult Dispatcher::_method_tools_call(Session &r_session, const Dictionary &p_params,
		const Variant &p_request_id, bool p_has_request_id) {
	CallResult cr;

	if (!p_params.has("name") || p_params["name"].get_type() != Variant::STRING) {
		cr.ok = false;
		cr.error = rpc::ErrorCode::InvalidParams;
		cr.message = String::utf8("缺少 name");
		cr.data["param"] = "name";
		return cr;
	}

	const String name = p_params["name"];
	const ToolDef *def = registry_.find(StringName(name));
	if (def == nullptr || !_is_visible(r_session, *def)) {
		cr.ok = false;
		cr.error = rpc::ErrorCode::ToolNotVisible;
		cr.data["tool"] = name;
		return cr;
	}

	Dictionary args;
	if (p_params.has("args")) {
		const Variant &av = p_params["args"];
		if (av.get_type() == Variant::DICTIONARY) {
			// 复制一份再动：下面可能要把 args 里的 confirm 摘掉，而 p_msg 是
			// 调用方（io/ 或内联模式）手上的字典，改它等于改别人的消息。
			args = Dictionary(av).duplicate();
		} else if (av.get_type() != Variant::NIL) {
			cr.ok = false;
			cr.error = rpc::ErrorCode::InvalidParams;
			cr.message = String::utf8("args 必须是对象");
			cr.data["param"] = "args";
			cr.data["got"] = av;
			return cr;
		}
	}

	// 确认门：先把 confirm 摘出来。
	//
	// 位置有讲究——必须在 validate_args **之前**，而且必须在进工具之前，
	// 否则 confirm 会被当成工具参数，按 [params] unknown_param = reject 直接
	// 报 -32602，客户端拿到的结论会是"我参数写错了"而不是"确认生效了"。
	//
	// 两个位置都接受：契约写的是 params.confirm（与 name/args/dry_run 同级），
	// 但客户端更容易把它塞进 args（"重发同一个请求，只加一个字段"）。两种写法
	// 都认，行为一致；args 里那个会被摘掉、不参与参数校验，也不参与指纹。
	String confirm_token;
	if (p_params.has("confirm")) {
		const Variant &cv = p_params["confirm"];
		if (cv.get_type() != Variant::STRING) {
			cr.ok = false;
			cr.error = rpc::ErrorCode::InvalidParams;
			cr.message = vformat(String::utf8("confirm 必须是字符串（上一条 %s 的 data.confirm_token）"), int(rpc::ErrorCode::ConfirmationRequired));
			cr.data["param"] = "confirm";
			cr.data["got"] = cv;
			return cr;
		}
		confirm_token = cv;
	}
	if (args.has("confirm")) {
		const Variant &cv = args["confirm"];
		if (confirm_token.is_empty()) {
			if (cv.get_type() != Variant::STRING) {
				cr.ok = false;
				cr.error = rpc::ErrorCode::InvalidParams;
				cr.message = vformat(String::utf8("args.confirm 必须是字符串（上一条 %s 的 data.confirm_token）"), int(rpc::ErrorCode::ConfirmationRequired));
				cr.data["param"] = "confirm";
				cr.data["got"] = cv;
				return cr;
			}
			confirm_token = cv;
		}
		args.erase("confirm");
	}

	bool dry_run = false;
	if (p_params.has("dry_run")) {
		if (p_params["dry_run"].get_type() != Variant::BOOL) {
			cr.ok = false;
			cr.error = rpc::ErrorCode::InvalidParams;
			cr.data["param"] = "dry_run";
			return cr;
		}
		dry_run = p_params["dry_run"];
	}

	// 二进制旁路：blob=true 时，大结果不再塞 base64，而是回 __bin__ + 随后发二进制帧。
	// 只对 tools.call 生效；tools.batch 的 results[] 没有地方挂后续帧，保持 base64。
	bool wants_blob = false;
	if (p_params.has("blob")) {
		if (p_params["blob"].get_type() != Variant::BOOL) {
			cr.ok = false;
			cr.error = rpc::ErrorCode::InvalidParams;
			cr.message = String::utf8("blob 必须是布尔");
			cr.data["param"] = "blob";
			cr.data["got"] = p_params["blob"];
			return cr;
		}
		wants_blob = p_params["blob"];
	}

	if (dry_run && !def->dry_run) {
		cr.ok = false;
		cr.error = rpc::ErrorCode::InvalidParams;
		cr.message = vformat(String::utf8("%s 不支持 dry_run（该工具没有实现预演，只能直接执行）"), name);
		cr.data["param"] = "dry_run";
		cr.data["tool"] = name;
		return cr;
	}

	// timeout_ms 的解析结果要留到执行之后用：它不再只是"范围校验"，
	// 而是真的会变成一个中断信号（见下面 CancelCtx 的说明）。
	// -1 = 客户端没给，用 --agent 层的默认值（当前不设超时，与 M1 一致）。
	int64_t timeout_ms = -1;
	if (p_params.has("timeout_ms")) {
		const Variant &tv = p_params["timeout_ms"];
		// 同样：线上整数一律是 FLOAT，必须归一化后再比范围。
		int64_t parsed_ms = 0;
		if (!coerce_int(tv, parsed_ms)) {
			cr.ok = false;
			cr.error = rpc::ErrorCode::InvalidParams;
			cr.message = String::utf8("timeout_ms 必须是整数");
			cr.data["param"] = "timeout_ms";
			cr.data["got"] = tv;
			return cr;
		}
		if (parsed_ms < 1 || parsed_ms > limits_.max_request_timeout_ms) {
			cr.ok = false;
			cr.error = rpc::ErrorCode::InvalidParams;
			cr.message = vformat(String::utf8("timeout_ms 应在 [1, %d] 之间"), limits_.max_request_timeout_ms);
			cr.data["param"] = "timeout_ms";
			return cr;
		}
		timeout_ms = parsed_ms;
	}

	// 参数校验在这里做，工具实现里不再重复检查：一个决定只写一次。
	Dictionary filled;
	String bad_param;
	String bad_reason;
	bool args_clamped = false;
	if (!registry_.validate_args(*def, args, filled, bad_param, bad_reason, args_clamped)) {
		cr.ok = false;
		cr.error = rpc::ErrorCode::InvalidParams;
		cr.message = vformat(String::utf8("%s 的 %s %s"), name, bad_param, bad_reason);
		cr.data["tool"] = name;
		cr.data["param"] = bad_param;
		if (args.has(bad_param)) {
			cr.data["got"] = args[bad_param];
		}
		// hint 说 "data.schema 给出该参数的 JSON Schema"，那就真的给。
		cr.data["schema"] = build_tool_schema(*def);
		return cr;
	}

	// 确认门：客户端重发了带 confirm 的请求，校验这个 token 是否真的对应
	// "这条连接 + 这个工具 + 这套参数"。
	//
	// 放在这里（参数校验之后、执行之前）而不是更早：指纹要对**填好默认值之后的**
	// 参数算，否则客户端两次写法不同（一次省略可选参数、一次显式给默认值）会被判成
	// args_changed——那是误报，agent 会以为自己做错了什么。
	// 确认门是否真的被满足。只有"token 校验通过并被消耗"才是 true——
	// 没带 token、带错 token 都是 false（后者已经在上面的分支里返回了）。
	// 这个值要传给工具，否则工具无法区分"第一次请求"与"用户已确认的重发"，
	// 会在每一轮都重新要求确认（见 ToolContext::confirmed 的注释）。
	bool confirm_satisfied = false;

	if (!confirm_token.is_empty()) {
		const uint64_t now_ms = OS::get_singleton()->get_ticks_msec();
		_sweep_confirms(now_ms);

		const uint32_t args_hash = _args_hash(filled);
		HashMap<String, PendingConfirm>::Iterator it = pending_confirms_.find(confirm_token);
		const char *reason = nullptr;
		if (!it) {
			// 不认识的 token：可能是过期后被扫掉了，也可能是伪造/笔误。
			// 对外统一成 unknown——区分"过期被扫"与"从来没有过"对客户端没有
			// 意义（两者都只能重新申请一次），而区分它们要留一张更长的历史表。
			reason = "unknown";
		} else if (it->value.expires_at_ms <= now_ms) {
			reason = "expired";
		} else if (it->value.peer_id != r_session.peer_id) {
			// 换了一条连接：确认必须由"当初被问的那个人"给出。
			reason = "peer_mismatch";
		} else if (it->value.tool != name) {
			reason = "tool_changed";
		} else if (it->value.args_hash != args_hash) {
			// 参数变了 = 不是同一件事：这正是"小操作拿 token、大操作复用"的防线。
			reason = "args_changed";
		}

		if (reason != nullptr) {
			// 失效的 token 立刻删掉：留着只会让它下次以同一个原因再失败一遍。
			const String stale_action = it ? it->value.action : String();
			if (it) {
				pending_confirms_.erase(confirm_token);
			}
			// 描述从旧记录里取；旧记录不存在时用工具名兜底——总比给客户端
			// 一个空描述、让它盲签要好。
			const String action = stale_action.is_empty() ? name : stale_action;
			const String fresh = _issue_confirm(r_session.peer_id, name, filled, action);
			return _confirm_required(name, action, fresh, reason);
		}

		// 校验通过 = **一次性消耗**。不消耗的话，客户端（或网络层）重发同一条
		// 请求就会执行第二次——删除类操作重放即双删，而 agent 完全可能因为
		// 超时重试而重发。
		pending_confirms_.erase(confirm_token);
		confirm_satisfied = true;
	}

	ToolContext ctx;
	ctx.peer_id = r_session.peer_id;
	ctx.args = &filled;
	ctx.handles = &handles_;
	ctx.dry_run = dry_run;
	// limit 被夹取过就要让工具知道，它会并进自己的 truncated 判断。
	ctx.args_clamped = args_clamped;
	ctx.confirmed = confirm_satisfied;
	// 撤销通道：可能为空（模板构建）或不可用（无编辑器）。写工具必须自己
	// 区分这两种情况，因为"压根没有撤销能力"要在 tools.list 阶段就消失，
	// 而"这次撤销失败"是一条错误响应。
	ctx.undo = undo_;
	// 异步任务队列同样逐调用传入。为空时工具必须退回同步执行——
	// 报 "queued" 却没人推进任务，比直接说"这里不支持异步"糟得多。
	ctx.tasks = tasks_;

	// 进度通道：只有"带 id 的请求"才有地方挂进度——通知帧没有 id，客户端
	// 无从归属，发了只是让对端困惑。route 放栈上而不是 Dispatcher 成员：
	// 同一条连接上若将来出现重入（工具内部再走一次分发），栈上对象天然
	// 按调用嵌套，成员会被覆盖。
	ProgressRoute route;
	if (p_has_request_id) {
		route.dispatcher = this;
		route.peer_id = r_session.peer_id;
		route.request_id = p_request_id;
		ctx.progress = &Dispatcher::_progress_trampoline;
		ctx.progress_ctx = &route;
	}

	const uint64_t t0 = OS::get_singleton()->get_ticks_usec();

	// 中断通道（M4）。两个信号合并成"该不该停"一个问题传给工具：
	//   - 超时到点（timeout_ms 给了才有）；
	//   - 对端发来 $/cancel 且目标就是这条请求。
	//
	// 为什么必须协作：主线程上跑的是引擎的 C++ 栈，没有任何办法安全地强行
	// 终止它（TerminateThread 会留下半改的 Node 和半进撤销栈的 action）。
	// 所以 dispatcher 能做两件事：(a) 给工具一个可靠的问询口；(b) 工具不配合时
	// 在事后如实报"超时且工具未响应中断"——绝不假装成功，也不假装已被中止。
	cancel_requested_.store(false, std::memory_order_relaxed);
	CancelCtx cancel_ctx;
	cancel_ctx.dispatcher = this;
	cancel_ctx.deadline_us = (timeout_ms > 0) ? (t0 + uint64_t(timeout_ms) * 1000u) : 0;
	ctx.cancelled_fn = &Dispatcher::_cancel_trampoline;
	ctx.cancel_ctx = &cancel_ctx;

	const ToolOutcome outcome = def->fn(ctx);
	const uint64_t elapsed_us = OS::get_singleton()->get_ticks_usec() - t0;

	// 只统计工具函数本身：解帧、参数校验、回包组装都不算，
	// 否则"哪个工具慢"会被协议开销淹没。
	tool_time_us_.observe(elapsed_us);

	const bool deadline_passed = cancel_ctx.deadline_us != 0 && OS::get_singleton()->get_ticks_usec() >= cancel_ctx.deadline_us;
	const bool was_cancelled = cancel_requested_.load(std::memory_order_relaxed);
	// 标记是"本请求的"，必须清掉：否则下一个请求会立刻看到 true 自杀。
	cancel_requested_.store(false, std::memory_order_relaxed);

	if (!outcome.ok) {
		cr.message = outcome.message;
		cr.data = outcome.error_data;
		cr.data["tool"] = name;

		// 工具要求二次确认：由 dispatcher 签发 token，工具**不生成** token。
		//
		// 为什么把签发放在这一层而不是工具里：token 必须绑住"这条连接"
		// （peer_id），而工具函数的上下文（ToolContext）里没有、也不该有
		// 会话身份的概念——它拿到了就只能自己做一张全局表，那是第二份真相。
		//
		// 工具只提供一件事：error_data["confirm_request"] 一句人能读的动作描述
		// （例："删除 13 个节点（超过 10 个）"）。它决定了用户在确认框里看到什么，
		// 所以必须描述**具体这一次**，不能是"这个工具需要确认"这种废话。
		if (outcome.error == rpc::ErrorCode::ConfirmationRequired) {
			const Variant request = outcome.error_data.get("confirm_request", Variant());
			if (request.get_type() == Variant::STRING) {
				const String action = request;
				const String token = _issue_confirm(r_session.peer_id, name, filled, action);
				// 工具在 error_data 里已经写好了 risk/risk_why/fix 等判断依据，
				// 一并带出去（_confirm_required 会把 token 一类的键盖回去）。
				return _confirm_required(name, action, token, nullptr, outcome.error_data);
			}
			// 工具回了 -32012 却没给 confirm_request：这是工具侧的实现错误。
			// 不静默降级成"直接执行"——那等于把确认门关掉了，而调用方完全不
			// 知道自己漏了一道闸。改报 internal_error 并说清原因。
			cr.ok = false;
			cr.error = rpc::ErrorCode::InternalError;
			cr.message = vformat(String::utf8("%s 返回了 confirmation_required 但没给 data.confirm_request（工具侧实现错误）"), name);
			return cr;
		}

		// 工具自己停下了（说明它查过 ctx.cancelled()）：按真实原因归类。
		// 超时优先于显式取消 —— 两者同时成立时，超时是那个能解释"为什么慢"的。
		if (outcome.error == rpc::ErrorCode::Cancelled) {
			cr.ok = false;
			cr.error = deadline_passed ? rpc::ErrorCode::Timeout : rpc::ErrorCode::Cancelled;
			cr.data["elapsed_ms"] = int64_t(elapsed_us / 1000);
			cr.data["interrupted"] = true;
			cr.data["by"] = deadline_passed ? "timeout" : "cancel";
			return cr;
		}

		cr.ok = false;
		cr.error = outcome.error;
		return cr;
	}

	// 工具跑完了，但已经超过 deadline：**不能报成功**。
	//
	// 报成功会让 agent 得到一个"超时了却成功了"的矛盾结论；而报 timeout 又可能
	// 让它重试一次已经生效的写操作。折中是：如实报 timeout，并明确写出
	// "工具没有响应中断，副作用可能已经发生"，同时把已经算出来的结果放进
	// data 里（有的话），让 agent 有办法自己判断要不要重试。
	if (deadline_passed) {
		cr.ok = false;
		cr.error = rpc::ErrorCode::Timeout;
		cr.message = vformat(String::utf8("%s 超过 %d ms 仍未结束（已耗时 %d ms）；工具未响应中断信号，副作用可能已经发生"),
				name, int(timeout_ms), int(elapsed_us / 1000));
		cr.data["tool"] = name;
		cr.data["elapsed_ms"] = int64_t(elapsed_us / 1000);
		cr.data["timeout_ms"] = timeout_ms;
		cr.data["interrupted"] = false;
		cr.data["by"] = "timeout";
		cr.data["completed"] = true;
		// 结果仍然给出：它是真实发生的，藏起来只会让 agent 更想重试。
		cr.data["result"] = outcome.value;
		if (outcome.undo_seq > 0) {
			cr.data["undo_seq"] = int64_t(outcome.undo_seq);
		} else {
			cr.data["undo_seq"] = Variant();
		}
		return cr;
	}

	// 工具查到了 $/cancel 并且干净地提前返回了（带部分结果）——这种情况按取消报，
	// 但把部分结果一并给出去：agent 需要知道"已经做到哪了"。
	if (was_cancelled) {
		cr.ok = false;
		cr.error = rpc::ErrorCode::Cancelled;
		cr.message = vformat(String::utf8("%s 被 $/cancel 中止（已完成的部分在 data.result 里）"), name);
		cr.data["tool"] = name;
		cr.data["elapsed_ms"] = int64_t(elapsed_us / 1000);
		cr.data["interrupted"] = true;
		cr.data["by"] = "cancel";
		cr.data["result"] = outcome.value;
		return cr;
	}

	if (wants_blob && sink_ != nullptr && outcome.value.get_type() == Variant::DICTIONARY) {
		Dictionary value = outcome.value;
		// 两类大载荷都走同一条旁路：截图是 base64；fs.read 的二进制是
		// content + encoding=base64。只认显式声明，避免把普通文本里的
		// 同名键误判成二进制。
		String payload_key;
		if (value.get("base64", Variant()).get_type() == Variant::STRING) {
			payload_key = "base64";
		} else if (String(value.get("encoding", Variant())) == "base64" &&
				value.get("content", Variant()).get_type() == Variant::STRING) {
			payload_key = "content";
		}
		if (!payload_key.is_empty()) {
			const Variant b64 = value[payload_key];
			const Vector<uint8_t> bytes = CoreBind::Marshalls::get_singleton()->base64_to_raw(b64);
			if ((int)bytes.size() > rpc::kBinaryThreshold) {
				// 复制一份再改：outcome.value 可能仍被工具侧的其它引用持有，
				// 原地 erase 会改变它们看到的结果。
				value = value.duplicate();
				value.erase(payload_key);
				const uint64_t stream_id = next_binary_stream_++;
				value[rpc::kBinaryReferenceField] = int64_t(stream_id);
				value["bytes"] = int64_t(bytes.size());
				cr.binary = bytes;
				cr.binary_stream_id = stream_id;
				cr.value = value;
				// 走到这里时 cr.value 已经是最终结果；下面的统一组装会用它。
			}
		}
	}

	Dictionary r;
	r["ok"] = true;
	r["result"] = cr.value.get_type() == Variant::NIL ? outcome.value : cr.value;
	// 有撤销步骤就给序号，没有就回 null——**不回 0**：0 会被误读成"第 0 步"。
	// dry_run 与只读工具都不会产生序号，这里统一走 else 分支。
	if (outcome.undo_seq > 0) {
		r["undo_seq"] = outcome.undo_seq;
	} else {
		r["undo_seq"] = Variant();
	}
	r["ms"] = int64_t(elapsed_us / 1000);
	r["dry_run"] = dry_run;

	cr.value = r;
	return cr;
}

} // namespace agenthost
