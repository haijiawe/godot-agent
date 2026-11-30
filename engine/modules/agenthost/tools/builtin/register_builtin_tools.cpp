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
	// editor_ui 最后：它依赖的编辑器全局（EditorDockManager 等）在
	// registration 时不读，但放在最后可以保证前四组的任何冲突都保持不变。
	register_editor_ui_tools(r_registry);
	// runtime 最后：它不依赖任何编辑器全局，但保持"越靠后越不会覆盖前面"的
	// 既有约定，避免将来加同名工具时行为不确定。
	register_runtime_tools(r_registry);
	register_logs_tools(r_registry);
	register_script_tools(r_registry);
	// P5 域宽度：四组互不依赖，放在最后不影响既有工具的顺序语义。
	register_animation_tools(r_registry);
	register_tilemap_tools(r_registry);
	register_audio_tools(r_registry);
}

} // namespace agenthost