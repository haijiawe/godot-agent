/**************************************************************************/
/*  resource_tools.cpp                                                    */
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

// resource_tools.cpp
// 薄注册入口：把 resource/ 子目录里三组工具的子注册函数按原表顺序串起来。
// 对外签名与语义不变——仍由 ../register_builtin_tools.cpp 调用
// register_resource_tools(ToolRegistry&)，一次注册全部 9 个工具：
//   resource.info / resource.list / fs.read / fs.write   （resource_fs_tools.cpp）
//   resource.reimport / resource.reimport_all            （resource_import_tools.cpp）
//   engine.info / engine.stats / render.screenshot       （engine_render_tools.cpp）
// 调用顺序刻意与原 kResourceTools 表一致，保证注册顺序（进而 tools.list 顺序）不变。

#include "tools/builtin/register_builtin_tools.h"

#include "tools/builtin/resource/resource_internal.h"

namespace agenthost {

void register_resource_tools(ToolRegistry &r_registry) {
	register_resource_fs_tools(r_registry);
	register_resource_import_tools(r_registry);
	register_engine_render_tools(r_registry);
	register_resource_material_tools(r_registry);
}

} // namespace agenthost