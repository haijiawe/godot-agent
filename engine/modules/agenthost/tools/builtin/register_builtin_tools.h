#pragma once

namespace agenthost {

class ToolRegistry;

// 内建工具的注册入口。
//
// 为什么注册函数住在这里而不是 dispatch/：dispatch 是 layer 2，tools/builtin 是
// layer 3，依赖方向只能是 3 → 2。所以由 runtime/（layer 4）在初始化时调用
// register_builtin_tools(dispatcher.registry())，dispatch 全程不认识任何具体工具。
//
// 这个头文件刻意**不** include dispatch/tool_registry.h：注册方只需要一个
// 前向声明，把 ToolDef 表的可见范围限制在各个 .cpp 里，编译依赖更小。
void register_builtin_tools(ToolRegistry &r_registry);

// 分命名空间的注册函数，各自由一个 .cpp 实现。
// 拆开的理由：一个文件一类工具，改 scene 的代码不会碰 engine 的行号。
void register_scene_tools(ToolRegistry &r_registry);
void register_engine_tools(ToolRegistry &r_registry);
// 资源与文件（resource.* / fs.*）、引擎信息与截图（engine.info/stats、render.screenshot）。
void register_resource_tools(ToolRegistry &r_registry);
// 编辑器级操作（editor.undo / editor.selection.* / editor.scene.*）。
// 非编辑器构建里它是空实现——这 3 个工具全都依赖 editor/ 的头。
void register_editor_tools(ToolRegistry &r_registry);
// 界面操作（editor_ui.*，25 个：读界面状态、切主屏幕、开关面板、换工具模式、
// 视口相机、选中、跑命令、关对话框、按控件名按按钮）。
//
// 其中 6 个是 T3（能力位 editor.ui.input）：4 个视口输入
// （click_at / drag / gizmo_drag / box_select）、dialog.accept、control.press。
// 它们只在危险档（--agent-allow-danger）可见，理由见 specs/tools/editor_ui.toml
// 与 docs/14 §4。另外 command.run 本身是 T2，但它会按命令的风险分级拦一道
// （destructive 必须走确认门）。
// 非编辑器构建里它是空实现。
void register_editor_ui_tools(ToolRegistry &r_registry);

// 运行中的游戏进程（runtime.*，5 个：读实时状态、列/注入输入动作、控制时间缩放）。
// 控制与注入类工具（能力位 engine.control / input）只在游戏进程可见——编辑器
// 进程里冻住的只会是编辑器自己（dispatch/dispatcher.cpp 的 _is_visible 第三道门槛）。
void register_runtime_tools(ToolRegistry &r_registry);

// 日志读取（logs.*，2 个：列出可用日志、读某一份的尾部）。只读 T1，能力位 engine.read。
// 读的是 user://logs/ 下的引擎日志，不是项目里的文件——所以不是 fs.read 的替代品。
void register_logs_tools(ToolRegistry &r_registry);

// 脚本执行（script.*，1 个：在引擎进程内跑项目里的 GDScript 测试脚本）。
// 能力位 engine.script 属危险档：能执行代码就等于能绕过前面所有策略。
void register_script_tools(ToolRegistry &r_registry);

// 域宽度（P5）：动画、TileMap/TileMapLayer、GridMap、音频总线。
// 每组只做"能完成一次真实操作"的最小闭环，能力位复用既有读/写位。
void register_animation_tools(ToolRegistry &r_registry);
void register_tilemap_tools(ToolRegistry &r_registry);
void register_audio_tools(ToolRegistry &r_registry);

// 模块反初始化时调用：释放 resource.material.* 按 path 打开的强引用缓存。
// 必须在引擎销毁 ResourceCache / ObjectDB 之前调用（见 material_tools.cpp）。
void clear_material_cache();

} // namespace agenthost