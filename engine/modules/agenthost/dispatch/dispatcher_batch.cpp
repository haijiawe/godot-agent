/**************************************************************************/
/*  dispatcher_batch.cpp                                                  */
/**************************************************************************/
/*                         Godot Agent Host                               */
/*                                                                        */
/*  tools.batch：一次请求里串行执行多条工具调用（fail-fast），失败时按需回滚。 */
/*                                                                        */
/*  为什么单独成文件（判据与 dispatcher_tools_call.cpp / dispatcher_cancel.cpp 同）： */
/*  批量的失败模式与单次调用不同。单次调用只有"成功/失败"两档；批量多出第三档 */
/*  ——"前半成功、后半失败，已经生效的那几条要不要退回去"。这一档要求维护一份  */
/*  账本（哪些步骤生效了、还能不能撤）并与撤销栈对齐；塞进 dispatcher.cpp 会让  */
/*  主干开始认识"部分成功"，而主干至今只有一个返回点（CallResult），收尾只有  */
/*  一处。账本放在这里，主干的形状不变。                                      */
/*                                                                        */
/*  为什么回滚走 editor.undo 这个工具，而不是直接调 undo_->undo()：            */
/*  dispatch/ 不认识 UndoService 的完整类型（见 dispatcher.h 里 set_undo_service  */
/*  的注释：只认识一个指针、一个函数指针，故这里没有 undo/undo_seam.h 的 include）。 */
/*  工具层的撤销入口本来就是这个工具，它带同一套能力位与参数校验；绕过它等于  */
/*  在 dispatch 里开一条只有批量才有的特权通道——那条通道一旦与工具层的撤销  */
/*  语义漂移，就只有靠读两个文件才能发现。所以这里按名走注册表，与调其它工具  */
/*  完全同路（editor.undo 一次能退多步，见 specs/tools/scene.toml 的 steps）。   */
/*                                                                        */
/*  为什么"存在不可撤销步骤"直接否决整次回滚（而不是尽力回滚）：               */
/*  一个 undo=false 的工具（fs.write、resource.reimport）已经落地且不可逆，此时  */
/*  把其余步骤退回去只会得到"一半生效、一半已撤"的中间态——对调用方来说，那个  */
/*  状态比"什么都没做"和"全都做了"都更难收拾，而且没有任何字段能描述它。诚实  */
/*  的做法是：不撤，回 rolled_back=false，把不可撤销的下标放进 non_undoable， */
/*  让调用方自己决定是继续、还是自己收拾残局。                                */
/*                                                                        */
/*  本文件的三个决定（冻结契约没写死、由实现选一种讲清楚的地方）：             */
/*   1) 信封形状错误（calls 不是 1..32 的数组、元素不是对象、args/dry_run 类型  */
/*      不对）在**执行前**整批拒掉，一条都不跑。理由：这类错误与"工具执行失败" */
/*      不是一回事，它说明请求本身拼错了；先跑一半再因为第 5 条少个引号回滚，  */
/*      是让调用方为拼写错误付撤销栈的代价。                                  */
/*   2) name 缺失/不可见/参数不合 schema 属于**工具执行失败**，按 fail-fast 处理  */
/*      （跑到那一条停、记 stopped_at、按需回滚）。                          */
/*   3) applied 是"成功执行过的条数"（回滚前），净生效 = applied - rolled_back_count。 */
/*      不用"净生效"当 applied：那样一来 3 条成功全回滚和 0 条成功会回同一个数， */
/*      调用方再也无法从回包里区分"一条没跑"与"跑完又全退了"。                 */
/**************************************************************************/

#include "dispatcher.h"

#include "core/variant/array.h"

