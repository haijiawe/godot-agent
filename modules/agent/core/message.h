/**************************************************************************/
/*  message.h                                                             */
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

// B3: a typed view of one transcript message.
//
// History is stored, journaled and sent to providers as Dictionaries with a
// `role` string plus provider-specific keys (tool_calls, tool_call_id, name,
// images, thinking, context_compaction, ...). Those dictionaries are the wire
// format and stay unchanged; Message is the typed shape the C++ side reads so
// that field names and defaults live in one place instead of being spelled in
// every projection, compaction and tool-result path.
//
// Message is a lossless view: `raw` keeps every key exactly as stored, and
// `to_dict()` returns it untouched. Use `from_dict()` to read, mutate through
// the typed fields, then `to_dict()` to write back.

#include "core/string/ustring.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"
#include "core/variant/variant.h"

namespace agent {

struct Message {
	enum Role {
		ROLE_USER,
		ROLE_ASSISTANT,
		ROLE_SYSTEM,
		ROLE_TOOL,
		ROLE_UNKNOWN,
	};

	String role;
	// Text content. A multimodal message stores an array in `content`; in that
	// case `content_parts` holds it and `content` is the concatenated text.
	String content;
	Array content_parts;
	String tool_call_id;
	String tool_call_name;
	Array tool_calls;
	Array images;
	String thinking;
	bool context_compaction = false;
	// Original dictionary, including keys this view does not model.
	Dictionary raw;

	static Role role_from_string(const String &p_role) {
		if (p_role == "user") {
			return ROLE_USER;
		}
		if (p_role == "assistant") {
			return ROLE_ASSISTANT;
		}
		if (p_role == "system") {
			return ROLE_SYSTEM;
		}
		if (p_role == "tool") {
			return ROLE_TOOL;
		}
		return ROLE_UNKNOWN;
	}

	static String role_to_string(Role p_role) {
		switch (p_role) {
			case ROLE_USER:
				return "user";
			case ROLE_ASSISTANT:
				return "assistant";
			case ROLE_SYSTEM:
				return "system";
			case ROLE_TOOL:
				return "tool";
			default:
				return String();
		}
	}

	bool is_user() const { return role == "user"; }
	bool is_assistant() const { return role == "assistant"; }
	bool is_system() const { return role == "system"; }
	bool is_tool() const { return role == "tool"; }

	static Message from_dict(const Dictionary &p_dict) {
		Message m;
		m.raw = p_dict;
		m.role = String(p_dict.get("role", ""));
		const Variant content_value = p_dict.get("content", Variant());
		if (content_value.get_type() == Variant::ARRAY) {
			m.content_parts = content_value;
			String text;
			for (int i = 0; i < m.content_parts.size(); i++) {
				if (m.content_parts[i].get_type() == Variant::DICTIONARY) {
					const Dictionary part = m.content_parts[i];
					if (String(part.get("type", "")) == "text") {
						text += String(part.get("text", ""));
					}
				} else if (m.content_parts[i].get_type() == Variant::STRING) {
					text += String(m.content_parts[i]);
				}
			}
			m.content = text;
		} else if (content_value.get_type() != Variant::NIL) {
			m.content = String(content_value);
		}
		m.tool_call_id = String(p_dict.get("tool_call_id", ""));
		m.tool_call_name = String(p_dict.get("name", ""));
		if (p_dict.get("tool_calls", Variant()).get_type() == Variant::ARRAY) {
			m.tool_calls = Array(p_dict.get("tool_calls", Array()));
		}
		if (p_dict.get("images", Variant()).get_type() == Variant::ARRAY) {
			m.images = Array(p_dict.get("images", Array()));
		}
		m.thinking = String(p_dict.get("thinking", ""));
		m.context_compaction = bool(p_dict.get("context_compaction", false));
		return m;
	}

	// Returns the original dictionary with the typed fields written back. Extra
	// keys (runtime_context, runtime_hash, pending flags, ...) are preserved.
	Dictionary to_dict() const {
		Dictionary out = raw.duplicate(true);
		if (!role.is_empty()) {
			out["role"] = role;
		}
		if (!content_parts.is_empty()) {
			out["content"] = content_parts.duplicate(true);
		} else if (!content.is_empty() || !out.has("content")) {
			out["content"] = content;
		}
		if (!tool_call_id.is_empty()) {
			out["tool_call_id"] = tool_call_id;
		}
		if (!tool_call_name.is_empty()) {
			out["name"] = tool_call_name;
		}
		if (!tool_calls.is_empty()) {
			out["tool_calls"] = tool_calls.duplicate(true);
		}
		if (!images.is_empty()) {
			out["images"] = images.duplicate(true);
		}
		if (!thinking.is_empty()) {
			out["thinking"] = thinking;
		}
		if (context_compaction) {
			out["context_compaction"] = true;
		}
		return out;
	}
};

} // namespace agent
