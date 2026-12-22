#pragma once

// B3: typed, read-only view over a tool call's `args` dictionary.
//
// Tool handlers used to read every argument with `args.get("name", default)`
// and a free conversion at each call site. That hid the expected type in a
// cast, defaulted silently on a missing or misspelled key, and turned a wrong
// argument type into a Godot conversion error far from the tool's contract.
// ArgsView keeps the dictionary as the wire format (it is still what the model
// and external callers send) but gives each read an explicit type.
//
// The view holds a reference to the caller's dictionary and must not outlive
// it. Reads never mutate the dictionary and never insert defaults.

#include "core/string/ustring.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"
#include "core/variant/variant.h"

namespace agent {

class ArgsView {
public:
	explicit ArgsView(const Dictionary &p_args) :
			args(p_args) {}

	// True only when the key exists with a non-nil value.
	bool has(const String &p_key) const {
		const Variant v = args.get(p_key, Variant());
		return v.get_type() != Variant::NIL;
	}

	// String argument. Numbers and booleans convert the same way the previous
	// `String(args.get(...))` casts did; a missing key returns p_default.
	String str(const String &p_key, const String &p_default = String()) const {
		const Variant v = args.get(p_key, Variant());
		if (v.get_type() == Variant::NIL) {
			return p_default;
		}
		return String(v);
	}

	// Boolean argument. Only a real bool (or a number) counts; a missing key or
	// nil returns p_default, matching `bool(args.get(key, default))`.
	bool boolean(const String &p_key, bool p_default = false) const {
		const Variant v = args.get(p_key, Variant());
		if (v.get_type() == Variant::NIL) {
			return p_default;
		}
		return bool(v);
	}

	// Integer argument. Floats and numeric strings convert like `int(...)`.
	int integer(const String &p_key, int p_default = 0) const {
		const Variant v = args.get(p_key, Variant());
		if (v.get_type() == Variant::NIL) {
			return p_default;
		}
		return int(v);
	}

	int64_t integer64(const String &p_key, int64_t p_default = 0) const {
		const Variant v = args.get(p_key, Variant());
		if (v.get_type() == Variant::NIL) {
			return p_default;
		}
		return int64_t(v);
	}

	double number(const String &p_key, double p_default = 0.0) const {
		const Variant v = args.get(p_key, Variant());
		if (v.get_type() == Variant::NIL) {
			return p_default;
		}
		return double(v);
	}

	// True when the key holds an array (the `get(...).get_type() == ARRAY`
	// pattern used by tools that validate a list argument).
	bool is_array(const String &p_key) const {
		return args.get(p_key, Variant()).get_type() == Variant::ARRAY;
	}

	// Array argument; missing or non-array yields an empty array.
	Array array(const String &p_key) const {
		const Variant v = args.get(p_key, Variant());
		if (v.get_type() != Variant::ARRAY) {
			return Array();
		}
		return Array(v);
	}

	Dictionary dict(const String &p_key) const {
		const Variant v = args.get(p_key, Variant());
		if (v.get_type() != Variant::DICTIONARY) {
			return Dictionary();
		}
		return Dictionary(v);
	}

	// Escape hatch for the few call sites that need the raw Variant (or the
	// whole dictionary to forward it). New code should prefer typed reads.
	Variant raw(const String &p_key) const {
		return args.get(p_key, Variant());
	}
	const Dictionary &raw_args() const {
		return args;
	}

private:
	const Dictionary &args;
};

} // namespace agent