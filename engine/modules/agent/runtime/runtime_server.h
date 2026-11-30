#pragma once

#include "core/io/stream_peer_tcp.h"
#include "core/io/logger.h"
#include "core/io/tcp_server.h"
#include "core/os/mutex.h"
#include "core/string/ustring.h"
#include "core/variant/dictionary.h"

namespace agent {

class AgentHost;

// The game process owns stdout; this logger keeps a bounded in-memory tail for
// runtime.logs without making the editor open the child's log file while it is
// still being written.
class GameLog : public Logger {
	static GameLog *singleton;
	mutable Mutex mutex;
	Vector<String> lines;
	bool truncated = false;

public:
	static GameLog *ensure_installed();
	static GameLog *get_singleton() { return singleton; }

	virtual void logv(const char *p_format, va_list p_list, bool p_err) override;
	Array tail() const;
};

// The game-side endpoint intentionally exposes four methods only. It is not a
// remote tool dispatcher and never touches project files.
class GameEndpoint {
	AgentHost *host = nullptr;
	Ref<TCPServer> server;
	Ref<StreamPeerTCP> peer;
	String token;
	String run_id;
	String incoming;
	uint64_t started_ms = 0;
	bool quit_requested = false;
	bool connected_once = false;

	void _send(const Dictionary &p_message);
	void _handle_request(const Dictionary &p_request);
	Dictionary _capture();
	void _poll_peer();

public:
	GameEndpoint(AgentHost *p_host);
	~GameEndpoint();

	bool start(int p_port, const String &p_token, const String &p_run_id);
	void poll();
	bool is_quit_requested() const { return quit_requested; }
	const String &get_run_id() const { return run_id; }
};

} // namespace agent
