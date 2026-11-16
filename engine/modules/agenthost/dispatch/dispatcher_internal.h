/**************************************************************************/
/*  dispatcher_internal.h                                                 */
/**************************************************************************/
/*                         Godot Agent Host                               */
/*                                                                        */
/*  dispatch 内部共享的小工具。只有 dispatch/ 目录下的 translation unit     */
/*  会 include 它，不属于模块对外接口，也不进 ClassDB。                     */
/**************************************************************************/

#pragma once

#include "core/string/ustring.h"

namespace agenthost {

namespace dispatcher_detail {

// FNV-1a，32 位。etag 与确认门指纹都只需要"内容变了就变"，不需要抗碰撞强度。
//
// 为什么放这里而不是各自 cpp 的匿名命名空间：确认门（dispatcher_tools_call.cpp）
// 与 etag（dispatcher.cpp 的 _visible_etag）都要用同一个哈希。两处各写一份的话，
// "参数没变却要重新确认"或"参数变了却复用了旧 token"这两类 bug 只会在改动一边时
// 才暴露出来。
inline uint32_t fnv1a(uint32_t p_hash, const String &p_text) {
	uint32_t h = p_hash;
	for (int i = 0; i < p_text.length(); i++) {
		h ^= uint32_t(p_text[i]);
		h *= 16777619u;
	}
	return h;
}

inline String hex8(uint32_t p_value) {
	return String::num_uint64(p_value, 16).pad_zeros(8);
}

// 确认门的两个常量（specs/capabilities.toml [confirmation]）。
//
// kConfirmTtlMs 必须与 specs 的 token_ttl_ms 一致：-32012 的 hint 里写死了
// "30 秒过期"，改这里就得同改 specs 与生成物，否则 agent 会按错的时间窗重试。
constexpr int64_t kConfirmTtlMs = 30000;

// 待确认表的上限。超了按签发序号丢最旧的。
// 256 与 [quotas] max_pending_requests_per_peer 同量级：确认门不该成为
// 唯一能把这个进程的内存撑爆的地方。
constexpr int kMaxPendingConfirms = 256;

} // namespace dispatcher_detail

} // namespace agenthost