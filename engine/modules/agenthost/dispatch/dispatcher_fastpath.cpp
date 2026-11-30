/**************************************************************************/
/*  dispatcher_fastpath.cpp                                               */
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

// 线程无关方法（thread = "any"）的快路径。
//
// 这个文件里有一条必须守住的规矩：**落在跨线程共享结构里的东西只能是
// std::string / 紧凑标量，一个 Variant、String、Dictionary 都不许进去。**
//
// 原因不是洁癖：Godot 4.4+ 的 RefCounted 引用计数不是原子的（见
// core/object/ref_counted.h 的注释），两个线程同时拷贝同一个 String 就会把
// 计数器踩坏。这类 bug 表现为"偶发的崩溃/内存泄漏"，在 CI 里几乎抓不到。
// 所以这里的做法是：主线程把每条工具条目预先渲染成 JSON 文本（见
// Dispatcher::_rebuild_fast_snapshot），IO 线程只做字符串拼接。
//
// 与之配套的取舍：快照按 peer 存一份，用一把短锁保护"取指针"。不做无锁是因为
// 条目是 shared_ptr<const FastSnapshot>，写路径（握手/断连/可见性变化）每秒最多
// 几次，读路径的临界区只有一次 HashMap 查找 + 一次 shared_ptr 拷贝（约 50 ns），
// 相对 3 ms 的验收线完全不是瓶颈。无锁方案要自己管回收（hazard pointer / RCU），
// 换来的是把一个已经够快的路径变得更难证明正确——不值得。

#include "dispatch/dispatcher.h"

#include "core/io/json.h"
#include "core/os/os.h"
#include "core/variant/array.h"

#include <string>
#include <vector>

namespace agenthost {

// ---------------------------------------------------------------------------
// 快照
// ---------------------------------------------------------------------------

// 一个已握手会话的"可见工具集"预渲染结果。
//
// 三份数组按下标对齐（names[i] / entries[i] / schemas[i] 是同一个工具）：
// 用三份而不是一个 struct，是因为渲染时总是一份一份地遍历，分开存对缓存更友好，
// 也让"只要名字"的路径（detail=names）不用碰另外两份。
struct Dispatcher::FastSnapshot {
	std::string session_id;
	std::string etag;
	int tool_count = 0;

