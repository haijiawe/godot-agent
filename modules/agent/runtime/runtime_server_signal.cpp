/**************************************************************************/
/*  runtime_server_signal.cpp                                             */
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

// runtime.signal: one-shot signal watch on a scene node.

namespace agent {

struct SignalWatch {
	ObjectID node_id;
	String path;
	StringName signal;
	bool fired = false;
	int count = 0;
	Array args;
	Callable callable;
};

namespace {

class SignalWatchCallable : public CallableCustom {
	SignalWatch *watch = nullptr;

	static bool compare_equal(const CallableCustom *p_a, const CallableCustom *p_b) {
		return p_a == p_b;
	}

	static bool compare_less(const CallableCustom *p_a, const CallableCustom *p_b) {
		return reinterpret_cast<uintptr_t>(p_a) < reinterpret_cast<uintptr_t>(p_b);
	}

public:
	explicit SignalWatchCallable(SignalWatch *p_watch) :
			watch(p_watch) {}

	uint32_t hash() const override {
		return uint32_t(reinterpret_cast<uintptr_t>(watch));
	}

	String get_as_text() const override {
		return "agent.runtime.signal_watch";
	}

	CompareEqualFunc get_compare_equal_func() const override {
		return compare_equal;
	}

	CompareLessFunc get_compare_less_func() const override {
		return compare_less;
	}

	ObjectID get_object() const override {
		return ObjectID();
	}

	bool is_valid() const override {
		return watch != nullptr;
	}

	void call(const Variant **p_arguments, int p_argcount, Variant &r_return_value, Callable::CallError &r_call_error) const override {
		if (watch == nullptr) {
			r_call_error.error = Callable::CallError::CALL_ERROR_INSTANCE_IS_NULL;
			return;
		}
		watch->fired = true;
		watch->count++;
		watch->args.clear();
		for (int i = 0; i < p_argcount; i++) {
			watch->args.push_back(*p_arguments[i]);
		}
		r_call_error.error = Callable::CallError::CALL_OK;
	}
};

} // namespace

void GameEndpoint::_clear_signal_watch() {
	if (signal_watch == nullptr) {
		return;
	}
	Object *object = ObjectDB::get_instance(signal_watch->node_id);
	Node *node = Object::cast_to<Node>(object);
	if (node != nullptr && signal_watch->callable.is_valid() && node->is_connected(signal_watch->signal, signal_watch->callable)) {
		node->disconnect(signal_watch->signal, signal_watch->callable);
	}
	signal_watch->callable = Callable();
	memdelete(signal_watch);
	signal_watch = nullptr;
}

bool GameEndpoint::_handle_signal(const Dictionary &p_params, Dictionary &r_data, String &r_code, String &r_message) {
	const String action = p_params.has("action") ? String(p_params["action"]).strip_edges().to_lower() : String("poll");
	if (action == "watch") {
		_clear_signal_watch();
		const String path = p_params.has("path") ? String(p_params["path"]).strip_edges() : String();
		const String signal_name = p_params.has("signal") ? String(p_params["signal"]).strip_edges() : String();
		if (path.is_empty() || signal_name.is_empty()) {
			r_code = "precondition_failed";
			r_message = "runtime.signal watch needs path and signal";
			return false;
		}
		Node *node = _resolve_rpc_node(path, r_data, r_code, r_message);
		if (node == nullptr) {
			return false;
		}
		const StringName name(signal_name);
		if (!node->has_signal(name)) {
			r_data["node"] = path;
			r_data["signal"] = signal_name;
			r_data["fix"] = "check the signal name against Node.get_signal_list()";
			r_code = "not_found";
			r_message = "node has no such signal";
			return false;
		}
		SignalWatch *watch = memnew(SignalWatch);
		watch->node_id = node->get_instance_id();
		watch->path = String(node->get_path());
		watch->signal = name;
		watch->callable = Callable(memnew(SignalWatchCallable(watch)));
		const Error connect_error = node->connect(name, watch->callable, Object::CONNECT_ONE_SHOT);
		if (connect_error != OK) {
			watch->callable = Callable();
			memdelete(watch);
			r_data["node"] = path;
			r_data["signal"] = signal_name;
			r_data["error"] = int(connect_error);
			r_code = "connection_failed";
			r_message = "could not connect to the signal";
			return false;
		}
		signal_watch = watch;
		r_data["action"] = "watch";
		r_data["watching"] = true;
		r_data["node"] = watch->path;
		r_data["signal"] = signal_name;
		return true;
	}
	if (action == "poll") {
		if (signal_watch == nullptr) {
			r_data["action"] = "poll";
			r_data["watching"] = false;
			r_data["fired"] = false;
			return true;
		}
		r_data["action"] = "poll";
		r_data["watching"] = true;
		r_data["fired"] = signal_watch->fired;
		r_data["count"] = signal_watch->count;
		r_data["node"] = signal_watch->path;
		r_data["signal"] = String(signal_watch->signal);
		r_data["node_alive"] = ObjectDB::get_instance(signal_watch->node_id) != nullptr;
		if (signal_watch->fired) {
			r_data["args"] = signal_watch->args;
		}
		return true;
	}
	if (action == "unwatch") {
		_clear_signal_watch();
		r_data["action"] = "unwatch";
		r_data["watching"] = false;
		return true;
	}
	r_data["action"] = action;
	r_data["actions"] = Array{ "watch", "poll", "unwatch" };
	r_code = "invalid_params";
	r_message = "runtime.signal action must be watch, poll or unwatch";
	return false;
}

void GameEndpoint::_m_runtime_signal(const String &p_method, const Dictionary &p_params, Dictionary &r_response) {
	(void)p_method;
	Dictionary data;
	String code = "ok";
	String message;
	if (_handle_signal(p_params, data, code, message)) {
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
