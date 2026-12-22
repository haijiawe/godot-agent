#pragma once

#include "core/string/ustring.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"

namespace agent {

class AgentHost;

// ProjectionService (S2-C1): the read-only projection surface of AgentHost
// (snapshot / ui_state / llm_state / journal views / cards / chats / work-mode
// state). Methods are pure reads: they must not mutate chat, session or tool
// state. AgentHost keeps one-line forwards so ClassDB bindings and C++ callers
// stay unchanged.
class ProjectionService {
public:
	explicit ProjectionService(AgentHost *p_host) : host(p_host) {}

	Dictionary get_snapshot() const;
	Dictionary llm_state() const;
	Dictionary llm_state_chat(const String &p_chat_id) const;
	Array llm_cards() const;
	Dictionary llm_chats() const;
	Array llm_journal(int p_limit, const String &p_chat_id) const;
	Dictionary llm_journal_state(const String &p_chat_id) const;
	Dictionary llm_journal_projection(const String &p_chat_id) const;
	Dictionary ui_state() const;
	Dictionary work_mode_state() const;
	Dictionary team_policy_state() const;
	Dictionary _execution_snapshot() const;

private:
	AgentHost *host = nullptr;
};

} // namespace agent