#pragma once

#include "core/io/stream_peer_tcp.h"
#include "core/os/os.h"
#include "core/templates/hash_map.h"
#include "core/templates/vector.h"
#include "core/tool.h"
#include "core/variant/dictionary.h"

namespace agent {

class AgentHost;
class GameEndpoint;

class RuntimeManager {
public:
	struct Run {
		String run_id;
		String session_id;
		ProcessID pid = 0;
		int port = 0;
		String token;
		String scene;
		String log_path;
		String ready_marker;
		uint64_t started_ms = 0;
		int64_t timeout_ms = 0;
		String status = "starting";
		int exit_code = -1;
		bool has_exit_code = false;
		bool stop_requested = false;
		bool timeout_reported = false;
		Ref<StreamPeerTCP> peer;
		Vector<uint8_t> incoming;
		uint64_t next_request_id = 0;
		Dictionary screenshot;
		Array last_logs;
		String last_logs_source;
		bool endpoint_ready = false;
		String recording_path;
		int recording_fps = 0;

		~Run() {
			if (peer.is_valid()) {
				peer->disconnect_from_host();
			}
		}
	};

private:
	AgentHost *host = nullptr;
	GameEndpoint *endpoint = nullptr;
	HashMap<String, Run *> runs;
	uint64_t run_counter = 0;
	Vector<int64_t> rtt_us;
	Vector<int64_t> capture_us;

	void _parse_endpoint_args();
	int _find_free_port();
	String _new_run_id();
	String _new_token();
	bool _request(Run &p_run, const String &p_method, const Dictionary &p_params, Dictionary &r_response, int p_timeout_ms = 800);
	void _connect_endpoint(Run &p_run);
	void _poll_process(Run &p_run);
	bool _log_contains(const Array &p_logs, const String &p_marker) const;
	ToolResult _start(const String &p_scene, int64_t p_timeout_ms, const String &p_ready_marker, const Array &p_extra_args, const String &p_session_id);
	ToolResult _query(const String &p_run_id, bool p_capture, bool p_stop);
	ToolResult _control(const String &p_run_id, const String &p_session_id, const String &p_method, const Dictionary &p_params, int p_timeout_ms, const String &p_action);
	ToolResult _step(const String &p_run_id, const String &p_session_id, int p_frames, int64_t p_timeout_ms);
	Run *_owned_run(const String &p_run_id, const String &p_session_id, ToolResult &r_error);

public:
	RuntimeManager(AgentHost *p_host);
	~RuntimeManager();

	void initialize();
	void on_frame();
	void shutdown();
	ToolResult run(const Dictionary &p_args, const String &p_session_id = String());
	ToolResult input(const Dictionary &p_args, const String &p_session_id = String());
	ToolResult time(const Dictionary &p_args, const String &p_session_id = String());
	ToolResult scene(const Dictionary &p_args, const String &p_session_id = String());
	ToolResult step(const Dictionary &p_args, const String &p_session_id = String());
	ToolResult command(const Dictionary &p_args, const String &p_session_id = String());
	ToolResult script(const Dictionary &p_args, const String &p_session_id = String());
	ToolResult audio(const Dictionary &p_args, const String &p_session_id, bool p_dry_run);
	ToolResult animation(const Dictionary &p_args, const String &p_session_id, bool p_dry_run);
	ToolResult object(const Dictionary &p_args, const String &p_session_id, bool p_confirmed, bool p_dry_run);
	ToolResult ui(const Dictionary &p_args, const String &p_session_id, bool p_dry_run);
	ToolResult capture(const Dictionary &p_args, const String &p_session_id);
	ToolResult pick(const Dictionary &p_args, const String &p_session_id);
	ToolResult wait(const Dictionary &p_args, const String &p_session_id);
	ToolResult stats(const Dictionary &p_args, const String &p_session_id);
	ToolResult profile(const Dictionary &p_args, const String &p_session_id);
	ToolResult script_profile(const Dictionary &p_args, const String &p_session_id);
	ToolResult multiplayer(const Dictionary &p_args, const String &p_session_id);
	ToolResult xr(const Dictionary &p_args, const String &p_session_id);
	void stop_session_runs(const String &p_session_id);
	Dictionary snapshot() const;
};

} // namespace agent
