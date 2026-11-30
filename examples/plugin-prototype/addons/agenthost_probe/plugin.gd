@tool
extends EditorPlugin

## 最小插件原型：只验证两件事
##   1. 能力位：agent.hello 请求的 caps 是否被真的授予（不是"看起来有"）
##   2. dry_run：tools.call 信封里的 dry_run 是否被分发器当真（undo_seq 必须为 null）
##
## 它**不**实现工具、不碰 UndoRedo 事务、不改能力位。那些是引擎内模块的事；
## 插件只能当外部客户端。做不到的清单见 examples/plugin-prototype/README.md。

const CAPS := ["scene.read", "scene.write", "editor.scene", "editor.undo"]
const HELLO_TIMEOUT_MS := 5000

var _ws: WebSocketPeer = null
var _state := "idle"          # idle / connecting / hello / open / wait / dry / find / done
var _pending_id := 0
var _pending_method := ""
var _next_id := 100
var _retries := 0
var _retry_at := 0
var _open_at := 0
var _port := 4141
var _token := "dev"
var _quit_on_done := false
var _last_error := ""


func _enter_tree() -> void:
	_quit_on_done = _has_arg("--probe-quit")
	_port = int(_arg_value("--agent-port", "4141"))
	_token = _arg_value("--agent-token", "dev")
	print("[plugin-probe] enabled port=%d quit_on_done=%s" % [_port, str(_quit_on_done)])
	set_process(true)
	_connect()


func _exit_tree() -> void:
	set_process(false)
	if _ws != null:
		_ws.close()
		_ws = null


func _connect() -> void:
	_ws = WebSocketPeer.new()
	# 同一个编辑器进程里连自己的 agent server：插件是"外部客户端"，走真 WebSocket，
	# 不直接摸 AgentHost 单例——否则测不到能力位与信封的真实行为。
	var err := _ws.connect_to_url("ws://127.0.0.1:%d/agent" % _port)
	if err != OK:
		_fail("connect_to_url 返回 %d" % err)
		return
	_state = "connecting"
	print("[plugin-probe] connecting ws://127.0.0.1:%d/agent" % _port)


func _process(_delta: float) -> void:
	if _ws == null:
		return
	_ws.poll()
	var st := _ws.get_ready_state()

	if st == WebSocketPeer.STATE_CONNECTING:
		return

	if st == WebSocketPeer.STATE_CLOSED:
		if _state == "retry":
			if Time.get_ticks_msec() >= _retry_at:
				_connect()
			return
		if _state != "done" and _state != "idle":
			if _state == "connecting" and _retries < 5:
				# 插件可能比 agent server 先初始化；重试而不是直接判失败。
				_retries += 1
				_retry_at = Time.get_ticks_msec() + 400
				_state = "retry"
				print("[plugin-probe] 连接关闭，0.4s 后重试（%d/5）" % _retries)
				return
			_fail("连接关闭（state=%s code=%d）" % [_state, _ws.get_close_code()])
		return

	if st != WebSocketPeer.STATE_OPEN:
		return

	if _state == "connecting":
		_state = "hello"
		_send("agent.hello", {
			"protocol_version": 1,
			"client_name": "plugin-probe",
			"client_version": "0.1",
			"requested_capabilities": CAPS,
			"token": _token,
		})
		return

	while _ws.get_available_packet_count() > 0:
		var packet := _ws.get_packet()
		if not _ws.was_string_packet():
			continue
		_handle(packet.get_string_from_utf8())

	if _state == "wait" and Time.get_ticks_msec() >= _open_at:
		_state = "dry"
		_send("tools.call", {
			"name": "scene.node.create",
			"args": {"type": "Node3D", "name": "PluginProbe"},
			"dry_run": true,
		})


