#include "register_types.h"

#include "runtime/agent_runtime.h"

#include "core/config/engine.h"
#include "core/object/class_db.h"

#include "modules/register_module_types.h"

// 模块自己在场景级别的唯一实例。用文件内的静态指针而不是 AgentHost 的静态成员，
// 是为了让"谁 new 谁 delete"这件事只在本文件里发生一次，
// AgentHost 只负责对外身份（get_singleton），不负责生命周期。
static AgentHost *_agenthost = nullptr;

void initialize_agenthost_module(ModuleInitializationLevel p_level) {
	// 选 SCENE 而不是 CORE：AgentHost 虽然是 Object，但它的将来（Node/Resource/
	// SceneTree 访问、编辑器回调）都在 SCENE 之后才可用；提前注册只会拿到半个引擎。
	if (p_level != MODULE_INITIALIZATION_LEVEL_SCENE) {
		return;
	}

	GDREGISTER_CLASS(AgentHost);

	_agenthost = memnew(AgentHost);
	Engine::get_singleton()->add_singleton(Engine::Singleton("AgentHost", AgentHost::get_singleton()));
}

void uninitialize_agenthost_module(ModuleInitializationLevel p_level) {
	if (p_level != MODULE_INITIALIZATION_LEVEL_SCENE) {
		return;
	}

	// 反初始化顺序必须和初始化相反：先摘单例，再删对象。
	// 不摘的话，关掉引擎过程中拿 Singleton 的代码会摸到已 delete 的指针。
	if (_agenthost) {
		memdelete(_agenthost);
		_agenthost = nullptr;
	}
}