#pragma once

#include "core/tool.h"

namespace agent {

// The recurrence subset in `schedule_rule.cpp`: FREQ, INTERVAL, BYDAY, BYHOUR,
// BYMINUTE, COUNT, UNTIL. Nothing here reads a clock — DTSTART and "now" both
// arrive as epoch milliseconds — so an occurrence table is a deterministic
// oracle rather than a function of the day the test runs.
enum class ScheduleFreq {
	SECONDLY,
	MINUTELY,
	HOURLY,
	DAILY,
	WEEKLY,
	MONTHLY,
	YEARLY,
};

String schedule_freq_name(ScheduleFreq p_freq);
bool schedule_freq_parse(const String &p_text, ScheduleFreq &r_freq);

struct ScheduleRule {
	ScheduleFreq freq = ScheduleFreq::DAILY;
	int interval = 1;
	// Monday is zero. Empty means "the anchor's own day" for weekly and
	// "every day" for daily.
	Vector<int> by_day;
	// Empty means the anchor's hour / minute.
	Vector<int> by_hour;
	Vector<int> by_minute;
	// -1 means unset. COUNT and UNTIL are mutually exclusive, as the RFC says.
	int count = -1;
	// 0 means unset.
	int64_t until_ms = 0;
};

struct ScheduleRuleParse {
	bool ok = false;
	String error;
	ScheduleRule rule;
};

// Parses the rule text exactly as written. A leading `RRULE:` is allowed
// because operators paste lines out of calendar files.
ScheduleRuleParse schedule_rule_parse(const String &p_text);

// The first occurrence strictly after `p_after_ms`, or false when the rule has
// no more (exhausted, past UNTIL, or outside the walk bound).
bool schedule_rule_next_after(const ScheduleRule &p_rule, int64_t p_start_ms, int64_t p_after_ms, int64_t &r_next_ms);

// Up to `p_limit` occurrences in ascending order, all strictly after
// `p_after_ms`. Always terminates: every walk has a period cap.
Vector<int64_t> schedule_rule_occurrences(const ScheduleRule &p_rule, int64_t p_start_ms, int64_t p_after_ms, int p_limit);

// Calendar helpers, exposed because the store and the tools print the same
// instants the walk compares.
String schedule_format_ms(int64_t p_ms);
int64_t schedule_now_ms();

} // namespace agent