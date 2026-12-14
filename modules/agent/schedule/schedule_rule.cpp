#include "schedule/schedule_rule.h"

#include "core/os/time.h"
#include "core/string/print_string.h"

namespace agent {

namespace {

constexpr int64_t MS_PER_SECOND = 1000;
constexpr int64_t MS_PER_MINUTE = 60 * MS_PER_SECOND;
constexpr int64_t MS_PER_HOUR = 60 * MS_PER_MINUTE;
constexpr int64_t MS_PER_DAY = 24 * MS_PER_HOUR;

// One period of a rule, resolved from DTSTART. Holding the parts instead of the
// instant keeps every branch of the walk arithmetic on plain integers.
struct Anchor {
	int64_t day = 0;
	int year = 1970;
	int month = 1;
	int day_of_month = 1;
	int hour = 0;
	int minute = 0;
	int weekday = 0; // Monday is zero.
};

int64_t _floor_div(int64_t p_a, int64_t p_b) {
	const int64_t q = p_a / p_b;
	if ((p_a % p_b != 0) && ((p_a < 0) != (p_b < 0))) {
		return q - 1;
	}
	return q;
}

// Days since 1970-01-01 from a proleptic Gregorian date (Howard Hinnant's
// days_from_civil). Thirty lines that can be checked against a table beat a
// date library with the same answer.
int64_t _days_from_civil(int p_y, int p_m, int p_d) {
	p_y -= p_m <= 2 ? 1 : 0;
	const int era = (p_y >= 0 ? p_y : p_y - 399) / 400;
	const int yoe = p_y - era * 400;
	const int doy = (153 * (p_m + (p_m > 2 ? -3 : 9)) + 2) / 5 + p_d - 1;
	const int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return int64_t(era) * 146097 + int64_t(doe) - 719468;
}

void _civil_from_days(int64_t p_days, int &r_y, int &r_m, int &r_d) {
	const int64_t z = p_days + 719468;
	const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
	const int64_t doe = z - era * 146097;
	const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	const int64_t year = yoe + era * 400;
	const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	const int64_t mp = (5 * doy + 2) / 153;
	r_d = int(doy - (153 * mp + 2) / 5 + 1);
	r_m = int(mp < 10 ? mp + 3 : mp - 9);
	r_y = int(year + (r_m <= 2 ? 1 : 0));
}

int _weekday_from_days(int64_t p_days) {
	// 1970-01-01 was a Thursday, which is index 3 when Monday is zero.
	return int(((p_days + 3) % 7 + 7) % 7);
}

bool _is_leap(int p_year) {
	return (p_year % 4 == 0 && p_year % 100 != 0) || p_year % 400 == 0;
}

int _days_in_month(int p_year, int p_month) {
	static const int days[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	if (p_month == 2 && _is_leap(p_year)) {
		return 29;
	}
	return days[CLAMP(p_month, 1, 12) - 1];
}

bool _anchor_from_ms(int64_t p_ms, Anchor &r_anchor) {
	if (p_ms < -62135596800000LL || p_ms > 253402300799999LL) {
		// Outside 0001-01-01..9999-12-31: a rule anchored there cannot produce a
		// date this program can print, so it has no occurrences.
		return false;
	}
	r_anchor.day = _floor_div(p_ms, MS_PER_DAY);
	const int64_t rem = p_ms - r_anchor.day * MS_PER_DAY;
	r_anchor.hour = int(rem / MS_PER_HOUR);
	r_anchor.minute = int((rem % MS_PER_HOUR) / MS_PER_MINUTE);
	_civil_from_days(r_anchor.day, r_anchor.year, r_anchor.month, r_anchor.day_of_month);
	r_anchor.weekday = _weekday_from_days(r_anchor.day);
	return true;
}

int _period_cap(ScheduleFreq p_freq) {
	// Wide enough to cover at least a decade for every frequency, and finite so a
	// rule naming an empty set answers "nothing" instead of hanging.
	switch (p_freq) {
		case ScheduleFreq::SECONDLY:
		case ScheduleFreq::MINUTELY:
		case ScheduleFreq::HOURLY:
			return 500000;
		case ScheduleFreq::DAILY:
			return 3700;
		case ScheduleFreq::WEEKLY:
			return 1000;
		case ScheduleFreq::MONTHLY:
			return 1200;
		case ScheduleFreq::YEARLY:
			return 500;
	}
	return 1000;
}

int64_t _unit_ms(ScheduleFreq p_freq) {
	switch (p_freq) {
		case ScheduleFreq::SECONDLY:
			return MS_PER_SECOND;
		case ScheduleFreq::MINUTELY:
			return MS_PER_MINUTE;
		case ScheduleFreq::HOURLY:
			return MS_PER_HOUR;
		default:
			return 0;
	}
}

void _hour_minute_sets(const ScheduleRule &p_rule, const Anchor &p_anchor, Vector<int> &r_hours, Vector<int> &r_minutes) {
	if (p_rule.by_hour.is_empty()) {
		r_hours.push_back(p_anchor.hour);
	} else {
		r_hours = p_rule.by_hour;
	}
	if (p_rule.by_minute.is_empty()) {
		r_minutes.push_back(p_anchor.minute);
	} else {
		r_minutes = p_rule.by_minute;
	}
}

void _emit_day(int64_t p_day, const Vector<int> &p_hours, const Vector<int> &p_minutes, Vector<int64_t> &r_out) {
	for (int h = 0; h < p_hours.size(); h++) {
		for (int m = 0; m < p_minutes.size(); m++) {
			r_out.push_back(p_day * MS_PER_DAY + int64_t(p_hours[h]) * MS_PER_HOUR + int64_t(p_minutes[m]) * MS_PER_MINUTE);
		}
	}
}

bool _by_day_has(const ScheduleRule &p_rule, int p_weekday) {
	for (int i = 0; i < p_rule.by_day.size(); i++) {
		if (p_rule.by_day[i] == p_weekday) {
			return true;
		}
	}
	return false;
}

bool _small_set_has(const Vector<int> &p_set, int p_value) {
	for (int i = 0; i < p_set.size(); i++) {
		if (p_set[i] == p_value) {
			return true;
		}
	}
	return false;
}

// The candidate instants one `FREQ` period contributes, already filtered by the
// BY* parts and in the order the series will emit them.
void _period_candidates(const ScheduleRule &p_rule, const Anchor &p_anchor, int64_t p_start_ms, int p_index, Vector<int64_t> &r_out) {
	switch (p_rule.freq) {
		case ScheduleFreq::SECONDLY:
		case ScheduleFreq::MINUTELY:
		case ScheduleFreq::HOURLY: {
			const int64_t at = p_start_ms + p_index * int64_t(p_rule.interval) * _unit_ms(p_rule.freq);
			const int64_t day = _floor_div(at, MS_PER_DAY);
			const int64_t rem = at - day * MS_PER_DAY;
			const int hour = int(rem / MS_PER_HOUR);
			const int minute = int((rem % MS_PER_HOUR) / MS_PER_MINUTE);
			if (!p_rule.by_day.is_empty() && !_by_day_has(p_rule, _weekday_from_days(day))) {
				return;
			}
			if (!p_rule.by_hour.is_empty() && !_small_set_has(p_rule.by_hour, hour)) {
				return;
			}
			if (!p_rule.by_minute.is_empty() && !_small_set_has(p_rule.by_minute, minute)) {
				return;
			}
			r_out.push_back(at);
			return;
		}
		case ScheduleFreq::DAILY: {
			const int64_t day = p_anchor.day + p_index * int64_t(p_rule.interval);
			if (!p_rule.by_day.is_empty() && !_by_day_has(p_rule, _weekday_from_days(day))) {
				return;
			}
			Vector<int> hours;
			Vector<int> minutes;
			_hour_minute_sets(p_rule, p_anchor, hours, minutes);
			_emit_day(day, hours, minutes, r_out);
			return;
		}
		case ScheduleFreq::WEEKLY: {
			const int64_t week_start = p_anchor.day - p_anchor.weekday + p_index * 7 * int64_t(p_rule.interval);
			Vector<int> hours;
			Vector<int> minutes;
			_hour_minute_sets(p_rule, p_anchor, hours, minutes);
			if (p_rule.by_day.is_empty()) {
				_emit_day(week_start + p_anchor.weekday, hours, minutes, r_out);
				return;
			}
			for (int i = 0; i < p_rule.by_day.size(); i++) {
				_emit_day(week_start + p_rule.by_day[i], hours, minutes, r_out);
			}
			return;
		}
		case ScheduleFreq::MONTHLY: {
			const int64_t month_index = int64_t(p_anchor.year) * 12 + (p_anchor.month - 1) + p_index * int64_t(p_rule.interval);
			const int year = int(_floor_div(month_index, 12));
			const int month = int(month_index - int64_t(year) * 12) + 1;
			if (year < 1 || year > 9999) {
				return;
			}
			const int last = _days_in_month(year, month);
			Vector<int> hours;
			Vector<int> minutes;
			_hour_minute_sets(p_rule, p_anchor, hours, minutes);
			if (p_rule.by_day.is_empty()) {
				_emit_day(_days_from_civil(year, month, MIN(p_anchor.day_of_month, last)), hours, minutes, r_out);
				return;
			}
			for (int day = 1; day <= last; day++) {
				if (_by_day_has(p_rule, _weekday_from_days(_days_from_civil(year, month, day)))) {
					_emit_day(_days_from_civil(year, month, day), hours, minutes, r_out);
				}
			}
			return;
		}
		case ScheduleFreq::YEARLY: {
			const int year = p_anchor.year + int(p_index * int64_t(p_rule.interval));
			if (year < 1 || year > 9999) {
				return;
			}
			const int month = p_anchor.month;
			const int last = _days_in_month(year, month);
			Vector<int> hours;
			Vector<int> minutes;
			_hour_minute_sets(p_rule, p_anchor, hours, minutes);
			if (p_rule.by_day.is_empty()) {
				_emit_day(_days_from_civil(year, month, MIN(p_anchor.day_of_month, last)), hours, minutes, r_out);
				return;
			}
			for (int day = 1; day <= last; day++) {
				if (_by_day_has(p_rule, _weekday_from_days(_days_from_civil(year, month, day)))) {
					_emit_day(_days_from_civil(year, month, day), hours, minutes, r_out);
				}
			}
			return;
		}
	}
}

// `Vector<T>` in this engine has no sort, and these sets are a handful of
// integers, so an insertion sort is both enough and dependency-free.
void _sort_ints(Vector<int> &r_values) {
	for (int i = 1; i < r_values.size(); i++) {
		const int value = r_values[i];
		int j = i - 1;
		while (j >= 0 && r_values[j] > value) {
			r_values.write[j + 1] = r_values[j];
			j--;
		}
		r_values.write[j + 1] = value;
	}
}

void _sort_ms(Vector<int64_t> &r_values) {
	for (int i = 1; i < r_values.size(); i++) {
		const int64_t value = r_values[i];
		int j = i - 1;
		while (j >= 0 && r_values[j] > value) {
			r_values.write[j + 1] = r_values[j];
			j--;
		}
		r_values.write[j + 1] = value;
	}
}

String _two(int p_value) {
	return p_value < 10 ? String("0") + itos(p_value) : itos(p_value);
}

} // namespace

String schedule_freq_name(ScheduleFreq p_freq) {
	switch (p_freq) {
		case ScheduleFreq::SECONDLY:
			return "SECONDLY";
		case ScheduleFreq::MINUTELY:
			return "MINUTELY";
		case ScheduleFreq::HOURLY:
			return "HOURLY";
		case ScheduleFreq::DAILY:
			return "DAILY";
		case ScheduleFreq::WEEKLY:
			return "WEEKLY";
		case ScheduleFreq::MONTHLY:
			return "MONTHLY";
		case ScheduleFreq::YEARLY:
			return "YEARLY";
	}
	return "DAILY";
}

bool schedule_freq_parse(const String &p_text, ScheduleFreq &r_freq) {
	const String text = p_text.strip_edges().to_upper();
	if (text == "SECONDLY") {
		r_freq = ScheduleFreq::SECONDLY;
	} else if (text == "MINUTELY") {
		r_freq = ScheduleFreq::MINUTELY;
	} else if (text == "HOURLY") {
		r_freq = ScheduleFreq::HOURLY;
	} else if (text == "DAILY") {
		r_freq = ScheduleFreq::DAILY;
	} else if (text == "WEEKLY") {
		r_freq = ScheduleFreq::WEEKLY;
	} else if (text == "MONTHLY") {
		r_freq = ScheduleFreq::MONTHLY;
	} else if (text == "YEARLY") {
		r_freq = ScheduleFreq::YEARLY;
	} else {
		return false;
	}
	return true;
}

bool _weekday_parse(const String &p_text, int &r_index) {
	static const char *names[7] = { "MO", "TU", "WE", "TH", "FR", "SA", "SU" };
	const String text = p_text.strip_edges().to_upper();
	for (int i = 0; i < 7; i++) {
		if (text == names[i]) {
			r_index = i;
			return true;
		}
	}
	return false;
}

ScheduleRuleParse schedule_rule_parse(const String &p_text) {
	ScheduleRuleParse out;
	String body = p_text.strip_edges();
	// `RRULE:` is the property name operators paste along with the value.
	const int colon = body.find(":");
	if (colon > 0 && body.substr(0, colon).strip_edges().to_upper() == "RRULE") {
		body = body.substr(colon + 1).strip_edges();
	}
	if (body.is_empty()) {
		out.error = "rrule: the rule is empty";
		return out;
	}

	bool has_freq = false;
	Vector<String> seen;
	const Vector<String> parts = body.split(";", false);
	for (int i = 0; i < parts.size(); i++) {
		const String part = parts[i].strip_edges();
		if (part.is_empty()) {
			continue;
		}
		const int eq = part.find("=");
		if (eq <= 0) {
			out.error = "rrule: " + part + " is not a KEY=VALUE part";
			return out;
		}
		const String key = part.substr(0, eq).strip_edges().to_upper();
		const String value = part.substr(eq + 1).strip_edges();
		if (key.is_empty() || value.is_empty()) {
			out.error = "rrule: " + part + " is not a KEY=VALUE part";
			return out;
		}
		// Two of the same part is ambiguous, and preferring one of them would
		// make two readers disagree about the same text.
		if (seen.has(key)) {
			out.error = "rrule: " + key + " appears twice";
			return out;
		}
		seen.push_back(key);

		if (key == "FREQ") {
			if (!schedule_freq_parse(value, out.rule.freq)) {
				out.error = "rrule: unknown FREQ " + value;
				return out;
			}
			has_freq = true;
		} else if (key == "INTERVAL") {
			if (!value.is_valid_int()) {
				out.error = "rrule: INTERVAL=" + value + " is not a number";
				return out;
			}
			const int parsed = value.to_int();
			if (parsed < 1) {
				out.error = "rrule: INTERVAL must be at least 1";
				return out;
			}
			out.rule.interval = parsed;
		} else if (key == "BYDAY") {
			const Vector<String> items = value.split(",", false);
			if (items.is_empty()) {
				out.error = "rrule: BYDAY " + value + " has an empty day";
				return out;
			}
			for (int j = 0; j < items.size(); j++) {
				const String item = items[j].strip_edges();
				if (item.is_empty()) {
					out.error = "rrule: BYDAY " + value + " has an empty day";
					return out;
				}
				// `1MO` / `-1FR` mean "first / last Monday of the month". Accepting
				// the text without that meaning would fire on the wrong day.
				const char32_t first = item[0];
				if ((first >= '0' && first <= '9') || first == '+' || first == '-') {
					out.error = "rrule: BYDAY " + item + " uses an ordinal, which is not part of this subset";
					return out;
				}
				int weekday = 0;
				if (!_weekday_parse(item, weekday)) {
					out.error = "rrule: unknown BYDAY " + item;
					return out;
				}
				if (!out.rule.by_day.has(weekday)) {
					out.rule.by_day.push_back(weekday);
				}
			}
			_sort_ints(out.rule.by_day);
		} else if (key == "BYHOUR" || key == "BYMINUTE") {
			const int max = key == "BYHOUR" ? 23 : 59;
			const Vector<String> items = value.split(",", false);
			Vector<int> &target = key == "BYHOUR" ? out.rule.by_hour : out.rule.by_minute;
			for (int j = 0; j < items.size(); j++) {
				const String item = items[j].strip_edges();
				if (!item.is_valid_int()) {
					out.error = "rrule: " + key + "=" + value + " is not a number";
					return out;
				}
				const int parsed = item.to_int();
				if (parsed < 0 || parsed > max) {
					out.error = "rrule: " + key + " " + itos(parsed) + " is outside 0.." + itos(max);
					return out;
				}
				if (!target.has(parsed)) {
					target.push_back(parsed);
				}
			}
			_sort_ints(target);
		} else if (key == "COUNT") {
			if (!value.is_valid_int()) {
				out.error = "rrule: COUNT=" + value + " is not a number";
				return out;
			}
			const int parsed = value.to_int();
			if (parsed < 1) {
				out.error = "rrule: COUNT must be at least 1";
				return out;
			}
			out.rule.count = parsed;
		} else if (key == "UNTIL") {
			// `YYYYMMDDTHHMMSSZ`, or a bare `YYYYMMDD` meaning 00:00:00Z.
			const String text = value.to_upper().trim_suffix("Z");
			const int t = text.find("T");
			const String date_part = t >= 0 ? text.substr(0, t) : text;
			const String time_part = t >= 0 ? text.substr(t + 1) : String("000000");
			if (date_part.length() != 8 || time_part.length() != 6 ||
					!date_part.is_valid_int() || !time_part.is_valid_int()) {
				out.error = "rrule: UNTIL " + value + " is not YYYYMMDDTHHMMSSZ";
				return out;
			}
			const int year = date_part.substr(0, 4).to_int();
			const int month = date_part.substr(4, 2).to_int();
			const int day = date_part.substr(6, 2).to_int();
			const int hour = time_part.substr(0, 2).to_int();
			const int minute = time_part.substr(2, 2).to_int();
			const int second = time_part.substr(4, 2).to_int();
			if (month < 1 || month > 12 || day < 1 || day > _days_in_month(year, month) ||
					hour > 23 || minute > 59 || second > 59) {
				out.error = "rrule: UNTIL " + value + " is not a real instant";
				return out;
			}
			out.rule.until_ms = _days_from_civil(year, month, day) * MS_PER_DAY +
					int64_t(hour) * MS_PER_HOUR + int64_t(minute) * MS_PER_MINUTE + int64_t(second) * MS_PER_SECOND;
		} else {
			out.error = "rrule: " + key + " is not part of this subset";
			return out;
		}
	}

	if (!has_freq) {
		out.error = "rrule: FREQ is required";
		return out;
	}
	// The RFC forbids both, and silently preferring one would turn one text into
	// two schedules depending on who read it.
	if (out.rule.count > 0 && out.rule.until_ms > 0) {
		out.error = "rrule: COUNT and UNTIL cannot both be given";
		return out;
	}
	out.ok = true;
	return out;
}

Vector<int64_t> schedule_rule_occurrences(const ScheduleRule &p_rule, int64_t p_start_ms, int64_t p_after_ms, int p_limit) {
	Vector<int64_t> out;
	const int limit = MIN(p_limit, 10000);
	if (limit <= 0 || p_rule.interval < 1) {
		return out;
	}
	Anchor anchor;
	if (!_anchor_from_ms(p_start_ms, anchor)) {
		return out;
	}
	const int cap = _period_cap(p_rule.freq);
	int emitted = 0;
	for (int index = 0; index < cap; index++) {
		Vector<int64_t> candidates;
		_period_candidates(p_rule, anchor, p_start_ms, index, candidates);
		if (candidates.is_empty()) {
			continue;
		}
		_sort_ms(candidates);
		for (int i = 0; i < candidates.size(); i++) {
			const int64_t at = candidates[i];
			// DTSTART is the start line, not the first occurrence.
			if (at <= p_start_ms) {
				continue;
			}
			if (p_rule.until_ms > 0 && at > p_rule.until_ms) {
				return out;
			}
			emitted++;
			if (p_rule.count > 0 && emitted > p_rule.count) {
				return out;
			}
			if (at > p_after_ms) {
				out.push_back(at);
				if (out.size() >= limit) {
					return out;
				}
			}
		}
	}
	return out;
}

bool schedule_rule_next_after(const ScheduleRule &p_rule, int64_t p_start_ms, int64_t p_after_ms, int64_t &r_next_ms) {
	const Vector<int64_t> next = schedule_rule_occurrences(p_rule, p_start_ms, p_after_ms, 1);
	if (next.is_empty()) {
		return false;
	}
	r_next_ms = next[0];
	return true;
}

String schedule_format_ms(int64_t p_ms) {
	Anchor anchor;
	if (!_anchor_from_ms(p_ms, anchor)) {
		return itos(p_ms);
	}
	return itos(anchor.year) + "-" + _two(anchor.month) + "-" + _two(anchor.day_of_month) + " " +
			_two(anchor.hour) + ":" + _two(anchor.minute) + "Z";
}

int64_t schedule_now_ms() {
	if (Time::get_singleton() == nullptr) {
		return 0;
	}
	return int64_t(Time::get_singleton()->get_unix_time_from_system() * 1000.0);
}

} // namespace agent