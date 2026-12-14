#pragma once

#include "core/string/ustring.h"
#include "core/variant/dictionary.h"

namespace agent {

struct ToolContext;
struct ToolResult;

// `net.fetch`: GET one http(s) URL and hand the model readable text.
ToolResult tool_net_fetch(ToolContext &p_ctx);

// One GET with redirects followed, body as bytes: the market installer verifies
// a sha256 over exactly what the server sent, so it cannot go through a UTF-8
// round trip. Returns {ok, status, content_type, final_url, body, bytes} or
// {ok:false, error, message}.
Dictionary agent_http_get(const String &p_url, int p_timeout_ms, int64_t p_max_bytes);

// Visible for the probe: turn an HTML document into plain text by dropping
// script/style bodies, mapping block-level tags to newlines, and decoding the
// entity subset that shows up in documentation pages.
String html_to_text(const String &p_html);

// Visible for the probe: decode `&amp;`-style and numeric character references.
String decode_html_entities(const String &p_text);

} // namespace agent