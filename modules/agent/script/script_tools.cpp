#include "script/script_tools.h"

#include "agent_host.h"
#include "core/io/file_access.h"
#include "core/io/resource_loader.h"
#include "core/object/ref_counted.h"
#include "core/object/script_language.h"
#include "core/os/memory.h"
#include "core/os/os.h"
#include "logs/agent_log.h"
#include "scene/main/node.h"
#include "scene/main/scene_tree.h"
#include "scene/main/window.h"

namespace agent {

namespace {

String _call_error_text(Callable::CallError::Error p_error) {
	switch (p_error) {
		case Callable::CallError::CALL_OK:
			return "ok";
		case Callable::CallError::CALL_ERROR_INVALID_METHOD:
			return "method not found";
		case Callable::CallError::CALL_ERROR_INVALID_ARGUMENT:
			return "invalid argument";
		case Callable::CallError::CALL_ERROR_TOO_MANY_ARGUMENTS:
			return "too many arguments";
		case Callable::CallError::CALL_ERROR_TOO_FEW_ARGUMENTS:
			return "too few arguments";
		case Callable::CallError::CALL_ERROR_INSTANCE_IS_NULL:
			return "instance is null";
		case Callable::CallError::CALL_ERROR_METHOD_NOT_CONST:
			return "method is not const";
		default:
			return "call failed";
	}
}

void _dispose_instance(Object *p_instance, const Variant &p_run_result) {
	if (p_instance == nullptr) {
		return;
	}
	if (Object::cast_to<RefCounted>(p_instance) != nullptr) {
		return;
	}
	if (p_run_result.get_type() == Variant::OBJECT && static_cast<Object *>(p_run_result) == p_instance) {
		return;
	}
	memdelete(p_instance);
}

Array _logs_since(uint64_t p_start_seq, bool &r_truncated) {
	Array out;
	r_truncated = false;
	AgentLog *log = AgentLog::get_singleton();
	if (log == nullptr) {
		return out;
	}
	const Dictionary tail = log->query(2000, "all", p_start_seq);
	r_truncated = bool(tail.get("truncated", false));
	const Array lines = tail.get("lines", Array());
	for (int i = 0; i < lines.size(); i++) {
		const Dictionary item = lines[i];
		Dictionary entry;
		entry["level"] = item.get("level", "info");
		entry["text"] = item.get("text", "");
		out.push_back(entry);
	}
	return out;
}

ToolResult _fail(const String &p_path, const String &p_phase, const String &p_detail, uint64_t p_start_seq, int64_t p_ms) {
	bool truncated = false;
	const Array logs = _logs_since(p_start_seq, truncated);
	Dictionary data;
	data["path"] = p_path;
	data["phase"] = p_phase;
	data["detail"] = p_detail;
	data["logs"] = logs;
	data["truncated"] = truncated;
	data["ms"] = p_ms;
	return ToolResult::failure("precondition_failed", p_detail, data);
}

} // namespace

ToolResult tool_script_run(ToolContext &p_ctx) {
	const String input = String(p_ctx.args.get("path", ""));
	const String method = String(p_ctx.args.get("method", "run")).strip_edges();
	const Array input_args = p_ctx.args.get("args", Array());

	if (method.is_empty()) {
		Dictionary data;
		data["param"] = "method";
		return ToolResult::failure("invalid_params", "script.run method must not be empty", data);
	}

	const PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(input);
	if (!resolved.ok) {
		Dictionary data;
		data["path"] = input;
		return ToolResult::failure(resolved.error_code, resolved.error_message, data);
	}
	if (resolved.logical.get_extension().to_lower() != "gd") {
		Dictionary data;
		data["path"] = input;
		data["expected"] = ".gd";
		data["got"] = resolved.logical.get_extension();
		return ToolResult::failure("invalid_params", "script.run only accepts res:// .gd scripts", data);
	}
	if (!FileAccess::exists(resolved.absolute)) {
		Dictionary data;
		data["path"] = resolved.logical;
		return ToolResult::failure("not_found", "script file does not exist", data);
	}

	const int64_t start_ms = int64_t(OS::get_singleton()->get_ticks_usec() / 1000);
	AgentLog *log = AgentLog::get_singleton();
	uint64_t start_seq = 0;
	if (log != nullptr) {
		const Dictionary before = log->query(1, "all", 0);
		const int64_t next_seq = before.get("next_seq", 0);
		start_seq = next_seq > 0 ? uint64_t(next_seq - 1) : 0;
	}

	Ref<Resource> resource = ResourceLoader::load(resolved.logical, "Script", ResourceLoader::CACHE_MODE_IGNORE);
	Ref<Script> script = Ref<Script>(Object::cast_to<Script>(resource.ptr()));
	if (script.is_null() || !script->is_script_valid()) {
		const int64_t ms = int64_t(OS::get_singleton()->get_ticks_usec() / 1000) - start_ms;
		return _fail(resolved.logical, "load", "script could not be loaded or parsed", start_seq, ms);
	}
	if (script->is_abstract()) {
		const int64_t ms = int64_t(OS::get_singleton()->get_ticks_usec() / 1000) - start_ms;
		return _fail(resolved.logical, "instantiate", "script is abstract and cannot be instantiated", start_seq, ms);
	}

	Callable::CallError new_error;
	const Variant instance = script->callp(StringName("new"), nullptr, 0, new_error);
	if (new_error.error != Callable::CallError::CALL_OK || instance.get_type() == Variant::NIL) {
		const int64_t ms = int64_t(OS::get_singleton()->get_ticks_usec() / 1000) - start_ms;
		return _fail(resolved.logical, "instantiate", "new() failed: " + _call_error_text(new_error.error), start_seq, ms);
	}

	Object *object = static_cast<Object *>(instance);
	if (object == nullptr) {
		const int64_t ms = int64_t(OS::get_singleton()->get_ticks_usec() / 1000) - start_ms;
		return _fail(resolved.logical, "instantiate", "new() did not return an Object", start_seq, ms);
	}
	if (!object->has_method(StringName(method))) {
		const int64_t ms = int64_t(OS::get_singleton()->get_ticks_usec() / 1000) - start_ms;
		_dispose_instance(object, Variant());
		return _fail(resolved.logical, "call", "script does not implement the requested method", start_seq, ms);
	}

	// G292: a Node script only gets a SceneTree once it is in the tree. Without
	// this, `get_tree()` is null inside the tested method, and a model that writes
	// a perfectly normal Node script sees "Parameter data.tree is null".
	// G291 run2 spent a dozen steps on exactly that.
	Node *as_node = Object::cast_to<Node>(object);
	Window *tree_parent = nullptr;
	if (as_node != nullptr && as_node->get_parent() == nullptr) {
		SceneTree *tree = SceneTree::get_singleton();
		if (tree != nullptr && tree->get_root() != nullptr) {
			tree_parent = tree->get_root();
			tree_parent->add_child(as_node);
		}
	}

	Vector<Variant> argv;
	for (int i = 0; i < input_args.size(); i++) {
		argv.push_back(input_args[i]);
	}
	Vector<const Variant *> argv_ptrs;
	for (int i = 0; i < argv.size(); i++) {
		argv_ptrs.push_back(&argv[i]);
	}

	Callable::CallError call_error;
	const Variant **arg_ptrs = argv_ptrs.is_empty() ? nullptr : const_cast<const Variant **>(argv_ptrs.ptr());
	const Variant run_result = object->callp(StringName(method), arg_ptrs, argv_ptrs.size(), call_error);
	const int64_t ms = int64_t(OS::get_singleton()->get_ticks_usec() / 1000) - start_ms;
	if (tree_parent != nullptr && as_node != nullptr && as_node->get_parent() == tree_parent) {
		tree_parent->remove_child(as_node);
	}

	// G292: a `func run() -> bool:` that awaits returns a GDScriptFunctionState,
	// not the bool. Saying "passed=false" to that is a lie the model cannot act on;
	// name the limit and the alternative instead.
	if (run_result.get_type() == Variant::OBJECT) {
		Object *returned = static_cast<Object *>(run_result);
		if (returned != nullptr && returned->get_class_name() == StringName("GDScriptFunctionState")) {
			bool truncated_async = false;
			const Array async_logs = _logs_since(start_seq, truncated_async);
			Dictionary async_data;
			async_data["path"] = resolved.logical;
			async_data["method"] = method;
			async_data["logs"] = async_logs;
			async_data["truncated"] = truncated_async;
			async_data["ms"] = ms;
			async_data["fix"] = "script.run is synchronous: do not await inside the tested method. Drive frame/time-dependent behaviour with playtest.run wait/input steps, or split the check into several calls";
			_dispose_instance(object, Variant());
			return ToolResult::failure("unsupported_coroutine",
					"the method returned a GDScriptFunctionState, so script.run cannot report its result", async_data);
		}
	}
	_dispose_instance(object, run_result);

	if (call_error.error != Callable::CallError::CALL_OK) {
		return _fail(resolved.logical, "call", "method call failed: " + _call_error_text(call_error.error), start_seq, ms);
	}

	bool truncated = false;
	const Array logs = _logs_since(start_seq, truncated);
	Dictionary data;
	data["path"] = resolved.logical;
	data["method"] = method;
	data["ok"] = true;
	data["result"] = run_result;
	data["logs"] = logs;
	data["truncated"] = truncated;
	data["ms"] = ms;
	return ToolResult::success(data);
}

} // namespace agent
