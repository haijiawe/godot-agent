/**************************************************************************/
/*  script_tools.h                                                        */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

// script_tools.h
// script.* 命名空间的注册入口。目前只有一个工具 script.test_run：在**本进程**里
// 跑项目中的 GDScript 测试脚本，把它的返回值与输出行收回来。
//
// 为什么注册函数声明在这个子目录的头里而不是 register_builtin_tools.h：
// 后者只前向声明 class ToolRegistry 并列出"每个命名空间一个注册函数"，由
// tools/builtin/register_builtin_tools.cpp 汇总调用；本目录只提供一个子注册入口，
// 形状与 ../resource/resource_internal.h 末尾的三个子注册声明一致（那里也把子注册
// 声明与共享 helper 放在同一个头里）。
//
// 这个头**不** include dispatch/tool_registry.h，理由同 register_builtin_tools.h：
// 注册方只需要一个前向声明，ToolDef 表的可见范围限制在 .cpp 里，编译依赖更小。

#pragma once

namespace agenthost {

class ToolRegistry;

// 注册 script.* 工具（当前 1 个：script.test_run）。
//
// 能力位是 engine.script（specs/capabilities.toml 的 [group.danger]）：
// 它是"执行任意代码"这一档，所以只在 --agent-allow-danger 启动时可见，
// 且不进撤销栈（undo=false）——脚本改了什么是脚本自己的事。
void register_script_tools(ToolRegistry &r_registry);

} // namespace agenthost