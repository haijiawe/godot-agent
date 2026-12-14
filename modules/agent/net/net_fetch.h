#pragma once

#include "core/string/ustring.h"

namespace agent {

struct ToolContext;
struct ToolResult;

// `net.fetch`: GET one http(s) URL and hand the model readable text.
ToolResult tool_net_fetch(ToolContext &p_ctx);

// Visible for the probe: turn an HTML document into plain text by dropping
// script/style bodies, mapping block-level tags to newlines, and decoding the
// entity subset that shows up in documentation pages.
String html_to_text(const String &p_html);

// Visible for the probe: decode `&amp;`-style and numeric character references.
String decode_html_entities(const String &p_text);

} // namespace agent