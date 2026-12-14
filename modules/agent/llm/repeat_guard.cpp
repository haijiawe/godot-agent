#include "repeat_guard.h"

#include "core/io/json.h"

namespace agent {

static const int ADVISORY_AT[] = { 3, 5, 8 };
static const int REFUSE_AT = 12;

String RepeatGuard::canonical_json(const Variant &p_value) {
	switch (p_value.get_type()) {
		case Variant::DICTIONARY: {
			const Dictionary dict = p_value;
			Array keys = dict.keys();
			keys.sort();
			String out = "{";
			for (int i = 0; i < keys.size(); i++) {
				if (i > 0) {
					out += ",";
				}
				const String key = String(keys[i]);
				out += JSON::stringify(key) + ":" + canonical_json(dict[keys[i]]);
			}
			return out + "}";
		}
		case Variant::ARRAY: {
			const Array array = p_value;
			String out = "[";
			for (int i = 0; i < array.size(); i++) {
				if (i > 0) {
					out += ",";
				}
				out += canonical_json(array[i]);
			}
			return out + "]";
		}
		default:
			return JSON::stringify(p_value, "", false);
	}
}

String RepeatGuard::key_of(const String &p_tool, const Variant &p_args) {
	// `#` cannot appear in a tool identifier, so the concatenation cannot
	// collide with a different (tool, args) pair.
	return p_tool + "#" + canonical_json(p_args);
}

RepeatGuard::Observation RepeatGuard::peek(const String &p_tool, const Variant &p_args) const {
	const String key = key_of(p_tool, p_args);
	const int count = counts.has(key) ? counts[key] + 1 : 1;
	Observation observation;
	observation.count = count;
	if (count >= REFUSE_AT) {
		observation.decision = Decision::Refuse;
		observation.note = "[repeat guard] this is identical call #" + itos(count) + " to `" + p_tool +
				"` since the last user message. It was not run: repeating the same arguments will not produce a new result. Change the arguments, inspect the earlier result, or stop and report what is blocking you.";
		return observation;
	}
	for (int threshold : ADVISORY_AT) {
		if (count == threshold) {
			observation.decision = Decision::Advisory;
			observation.note = "[reminder] this is identical call #" + itos(count) + " to `" + p_tool +
					"` since the last user message. Repeating it with the same arguments rarely returns anything new: read the earlier result, change the arguments, or stop and say what is blocking you.";
			return observation;
		}
	}
	return observation;
}

RepeatGuard::Observation RepeatGuard::observe(const String &p_tool, const Variant &p_args) {
	const String key = key_of(p_tool, p_args);
	const Observation observation = peek(p_tool, p_args);
	counts[key] = observation.count;
	return observation;
}

void RepeatGuard::reset() {
	counts.clear();
}

} // namespace agent
