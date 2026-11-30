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
// script.* 命名空间的注册入口。目前三个工具：create / patch / test_run。
//   * script.create  ── 新建 res:// 下的 .gd（已存在时覆盖需确认）
//   * script.patch   ── 按原文精确替换修改已有 .gd（默认唯一匹配）
//   * script.test_run── 在**本进程**里跑项目中的 GDScript 测试脚本，把它的
//                       返回值与输出行收回来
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

// 注册 script.* 工具（当前 3 个：create / patch / test_run）。
//
// 能力位分两档：
//   * create / patch 只改工程文件，走 fs.write（写档可见），不进撤销栈，
//     覆盖已有脚本要确认；patch 默认要求 old 唯一匹配，不另设确认门。
//   * test_run 执行任意代码，走 engine.script（危险档），不进撤销栈。
void register_script_tools(ToolRegistry &r_registry);

} // namespace agenthost