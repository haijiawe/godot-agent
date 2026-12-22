#pragma once

#include "core/os/os.h"
#include "core/typedefs.h"

// Polling helper for non-blocking loops (HTTPClient, subprocess pipes, navmesh
// rebuilds). Starts at 1 ms for low latency, then backs off exponentially up
// to the caller's cap so waiting does not wake the process 1000 times/second.
class PollBackoff {
	int m_delay_usec = 1000;
	int m_cap_usec = 8000;

public:
	explicit PollBackoff(int p_max_delay_ms = 8) : m_cap_usec(MAX(1, p_max_delay_ms) * 1000) {}

	void wait() {
		OS::get_singleton()->delay_usec(m_delay_usec);
		m_delay_usec = MIN(m_delay_usec * 2, m_cap_usec);
	}

	void reset() { m_delay_usec = 1000; }
};

