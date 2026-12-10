#pragma once

#include "core/string/ustring.h"

namespace agent {

// Model-facing prompt text is not editor UI: it must not live in the editor
// translation catalog, because changing the UI language should not silently
// rewrite the agent's operating rules. Prompt sites pass a Chinese and an
// English variant; this helper picks the one matching the editor UI language.
//
// The arguments are UTF-8 `const char *` on purpose. Call sites stay readable
// (`agent_prompt("中文", "English")`) and the helper performs the single
// `String::utf8` conversion, so the i18n audit can keep treating editor-facing
// `String::utf8("...")` literals as UI work.
String agent_prompt(const char *p_zh, const char *p_en);

// True when the editor UI is currently using a Chinese locale.
bool agent_prompt_is_chinese();

} // namespace agent
