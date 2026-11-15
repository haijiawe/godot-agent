#pragma once

#include "modules/register_module_types.h"

// 引擎在启动/关闭时按 ModuleInitializationLevel 逐级回调这两个函数。
// 声明放这里而不是塞进 .cpp，是为了让 SCons 生成模块表时能看见符号。
void initialize_agenthost_module(ModuleInitializationLevel p_level);
void uninitialize_agenthost_module(ModuleInitializationLevel p_level);