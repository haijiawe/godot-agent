#pragma once

#include "core/object/object.h"
#include "core/string/ustring.h"
#include "core/variant/dictionary.h"
#include "engine/engine_object_store.h"

class Node;

namespace agent {

class AgentHost;

// Game-process counterpart of engine.object. It gives the editor agent leases
// over live game nodes/resources: tree navigation, attach, inspect, get/set/call
// and release. Handles are scoped to this game endpoint and cleared on quit.
class GameObjectService {
	AgentHost *host = nullptr;
	EngineObjectStore store;

	String _session() const { return "game"; }
	Object *_resolve(int p_handle, Dictionary &r_data, String &r_code, String &r_message);
	bool _resolve_node_arg(const Dictionary &p_args, Node *p_root, const String &p_action, Node *&r_node,
			Dictionary &r_data, String &r_code, String &r_message);
	Dictionary _describe(Object *p_object, int p_handle, const Array &p_names, int p_limit);
	Dictionary _object_value(Object *p_object, int &r_handles);
	Variant _value(const Variant &p_value, bool p_handle_objects, int p_depth, int &r_handles, bool &r_truncated);
	bool _coerce_value(const PropertyInfo &p_info, const Variant &p_value, Variant &r_out, Dictionary &r_data,
			String &r_code, String &r_message);
	bool _attach(const Dictionary &p_args, bool p_dry_run, Dictionary &r_data, String &r_code, String &r_message);
	bool _tree(const Dictionary &p_args, Dictionary &r_data, String &r_code, String &r_message);
	bool _inspect(const Dictionary &p_args, Dictionary &r_data, String &r_code, String &r_message);
	bool _get(const Dictionary &p_args, bool p_dry_run, Dictionary &r_data, String &r_code, String &r_message);
	bool _set(const Dictionary &p_args, bool p_dry_run, Dictionary &r_data, String &r_code, String &r_message);
	bool _call(const Dictionary &p_args, bool p_dry_run, Dictionary &r_data, String &r_code, String &r_message);
	bool _add(const Dictionary &p_args, bool p_dry_run, Dictionary &r_data, String &r_code, String &r_message);
	bool _remove(const Dictionary &p_args, bool p_dry_run, Dictionary &r_data, String &r_code, String &r_message);
	bool _reparent(const Dictionary &p_args, bool p_dry_run, Dictionary &r_data, String &r_code, String &r_message);
	bool _release(const Dictionary &p_args, Dictionary &r_data, String &r_code, String &r_message);
	bool _list(const Dictionary &p_args, Dictionary &r_data, String &r_code, String &r_message);

public:
	explicit GameObjectService(AgentHost *p_host);
	~GameObjectService();

	bool handle(const Dictionary &p_args, Dictionary &r_data, String &r_code, String &r_message);
	void clear();
	int handle_count() const { return store.handle_count(); }
};

} // namespace agent