namespace agenthost {

// calls 的条数上限。
//
// 32 是 specs/protocol.toml 里 tools.batch 的 [[method.params]]（calls 的 max）。
// 写死在 C++ 侧是因为 dispatch 读不到 toml——**改契约必须同改这里**，否则 specs
// 与实际行为分叉。注意它不是 DispatcherLimits::max_batch_size（那是 JSON-RPC 顶层
// 批量帧的上限 64，两件事，别互相借用）。
constexpr int kMaxBatchCalls = 32;

Dispatcher::CallResult Dispatcher::_method_tools_batch(Session &r_session, const Dictionary &p_params,
		const Variant &p_request_id, bool p_has_request_id) {
	CallResult cr;

	// -------------------------------------------------------------------
	// 1) 信封：calls 必须是 1..32 的数组
	// -------------------------------------------------------------------
	if (!p_params.has("calls") || p_params["calls"].get_type() != Variant::ARRAY) {
		cr.ok = false;
		cr.error = rpc::ErrorCode::InvalidParams;
		cr.message = String::utf8("缺少 calls（必须是数组）");
		cr.data["param"] = "calls";
		return cr;
	}
	const Array calls = p_params["calls"];
	const int total = calls.size();
	if (total < 1 || total > kMaxBatchCalls) {
		cr.ok = false;
		cr.error = rpc::ErrorCode::InvalidParams;
		cr.message = vformat(String::utf8("calls 的条数必须在 1..%d 之间，收到 %d"), kMaxBatchCalls, total);
		cr.data["param"] = "calls";
		cr.data["min"] = 1;
		cr.data["max"] = kMaxBatchCalls;
		cr.data["got"] = total;
		return cr;
	}

	// atomic 默认 true：批量之所以叫批量，是因为调用方想"要么全成、要么全退"。
	bool atomic = true;
	if (p_params.has("atomic")) {
		if (p_params["atomic"].get_type() != Variant::BOOL) {
			cr.ok = false;
			cr.error = rpc::ErrorCode::InvalidParams;
			cr.message = String::utf8("atomic 必须是布尔");
			cr.data["param"] = "atomic";
			return cr;
		}
		atomic = bool(p_params["atomic"]);
	}

	// -------------------------------------------------------------------
	// 2) 结构预检：任何一条形状不对就整批拒绝，一条都不执行
	// -------------------------------------------------------------------
	// 只查**信封**（元素是对象、args 是对象、dry_run 是布尔）。name 是否存在、
	// 是否有能力位、参数是否符合工具 schema，都留给第 3 步按工具执行失败处理——
	// 那些是"这条调用不成立"，而不是"这个请求不成立"。
	for (int i = 0; i < total; i++) {
		if (calls[i].get_type() != Variant::DICTIONARY) {
			cr.ok = false;
			cr.error = rpc::ErrorCode::InvalidParams;
			cr.message = vformat(String::utf8("calls[%d] 必须是对象"), i);
			cr.data["param"] = "calls";
			cr.data["index"] = i;
			return cr;
		}
		const Dictionary item = calls[i];
		if (item.has("args") && item["args"].get_type() != Variant::DICTIONARY) {
			cr.ok = false;
			cr.error = rpc::ErrorCode::InvalidParams;
			cr.message = vformat(String::utf8("calls[%d].args 必须是对象"), i);
			cr.data["param"] = "args";
			cr.data["index"] = i;
			return cr;
		}
		if (item.has("dry_run") && item["dry_run"].get_type() != Variant::BOOL) {
			cr.ok = false;
			cr.error = rpc::ErrorCode::InvalidParams;
			cr.message = vformat(String::utf8("calls[%d].dry_run 必须是布尔"), i);
			cr.data["param"] = "dry_run";
			cr.data["index"] = i;
			return cr;
		}
	}

	// -------------------------------------------------------------------
	// 3) 串行执行（fail-fast）
	// -------------------------------------------------------------------
	// 账本三件：applied（成功条数）、undoable_steps（回滚时要退几条）、
	// non_undoable（已生效但撤不回来的下标，用于否决回滚）。
	Array results;
	Array undoable_steps;
	Array non_undoable;
	int applied = 0;
	int stopped_at = total; // 全成功时等于 calls 的长度（契约）
	bool failed = false;

	for (int i = 0; i < total; i++) {
		const Dictionary item = calls[i];

		// 逐条拼成一次 tools.call 的参数。**只透传契约允许的三个键**：多传一个
		// 键就等于替调用方做了它没写的决定（尤其是 confirm——批量的元素里没有
		// 这个字段，有的确认门必须由调用方在批外单独走）。
		Dictionary sub;
		sub["name"] = item.has("name") ? Variant(item["name"]) : Variant();
		sub["args"] = item.has("args") ? Variant(item["args"]) : Variant(Dictionary());
		if (item.has("dry_run")) {
			sub["dry_run"] = item["dry_run"];
		}

		// 直接复用单次调用的整条路径（可见性、schema 校验、确认门、progress、
		// 计时、undo_seq 序列化）。results[i] 因此与 tools.call 的回包**同形**，
		// 不多也不少——这是契约里明写的一条，也是"批量不做第二套工具调用语义"
		// 的落地方式。
		CallResult sub_cr = _method_tools_call(r_session, sub, p_request_id, p_has_request_id);

		if (sub_cr.ok) {
			results.push_back(sub_cr.value);
			applied++;

			// 这一步"已经生效了"，现在判定它还能不能退回去。
			//
			// 判据不是"工具声明了 undo=true"就算数，而是"声明了 undo=true **且**
			// 回包里真的带了正的 undo_seq**且**不是 dry_run"：
			//   - dry_run 一个字节都没落地，无需求撤销（进 non_undoable 会误伤
			//     回滚：预演过的批量明明可以安全回滚）；
			//   - undo_seq 为空说明这次调用**没有**产生撤销步骤（工具在某种条件下
			//     走了无事务的快路径）。这种成功步骤同样退不回去，必须算不可撤销，
			//     否则回滚会静默少退一步，而回包还宣称 rolled_back=true。
			const Dictionary env = sub_cr.value;
			const bool dry = bool(env.get("dry_run", false));
			if (!dry) {
				const Variant seq = env.get("undo_seq", Variant());
				const StringName tool_name(item.get("name", String()));
				const ToolDef *def = registry_.find(tool_name);
				const bool declared_undoable = def != nullptr && def->undo;
				if (declared_undoable && seq.get_type() == Variant::INT && int64_t(seq) > 0) {
					undoable_steps.push_back(i);
				} else {
					non_undoable.push_back(i);
				}
			}
			continue;
		}

		// 失败：把 CallResult 折成"与单次调用同形"的失败元素。
		// error 对象本身用 _error 生成，是为了拿生成物里的 error_name / hint /
		// retry——这三个字段只许有一处（dispatcher.cpp:584 的注释），这里不抄一份。
		Dictionary failed_item;
		failed_item["ok"] = false;
		const Dictionary err_env = _error(Variant(), sub_cr.error, sub_cr.message, sub_cr.data);
		failed_item["error"] = err_env["error"];
		results.push_back(failed_item);

		failed = true;
		stopped_at = i;
		break; // fail-fast：后面的 calls 一条都不跑
	}

	// -------------------------------------------------------------------
	// 4) 回滚（只有 atomic 且确实有失败才做）
	// -------------------------------------------------------------------
	bool rolled_back = false;
	int rolled_back_count = 0;

	const bool may_rollback = atomic && failed && applied > 0 && !undoable_steps.is_empty();
	if (may_rollback && !non_undoable.is_empty()) {
		// 有步骤撤不回来 → 整次回滚被否决（理由见文件头）。此时 rolled_back
		// 保持 false，rolled_back_count 保持 0：**一个都没退**，不是"退了一部分"。
	} else if (may_rollback) {
		// 一次 editor.undo 退 N 步（N <= 32，远小于该工具 steps 的上限 100）。
		//
		// 用 undone 的实际值而不是"我请求了 N 步"，是因为撤销栈上真正被试掉
		// 几步只有它知道：不够退（比如栈顶混进了非 agent 的历史）时它会如实
		// 数得比 N 小。回包据此判 rolled_back，而不是替它假装成功。
		Dictionary undo_sub;
		undo_sub["name"] = String::utf8("editor.undo");
		Dictionary undo_args;
		undo_args["steps"] = undoable_steps.size();
		// agent_only=true 是契约默认，写出来是要明确：批量只退自己做的那几步。
		// 关掉它就会去撤用户的 Ctrl+Z 历史，那是一次跨用户的越权。
		undo_args["agent_only"] = true;
		undo_sub["args"] = undo_args;

		CallResult undo_cr = _method_tools_call(r_session, undo_sub, p_request_id, p_has_request_id);
		if (undo_cr.ok && undo_cr.value.get_type() == Variant::DICTIONARY) {
			const Dictionary body = undo_cr.value;
			const Dictionary inner = body.get("result", Dictionary());
			const Variant undone = inner.get("undone", Variant());
			if (undone.get_type() == Variant::INT) {
				rolled_back_count = int(undone);
			}
		}
		rolled_back = rolled_back_count == undoable_steps.size();
	}

	// -------------------------------------------------------------------
	// 5) 回包
	// -------------------------------------------------------------------
	// 注意这里 cr.ok 恒为 true：批量**自身**跑完了。某条工具调用失败不是
	// RPC 层失败——它就在 results[stopped_at] 里，调用方读得比顶层错误更细。
	// 顶层只报"这个请求不成立"（信封/参数错），那是第 1、2 步的返回值。
	Dictionary out;
	out["results"] = results;
	out["applied"] = applied;
	out["rolled_back"] = rolled_back;
	out["rolled_back_count"] = rolled_back_count;
	out["non_undoable"] = non_undoable;
	out["stopped_at"] = stopped_at;
	// partial：批停了，但还有步骤仍然生效（回滚被否决，或调用方关了 atomic）。
	// 单看 rolled_back=false 分不清"没东西可回滚"和"回滚被否决还留着东西"。
	out["partial"] = failed && applied > 0 && !rolled_back;
	cr.ok = true;
	cr.value = out;
	return cr;
}

} // namespace agenthost
