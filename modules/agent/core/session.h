#pragma once

#include "core/capability.h"

#include "core/string/ustring.h"

#include <atomic>
#include <cstdint>

namespace agent {

// Cooperative cancellation. Tool entry points and long loops check this flag;
// atomic operations cannot be interrupted halfway (docs/02 §3.5).
class CancelToken {
	std::atomic<bool> cancelled{ false };
	String reason;

public:
	void cancel(const String &p_reason);
	void reset();
	bool is_cancelled() const { return cancelled.load(std::memory_order_relaxed); }
	String get_reason() const { return reason; }
};

// One session owns its capability mask, cancellation state and write lock.
// Sessions never own UI controls; snapshots are read by the dock.
struct AgentSession {
	String id;
	String tier;
	String mode;
	CapabilitySet capabilities;
	int max_tier = 1;
	uint64_t created_ms = 0;
	CancelToken cancel;

	bool write_active = false;
	String write_tool;
	uint64_t write_started_ms = 0;
};

} // namespace agent
