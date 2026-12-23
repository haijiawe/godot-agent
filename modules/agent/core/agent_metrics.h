/**************************************************************************/
/*  agent_metrics.h                                                       */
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

#pragma once

#include "core/string/string_name.h"
#include "core/string/ustring.h"
#include "core/templates/hash_map.h"
#include "core/templates/vector.h"
#include "core/variant/dictionary.h"

#include <cstdint>

namespace agent {

// Process-wide timing/counter store for the agent module (S0 observability).
// Main thread only: every producer (dock refresh, state projection, tool
// dispatch, runtime request) already runs on the main thread, so no lock is
// taken and nothing is shared with the external bridge worker threads.
class AgentMetrics {
public:
	static AgentMetrics &singleton();

	// True when AGENT_PERF_TRACE is set in the process environment.
	static bool trace_enabled();

	void record_us(const StringName &p_metric, uint64_t p_usec);
	void increment(const StringName &p_counter, int64_t p_delta = 1);
	void set_gauge(const StringName &p_gauge, double p_value);

	// { "ok": true, "metrics": { name: { count, total_ms, min_ms, max_ms,
	//   mean_ms, p50_ms, p95_ms, p99_ms, last_ms, last_at_ms, samples } },
	//   "counters": { name: value }, "gauges": { name: value },
	//   "trace": bool }
	Dictionary snapshot() const;

	// Prints one line "AGENT_METRICS <json>" when AGENT_PERF_TRACE is set.
	void trace_snapshot(const String &p_tag = String()) const;

	void reset();

private:
	struct Series {
		uint64_t count = 0;
		uint64_t total_usec = 0;
		uint64_t min_usec = UINT64_MAX;
		uint64_t max_usec = 0;
		uint64_t last_usec = 0;
		uint64_t last_at_usec = 0;
		Vector<uint64_t> samples;
		int next_sample = 0;
	};

	static constexpr int kMaxSamples = 512;

	HashMap<StringName, Series> series;
	HashMap<StringName, int64_t> counters;
	HashMap<StringName, double> gauges;
};

// RAII timer: records elapsed microseconds into AgentMetrics on scope exit.
class ScopedMetricTimer {
public:
	explicit ScopedMetricTimer(const StringName &p_metric);
	~ScopedMetricTimer();

	ScopedMetricTimer(const ScopedMetricTimer &) = delete;
	ScopedMetricTimer &operator=(const ScopedMetricTimer &) = delete;

private:
	StringName metric;
	uint64_t started_usec = 0;
	bool active = false;
};

} // namespace agent