	std::vector<std::string> names; // 工具名（纯文本，渲染时再加引号）
	std::vector<std::string> entries; // detail=params 档的完整条目 JSON
	std::vector<std::string> schemas; // tools.schema 的 JSON Schema
};

namespace {

// String → std::string。
//
// 只在主线程的安装路径里用（把刚渲染好的 String 拷成 std::string）。
// 反过来（std::string → String）在快路径里一次都不许出现。
std::string _to_std(const String &p_text) {
	return std::string(p_text.utf8().get_data());
}

// 把一段 UTF-8 文本按 JSON 字符串规则转义后追加（不加两侧引号）。
//
// 为什么不用 String::json_escape()：那要先造一个 String（Variant），
// 正好违反本文件的规矩。多字节 UTF-8 一律原样透传——JSON 允许 UTF-8 原文，
// 转义成 \uXXXX 只会让报文变大、还容易被对端误解成两次编码。
void _append_escaped(std::string &r_out, const char *p_text) {
	if (p_text == nullptr) {
		return;
	}
	for (const unsigned char *p = reinterpret_cast<const unsigned char *>(p_text); *p != 0; p++) {
		switch (*p) {
			case '"':
				r_out += "\\\"";
				break;
			case '\\':
				r_out += "\\\\";
				break;
			case '\b':
				r_out += "\\b";
				break;
			case '\f':
				r_out += "\\f";
				break;
			case '\n':
				r_out += "\\n";
				break;
			case '\r':
				r_out += "\\r";
				break;
			case '\t':
				r_out += "\\t";
				break;
			default:
				if (*p < 0x20) {
					// 其余控制字符必须转义：JSON 不允许它们出现在字符串里。
					char buf[8];
					snprintf(buf, sizeof(buf), "\\u%04x", *p);
					r_out += buf;
				} else {
					r_out += char(*p);
				}
				break;
		}
	}
}

void _append_quoted(std::string &r_out, const char *p_text) {
	r_out += '"';
	_append_escaped(r_out, p_text);
	r_out += '"';
}

void _append_quoted(std::string &r_out, const std::string &p_text) {
	_append_quoted(r_out, p_text.c_str());
}

// 追加一个 JSON 字符串数组（["a","b"]）。
void _append_names_array(std::string &r_out, const std::vector<std::string> &p_names, const std::vector<int> &p_pick) {
	r_out += '[';
	bool first = true;
	for (int idx : p_pick) {
		if (!first) {
			r_out += ',';
		}
		first = false;
		_append_quoted(r_out, p_names[size_t(idx)]);
	}
	r_out += ']';
}

// 追加一个"已经是 JSON"的条目数组（[{"name":..},...]）。
void _append_json_array(std::string &r_out, const std::vector<std::string> &p_items, const std::vector<int> &p_pick) {
	r_out += '[';
	bool first = true;
	for (int idx : p_pick) {
		if (!first) {
			r_out += ',';
		}
		first = false;
		r_out += p_items[size_t(idx)];
	}
	r_out += ']';
}

// 错误响应。形状必须与 Dispatcher::_error() 完全一致（那个在主线程用 Dictionary
// 拼，这个在 IO 线程用字符串拼，两者给出的键一个都不能差）。
void _render_error(std::string &r_out, const std::string &p_id_json, rpc::ErrorCode p_code,
		const char *p_message_override, const char *p_extra_key, const std::string *p_extra_value) {
	r_out += "{\"jsonrpc\":\"";
	r_out += rpc::kWireVersion;
	r_out += "\",\"id\":";
	r_out += p_id_json;
	r_out += ",\"error\":{\"code\":";
	r_out += std::to_string(int(p_code));
	r_out += ",\"message\":";
	const char *msg = (p_message_override != nullptr) ? p_message_override : rpc::error_message(p_code);
	_append_quoted(r_out, msg);
	r_out += ",\"error_name\":";
	_append_quoted(r_out, rpc::error_name(p_code));
	r_out += ",\"hint\":";
	_append_quoted(r_out, rpc::error_hint(p_code));
	r_out += ",\"retry\":";
	_append_quoted(r_out, rpc::error_retry(p_code));
	if (p_extra_key != nullptr) {
		r_out += ",\"data\":{\"";
		r_out += p_extra_key;
		r_out += "\":";
		if (p_extra_value != nullptr) {
			r_out += *p_extra_value;
		} else {
			r_out += "null";
		}
		r_out += '}';
	}
	r_out += "}}";
}

// 直方图 → JSON。键名与 Dispatcher::_histogram_dict() 一致（含 count/samples 双键，
// 兼容历史叫法）。
void _append_histogram(std::string &r_out, const Histogram &p_hist, bool p_with_samples_alias) {
	r_out += "{\"count\":";
	r_out += std::to_string(p_hist.count());
	if (p_with_samples_alias) {
		r_out += ",\"samples\":";
		r_out += std::to_string(p_hist.count());
	}
	r_out += ",\"p50_us\":";
	r_out += std::to_string(p_hist.percentile(50.0));
	r_out += ",\"p95_us\":";
	r_out += std::to_string(p_hist.percentile(95.0));
	r_out += ",\"p99_us\":";
	r_out += std::to_string(p_hist.percentile(99.0));
	r_out += ",\"max_us\":";
	r_out += std::to_string(p_hist.max());
	r_out += '}';
}

// 从 Dictionary 里读一个可选字符串参数。
//
// 返回：0 = 没给（或显式 null，[params] null_means_absent = true），
//      1 = 读到了，-1 = 类型不对（调用方要回 invalid_params）。
//
// 这里会碰 Variant，但只在**调用线程自己持有的** Dictionary 上读（io 线程刚解出来
// 的那个），没有任何跨线程共享，所以不需要紧张。
int _read_opt_string(const Dictionary &p_params, const char *p_key, String &r_out) {
	const Variant *v = p_params.getptr(p_key);
	if (v == nullptr || v->get_type() == Variant::NIL) {
		return 0;
	}
	if (v->get_type() != Variant::STRING) {
		return -1;
	}
	r_out = *v;
	return 1;
}

} // namespace

// ---------------------------------------------------------------------------
// 快照的存 / 删（主线程调用）
// ---------------------------------------------------------------------------

void Dispatcher::_fast_install_snapshot(int p_peer_id, const String &p_session_id, const String &p_etag,
		int p_tool_count, const Vector<String> &p_names, const Vector<String> &p_entries,
		const Vector<String> &p_schemas) {
	// 先在任何锁之外把 std::string 全造好：造字符串会分配内存，持锁分配是
	// 把主线程的分配器竞争带进 IO 线程的临界区，没必要。
	std::shared_ptr<FastSnapshot> snap = std::make_shared<FastSnapshot>();
	snap->session_id = _to_std(p_session_id);
	snap->etag = _to_std(p_etag);
	snap->tool_count = p_tool_count;
	snap->names.reserve(size_t(p_names.size()));
	snap->entries.reserve(size_t(p_entries.size()));
	snap->schemas.reserve(size_t(p_schemas.size()));
	for (int i = 0; i < p_names.size(); i++) {
		snap->names.push_back(_to_std(p_names[i]));
	}
	for (int i = 0; i < p_entries.size(); i++) {
		snap->entries.push_back(_to_std(p_entries[i]));
	}
	for (int i = 0; i < p_schemas.size(); i++) {
		snap->schemas.push_back(_to_std(p_schemas[i]));
	}

	std::shared_ptr<const FastSnapshot> immutable = snap;
	{
		std::lock_guard<std::mutex> lock(fast_mutex_);
		fast_snapshots_[p_peer_id] = immutable;
	}
}

void Dispatcher::_fast_remove_snapshot(int p_peer_id) {
	// 这里只从表里摘掉；shared_ptr 的最后一个引用可能在 IO 线程上手（它正持着
	// 一份渲染），所以真正的释放可能发生在任意线程 —— 这也是快照里绝不允许有
	// Variant 的又一个理由：释放 std::string 是安全的，释放 String 不是。
	std::lock_guard<std::mutex> lock(fast_mutex_);
	fast_snapshots_.erase(p_peer_id);
}

// ---------------------------------------------------------------------------
// 哪些方法可以在 IO 线程跑
// ---------------------------------------------------------------------------

bool Dispatcher::is_thread_agnostic_method(const String &p_method) const {
	int count = 0;
	const char *const *table = thread_agnostic_methods(count);
	for (int i = 0; i < count; i++) {
		if (p_method == String::utf8(table[i])) {
			return true;
		}
	}
	return false;
}

const char *const *Dispatcher::thread_agnostic_methods(int &r_count) {
	// 唯一事实来源是 specs/protocol.toml 里 [[method]] 的 thread = "any"。
	// 那份清单没有生成器（生成物只出名字常量），所以这里是手写的一份，
	// 改任一处必须同改另一处 —— tests 与 docs 都按这条约定写。
	//
	// 判据（加新方法前先过一遍）：
	//   1) 不碰 SceneTree / Node / Resource / EditorInterface / 任何引擎全局状态；
	//   2) 数据全部来自本进程内存（注册表、原子计数、直方图）；
	//   3) 返回内容不依赖"当前帧"。
	// tools.call 永远不满足第 1 条 —— 工具函数就是干引擎的。
	// agent.hello 不满足第 3 条（它读 Engine::get_version_info() 并建会话）。
	static const char *const kThreadAgnostic[] = {
		rpc::kMethodAgentStats,
		rpc::kMethodToolsList,
		rpc::kMethodToolsSchema,
	};
	r_count = int(sizeof(kThreadAgnostic) / sizeof(kThreadAgnostic[0]));
	return kThreadAgnostic;
}

int Dispatcher::fast_snapshot_count() const {
	std::lock_guard<std::mutex> lock(fast_mutex_);
	return fast_snapshots_.size();
}

// ---------------------------------------------------------------------------
// 快路径的渲染与入口
// ---------------------------------------------------------------------------

bool Dispatcher::try_handle_off_main_thread(int p_peer_id, const Dictionary &p_msg, String &p_json_out) {
	p_json_out = String();

	const Variant *v_method = p_msg.getptr("method");
	if (v_method == nullptr || v_method->get_type() != Variant::STRING) {
		return false; // 结构不对：交给主线程的 _check_frame 去回规范的那条错误
	}
	const String method = *v_method;
	if (!is_thread_agnostic_method(method)) {
		return false;
	}

	// 取快照。拷贝 shared_ptr 之后立刻放锁：后面所有渲染都在锁外，
	// 且渲染期间即使主线程重建/删除快照，我们手里这份引用也保证存活。
	std::shared_ptr<const FastSnapshot> snap;
	{
		std::lock_guard<std::mutex> lock(fast_mutex_);
		HashMap<int, std::shared_ptr<const FastSnapshot>>::ConstIterator it = fast_snapshots_.find(p_peer_id);
		if (it) {
			snap = it->value;
		}
	}
	if (!snap) {
		// 没有快照 = 还没握手成功 / 刚被删。交给主线程按正常路径处理
		// （它会回 -32003 未握手，或者走 _is_visible 的完整判断）。
		return false;
	}

	// id：可能没有（通知）。没有 id 就不回包，但仍计入请求数。
	const Variant *v_id = p_msg.getptr("id");
	std::string id_json = "null";
	const bool has_id = (v_id != nullptr && v_id->get_type() != Variant::NIL);
	if (has_id) {
		// JSON::stringify 在本地 Variant 上操作（不共享），安全。
		id_json = _to_std(JSON::stringify(*v_id));
	}

	Dictionary params;
	if (p_msg.has("params")) {
		const Variant &pv = p_msg["params"];
		if (pv.get_type() == Variant::DICTIONARY) {
			params = pv;
		} else if (pv.get_type() != Variant::NIL) {
			// 与 _check_frame 一致：params 必须是对象或 null。
			// 这条错误不碰引擎状态，就地回掉。
			std::string out;
			_render_error(out, id_json, rpc::ErrorCode::InvalidRequest, nullptr, nullptr, nullptr);
			if (has_id) {
				p_json_out = String::utf8(out.c_str());
			}
			requests_total_.fetch_add(1, std::memory_order_relaxed);
			errors_total_.fetch_add(1, std::memory_order_relaxed);
			return true;
		}
	}

	requests_total_.fetch_add(1, std::memory_order_relaxed);

	// ---- tools.list ----
	if (method == String::utf8(rpc::kMethodToolsList)) {
		String detail = "params";
		const int dr = _read_opt_string(params, "detail", detail);
		if (dr < 0) {
			std::string out;
			_render_error(out, id_json, rpc::ErrorCode::InvalidParams, nullptr, nullptr, nullptr);
			errors_total_.fetch_add(1, std::memory_order_relaxed);
			if (has_id) {
				p_json_out = String::utf8(out.c_str());
			}
			return true;
		}
		if (detail != "names" && detail != "params" && detail != "schema") {
			std::string out;
			_render_error(out, id_json, rpc::ErrorCode::InvalidParams,
					"detail 只允许 names | params | schema", nullptr, nullptr);
			errors_total_.fetch_add(1, std::memory_order_relaxed);
			if (has_id) {
				p_json_out = String::utf8(out.c_str());
			}
			return true;
		}

		String ns;
		const int nr = _read_opt_string(params, "namespace", ns);
		if (nr < 0) {
			std::string out;
			_render_error(out, id_json, rpc::ErrorCode::InvalidParams, nullptr, nullptr, nullptr);
			errors_total_.fetch_add(1, std::memory_order_relaxed);
			if (has_id) {
				p_json_out = String::utf8(out.c_str());
			}
			return true;
		}
		const std::string ns_std = (nr > 0) ? _to_std(ns) : std::string();

		// namespace 过滤与主路径同语义：**前缀**匹配，且必须落在点边界上
		// （"scene" 命中 "scene.node.get"，但 "scen" 不命中）。
		std::vector<int> pick;
		pick.reserve(snap->names.size());
		for (size_t i = 0; i < snap->names.size(); i++) {
			if (ns_std.empty()) {
				pick.push_back(int(i));
				continue;
			}
			const std::string &n = snap->names[i];
			if (n.size() > ns_std.size() && n.compare(0, ns_std.size(), ns_std) == 0 &&
					n[ns_std.size()] == '.') {
				pick.push_back(int(i));
			}
		}

		// etag 未变 → 只回 {unchanged:true, etag}，不带 tools/count。
		// 注意：命中 etag 的短路**必须**在算完 pick 之前也可以做，但那时候
		// 我们已经算完了（几十个字符串比较，纳秒级），所以直接复用结果。
		String etag_param;
		const int er = _read_opt_string(params, "etag", etag_param);
		if (er > 0 && _to_std(etag_param) == snap->etag) {
			if (has_id) {
				std::string out = "{\"jsonrpc\":\"";
				out += rpc::kWireVersion;
				out += "\",\"id\":";
				out += id_json;
				out += ",\"result\":{\"unchanged\":true,\"etag\":";
				_append_quoted(out, snap->etag);
				out += "}}";
				p_json_out = String::utf8(out.c_str());
			}
			return true;
		}

		if (has_id) {
			std::string out = "{\"jsonrpc\":\"";
			out += rpc::kWireVersion;
			out += "\",\"id\":";
			out += id_json;
			out += ",\"result\":{\"tools\":";
			// detail=schema 与 params 同形（契约里 schema 字段暂不塞，
			// 要完整 JSON Schema 用 tools.schema 方法）。
			if (detail == "names") {
				_append_names_array(out, snap->names, pick);
			} else {
				_append_json_array(out, snap->entries, pick);
			}
			out += ",\"etag\":";
			_append_quoted(out, snap->etag);
			out += ",\"count\":";
			out += std::to_string(pick.size());
			out += "}}";
			p_json_out = String::utf8(out.c_str());
		}
		return true;
	}

	// ---- tools.schema ----
	if (method == String::utf8(rpc::kMethodToolsSchema)) {
		String name;
		const int nrr = _read_opt_string(params, "name", name);
		if (nrr <= 0) {
			std::string out;
			_render_error(out, id_json, rpc::ErrorCode::InvalidParams, nullptr, nullptr, nullptr);
			errors_total_.fetch_add(1, std::memory_order_relaxed);
			if (has_id) {
				p_json_out = String::utf8(out.c_str());
			}
			return true;
		}
		const std::string wanted = _to_std(name);
		for (size_t i = 0; i < snap->names.size(); i++) {
			if (snap->names[i] != wanted) {
				continue;
			}
			if (has_id) {
				std::string out = "{\"jsonrpc\":\"";
				out += rpc::kWireVersion;
				out += "\",\"id\":";
				out += id_json;
				out += ",\"result\":{\"schema\":";
				out += snap->schemas[i];
				out += "}}";
				p_json_out = String::utf8(out.c_str());
			}
			return true;
		}
		// 不在可见集合里 → 与主路径同一个错误（tool_not_visible，不泄露工具存在性）。
		std::string tool_json;
		_append_quoted(tool_json, wanted);
		std::string out;
		_render_error(out, id_json, rpc::ErrorCode::ToolNotVisible, nullptr, "tool", &tool_json);
		errors_total_.fetch_add(1, std::memory_order_relaxed);
		if (has_id) {
			p_json_out = String::utf8(out.c_str());
		}
		return true;
	}

	// ---- agent.stats ----
	if (method == String::utf8(rpc::kMethodAgentStats)) {
		if (!has_id) {
			return true; // 通知：没有可以回的地方
		}
		std::string out = "{\"jsonrpc\":\"";
		out += rpc::kWireVersion;
		out += "\",\"id\":";
		out += id_json;
		out += ",\"result\":{\"requests\":";
		out += std::to_string(requests_total_.load(std::memory_order_relaxed));
		out += ",\"errors\":";
		out += std::to_string(errors_total_.load(std::memory_order_relaxed));

		out += ",\"latency\":";
		_append_histogram(out, request_latency_us_, false);
		out += ",\"frame_budget\":";
		_append_histogram(out, frame_budget_used_us_, true);
		out += ",\"tool_time\":";
		_append_histogram(out, tool_time_us_, false);

		out += ",\"tasks\":{\"queued\":";
		out += std::to_string(stat_queued_.load(std::memory_order_relaxed));
		out += ",\"inflight\":0}";

		out += ",\"handles\":";
		out += std::to_string(stat_handles_.load(std::memory_order_relaxed));
		out += ",\"leases\":";
		out += std::to_string(stat_leases_.load(std::memory_order_relaxed));
		out += ",\"peers\":";
		out += std::to_string(stat_peers_.load(std::memory_order_relaxed));
		out += ",\"session_id\":";
		_append_quoted(out, snap->session_id);

		// 传输层统计：与主路径 _method_stats 调用同一个注入点、同一份字典。
		// 放在 fastpath 块之前只是为了让两份响应的键序一致，便于直接 diff。
		{
			Dictionary io = transport_stats();
			if (!io.is_empty()) {
				out += ",\"io\":";
				out += _to_std(JSON::stringify(io));
			}
		}

		// 事件统计：主线程序列化好的 JSON 原文（见 Dispatcher::events_stats_json）。
		// **不能**在这里调 hub_->get_stats()：peers_ / queue_ 都是主线程容器，
		// 从 IO 线程读就是数据竞争。代价是最多滞后 30 帧（约 0.5 s）。
		{
			const std::string ev = events_stats_json();
			if (!ev.empty()) {
				out += ",\"events\":";
				out += ev;
			}
		}

		// 与主路径 _method_stats 同一份形状：同一个方法不管谁处理，字段必须一致。
		// served_by 是唯一"额外"的信息，主路径也填，所以两份仍然对称。
		out += ",\"fastpath\":{\"thread_agnostic\":[";
		{
			int ta_count = 0;
			const char *const *ta = thread_agnostic_methods(ta_count);
			for (int i = 0; i < ta_count; i++) {
				if (i > 0) {
					out += ",";
				}
				_append_quoted(out, ta[i]);
			}
		}
		out += "],\"snapshots\":";
		out += std::to_string(fast_snapshot_count());
		out += ",\"served_by\":\"io_thread\"}";
		out += "}}";
		p_json_out = String::utf8(out.c_str());
		return true;
	}

	return false;
}

// 一条响应 + 它背后的二进制旁路。顺序不能反：客户端先拿到 JSON 里的
// __bin__ 流 id，才知道随后到达的二进制帧该往哪个 stream 归。
void Dispatcher::_send_exec_out(int p_peer_id, const ExecOut &p_out) {
	if (!p_out.response.is_empty()) {
		sink_->send_text(p_peer_id, JSON::stringify(p_out.response));
	}
	if (!p_out.binary.is_empty() && p_out.binary_stream_id != 0) {
		sink_->send_binary(p_peer_id, p_out.binary_stream_id, p_out.binary);
	}
}

} // namespace agenthost