/**************************************************************************/
/*  ws_stats.cpp                                                          */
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

// 传输层统计。单独一个 TU 是为了把 ws_server.cpp 留在 1500 行以内；
// 键集合必须稳定：A/B 复算脚本按固定键读，少一个键会 KeyError 而不是读默认值。

#include "io/ws_server.h"

#include "modules/modules_enabled.gen.h" // For MODULE_WEBSOCKET_ENABLED.

namespace agenthost {

#ifdef MODULE_WEBSOCKET_ENABLED

Dictionary WSServer::get_stats() const {
	Dictionary stats;
	stats["listening"] = is_listening();
	stats["port"] = get_local_port();
	stats["peers"] = peer_count();
	stats["peers_total"] = (int64_t)stat_peers_total.load(std::memory_order_relaxed);
	stats["frames_in"] = (int64_t)stat_frames_in.load(std::memory_order_relaxed);
	stats["frames_out"] = (int64_t)stat_frames_out.load(std::memory_order_relaxed);
	stats["bytes_in"] = (int64_t)stat_bytes_in.load(std::memory_order_relaxed);
	stats["bytes_out"] = (int64_t)stat_bytes_out.load(std::memory_order_relaxed);
	stats["parse_errors"] = (int64_t)stat_parse_errors.load(std::memory_order_relaxed);
	stats["dropped_binary"] = (int64_t)stat_dropped_binary.load(std::memory_order_relaxed);
	stats["binary_out"] = (int64_t)stat_binary_out.load(std::memory_order_relaxed);
	stats["rejected_capacity"] = (int64_t)stat_rejected_capacity.load(std::memory_order_relaxed);
	stats["handshake_timeouts"] = (int64_t)stat_handshake_timeouts.load(std::memory_order_relaxed);
	stats["pre_handshake_violations"] = (int64_t)stat_pre_handshake_violations.load(std::memory_order_relaxed);
	stats["idle_timeouts"] = (int64_t)stat_idle_timeouts.load(std::memory_order_relaxed);
	stats["last_poll_us"] = (int64_t)stat_last_poll_us.load(std::memory_order_relaxed);
	stats["polls"] = (int64_t)stat_polls.load(std::memory_order_relaxed);
	{
		MutexLock lock(stat_reason_mutex);
		stats["last_close_reason"] = stat_last_close_reason;
	}

	// 无论开没开都输出，这样 A/B 对比时两边的键集合完全一致。
	stats["io_thread"] = is_io_thread_running();
	const int64_t posted = io_inbox_posted.load(std::memory_order_relaxed);
	const int64_t handled = io_inbox_handled.load(std::memory_order_relaxed);
	stats["inbox_depth"] = posted - handled;
	stats["inbox_dropped"] = (int64_t)io_inbox_dropped.load(std::memory_order_relaxed);
	stats["outbox_depth"] = (int64_t)io_outbox_depth.load(std::memory_order_relaxed);
	stats["frames_decoded"] = (int64_t)io_frames_decoded.load(std::memory_order_relaxed);
	stats["io_loops"] = (int64_t)io_loops.load(std::memory_order_relaxed);
	stats["decode_us_p50"] = (int64_t)io_decode_us.percentile(50.0);
	stats["decode_us_p99"] = (int64_t)io_decode_us.percentile(99.0);
	return stats;
}

#endif // MODULE_WEBSOCKET_ENABLED

} // namespace agenthost
