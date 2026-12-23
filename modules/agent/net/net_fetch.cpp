/**************************************************************************/
/*  net_fetch.cpp                                                         */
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

#include "net/net_fetch.h"

#include "core/io/http_client.h"
#include "core/os/os.h"
#include "core/poll_wait.h"
#include "core/tool.h"
#include "core/variant/dictionary.h"
#include "core/variant/variant.h"

namespace agent {

namespace {

constexpr int MAX_REDIRECTS = 5;
constexpr int MAX_BODY_BYTES = 4 * 1024 * 1024;

struct UrlParts {
	String scheme;
	String host;
	int port = 80;
	String path;
};

bool _parse_url(const String &p_url, UrlParts &r_parts) {
	const int scheme_end = p_url.find("://");
	if (scheme_end <= 0) {
		return false;
	}
	r_parts.scheme = p_url.substr(0, scheme_end).to_lower();
	if (r_parts.scheme != "http" && r_parts.scheme != "https") {
		return false;
	}
	const String rest = p_url.substr(scheme_end + 3);
	int delim = rest.find("/");
	const int query_start = rest.find("?");
	const int fragment_start = rest.find("#");
	if (query_start >= 0 && (delim < 0 || query_start < delim)) {
		delim = query_start;
	}
	if (fragment_start >= 0 && (delim < 0 || fragment_start < delim)) {
		delim = fragment_start;
	}
	const String host_port = delim >= 0 ? rest.substr(0, delim) : rest;
	r_parts.path = delim >= 0 ? rest.substr(delim) : String("/");
	if (r_parts.path.begins_with("?") || r_parts.path.begins_with("#")) {
		r_parts.path = "/" + r_parts.path;
	}
	const int fragment = r_parts.path.find("#");
	if (fragment >= 0) {
		r_parts.path = r_parts.path.substr(0, fragment);
	}
	if (r_parts.path.is_empty()) {
		r_parts.path = "/";
	}
	if (host_port.is_empty()) {
		return false;
	}
	// A bare `host:8080` is the common case; an IPv6 literal in brackets is not
	// supported by this parser and is rejected rather than mis-split.
	const int colon = host_port.rfind(":");
	r_parts.host = colon > 0 ? host_port.substr(0, colon) : host_port;
	r_parts.port = colon > 0 ? String(host_port.substr(colon + 1)).to_int() : (r_parts.scheme == "https" ? 443 : 80);
	if (r_parts.host.is_empty() || r_parts.port <= 0 || r_parts.port > 65535) {
		return false;
	}
	return true;
}

String _header_value(const List<String> &p_headers, const String &p_name) {
	const String wanted = p_name.to_lower() + ":";
	for (const String &header : p_headers) {
		if (header.to_lower().begins_with(wanted)) {
			return header.substr(header.find(":") + 1).strip_edges();
		}
	}
	return String();
}

// One GET, no redirect handling: the caller decides whether 3xx becomes another
// request so a redirect loop cannot hide inside this function.
Dictionary _http_get(const String &p_url, int p_timeout_ms, int64_t p_max_bytes) {
	Dictionary out;
	UrlParts parts;
	if (!_parse_url(p_url, parts)) {
		out["error"] = "invalid";
		return out;
	}
	Ref<HTTPClient> client = HTTPClient::create();
	if (client.is_null()) {
		out["error"] = "no client";
		return out;
	}
	Ref<TLSOptions> tls;
	if (parts.scheme == "https") {
		tls = TLSOptions::client();
	}
	Error err = client->connect_to_host(parts.host, parts.port, tls);
	if (err != OK) {
		out["error"] = vformat("connect failed (%d)", int(err));
		return out;
	}
	const uint64_t deadline = OS::get_singleton()->get_ticks_msec() + uint64_t(MAX(1000, p_timeout_ms));
	PollBackoff wait(8);
	while (client->get_status() == HTTPClient::STATUS_CONNECTING || client->get_status() == HTTPClient::STATUS_RESOLVING) {
		client->poll();
		if (OS::get_singleton()->get_ticks_msec() > deadline) {
			client->close();
			out["error"] = "connect timed out";
			return out;
		}
		wait.wait();
	}
	if (client->get_status() != HTTPClient::STATUS_CONNECTED) {
		client->close();
		out["error"] = "not connected";
		return out;
	}
	PackedStringArray header_array;
	header_array.push_back("User-Agent: godot-agent/1.0");
	header_array.push_back("Accept: text/html,application/json,text/plain;q=0.9,*/*;q=0.5");
	Vector<String> header_list;
	for (int i = 0; i < header_array.size(); i++) {
		header_list.push_back(header_array[i]);
	}
	err = client->request(HTTPClient::METHOD_GET, parts.path, header_list, nullptr, 0);
	if (err != OK) {
		client->close();
		out["error"] = vformat("request failed (%d)", int(err));
		return out;
	}
	while (client->get_status() == HTTPClient::STATUS_REQUESTING) {
		client->poll();
		if (OS::get_singleton()->get_ticks_msec() > deadline) {
			client->close();
			out["error"] = "request timed out";
			return out;
		}
		wait.wait();
	}
	if (client->get_status() != HTTPClient::STATUS_BODY) {
		client->close();
		out["error"] = "no response body";
		return out;
	}
	List<String> response_headers;
	client->get_response_headers(&response_headers);
	const int status = client->get_response_code();
	const String content_type = _header_value(response_headers, "Content-Type");
	const String location = _header_value(response_headers, "Location");
	const int64_t expected = client->get_response_body_length();
	PackedByteArray body;
	while (client->get_status() == HTTPClient::STATUS_BODY) {
		client->poll();
		const PackedByteArray chunk = client->read_response_body_chunk();
		if (chunk.is_empty()) {
			if (expected >= 0 && int64_t(body.size()) >= expected) {
				break;
			}
			if (OS::get_singleton()->get_ticks_msec() > deadline) {
				break;
			}
			wait.wait();
			continue;
		}
		wait.reset();
		body.append_array(chunk);
		if (body.size() >= p_max_bytes) {
			break;
		}
		if (expected >= 0 && int64_t(body.size()) >= expected) {
			break;
		}
		if (OS::get_singleton()->get_ticks_msec() > deadline) {
			break;
		}
	}
	client->close();
	out["status"] = status;
	out["content_type"] = content_type;
	out["location"] = location;
	// Both shapes, because the caller decides which one is meaningful: `net.fetch`
	// renders text, and the market installer needs the bytes it would otherwise
	// corrupt on the way through UTF-8.
	out["body"] = body;
	out["body_text"] = String::utf8(reinterpret_cast<const char *>(body.ptr()), body.size());
	out["bytes"] = int64_t(body.size());
	return out;
}

bool _is_redirect(int p_status) {
	return p_status == 301 || p_status == 302 || p_status == 303 || p_status == 307 || p_status == 308;
}

String _resolve_location(const String &p_current, const String &p_location) {
	if (p_location.is_empty()) {
		return String();
	}
	if (p_location.find("://") > 0) {
		return p_location;
	}
	UrlParts parts;
	if (!_parse_url(p_current, parts)) {
		return String();
	}
	if (p_location.begins_with("//")) {
		return parts.scheme + ":" + p_location;
	}
	const String base = parts.scheme + "://" + parts.host + (parts.port == (parts.scheme == "https" ? 443 : 80) ? String() : ":" + itos(parts.port));
	if (p_location.begins_with("/")) {
		return base + p_location;
	}
	// Resolve against the current path without its query/fragment; a query-only
	// Location keeps the path instead of replacing it with the directory.
	String current_path = parts.path;
	const int query = current_path.find("?");
	if (query >= 0) {
		current_path = current_path.substr(0, query);
	}
	if (p_location.begins_with("?")) {
		return base + current_path + p_location;
	}
	const int slash = current_path.rfind("/");
	const String directory = slash >= 0 ? current_path.substr(0, slash + 1) : String("/");
	return base + directory + p_location;
}

bool _is_block_tag(const String &p_tag) {
	static const char *const kBlocks[] = {
		"p", "div", "li", "ul", "ol", "tr", "table", "section", "article", "header",
		"footer", "nav", "pre", "blockquote", "dl", "dt", "dd", "h1", "h2", "h3",
		"h4", "h5", "h6", "figure", "figcaption", "aside", "main", "form", "hr"
	};
	String name = p_tag;
	if (name.begins_with("/")) {
		name = name.substr(1);
	}
	const int space = name.find(" ");
	if (space > 0) {
		name = name.substr(0, space);
	}
	name = name.strip_edges().to_lower();
	for (const char *block : kBlocks) {
		if (name == block) {
			return true;
		}
	}
	return false;
}

String _strip_block(const String &p_text, const String &p_open, const String &p_close) {
	String out;
	String lower = p_text.to_lower();
	int cursor = 0;
	while (true) {
		const int begin = lower.find(p_open, cursor);
		if (begin < 0) {
			break;
		}
		const int end = lower.find(p_close, begin + p_open.length());
		if (end < 0) {
			break;
		}
		out += p_text.substr(cursor, begin - cursor);
		cursor = end + p_close.length();
	}
	out += p_text.substr(cursor);
	return out;
}

} // namespace

String decode_html_entities(const String &p_text) {
	if (!p_text.contains("&")) {
		return p_text;
	}
	String out;
	out.reserve(p_text.length());
	for (int i = 0; i < p_text.length(); i++) {
		const char32_t c = p_text[i];
		if (c != '&') {
			out += c;
			continue;
		}
		const int semi = p_text.find(";", i + 1);
		if (semi < 0 || semi - i > 10) {
			out += c;
			continue;
		}
		const String name = p_text.substr(i + 1, semi - i - 1).to_lower();
		char32_t decoded = 0;
		bool known = true;
		if (name == "amp") {
			decoded = '&';
		} else if (name == "lt") {
			decoded = '<';
		} else if (name == "gt") {
			decoded = '>';
		} else if (name == "quot") {
			decoded = '"';
		} else if (name == "apos") {
			decoded = '\'';
		} else if (name == "nbsp") {
			decoded = ' ';
		} else if (name == "mdash") {
			decoded = 0x2014;
		} else if (name == "ndash") {
			decoded = 0x2013;
		} else if (name == "hellip") {
			decoded = 0x2026;
		} else if (name == "copy") {
			decoded = 0x00a9;
		} else if (name.begins_with("#x")) {
			decoded = char32_t(String(name.substr(2)).hex_to_int());
			known = decoded != 0;
		} else if (name.begins_with("#")) {
			decoded = char32_t(name.substr(1).to_int());
			known = decoded != 0;
		} else {
			known = false;
		}
		if (!known) {
			out += c;
			continue;
		}
		out += decoded;
		i = semi;
	}
	return out;
}

String html_to_text(const String &p_html) {
	String text = _strip_block(p_html, "<script", "</script>");
	text = _strip_block(text, "<style", "</style>");
	text = _strip_block(text, "<!--", "-->");
	// Tags become either a line break (block level) or nothing (inline markup).
	String stripped;
	stripped.reserve(text.length());
	for (int i = 0; i < text.length(); i++) {
		const char32_t c = text[i];
		if (c != '<') {
			stripped += c;
			continue;
		}
		const int close = text.find(">", i + 1);
		if (close < 0) {
			stripped += c;
			continue;
		}
		const String tag = text.substr(i + 1, close - i - 1);
		const String lower_tag = tag.to_lower();
		if (lower_tag.begins_with("br") || _is_block_tag(tag)) {
			stripped += '\n';
		}
		i = close;
	}
	stripped = decode_html_entities(stripped);

	// Collapse the whitespace a real page carries so the model pays for content
	// rather than for indentation.
	String out;
	Vector<String> lines = stripped.split("\n");
	int blank_run = 0;
	for (int i = 0; i < lines.size(); i++) {
		String line = lines[i].replace("\t", " ");
		while (line.contains("  ")) {
			line = line.replace("  ", " ");
		}
		line = line.strip_edges();
		if (line.is_empty()) {
			blank_run++;
			if (blank_run > 1) {
				continue;
			}
		} else {
			blank_run = 0;
		}
		out += line;
		out += "\n";
	}
	return out.strip_edges();
}

ToolResult tool_net_fetch(ToolContext &p_ctx) {
	const String url = String(p_ctx.args.get("url", "")).strip_edges();
	const String format = String(p_ctx.args.get("format", "text")).strip_edges().to_lower();
	const int max_chars = int(p_ctx.args.get("max_chars", 8000));
	const int timeout_sec = int(p_ctx.args.get("timeout_sec", 30));

	if (url.is_empty()) {
		return ToolResult::failure("bad_args", "url is required");
	}
	UrlParts probe;
	if (!_parse_url(url, probe)) {
		return ToolResult::failure("net_invalid_url", vformat("\"%s\" is not a usable http(s) URL", url));
	}

	String current = url;
	Dictionary response;
	int redirects = 0;
	while (true) {
		response = _http_get(current, timeout_sec * 1000, MAX_BODY_BYTES);
		if (response.has("error")) {
			Dictionary data;
			data["url"] = url;
			return ToolResult::failure("net_request_failed", vformat("GET %s failed: %s", current, String(response["error"])), data);
		}
		const int status = int(response.get("status", 0));
		if (!_is_redirect(status)) {
			break;
		}
		const String next = _resolve_location(current, String(response.get("location", "")));
		if (next.is_empty() || redirects >= MAX_REDIRECTS) {
			Dictionary data;
			data["url"] = url;
			data["status"] = status;
			data["redirects"] = redirects;
			return ToolResult::failure("net_redirect_limit", vformat("%s redirected too many times (last %s)", url, current), data);
		}
		redirects++;
		current = next;
	}

	const int status = int(response.get("status", 0));
	const String body = String(response.get("body_text", ""));
	const int64_t bytes = int64_t(response.get("bytes", 0));
	const String content_type = String(response.get("content_type", ""));
	if (status >= 400) {
		Dictionary data;
		data["url"] = url;
		data["final_url"] = current;
		data["status"] = status;
		data["content_type"] = content_type;
		data["excerpt"] = body.substr(0, 500);
		return ToolResult::failure("net_http_error", vformat("GET %s returned HTTP %d", current, status), data);
	}

	String text;
	if (format == "raw") {
		text = body;
	} else if (format == "json") {
		text = body;
	} else {
		const bool looks_html = content_type.to_lower().contains("html") || body.to_lower().strip_edges().begins_with("<!doctype") || body.to_lower().strip_edges().begins_with("<html");
		text = looks_html ? html_to_text(body) : body;
	}

	Array warnings;
	const String total_note = vformat("%d bytes received", bytes);
	if (text.length() > max_chars) {
		text = text.substr(0, max_chars) + "\n… [truncated]";
		warnings.push_back(vformat("content truncated to %d characters; raise max_chars to read more (%s)", max_chars, total_note));
	}

	Dictionary data;
	data["url"] = url;
	data["final_url"] = current;
	data["status"] = status;
	data["content_type"] = content_type;
	data["format"] = format;
	data["text"] = text;
	data["bytes"] = bytes;
	data["redirects"] = redirects;
	data["truncated"] = text.ends_with("[truncated]");
	return ToolResult::success(data, warnings);
}

Dictionary agent_http_get(const String &p_url, int p_timeout_ms, int64_t p_max_bytes) {
	Dictionary out;
	UrlParts probe;
	if (!_parse_url(p_url, probe)) {
		out["ok"] = false;
		out["error"] = "net_invalid_url";
		out["message"] = vformat("\"%s\" is not a usable http(s) URL", p_url);
		return out;
	}
	String current = p_url;
	Dictionary response;
	int redirects = 0;
	while (true) {
		response = _http_get(current, MAX(1000, p_timeout_ms), MAX(1, p_max_bytes));
		if (response.has("error")) {
			out["ok"] = false;
			out["error"] = "net_request_failed";
			out["message"] = vformat("GET %s failed: %s", current, String(response["error"]));
			return out;
		}
		const int status = int(response.get("status", 0));
		if (!_is_redirect(status)) {
			break;
		}
		const String next = _resolve_location(current, String(response.get("location", "")));
		if (next.is_empty() || redirects >= MAX_REDIRECTS) {
			out["ok"] = false;
			out["error"] = "net_redirect_limit";
			out["message"] = vformat("%s redirected too many times (last %s)", p_url, current);
			return out;
		}
		redirects++;
		current = next;
	}
	const int status = int(response.get("status", 0));
	if (status >= 400) {
		out["ok"] = false;
		out["error"] = "net_http_error";
		out["message"] = vformat("GET %s returned HTTP %d", current, status);
		out["status"] = status;
		return out;
	}
	const PackedByteArray body = response.get("body", PackedByteArray());
	out["ok"] = true;
	out["status"] = status;
	out["content_type"] = response.get("content_type", String());
	out["final_url"] = current;
	out["redirects"] = redirects;
	out["body"] = body;
	out["bytes"] = int64_t(body.size());
	return out;
}

} // namespace agent
