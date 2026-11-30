#include "register_types.h"

#include "runtime/agent_runtime.h"
#include "tools/builtin/register_builtin_tools.h"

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
	//
	// 这条注释原来和代码不一致——只 memdelete 没有 remove_singleton，
	// Engine 里那条 Singleton 就成了指向已释放内存的悬空指针。
	// 症状是**间歇性**的退出崩溃（0xC0000005）：只有恰好有代码在模块反初始化
	// 之后还遍历/查询 Engine 单例表时才会踩到（实测 `--headless --quit`
	// 6 次里崩 4 次，加 --verbose 变慢就不崩）。这类 bug 在测试里几乎抓不到，
	// 因为进程已经要退出了，退出码通常没人看。
	if (_agenthost) {
		Engine *engine = Engine::get_singleton();
		if (engine != nullptr) {
			engine->remove_singleton(StringName("AgentHost"));
		}
		// 工具里的静态强引用缓存必须在引擎资源系统还活着时放掉；留着的话
		// 静态析构会晚于引擎析构，正常退出变成 0xC000013A。
		agenthost::clear_material_cache();
		memdelete(_agenthost);
		_agenthost = nullptr;
	}
}