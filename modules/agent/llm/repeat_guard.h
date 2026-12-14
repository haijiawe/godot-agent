#pragma once

#include "core/string/ustring.h"
#include "core/templates/hash_map.h"
#include "core/variant/variant.h"

namespace agent {

// Port of agent-evolution's loop/repeat.rs. It counts identical tool calls
// since the last user message, reminds on the 3rd/5th/8th occurrence and
// refuses the 12th. The counter is per chat and is reset by a user message.
class RepeatGuard {
public:
	enum class Decision {
		Silent,
		Advisory,
		Refuse,
	};

	struct Observation {
		Decision decision = Decision::Silent;
		int count = 0;
		String note;
	};

	Observation observe(const String &p_tool, const Variant &p_args);
	// Same decision as observe() would make, without consuming a count. The
	// parallel scheduler uses it to fall back to the guarded serial path before
	// a batch can bypass the repeat guard.
	Observation peek(const String &p_tool, const Variant &p_args) const;
	void reset();
	static String key_of(const String &p_tool, const Variant &p_args);
	static String canonical_json(const Variant &p_value);

private:
	HashMap<String, int> counts;
};

} // namespace agent
