/**************************************************************************/
/*  logs_tools.h                                                          */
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

#pragma once

#include "dispatch/tool_registry.h"

namespace agenthost {

// logs 命名空间的两张工具表：logs.list / logs.read。
//
// 表在 .h 里声明、.cpp 里定义，而不是像 resource 那组一样整张表塞进 .cpp 的
// 匿名命名空间：日志的两个来源（editor / agent 各自对应哪个文件）是这份契约里
// 最容易被后人"顺手"改掉的部分，把它暴露成 kLogsTools 之后，规格校验和集成测试
// 能直接对照这张表，而不必再抄一份名单出来比对。
//
// 注意表的顺序 = logs.list 的返回顺序，也是 docs/specs 里列举来源的顺序。
extern const ToolDef kLogsTools[];
extern const int kLogsToolCount;

void register_logs_tools(ToolRegistry &r_registry);

} // namespace agenthost