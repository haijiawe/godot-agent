#include "tools/builtin/register_builtin_tools.h"

namespace agenthost {

void register_builtin_tools(ToolRegistry &r_registry) {
	// 顺序不重要（list_sorted 会按名字排序），但注册顺序会影响重复定义时的覆盖结果。
	// 所以这里按命名空间首字母排：engine 先于 scene，让"后注册的覆盖先注册的"这条
	// 规则在有冲突时是确定的。
	register_engine_tools(r_registry);
	register_resource_tools(r_registry);
	register_scene_tools(r_registry);
	register_editor_tools(r_registry);
}

} // namespace agenthost