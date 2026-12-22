#pragma once

#include "core/string/ustring.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"

namespace agent {

class AgentHost;

// StagingService (S2-C1): apply_staged_files lifted out of AgentHost.
// AgentHost keeps one-line forwards so ClassDB bindings and C++ callers stay unchanged.
class StagingService {
public:
	explicit StagingService(AgentHost *p_host) : host(p_host) {}

	Dictionary apply_staged_files(const String &p_session_id);

private:
	AgentHost *host = nullptr;
};

} // namespace agent
