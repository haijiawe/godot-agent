/**************************************************************************/
/*  ws_binary.cpp                                                         */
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

// 二进制旁路（docs/05 §8）：把一块大载荷切成 64 KiB 帧，先 JSON 后二进制。
//
// 为什么单独一个 TU：ws_server.cpp 已经贴着 1500 行上限。帧头的字节序、
// 首片/中间片/结束片的 kind 是一组容易写错的规则，集中在这里比散在
// 发送路径里更容易测；IO 线程与主线程两种模式共用同一个 make_frame。

#include "io/ws_server.h"

#include "core/error/error_macros.h"

#include <cstring>

namespace agenthost {

namespace {

// 64 KiB 是"一帧不会撑爆对端缓冲"与"分片数不爆炸"的折中。
constexpr int kBinaryChunkBytes = 64 * 1024;

} // namespace

void WSServer::send_binary(int p_peer_id, uint64_t p_stream_id, const Vector<uint8_t> &p_data) {
	if (p_data.is_empty()) {
		return;
	}
	const uint32_t total = (uint32_t)p_data.size();

	auto make_frame = [&](uint8_t p_kind, uint32_t p_offset, uint32_t p_chunk) {
		Vector<uint8_t> frame;
		frame.resize(17 + p_chunk);
		frame.write[0] = p_kind;
		for (int i = 0; i < 8; i++) {
			frame.write[1 + i] = uint8_t((p_stream_id >> (8 * (7 - i))) & 0xFF);
		}
		for (int i = 0; i < 4; i++) {
			frame.write[9 + i] = uint8_t((total >> (8 * (3 - i))) & 0xFF);
			frame.write[13 + i] = uint8_t((p_offset >> (8 * (3 - i))) & 0xFF);
		}
		if (p_chunk > 0) {
			memcpy(frame.ptrw() + 17, p_data.ptr() + p_offset, p_chunk);
		}
		return frame;
	};

	if (io_thread != nullptr) {
		uint32_t offset = 0;
		bool first = true;
		while (offset < total) {
			const uint32_t chunk = MIN<uint32_t>(kBinaryChunkBytes, total - offset);
			WSServer::OutMsg m;
			m.kind = WSServer::OutMsg::Binary;
			m.peer_id = p_peer_id;
			m.bytes = make_frame(first ? 0x01 : 0x02, offset, chunk);
			WSServer::_enqueue_out(m);
			offset += chunk;
			first = false;
		}
		WSServer::OutMsg end;
		end.kind = WSServer::OutMsg::Binary;
		end.peer_id = p_peer_id;
		end.bytes = make_frame(0x03, total, 0);
		WSServer::_enqueue_out(end);
		return;
	}

	uint32_t offset = 0;
	bool first = true;
	while (offset < total) {
		const uint32_t chunk = MIN<uint32_t>(kBinaryChunkBytes, total - offset);
		const Vector<uint8_t> frame = make_frame(first ? 0x01 : 0x02, offset, chunk);
		if (!_send_binary_frame_by_id(p_peer_id, frame)) {
			return;
		}
		offset += chunk;
		first = false;
	}
	const Vector<uint8_t> end = make_frame(0x03, total, 0);
	_send_binary_frame_by_id(p_peer_id, end);
}

} // namespace agenthost
