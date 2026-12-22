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