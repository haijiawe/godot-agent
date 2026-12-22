#include "register_types.h"

#include "agent_host.h"
#include "audio/agent_dsp_effect.h"
#include "audio/agent_send_gain_effect.h"
#include "engine/engine_tools.h"
#include "exec/exec_tools.h"
#include "logs/agent_log.h"

#include "core/config/engine.h"
#include "core/object/class_db.h"

using namespace agent;

void initialize_agent_module(ModuleInitializationLevel p_level) {
	if (p_level == MODULE_INITIALIZATION_LEVEL_SCENE) {
		AgentLog::ensure_installed();
		ClassDB::register_class<AudioEffectAgentDSP>();
		ClassDB::register_class<AudioEffectAgentSendGain>();
		ClassDB::register_class<AgentHost>();
		AgentHost *host = AgentHost::create_singleton();
		host->initialize();
		if (Engine::get_singleton() != nullptr) {
			Engine::get_singleton()->add_singleton(Engine::Singleton("AgentHost", host, "AgentHost"));
		}
	}
}

void uninitialize_agent_module(ModuleInitializationLevel p_level) {
	if (p_level == MODULE_INITIALIZATION_LEVEL_SCENE) {
		engine_build_cleanup();
		exec_jobs_cleanup();
		if (Engine::get_singleton() != nullptr) {
			Engine::get_singleton()->remove_singleton("AgentHost");
		}
		AgentHost::destroy_singleton();
	}
}
