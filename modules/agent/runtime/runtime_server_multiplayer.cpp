/**************************************************************************/
/*  runtime_server_multiplayer.cpp                                        */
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

#include "runtime/runtime_server_internal.h"

// runtime.multiplayer and runtime.xr handlers plus the multiplayer peer/RPC helpers.

namespace agent {

Ref<MultiplayerPeer> _make_multiplayer_peer(const String &p_transport, String &r_code, String &r_message) {
	const char *peer_class = p_transport == "websocket" ? "WebSocketMultiplayerPeer" : "ENetMultiplayerPeer";
	Object *raw = ClassDB::instantiate(peer_class);
	MultiplayerPeer *casted = Object::cast_to<MultiplayerPeer>(raw);
	if (casted == nullptr) {
		if (raw != nullptr) {
			memdelete(raw);
		}
		r_code = "unsupported";
		r_message = String(peer_class) + " is not available in this build";
		return Ref<MultiplayerPeer>();
	}
	return Ref<MultiplayerPeer>(casted);
}

Node *GameEndpoint::_resolve_rpc_node(const String &p_path, Dictionary &r_data, String &r_code, String &r_message) {
	String path = p_path.strip_edges();
	if (path.is_empty()) {
		r_code = "precondition_failed";
		r_message = "node is required";
		return nullptr;
	}
	SceneTree *tree = SceneTree::get_singleton();
	Node *root = tree != nullptr ? tree->get_root() : nullptr;
	if (root == nullptr) {
		r_code = "runtime_unavailable";
		r_message = "scene tree is not available";
		return nullptr;
	}
	Node *node = path == "/root" ? root : root->get_node_or_null(NodePath(path));
	if (node == nullptr && !path.begins_with("/")) {
		node = root->get_node_or_null(NodePath(path));
	}
	if (node == nullptr) {
		r_data["node"] = path;
		r_code = "not_found";
		r_message = "game node does not exist";
	}
	return node;
}

bool GameEndpoint::_handle_multiplayer(const Dictionary &p_params, Dictionary &r_data, String &r_code, String &r_message) {
	SceneTree *tree = SceneTree::get_singleton();
	Ref<MultiplayerAPI> api;
	if (tree != nullptr) {
		api = tree->get_multiplayer();
	}
	if (api.is_null()) {
		r_code = "runtime_unavailable";
		r_message = "multiplayer API is not available";
		return false;
	}
	const String action = p_params.has("action") ? String(p_params["action"]).strip_edges().to_lower() : String("state");
	const String transport = p_params.has("transport") ? String(p_params["transport"]).strip_edges().to_lower() : String("enet");
	if (transport != "enet" && transport != "websocket") {
		r_code = "invalid_params";
		r_message = "transport must be enet or websocket";
		return false;
	}

	auto fill_state = [&]() {
		Ref<MultiplayerPeer> peer = api->get_multiplayer_peer();
		const bool active_peer = peer.is_valid() && peer->get_class() != "OfflineMultiplayerPeer";
		r_data["has_peer"] = active_peer;
		r_data["unique_id"] = api->get_unique_id();
		r_data["is_server"] = api->is_server();
		Array peers;
		const Vector<int> ids = api->get_peer_ids();
		for (int i = 0; i < ids.size(); i++) {
			peers.push_back(ids[i]);
		}
		r_data["peers"] = peers;
		r_data["peer_count"] = peers.size();
		if (active_peer) {
			r_data["peer_class"] = peer->get_class();
			r_data["transport"] = peer->get_class().contains("WebSocket") ? "websocket" : "enet";
			r_data["connection_status"] = int(peer->get_connection_status());
			r_data["connected"] = peer->get_connection_status() == MultiplayerPeer::CONNECTION_CONNECTED;
			r_data["server_relay"] = peer->is_server_relay_supported();
		} else {
			r_data["peer_class"] = "";
			r_data["transport"] = "";
			r_data["connection_status"] = int(MultiplayerPeer::CONNECTION_DISCONNECTED);
			r_data["connected"] = false;
			r_data["server_relay"] = false;
		}
	};

	if (action == "state") {
		fill_state();
		return true;
	}
	if (action == "host") {
		const Ref<MultiplayerPeer> existing = api->get_multiplayer_peer();
		if (existing.is_valid() && existing->get_class() != "OfflineMultiplayerPeer") {
			r_code = "precondition_failed";
			r_message = "multiplayer peer already exists; close it first";
			return false;
		}
		const int port = CLAMP(int(p_params.get("port", 9000)), 1024, 65535);
		const int max_clients = CLAMP(int(p_params.get("max_clients", 8)), 1, 64);
		Ref<MultiplayerPeer> new_peer = _make_multiplayer_peer(transport, r_code, r_message);
		if (new_peer.is_null()) {
			return false;
		}
		Error err = OK;
		if (transport == "websocket") {
			const String bind_address = String(p_params.get("bind_address", "*")).strip_edges();
			err = Error(int(new_peer->call("create_server", port, bind_address)));
		} else {
			err = Error(int(new_peer->call("create_server", port, max_clients)));
		}
		if (err != OK) {
			r_code = "network_failed";
			r_message = String("create_server failed: ") + error_names[err];
			return false;
		}
		api->set_multiplayer_peer(new_peer);
		fill_state();
		r_data["transport"] = transport;
		r_data["host_port"] = port;
		r_data["max_clients"] = transport == "websocket" ? 0 : max_clients;
		r_data["error"] = 0;
		return true;
	}
	if (action == "join") {
		const Ref<MultiplayerPeer> existing = api->get_multiplayer_peer();
		if (existing.is_valid() && existing->get_class() != "OfflineMultiplayerPeer") {
			r_code = "precondition_failed";
			r_message = "multiplayer peer already exists; close it first";
			return false;
		}
		const String address = String(p_params.get("address", "127.0.0.1")).strip_edges();
		if (address.is_empty()) {
			r_code = "precondition_failed";
			r_message = "address is required";
			return false;
		}
		const int port = CLAMP(int(p_params.get("port", 9000)), 1024, 65535);
		String url = p_params.has("url") ? String(p_params["url"]).strip_edges() : String();
		if (transport == "websocket") {
			if (url.is_empty()) {
				url = "ws://" + address + ":" + String::num_int64(port);
			}
			if (!url.begins_with("ws://") && !url.begins_with("wss://")) {
				r_code = "invalid_params";
				r_message = "websocket url must start with ws:// or wss://";
				return false;
			}
		}
		Ref<MultiplayerPeer> new_peer = _make_multiplayer_peer(transport, r_code, r_message);
		if (new_peer.is_null()) {
			return false;
		}
		Error err = OK;
		if (transport == "websocket") {
			err = Error(int(new_peer->call("create_client", url)));
		} else {
			err = Error(int(new_peer->call("create_client", address, port)));
		}
		if (err != OK) {
			r_code = "network_failed";
			r_message = String("create_client failed: ") + error_names[err];
			return false;
		}
		api->set_multiplayer_peer(new_peer);
		fill_state();
		r_data["transport"] = transport;
		r_data["address"] = address;
		r_data["port"] = port;
		if (transport == "websocket") {
			r_data["url"] = url;
		}
		r_data["error"] = 0;
		return true;
	}
	if (action == "close" || action == "disconnect") {
		Ref<MultiplayerPeer> current_peer = api->get_multiplayer_peer();
		if (current_peer.is_valid() && current_peer->get_class() != "OfflineMultiplayerPeer") {
			current_peer->close();
			api->set_multiplayer_peer(Ref<MultiplayerPeer>());
		}
		fill_state();
		r_data["closed"] = true;
		return true;
	}
	if (action == "upnp") {
		if (!ClassDB::class_exists("UPNP")) {
			r_code = "unsupported";
			r_message = "UPNP is not available in this build";
			return false;
		}
		const String upnp_action = p_params.has("upnp_action") ? String(p_params["upnp_action"]).strip_edges().to_lower() : String("status");
		if (upnp_action == "discover") {
			// Off-thread sweep: this returns immediately and the caller polls
			// discover_status. UPNP::discover cannot be bounded by a timeout, so a
			// synchronous call would freeze the game for however long the machine's
			// adapter set takes.
			if (upnp_discovery.is_valid() && upnp_discovery->state == 1) {
				r_data["discovering"] = true;
				r_data["already_running"] = true;
				return true;
			}
			Ref<UpnpDiscovery> discovery = memnew(UpnpDiscovery);
			discovery->reference();
			upnp_discovery = discovery;
			WorkerThreadPool *pool = WorkerThreadPool::get_singleton();
			if (pool != nullptr) {
				upnp_task_id = int64_t(pool->add_task(
						callable_mp(discovery.ptr(), &UpnpDiscovery::run), false, "agent upnp discover"));
			}
			if (upnp_task_id <= 0) {
				upnp_discovery->unreference();
				upnp_discovery.unref();
				r_code = "internal";
				r_message = "UPNP discovery task could not be queued";
				return false;
			}
			r_data["discovering"] = true;
			r_data["blocking"] = false;
			r_data["timeout_ms"] = 1000;
			return true;
		}
		if (upnp_action == "discover_status") {
			if (upnp_discovery.is_null()) {
				r_data["discovering"] = false;
				r_data["discover_state"] = "idle";
				r_data["discover_result"] = -1;
				r_data["device_count"] = upnp_instance.is_valid() ? int(upnp_instance->call("get_device_count")) : 0;
				return true;
			}
			int state = 0;
			int result = -1;
			int count = 0;
			bool task_started = false;
			Ref<RefCounted> discovered;
			{
				MutexLock<Mutex> lock(upnp_discovery->mutex);
				state = upnp_discovery->state;
				task_started = upnp_discovery->started;
				result = upnp_discovery->discover_result;
				count = upnp_discovery->device_count;
				discovered = upnp_discovery->upnp;
			}
			r_data["discovering"] = state == 1;
			r_data["discover_state"] = state == 2 ? "done" : "running";
			r_data["task_started"] = task_started;
			r_data["discover_result"] = result;
			r_data["device_count"] = count;
			r_data["gateway_found"] = false;
			if (discovered.is_valid()) {
				if (upnp_instance != discovered) {
					upnp_instance = discovered;
				}
				const Variant gateway_value = discovered->call("get_gateway");
				Object *gateway = gateway_value.get_type() == Variant::OBJECT ? Object::cast_to<Object>(gateway_value) : nullptr;
				r_data["gateway_found"] = gateway != nullptr;
				if (gateway != nullptr) {
					r_data["gateway_control_url"] = gateway->get("igd_control_url");
					r_data["gateway_local_address"] = gateway->get("igd_our_addr");
					r_data["gateway_status"] = gateway->get("igd_status");
				}
			}
			return true;
		}
		_adopt_upnp_result();
		if (upnp_instance.is_null()) {
			Object *raw = ClassDB::instantiate("UPNP");
			RefCounted *ref_counted = Object::cast_to<RefCounted>(raw);
			if (ref_counted == nullptr) {
				if (raw != nullptr) {
					memdelete(raw);
				}
				r_code = "unsupported";
				r_message = "UPNP could not be instantiated";
				return false;
			}
			upnp_instance = Ref<RefCounted>(ref_counted);
		}
		Ref<RefCounted> upnp = upnp_instance;
		const int device_count = int(upnp->call("get_device_count"));
		r_data["discovered"] = device_count > 0;
		r_data["device_count"] = device_count;
		Object *gateway = nullptr;
		const Variant gateway_value = upnp->call("get_gateway");
		if (gateway_value.get_type() == Variant::OBJECT) {
			gateway = Object::cast_to<Object>(gateway_value);
		}
		r_data["gateway_found"] = gateway != nullptr;
		if (gateway != nullptr) {
			r_data["gateway_control_url"] = gateway->get("igd_control_url");
			r_data["gateway_local_address"] = gateway->get("igd_our_addr");
			r_data["gateway_status"] = gateway->get("igd_status");
		}
		if (upnp_action == "status" || upnp_action == "probe") {
			if (bool(p_params.get("query_external_address", false)) && gateway != nullptr) {
				r_data["external_address"] = String(upnp->call("query_external_address"));
			}
			return true;
		}
		if (gateway == nullptr) {
			r_code = "upnp_unavailable";
			r_message = "no gateway in the current table; run upnp_action=discover first and poll discover_status";
			r_data["hint"] = "discover runs off-thread; poll upnp_action=discover_status until discover_state=done";
			return false;
		}
		const int port = CLAMP(int(p_params.get("port", 9000)), 1, 65535);
		const String protocol = p_params.has("protocol") ? String(p_params["protocol"]).strip_edges().to_upper() : String("UDP");
		if (protocol != "UDP" && protocol != "TCP") {
			r_code = "invalid_params";
			r_message = "protocol must be UDP or TCP";
			return false;
		}
		if (upnp_action == "map") {
			const int internal_port = CLAMP(int(p_params.get("internal_port", port)), 1, 65535);
			const String description = p_params.has("description") ? String(p_params["description"]) : String("godot-agent");
			const int duration = CLAMP(int(p_params.get("duration", 0)), 0, 604800);
			const int mapping_result = int(upnp->call("add_port_mapping", port, internal_port, description, protocol, duration));
			r_data["upnp_action"] = "map";
			r_data["port"] = port;
			r_data["internal_port"] = internal_port;
			r_data["protocol"] = protocol;
			r_data["duration"] = duration;
			r_data["mapping_result"] = mapping_result;
			r_data["mapped"] = mapping_result == 0;
			if (mapping_result != 0) {
				r_code = "upnp_failed";
				r_message = vformat("add_port_mapping failed with UPNP result %d", mapping_result);
				return false;
			}
			if (bool(p_params.get("query_external_address", false))) {
				r_data["external_address"] = String(upnp->call("query_external_address"));
			}
			return true;
		}
		if (upnp_action == "unmap") {
			const int mapping_result = int(upnp->call("delete_port_mapping", port, protocol));
			r_data["upnp_action"] = "unmap";
			r_data["port"] = port;
			r_data["protocol"] = protocol;
			r_data["mapping_result"] = mapping_result;
			r_data["unmapped"] = mapping_result == 0;
			if (mapping_result != 0) {
				r_code = "upnp_failed";
				r_message = vformat("delete_port_mapping failed with UPNP result %d", mapping_result);
				return false;
			}
			return true;
		}
		r_code = "invalid_params";
		r_message = "upnp_action must be status, discover, discover_status, map or unmap";
		return false;
	}
	if (action == "rpc") {
		if (!api->has_multiplayer_peer()) {
			r_code = "precondition_failed";
			r_message = "no multiplayer peer is active";
			return false;
		}
		Dictionary detail;
		String node_error;
		Node *node = _resolve_rpc_node(String(p_params.get("node", "")), detail, r_code, node_error);
		if (node == nullptr) {
			r_data = detail;
			r_message = node_error;
			return false;
		}
		const String method = String(p_params.get("method", "")).strip_edges();
		if (method.is_empty()) {
			r_code = "precondition_failed";
			r_message = "method is required";
			return false;
		}
		const int target = int(p_params.get("target", 0));
		if (target < 0) {
			r_code = "invalid_params";
			r_message = "target must be 0 (broadcast), 1 (server) or a peer id";
			return false;
		}
		Array args;
		if (p_params.get("args", Variant()).get_type() == Variant::ARRAY) {
			args = p_params["args"];
		}
		if (args.size() > 16) {
			r_code = "invalid_params";
			r_message = "rpc supports at most 16 arguments";
			return false;
		}
		Vector<Variant> values;
		Vector<const Variant *> pointers;
		values.resize(args.size());
		pointers.resize(args.size());
		for (int i = 0; i < args.size(); i++) {
			values.write[i] = args[i];
			pointers.write[i] = &values[i];
		}
		const Error err = node->rpcp(target, StringName(method), pointers.size() > 0 ? (const Variant **)pointers.ptr() : nullptr, pointers.size());
		r_data["node"] = String(node->get_path());
		r_data["method"] = method;
		r_data["target"] = target;
		r_data["args"] = args;
		r_data["arg_count"] = args.size();
		if (err != OK) {
			r_code = err == ERR_UNCONFIGURED ? "rpc_unconfigured" : "rpc_failed";
			r_message = "rpc failed: " + String(error_names[err]);
			return false;
		}
		fill_state();
		return true;
	}
	r_code = "invalid_params";
	r_message = "action must be state, host, join, close or rpc";
	return false;
}

bool GameEndpoint::_handle_xr(const Dictionary &p_params, Dictionary &r_data, String &r_code, String &r_message) {
	XRServer *xr = XRServer::get_singleton();
	if (xr == nullptr) {
		r_code = "runtime_unavailable";
		r_message = "XRServer is not available";
		return false;
	}
	const String action = p_params.has("action") ? String(p_params["action"]).strip_edges().to_lower() : String("state");

	auto describe_interface = [](const Ref<XRInterface> &p_interface) {
		Dictionary item;
		if (p_interface.is_null()) {
			return item;
		}
		item["name"] = String(p_interface->get_name());
		item["initialized"] = p_interface->is_initialized();
		item["primary"] = p_interface->is_primary();
		item["capabilities"] = int64_t(p_interface->get_capabilities());
		return item;
	};
	auto fill_state = [&]() {
		Array interfaces;
		for (int i = 0; i < xr->get_interface_count(); i++) {
			interfaces.push_back(describe_interface(xr->get_interface(i)));
		}
		const Ref<XRInterface> primary = xr->get_primary_interface();
		r_data["interface_count"] = xr->get_interface_count();
		r_data["interfaces"] = interfaces;
		r_data["primary_interface"] = primary.is_valid() ? String(primary->get_name()) : String();
		r_data["initialized"] = primary.is_valid() && primary->is_initialized();
		r_data["world_scale"] = xr->get_world_scale();
		r_data["tracker_count"] = xr->get_trackers(XRServer::TRACKER_ANY).size();
	};
	auto pick_interface = [&](const String &p_name) -> Ref<XRInterface> {
		if (!p_name.is_empty()) {
			return xr->find_interface(p_name);
		}
		Ref<XRInterface> primary = xr->get_primary_interface();
		if (primary.is_valid()) {
			return primary;
		}
		return xr->get_interface_count() > 0 ? xr->get_interface(0) : Ref<XRInterface>();
	};

	if (action == "state") {
		fill_state();
		return true;
	}
	if (action == "initialize") {
		const Ref<XRInterface> interface = pick_interface(String(p_params.get("interface", "")).strip_edges());
		if (interface.is_null()) {
			r_code = "unsupported";
			r_message = "no XR interface is registered in this build";
			return false;
		}
		r_data["interface"] = String(interface->get_name());
		if (interface->is_initialized()) {
			fill_state();
			r_data["already_initialized"] = true;
			return true;
		}
		if (!interface->initialize()) {
			r_code = "xr_unavailable";
			r_message = "XR interface failed to initialize (no headset/runtime?)";
			return false;
		}
		fill_state();
		r_data["already_initialized"] = false;
		return true;
	}
	if (action == "uninitialize") {
		const Ref<XRInterface> interface = pick_interface(String(p_params.get("interface", "")).strip_edges());
		if (interface.is_null()) {
			r_code = "unsupported";
			r_message = "no XR interface is registered in this build";
			return false;
		}
		r_data["interface"] = String(interface->get_name());
		if (interface->is_initialized()) {
			interface->uninitialize();
		}
		fill_state();
		return true;
	}
	if (action == "set_world_scale") {
		const double scale = CLAMP(double(p_params.get("world_scale", 1.0)), 0.01, 100.0);
		xr->set_world_scale(scale);
		fill_state();
		return true;
	}
	r_code = "invalid_params";
	r_message = "action must be state, initialize, uninitialize or set_world_scale";
	return false;
}

void GameEndpoint::_m_runtime_multiplayer(const String &p_method, const Dictionary &p_params, Dictionary &r_response) {
	Dictionary data;
	String code = "ok";
	String message;
	const bool handled = p_method == "runtime.multiplayer" ? _handle_multiplayer(p_params, data, code, message) : _handle_xr(p_params, data, code, message);
	if (handled) {
		r_response["ok"] = true;
		r_response["data"] = data;
	} else {
		r_response["ok"] = false;
		r_response["code"] = code;
		r_response["message"] = message;
		r_response["data"] = data;
	}
}

} // namespace agent
