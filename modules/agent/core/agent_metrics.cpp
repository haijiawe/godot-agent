/**************************************************************************/
/*  agent_metrics.cpp                                                     */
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

#include "core/agent_metrics.h"

#include "core/io/json.h"
#include "core/os/os.h"
#include "core/string/print_string.h"
#include "core/templates/sort_array.h"

namespace agent {

namespace {

int _percentile_index(int p_size, int p_percent) {
	if (p_size <= 1) {
		return 0;
	}
	const int index = ((p_size - 1) * p_percent + 50) / 100;
	return CLAMP(index, 0, p_size - 1);
}

} // namespace

AgentMetrics &AgentMetrics::singleton() {
	static AgentMetrics instance;
	return instance;
}

bool AgentMetrics::trace_enabled() {
	static const bool enabled = OS::get_singleton() != nullptr && OS::get_singleton()->has_environment("AGENT_PERF_TRACE");
	return enabled;
}

void AgentMetrics::record_us(const StringName &p_metric, uint64_t p_usec) {
	if (p_metric.is_empty()) {
		return;
	}
	Series &s = series[p_metric];
	s.count += 1;
	s.total_usec += p_usec;
	s.min_usec = MIN(s.min_usec, p_usec);
	s.max_usec = MAX(s.max_usec, p_usec);
	s.last_usec = p_usec;
	s.last_at_usec = OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_usec() : 0;
	if (s.samples.size() < kMaxSamples) {
		s.samples.push_back(p_usec);
	} else {
		s.samples.write[s.next_sample] = p_usec;
		s.next_sample = (s.next_sample + 1) % kMaxSamples;
	}
}

void AgentMetrics::increment(const StringName &p_counter, int64_t p_delta) {
	if (p_counter.is_empty()) {
		return;
	}
	counters[p_counter] += p_delta;
}

void AgentMetrics::set_gauge(const StringName &p_gauge, double p_value) {
	if (p_gauge.is_empty()) {
		return;
	}
	gauges[p_gauge] = p_value;
}

Dictionary AgentMetrics::snapshot() const {
	Dictionary out;
	out["ok"] = true;
	out["trace"] = trace_enabled();

	Dictionary metrics_out;
	Vector<StringName> names;
	names.reserve(series.size());
	for (const KeyValue<StringName, Series> &E : series) {
		names.push_back(E.key);
	}
	names.sort();
	for (int i = 0; i < names.size(); i++) {
		const Series &s = series[names[i]];
		Dictionary row;
		row["count"] = int64_t(s.count);
		row["total_ms"] = double(s.total_usec) / 1000.0;
		row["min_ms"] = s.count > 0 ? double(s.min_usec) / 1000.0 : 0.0;
		row["max_ms"] = double(s.max_usec) / 1000.0;
		row["mean_ms"] = s.count > 0 ? double(s.total_usec) / double(s.count) / 1000.0 : 0.0;
		row["last_ms"] = double(s.last_usec) / 1000.0;
		row["last_at_ms"] = double(s.last_at_usec) / 1000.0;
		const int sample_count = s.samples.size();
		row["samples"] = sample_count;
		if (sample_count > 0) {
			Vector<uint64_t> sorted = s.samples;
			SortArray<uint64_t> sort;
			sort.sort(sorted.ptrw(), sorted.size());
			row["p50_ms"] = double(sorted[_percentile_index(sample_count, 50)]) / 1000.0;
			row["p95_ms"] = double(sorted[_percentile_index(sample_count, 95)]) / 1000.0;
			row["p99_ms"] = double(sorted[_percentile_index(sample_count, 99)]) / 1000.0;
		}
		metrics_out[String(names[i])] = row;
	}
	out["metrics"] = metrics_out;

	Dictionary counters_out;
	Vector<StringName> counter_names;
	counter_names.reserve(counters.size());
	for (const KeyValue<StringName, int64_t> &E : counters) {
		counter_names.push_back(E.key);
	}
	counter_names.sort();
	for (int i = 0; i < counter_names.size(); i++) {
		counters_out[String(counter_names[i])] = counters[counter_names[i]];
	}
	out["counters"] = counters_out;

	Dictionary gauges_out;
	Vector<StringName> gauge_names;
	gauge_names.reserve(gauges.size());
	for (const KeyValue<StringName, double> &E : gauges) {
		gauge_names.push_back(E.key);
	}
	gauge_names.sort();
	for (int i = 0; i < gauge_names.size(); i++) {
		gauges_out[String(gauge_names[i])] = gauges[gauge_names[i]];
	}
	out["gauges"] = gauges_out;
	return out;
}

void AgentMetrics::trace_snapshot(const String &p_tag) const {
	if (!trace_enabled()) {
		return;
	}
	const String line = "AGENT_METRICS" + (p_tag.is_empty() ? String() : " " + p_tag) + " " + JSON::stringify(snapshot());
	print_line(line);
}

void AgentMetrics::reset() {
	series.clear();
	counters.clear();
	gauges.clear();
}

ScopedMetricTimer::ScopedMetricTimer(const StringName &p_metric) :
		metric(p_metric) {
	if (!metric.is_empty() && OS::get_singleton() != nullptr) {
		started_usec = OS::get_singleton()->get_ticks_usec();
		active = true;
	}
}

ScopedMetricTimer::~ScopedMetricTimer() {
	if (!active || OS::get_singleton() == nullptr) {
		return;
	}
	const uint64_t now = OS::get_singleton()->get_ticks_usec();
	AgentMetrics::singleton().record_us(metric, now >= started_usec ? now - started_usec : 0);
}

} // namespace agent
