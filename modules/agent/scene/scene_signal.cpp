#include "scene/scene_signal.h"

#include "agent_host.h"
#include "scene/main/node.h"
#include "scene/scene_node_store.h"

#ifdef TOOLS_ENABLED
#include "editor/editor_interface.h"
#include "editor/editor_node.h"
#endif

namespace agent {

namespace {

ToolResult signal_failure(const String &p_code, const String &p_message, const Dictionary &p_data = Dictionary()) {
	return ToolResult::failure(p_code, p_message, p_data);
}

Node *resolve_scene_node_path(Node *p_root, const String &p_path) {
	if (p_root == nullptr || p_path.is_empty() || p_path.contains("..")) {
		return nullptr;
	}
	const String prefix = "/root/" + String(p_root->get_name());
	if (p_path == prefix) {
		return p_root;
	}
	if (!p_path.begins_with(prefix + "/")) {
		return nullptr;
	}
	return p_root->get_node_or_null(p_path.substr(prefix.length() + 1));
}

ToolResult signal_handle_failure(int p_handle, SceneNodeHandleStatus p_status) {
	Dictionary data;
	data["handle"] = p_handle;
	if (p_status == SceneNodeHandleStatus::STALE) {
		data["fix"] = "re-query the node to get a fresh handle";
		return signal_failure("stale_handle", "node handle belongs to a closed or replaced scene", data);
	}
	return signal_failure("unknown_handle", "node handle was not issued in this session", data);
}

} // namespace

ToolResult tool_scene_signal(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	if (EditorNode::get_singleton() == nullptr) {
		return signal_failure("precondition_failed", "scene.signal requires an editor process");
	}
	EditorInterface *ei = EditorInterface::get_singleton();
	if (ei == nullptr) {
		return signal_failure("precondition_failed", "EditorInterface is not available");
	}
	Node *scene_root = ei->get_edited_scene_root();
	if (scene_root == nullptr) {
		Dictionary data;
		data["fix"] = "open a scene first with scene.open";
		return signal_failure("precondition_failed", "there is no edited scene", data);
	}

	const Dictionary &args = p_ctx.args;
	const bool has_node = args.has("node") && args["node"].get_type() == Variant::STRING;
	const bool has_handle = args.has("handle") && args["handle"].get_type() == Variant::INT;
	if (has_node == has_handle) {
		Dictionary data;
		data["param"] = "node";
		data["expected"] = "exactly one of node or handle";
		return signal_failure("invalid_params", "scene.signal needs exactly one of node or handle", data);
	}

	Node *node = nullptr;
	if (has_handle) {
		const int handle = int(int64_t(args["handle"]));
		if (handle <= 0) {
			Dictionary data;
			data["param"] = "handle";
			data["expected"] = "positive node handle";
			data["got"] = handle;
			return signal_failure("invalid_params", "handle must be positive", data);
		}
		SceneNodeHandleStatus status = SceneNodeHandleStatus::UNKNOWN;
		node = p_ctx.host->get_scene_node_store().resolve(handle, p_ctx.session_id, scene_root, status);
		if (status != SceneNodeHandleStatus::OK || node == nullptr) {
			return signal_handle_failure(handle, status);
		}
	} else {
		const String path = String(args["node"]).strip_edges();
		node = resolve_scene_node_path(scene_root, path);
		if (node == nullptr) {
			Dictionary data;
			data["node"] = path;
			data["expected"] = "node inside /root/<edited scene root>";
			return signal_failure("invalid_params", "target node was not found", data);
		}
	}

	String signal_name;
	if (!args.has("signal") || args["signal"].get_type() != Variant::STRING) {
		Dictionary data;
		data["param"] = "signal";
		data["expected"] = "signal name string";
		return signal_failure("invalid_params", "signal must be a string", data);
	}
	signal_name = String(args["signal"]).strip_edges();
	if (signal_name.is_empty()) {
		Dictionary data;
		data["param"] = "signal";
		data["expected"] = "non-empty signal name";
		return signal_failure("invalid_params", "signal must not be empty", data);
	}

	Array call_args;
	if (args.has("args")) {
		if (args["args"].get_type() != Variant::ARRAY) {
			Dictionary data;
			data["param"] = "args";
			data["expected"] = "array";
			data["got"] = Variant::get_type_name(args["args"].get_type());
			return signal_failure("invalid_params", "args must be an array", data);
		}
		call_args = args["args"];
	}

	List<MethodInfo> signal_list;
	node->get_signal_list(&signal_list);
	const MethodInfo *signal_info = nullptr;
	for (const MethodInfo &info : signal_list) {
		if (String(info.name) == signal_name) {
			signal_info = &info;
			break;
		}
	}
	if (signal_info == nullptr) {
		Dictionary data;
		data["node"] = String(node->get_path());
		data["type"] = node->get_class();
		data["signal"] = signal_name;
		data["fix"] = "query the node's signal list and use a declared signal name";
		return signal_failure("invalid_params", "signal is not declared by the target node", data);
	}

	const int max_args = signal_info->arguments.size();
	const int min_args = max_args - signal_info->default_arguments.size();
	if (call_args.size() < min_args || call_args.size() > max_args) {
		Dictionary data;
		data["node"] = String(node->get_path());
		data["signal"] = signal_name;
		data["expected"] = vformat("%d..%d args", min_args, max_args);
		data["got"] = call_args.size();
		return signal_failure("invalid_params", "signal argument count is out of range", data);
	}

	Dictionary data;
	data["action"] = "emit";
	data["node"] = String(node->get_path());
	data["type"] = node->get_class();
	data["signal"] = signal_name;
	data["args_count"] = call_args.size();
	data["applied"] = false;
	data["dry_run"] = p_ctx.dry_run;
	data["undo_recorded"] = false;
	if (p_ctx.dry_run) {
		data["would_emit"] = true;
		return ToolResult::success(data);
	}

	Vector<Variant> values;
	values.resize(call_args.size());
	for (int i = 0; i < call_args.size(); i++) {
		values.write[i] = call_args[i];
	}
	Vector<const Variant *> pointers;
	pointers.resize(values.size());
	for (int i = 0; i < values.size(); i++) {
		pointers.write[i] = &values[i];
	}
	const Error error = node->emit_signalp(StringName(signal_name), const_cast<const Variant **>(pointers.ptr()), pointers.size());
	if (error != OK) {
		Dictionary fail;
		fail["node"] = String(node->get_path());
		fail["signal"] = signal_name;
		fail["error"] = int(error);
		return signal_failure("invalid_params", "signal could not be emitted", fail);
	}
	data["emitted"] = true;
	data["applied"] = true;
	return ToolResult::success(data);
#else
	return signal_failure("unsupported", "scene.signal requires an editor build");
#endif
}

} // namespace agent
