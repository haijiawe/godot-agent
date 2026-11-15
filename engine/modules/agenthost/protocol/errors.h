// errors.h — 错误码的手写薄封装（协议层内部使用）。
//
// 这里**不许出现任何错误码数值**：数值只有一处，在 errors.gen.h（由
// tools/gen-protocol.py 从 specs/protocol.toml 生成）。本文件只做
// enum ↔ 线上整数 的搬运，所以增删错误码永远不需要改这里。
//
// 为什么还要这一层：编解码器拿到的是 JSON 里的整数，需要转成强类型再去查
// 消息与 hint；把 switch 散在 codec/frame 各处就又变成"同一个决定写两遍"。

#pragma once

#include "errors.gen.h"

#include <optional>

namespace agenthost::rpc {

// 线上整数 → 强类型错误码。
// 未知码返回 nullopt：调用方自己决定兜底方式（例如归一化成 internal_error
// 并把原始 code 放进 data.original_code，而不是在这里猜一个"最近的"错误码）。
inline std::optional<ErrorCode> from_wire(int code) {
	switch (code) {
		case static_cast<int>(ErrorCode::ParseError):
			return ErrorCode::ParseError;
		case static_cast<int>(ErrorCode::InvalidRequest):
			return ErrorCode::InvalidRequest;
		case static_cast<int>(ErrorCode::MethodNotFound):
			return ErrorCode::MethodNotFound;
		case static_cast<int>(ErrorCode::InvalidParams):
			return ErrorCode::InvalidParams;
		case static_cast<int>(ErrorCode::InternalError):
			return ErrorCode::InternalError;
		case static_cast<int>(ErrorCode::Timeout):
			return ErrorCode::Timeout;
		case static_cast<int>(ErrorCode::Busy):
			return ErrorCode::Busy;
		case static_cast<int>(ErrorCode::CapabilityDenied):
			return ErrorCode::CapabilityDenied;
		case static_cast<int>(ErrorCode::Cancelled):
			return ErrorCode::Cancelled;
		case static_cast<int>(ErrorCode::ToolNotVisible):
			return ErrorCode::ToolNotVisible;
		case static_cast<int>(ErrorCode::StaleHandle):
			return ErrorCode::StaleHandle;
		case static_cast<int>(ErrorCode::NotFound):
			return ErrorCode::NotFound;
		case static_cast<int>(ErrorCode::PathDenied):
			return ErrorCode::PathDenied;
		case static_cast<int>(ErrorCode::Unsupported):
			return ErrorCode::Unsupported;
		case static_cast<int>(ErrorCode::VersionMismatch):
			return ErrorCode::VersionMismatch;
		case static_cast<int>(ErrorCode::PreconditionFailed):
			return ErrorCode::PreconditionFailed;
		case static_cast<int>(ErrorCode::ConfirmationRequired):
			return ErrorCode::ConfirmationRequired;
		case static_cast<int>(ErrorCode::QuotaExceeded):
			return ErrorCode::QuotaExceeded;
		case static_cast<int>(ErrorCode::Conflict):
			return ErrorCode::Conflict;
	}
	return std::nullopt;
}

// 强类型 → 线上整数（JSON-RPC 的 error.code）。
inline int wire_code(ErrorCode code) {
	return static_cast<int>(code);
}

} // namespace agenthost::rpc