func _handle(text: String) -> void:
	var parsed = JSON.parse_string(text)
	if typeof(parsed) != TYPE_DICTIONARY:
		return
	var msg: Dictionary = parsed
	if not msg.has("id") or msg["id"] == null:
		return  # 通知（engine.ready 等）不参与这条顺序链
	if int(msg["id"]) != _pending_id:
		return

	if msg.has("error") and msg["error"] != null:
		var err: Dictionary = msg["error"]
		_fail("%s → [%s] %s" % [_pending_method, str(err.get("code", "?")), str(err.get("message", ""))])
		return

	var result = msg.get("result")
	match _pending_method:
		"agent.hello":
			_on_hello(result if typeof(result) == TYPE_DICTIONARY else {})
		"tools.call":
			_on_tool(result if typeof(result) == TYPE_DICTIONARY else {})
		_:
			_fail("未知响应 %s" % _pending_method)


func _on_hello(info: Dictionary) -> void:
	var caps: Array = info.get("capabilities", [])
	var missing: Array = []
	for c in CAPS:
		if not caps.has(c):
			missing.append(c)
	print("[plugin-probe] hello capabilities=%d tool_count=%d missing=%s" %
		[caps.size(), int(info.get("tool_count", 0)), str(missing)])
	if not missing.is_empty():
		_fail("缺少能力位 %s（启动时加 --agent-write，且 token 要对）" % str(missing))
		return

	_state = "open"
	_send("tools.call", {"name": "editor.scene.open", "args": {"path": "res://main.tscn"}})


func _on_tool(env: Dictionary) -> void:
	if _state == "open":
		if not env.get("ok", false):
			_fail("editor.scene.open 失败：%s" % str(env).substr(0, 300))
			return
		print("[plugin-probe] scene opened；等 0.3s 再 dry_run")
		_state = "wait"
		_open_at = Time.get_ticks_msec() + 300
		return

	if _state == "dry":
		if not env.get("ok", false):
			_fail("dry_run 调用失败：%s" % str(env).substr(0, 300))
			return
		if env.get("dry_run", false) != true:
			_fail("信封没有标记 dry_run=true")
			return
		if env.get("undo_seq") != null:
			_fail("dry_run 却产生了 undo_seq=%s" % str(env.get("undo_seq")))
			return
		var body: Dictionary = env.get("result", {})
		if not body.has("steps"):
			_fail("dry_run 结果没有 steps")
			return
		print("[plugin-probe] dry_run ok action=%s steps=%d undo_seq=null" %
			[str(body.get("action_name", "?")), (body.get("steps", []) as Array).size()])
		_state = "find"
		_send("tools.call", {"name": "scene.node.find", "args": {"name": "PluginProbe"}})
		return

	if _state == "find":
		if not env.get("ok", false):
			_fail("scene.node.find 失败：%s" % str(env).substr(0, 300))
			return
		var body: Dictionary = env.get("result", {})
		var count := int(body.get("count", 0))
		if count != 0:
			_fail("dry_run 之后场景里出现了 %d 个 PluginProbe（预演不该改状态）" % count)
			return
		_ok()


func _send(method: String, params: Dictionary) -> void:
	_next_id += 1
	_pending_id = _next_id
	_pending_method = method
	var frame := {"jsonrpc": "2.0", "id": _pending_id, "method": method, "params": params}
	var err := _ws.send_text(JSON.stringify(frame))
	if err != OK:
		_fail("send_text 返回 %d" % err)


func _ok() -> void:
	_state = "done"
	print("[plugin-probe] PASS：能力位齐全，dry_run 未改状态，undo_seq=null")
	print("PLUGIN_PROBE_PASS")
	if _ws != null:
		_ws.close()
	if _quit_on_done:
		get_tree().quit(0)


func _fail(reason: String) -> void:
	if _state == "done":
		return
	_state = "done"
	_last_error = reason
	print("[plugin-probe] FAIL：%s" % reason)
	print("PLUGIN_PROBE_FAIL: %s" % reason)
	if _ws != null:
		_ws.close()
	if _quit_on_done:
		get_tree().quit(1)


func _has_arg(flag: String) -> bool:
	return OS.get_cmdline_args().has(flag)


func _arg_value(flag: String, fallback: String) -> String:
	var args := OS.get_cmdline_args()
	var idx := args.find(flag)
	if idx >= 0 and idx + 1 < args.size():
		return args[idx + 1]
	return fallback
