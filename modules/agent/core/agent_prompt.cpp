#include "agent_prompt.h"

#include "core/string/translation_server.h"

namespace agent {

bool agent_prompt_is_chinese() {
	TranslationServer *server = TranslationServer::get_singleton();
	const String locale = server != nullptr ? server->get_tool_locale() : String("en");
	return locale.begins_with("zh");
}

String agent_prompt(const char *p_zh, const char *p_en) {
	return String::utf8(agent_prompt_is_chinese() ? p_zh : p_en);
}

} // namespace agent
