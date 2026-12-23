/**************************************************************************/
/*  llm_protocol.cpp                                                      */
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

#include "llm_protocol.h"

#include "core/io/json.h"

namespace agent {

Dictionary LlmConfig::describe() const {
	Dictionary out;
	out["endpoint"] = endpoint;
	out["model"] = model;
	out["fallback_model"] = fallback_model;
	out["provider"] = provider;
	out["api_style"] = api_style;
	out["api_key_env"] = api_key_env;
	out["retry_policy"] = retry_policy;
	out["reasoning_effort"] = reasoning_effort;
	out["api_key_required"] = api_key_required;
	Array fallback_chain;
	for (int i = 0; i < fallback_models.size(); i++) {
		fallback_chain.push_back(fallback_models[i]);
	}
	out["fallback_models"] = fallback_chain;
	out["model_routes"] = model_routes.duplicate();
	// Never echo the key: this dictionary goes into RPC replies and the dock.
	out["api_key_set"] = !api_key.is_empty();
	out["max_steps"] = max_steps;
	out["max_tokens"] = max_tokens;
	out["context_tokens"] = context_tokens;
	out["max_parallel_tool_calls"] = max_parallel_tool_calls;
	out["max_requests_per_minute"] = max_requests_per_minute;
	out["timeout_sec"] = timeout_sec;
	out["vision_mode"] = vision_mode;
	out["max_images_per_step"] = max_images_per_step;
	out["max_images_per_turn"] = max_images_per_turn;
	out["cache_enabled"] = cache_enabled;
	out["cache_ttl_sec"] = cache_ttl_sec;
	out["cache_max_entries"] = cache_max_entries;
	out["auto_continue"] = auto_continue;
	out["plan_auto"] = plan_auto;
	out["model_summarizer"] = model_summarizer;
	out["max_truncation_retries"] = max_truncation_retries;
	out["acceptance_gate"] = acceptance_gate;
	out["max_acceptance_retries"] = max_acceptance_retries;
	out["max_repair_rounds"] = max_repair_rounds;
	out["input_usd_per_mtok"] = input_usd_per_mtok;
	out["output_usd_per_mtok"] = output_usd_per_mtok;
	out["max_turn_cost_usd"] = max_turn_cost_usd;
	out["max_session_cost_usd"] = max_session_cost_usd;
	out["max_turn_tokens"] = max_turn_tokens;
	out["max_session_tokens"] = max_session_tokens;
	out["approval_timeout_ms"] = approval_timeout_ms;
	out["configured"] = is_configured();
	return out;
}

void LlmToolCallAccumulator::clear() {
	pending.clear();
}

void LlmToolCallAccumulator::ingest(const Vector<Dictionary> &p_deltas) {
	for (int i = 0; i < p_deltas.size(); i++) {
		const Dictionary &delta = p_deltas[i];
		int index = int(delta.get("index", 0));
		if (index < 0) {
			index = 0;
		}
		while (pending.size() <= index) {
			pending.push_back(Pending());
		}
		Pending &slot = pending.write[index];
		if (delta.has("id")) {
			const Variant id_value = delta["id"];
			if (id_value.get_type() == Variant::STRING && slot.id.is_empty()) {
				slot.id = String(id_value);
			}
		}
		if (!delta.has("function")) {
			continue;
		}
		const Variant fn_value = delta["function"];
		if (fn_value.get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary fn = fn_value;
		if (fn.has("name")) {
			const Variant name_value = fn["name"];
			if (name_value.get_type() == Variant::STRING && slot.name.is_empty()) {
				slot.name = String(name_value);
			}
		}
		if (fn.has("arguments")) {
			const Variant args_value = fn["arguments"];
			if (args_value.get_type() == Variant::STRING) {
				// SSE fragments append to the same arguments string; assigning
				// would keep only the last fragment.
				slot.arguments += String(args_value);
			}
		}
	}
}

Array LlmToolCallAccumulator::finish() const {
	Array out;
	for (int i = 0; i < pending.size(); i++) {
		const Pending &slot = pending[i];
		if (slot.name.is_empty()) {
			continue;
		}
		Dictionary call;
		call["id"] = slot.id.is_empty() ? String("call_") + itos(i) : slot.id;
		call["name"] = slot.name;
		call["raw"] = slot.arguments;
		Dictionary args;
		if (!slot.arguments.strip_edges().is_empty()) {
			const Variant parsed = JSON::parse_string(slot.arguments);
			if (parsed.get_type() == Variant::DICTIONARY) {
				args = parsed;
			}
		}
		call["arguments"] = args;
		out.push_back(call);
	}
	return out;
}

static Dictionary _anthropic_text_block(const String &p_text) {
	Dictionary block;
	block["type"] = "text";
	block["text"] = p_text;
	return block;
}

static bool _parse_image_data_uri(const String &p_url, String &r_media_type, String &r_data) {
	const String url = p_url.strip_edges();
	if (!url.begins_with("data:")) {
		return false;
	}
	const int comma = url.find(",");
	if (comma < 0) {
		return false;
	}
	const String header = url.substr(5, comma - 5);
	const int semicolon = header.find(";");
	if (semicolon < 0 || header.substr(semicolon).to_lower() != ";base64") {
		return false;
	}
	r_media_type = header.substr(0, semicolon).strip_edges();
	r_data = url.substr(comma + 1).strip_edges();
	return !r_media_type.is_empty() && !r_data.is_empty();
}

static Array _anthropic_blocks_from_content(const Variant &p_content) {
	Array blocks;
	if (p_content.get_type() == Variant::STRING) {
		const String text = String(p_content);
		if (!text.is_empty()) {
			blocks.push_back(_anthropic_text_block(text));
		}
		return blocks;
	}
	if (p_content.get_type() != Variant::ARRAY) {
		return blocks;
	}
	const Array parts = p_content;
	for (int i = 0; i < parts.size(); i++) {
		if (parts[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary part = parts[i];
		const String type = String(part.get("type", ""));
		if (type == "text") {
			Dictionary block = _anthropic_text_block(String(part.get("text", "")));
			if (!String(block["text"]).is_empty()) {
				blocks.push_back(block);
			}
		} else if (type == "image_url") {
			const Variant image_value = part.get("image_url", Variant());
			if (image_value.get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary image = image_value;
			String media_type;
			String data;
			if (!_parse_image_data_uri(String(image.get("url", "")), media_type, data)) {
				continue;
			}
			Dictionary source;
			source["type"] = "base64";
			source["media_type"] = media_type;
			source["data"] = data;
			Dictionary block;
			block["type"] = "image";
			block["source"] = source;
			blocks.push_back(block);
		} else if (type == "image" && part.get("source", Variant()).get_type() == Variant::DICTIONARY) {
			// Already Anthropic-shaped; keep it for callers that construct it.
			blocks.push_back(part);
		}
	}
	return blocks;
}

static void _append_anthropic_message(Array &r_messages, const String &p_role, const Array &p_content) {
	if (p_content.is_empty()) {
		return;
	}
	if (!r_messages.is_empty()) {
		const int last_index = r_messages.size() - 1;
		if (r_messages[last_index].get_type() == Variant::DICTIONARY) {
			Dictionary last = r_messages[last_index];
			if (String(last.get("role", "")) == p_role) {
				Array merged;
				const Variant existing = last.get("content", Variant());
				if (existing.get_type() == Variant::ARRAY) {
					merged = existing;
				}
				for (int i = 0; i < p_content.size(); i++) {
					merged.push_back(p_content[i]);
				}
				last["content"] = merged;
				r_messages[last_index] = last;
				return;
			}
		}
	}
	Dictionary message;
	message["role"] = p_role;
	message["content"] = p_content;
	r_messages.push_back(message);
}

static Array _anthropic_tool_use_blocks(const Dictionary &p_message) {
	Array blocks;
	const Array base = _anthropic_blocks_from_content(p_message.get("content", Variant()));
	for (int i = 0; i < base.size(); i++) {
		blocks.push_back(base[i]);
	}
	const Variant calls_value = p_message.get("tool_calls", Variant());
	if (calls_value.get_type() != Variant::ARRAY) {
		return blocks;
	}
	const Array calls = calls_value;
	for (int i = 0; i < calls.size(); i++) {
		if (calls[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary call = calls[i];
		const Variant function_value = call.get("function", Variant());
		if (function_value.get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary function = function_value;
		const String name = String(function.get("name", "")).strip_edges();
		if (name.is_empty()) {
			continue;
		}
		Dictionary input;
		const Variant args = function.get("arguments", Variant());
		if (args.get_type() == Variant::DICTIONARY) {
			input = args;
		} else if (args.get_type() == Variant::STRING) {
			const String raw = String(args).strip_edges();
			if (!raw.is_empty()) {
				const Variant parsed = JSON::parse_string(raw);
				if (parsed.get_type() == Variant::DICTIONARY) {
					input = parsed;
				}
			}
		}
		Dictionary block;
		block["type"] = "tool_use";
		block["id"] = String(call.get("id", String("call_") + itos(i)));
		block["name"] = name;
		block["input"] = input;
		blocks.push_back(block);
	}
	return blocks;
}

static String _build_anthropic_request(const LlmConfig &p_config, const Array &p_messages, const Array &p_tools) {
	String system;
	Array messages;
	for (int i = 0; i < p_messages.size(); i++) {
		if (p_messages[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary message = p_messages[i];
		const String role = String(message.get("role", "")).strip_edges();
		if (role == "system") {
			const String text = String(message.get("content", ""));
			if (!text.is_empty()) {
				if (!system.is_empty()) {
					system += "\n\n";
				}
				system += text;
			}
			continue;
		}
		if (role == "user") {
			_append_anthropic_message(messages, "user", _anthropic_blocks_from_content(message.get("content", Variant())));
			continue;
		}
		if (role == "assistant") {
			_append_anthropic_message(messages, "assistant", _anthropic_tool_use_blocks(message));
			continue;
		}
		if (role == "tool") {
			Dictionary result;
			result["type"] = "tool_result";
			result["tool_use_id"] = String(message.get("tool_call_id", ""));
			result["content"] = String(message.get("content", ""));
			Array blocks;
			blocks.push_back(result);
			_append_anthropic_message(messages, "user", blocks);
		}
	}

	Dictionary body;
	body["model"] = p_config.model;
	body["max_tokens"] = p_config.max_tokens > 0 ? p_config.max_tokens : 4096;
	body["stream"] = true;
	const String effort = p_config.reasoning_effort.strip_edges().to_lower();
	if (!effort.is_empty() && effort != "auto" && effort != "none" && effort != "off") {
		// Claude has no effort enum and wants an explicit extended-thinking budget.
		// We deliberately keep no per-level table here: the budget comes from the
		// request's own max_tokens, so nothing model-specific is guessed or stored.
		const int budget = MAX(1024, int(body["max_tokens"]));
		Dictionary thinking;
		thinking["type"] = "enabled";
		thinking["budget_tokens"] = budget;
		body["thinking"] = thinking;
		body["max_tokens"] = budget + 1024;
	}
	if (!system.is_empty()) {
		body["system"] = system;
	}
	body["messages"] = messages;
	if (!p_tools.is_empty()) {
		Array tools;
		for (int i = 0; i < p_tools.size(); i++) {
			if (p_tools[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary tool = p_tools[i];
			const Variant function_value = tool.get("function", Variant());
			if (function_value.get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary function = function_value;
			Dictionary converted;
			converted["name"] = String(function.get("name", ""));
			converted["description"] = String(function.get("description", ""));
			converted["input_schema"] = function.get("parameters", Dictionary());
			tools.push_back(converted);
		}
		if (!tools.is_empty()) {
			body["tools"] = tools;
		}
	}
	return JSON::stringify(body);
}

// Message dictionaries carry local bookkeeping besides the provider's fields:
// unix_time for the transcript clock, runtime_context/runtime_hash for the
// editor snapshot reminder, and so on. Forwarding those bloats every request
// and, worse, makes two otherwise identical requests different - unix_time
// alone is enough to keep the exact-request response cache from ever hitting.
// Only the fields the OpenAI-compatible message schema defines go on the wire.
static Dictionary _wire_message(const Variant &p_message) {
	Dictionary out;
	if (p_message.get_type() != Variant::DICTIONARY) {
		return out;
	}
	const Dictionary message = p_message;
	static const char *const keys[] = { "role", "content", "name", "tool_calls", "tool_call_id" };
	for (const char *key : keys) {
		const Variant value = message.get(key, Variant());
		if (value.get_type() != Variant::NIL) {
			out[key] = value;
		}
	}
	return out;
}

static Array _wire_messages(const Array &p_messages) {
	Array out;
	for (int i = 0; i < p_messages.size(); i++) {
		if (p_messages[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		out.push_back(_wire_message(p_messages[i]));
	}
	return out;
}

String build_chat_request(const LlmConfig &p_config, const Array &p_messages, const Array &p_tools) {
	if (p_config.api_style == "anthropic") {
		return _build_anthropic_request(p_config, p_messages, p_tools);
	}
	Dictionary body;
	body["model"] = p_config.model;
	body["messages"] = _wire_messages(p_messages);
	body["stream"] = true;
	Dictionary stream_options;
	stream_options["include_usage"] = true;
	body["stream_options"] = stream_options;
	if (p_config.max_tokens > 0) {
		body["max_tokens"] = p_config.max_tokens;
	}
	const String effort = p_config.reasoning_effort.strip_edges().to_lower();
	if (!effort.is_empty() && effort != "auto") {
		body["reasoning_effort"] = effort;
	}
	if (!p_tools.is_empty()) {
		body["tools"] = p_tools;
		body["tool_choice"] = "auto";
	}
	return JSON::stringify(body);
}

static String _image_mime_hint(const String &p_mime, const String &p_path, const String &p_format) {
	const String mime = p_mime.strip_edges().to_lower();
	if (mime.begins_with("image/")) {
		return mime;
	}
	const String format = p_format.strip_edges().to_lower();
	if (format == "png") {
		return "image/png";
	}
	if (format == "jpg" || format == "jpeg") {
		return "image/jpeg";
	}
	if (format == "webp") {
		return "image/webp";
	}
	const String extension = p_path.get_extension().to_lower();
	if (extension == "png") {
		return "image/png";
	}
	if (extension == "jpg" || extension == "jpeg") {
		return "image/jpeg";
	}
	if (extension == "webp") {
		return "image/webp";
	}
	return String();
}

static String _clean_base64(const String &p_value) {
	String value = p_value.strip_edges();
	if (value.begins_with("data:")) {
		const int comma = value.find(",");
		if (comma >= 0) {
			value = value.substr(comma + 1);
		}
	}
	return value;
}

Dictionary extract_tool_image(const Dictionary &p_tool_result) {
	Dictionary out;
	if (!bool(p_tool_result.get("ok", false))) {
		out["ok"] = false;
		out["reason"] = "tool_failed";
		return out;
	}
	if (p_tool_result.get("data", Variant()).get_type() != Variant::DICTIONARY) {
		out["ok"] = false;
		out["reason"] = "no_data";
		return out;
	}
	const Dictionary data = p_tool_result["data"];
	String base64;
	String mime;
	String path = String(data.get("path", ""));
	String format = String(data.get("format", ""));
	if (data.get("base64", Variant()).get_type() == Variant::STRING) {
		base64 = String(data["base64"]);
		mime = _image_mime_hint(String(data.get("mime", "")), path, format);
	} else if (data.get("preview", Variant()).get_type() == Variant::DICTIONARY) {
		const Dictionary preview = data["preview"];
		if (preview.get("base64", Variant()).get_type() == Variant::STRING) {
			base64 = String(preview["base64"]);
			path = String(preview.get("path", path));
			format = String(preview.get("format", format));
			mime = _image_mime_hint(String(data.get("preview_mime", "")), path, format);
			if (mime.is_empty()) {
				// A material preview is always encoded as PNG unless it says otherwise.
				mime = "image/png";
			}
		}
	}
	base64 = _clean_base64(base64);
	if (base64.is_empty()) {
		out["ok"] = false;
		out["reason"] = "no_base64";
		return out;
	}
	if (mime.is_empty()) {
		out["ok"] = false;
		out["reason"] = "unknown_mime";
		return out;
	}
	// Keep one request below typical provider payload limits. A larger image is
	// dropped rather than truncating the base64 into an invalid data URL.
	if (base64.length() > 12 * 1024 * 1024) {
		out["ok"] = false;
		out["reason"] = "too_large";
		out["base64_chars"] = base64.length();
		return out;
	}
	out["ok"] = true;
	out["base64"] = base64;
	out["mime"] = mime;
	if (!path.is_empty()) {
		out["path"] = path;
	}
	if (data.has("width")) {
		out["width"] = data["width"];
	}
	if (data.has("height")) {
		out["height"] = data["height"];
	}
	if (data.get("preview", Variant()).get_type() == Variant::DICTIONARY) {
		const Dictionary preview = data["preview"];
		if (preview.has("width")) {
			out["width"] = preview["width"];
		}
		if (preview.has("height")) {
			out["height"] = preview["height"];
		}
	}
	return out;
}

static void _clip_long_strings(Variant &r_value, int p_max_string, int p_depth = 0) {
	if (p_depth > 6) {
		return;
	}
	if (r_value.get_type() == Variant::STRING) {
		const String text = r_value;
		if (text.length() > p_max_string) {
			r_value = text.substr(0, p_max_string) + String::utf8("\n…[truncated]");
		}
		return;
	}
	if (r_value.get_type() == Variant::ARRAY) {
		Array array = r_value;
		for (int i = 0; i < array.size(); i++) {
			Variant item = array[i];
			_clip_long_strings(item, p_max_string, p_depth + 1);
			array[i] = item;
		}
		r_value = array;
		return;
	}
	if (r_value.get_type() == Variant::DICTIONARY) {
		Dictionary dict = r_value;
		const Array keys = dict.keys();
		for (int i = 0; i < keys.size(); i++) {
			Variant item = dict[keys[i]];
			_clip_long_strings(item, p_max_string, p_depth + 1);
			dict[keys[i]] = item;
		}
		r_value = dict;
	}
}

String tool_result_text(const Dictionary &p_tool_result, int p_max_chars) {
	// Deep copy: Dictionary::duplicate() is shallow, so the nested `data` map
	// below would still be the caller's object and erasing `base64` here would
	// silently strip the image from the live tool result before the vision
	// pipeline reads it. g99: screenshots arrived with the payload already gone.
	Dictionary result = p_tool_result.duplicate(true);
	// Strip image payloads wherever they sit: they are not useful as text and
	// can be hundreds of kilobytes. extract_tool_image() reads the original
	// dictionary before this function is called.
	if (result.has("data") && result["data"].get_type() == Variant::DICTIONARY) {
		Dictionary data = result["data"];
		bool removed = false;
		if (data.has("base64")) {
			data.erase("base64");
			removed = true;
		}
		if (data.get("preview", Variant()).get_type() == Variant::DICTIONARY) {
			Dictionary preview = data["preview"];
			if (preview.has("base64")) {
				preview.erase("base64");
				data["preview"] = preview;
				removed = true;
			}
		}
		if (removed) {
			data["image_base64_removed"] = true;
			data["image_note"] = "image payload is omitted from text; it may be attached in a following user message when vision is enabled";
			result["data"] = data;
		}
	}
	const String text = JSON::stringify(result, "", false);
	// G294: a bounded file read (`workspace.read`) already reports `truncated`,
	// `total_chars` and `next_offset`. Clipping its `text` again to a few KB makes
	// a complete 7 KB script look cut off, and a real model then rewrote it four
	// times with growing sizes. Trust the tool's own paging when it stays under
	// a sane ceiling.
	int clip_budget = p_max_chars;
	if (result.has("data") && result["data"].get_type() == Variant::DICTIONARY) {
		const Dictionary read_data = result["data"];
		if (read_data.has("total_chars") && read_data.has("text") &&
				read_data.get("truncated", Variant(false)).get_type() == Variant::BOOL &&
				!bool(read_data.get("truncated", false))) {
			const int64_t total_chars = int64_t(read_data.get("total_chars", 0));
			if (total_chars > 0 && total_chars <= 16384) {
				clip_budget = MAX(clip_budget, int(total_chars) + 2048);
			}
		}
	}
	if (text.length() <= clip_budget) {
		return text;
	}
	// Never cut serialized JSON in the middle: the saved chat reloads every
	// tool result, and a half-cut string makes the whole conversation look
	// corrupt. First shorten long string fields so the envelope stays valid.
	Dictionary clipped = result.duplicate(true);
	if (clipped.has("data")) {
		Variant data = clipped["data"];
		_clip_long_strings(data, clip_budget > 1024 ? clip_budget / 2 : 512);
		clipped["data"] = data;
	}
	const String clipped_text = JSON::stringify(clipped, "", false);
	if (clipped_text.length() <= p_max_chars) {
		return clipped_text;
	}
	// Last resort: keep a valid, small JSON envelope with a text preview.
	Dictionary envelope;
	envelope["ok"] = bool(result.get("ok", false));
	envelope["truncated"] = true;
	envelope["original_chars"] = text.length();
	envelope["note"] = TTR("Tool result is too long; structured fields were omitted. Narrow the arguments and retry.");
	const int preview_chars = p_max_chars > 512 ? p_max_chars - 320 : p_max_chars / 2;
	envelope["preview"] = text.substr(0, preview_chars);
	return JSON::stringify(envelope, "", false);
}

} // namespace agent
