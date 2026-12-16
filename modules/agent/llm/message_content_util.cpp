#include "llm/message_content_util.h"

namespace agent {

String message_content_text(const Variant &p_content, const String &p_separator) {
	if (p_content.get_type() == Variant::STRING) {
		return String(p_content);
	}
	if (p_content.get_type() != Variant::ARRAY) {
		return String();
	}
	String text;
	const Array parts = p_content;
	for (int i = 0; i < parts.size(); i++) {
		if (parts[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary part = parts[i];
		if (String(part.get("type", "")) != "text") {
			continue;
		}
		const String piece = String(part.get("text", ""));
		if (!text.is_empty() && !p_separator.is_empty()) {
			text += p_separator;
		}
		text += piece;
	}
	return text;
}

} // namespace agent