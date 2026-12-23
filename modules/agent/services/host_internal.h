/**************************************************************************/
/*  host_internal.h                                                       */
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

#include "core/string/ustring.h"
#include "core/templates/vector.h"
#include "core/tool.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"
#include "core/variant/variant.h"

namespace agent {

// Free helpers defined in agent_host.cpp and shared with the service TUs that
// were split out of it (S2-C1). They keep external linkage in agent_host.cpp;
// these declarations only make that contract explicit.
bool _stage_write_disk(const String &p_absolute, const String &p_text, bool p_bom, String &r_error);
bool _validate_tool_args_or_failure(const ToolRegistry &p_registry, const ToolDef &p_def, const Dictionary &p_args,
		const String &p_fix, Dictionary &r_validated, ToolResult &r_failure);
void _collect_write_targets(const Variant &p_value, Vector<String> &r_paths);
void _collect_patch_targets(const String &p_patch, Vector<String> &r_paths);
bool _targets_inside_write_scope(const Vector<String> &p_targets, const Array &p_scope, String &r_bad_path);
Error _load_external_clients_file(const String &p_path, Dictionary &r_clients, String &r_error);

} // namespace agent
