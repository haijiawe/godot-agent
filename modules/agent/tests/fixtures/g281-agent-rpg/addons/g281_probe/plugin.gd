@tool
extends EditorPlugin

# G281: ask the real model to write a small Chinese 2D text RPG, then launch
# the real game and drive its first choice through AgentHost's runtime tools.
# Every assertion is made against files/scene/game state, never the model's
# self-report. The endpoint/key/model arrive through the child environment.

const SCENE_PATH := "res://text_rpg/main.tscn"
const SCRIPT_PATH := "res://text_rpg/main.gd"
const RUN_MARKER := "TEXT_RPG_READY"
const SHOT_BEFORE := "user://agent/shots/G281-text-rpg-start.png"
const SHOT_AFTER := "user://agent/shots/G281-text-rpg-choice.png"
const SHOT_VICTORY := "user://agent/shots/G281-text-rpg-victory.png"

var host: Object = null
var failures: Array = []


func _enter_tree() -> void:
	call_deferred("_run")


func _check(name: String, condition: bool, detail: Variant = {}) -> void:
	if condition:
		print("G281_CHECK=", name, " PASS")
		return
	failures.append(name)
	print("G281_CHECK=", name, " FAIL ", JSON.stringify(detail))


func _tool(name: String, args: Dictionary, dry_run: bool = false) -> Dictionary:
	var reply: Dictionary = host.call_tool(name, args, dry_run, false)
	print("G281_TOOL=", name, " ", JSON.stringify(reply))
	return reply


func _wait_done(limit_ms: int = 900000) -> Dictionary:
	var deadline := Time.get_ticks_msec() + limit_ms
	var approved := {}
	var state: Dictionary = {}
	while Time.get_ticks_msec() < deadline:
		await get_tree().process_frame
		state = host.llm_state()
		var phase := String(state.get("phase", ""))
		var pending: Dictionary = state.get("pending_approval", {})
		var pending_id := String(pending.get("call_id", ""))
		if phase == "waiting_approval" and not pending_id.is_empty() and not approved.has(pending_id) and approved.size() < 12:
			var approval: Dictionary = host.llm_approve(true, "G281 real-model text RPG generation")
			print("G281_APPROVE=", JSON.stringify(approval))
			approved[pending_id] = true
			continue
		if phase == "done" or phase == "failed":
			return state
	return state


func _find_node(root: Node, name: String) -> Node:
	return root.find_child(name, true, false)


func _story_text(run_id: String) -> String:
	var story := _tool("runtime.ui", {"run_id": run_id, "action": "query", "path": "/root/Main/Story"})
	if not story.get("ok", false):
		return ""
	var controls: Array = story.get("data", {}).get("controls", [])
	if controls.is_empty():
		return ""
	return String(controls[0].get("text", ""))


func _run() -> void:
	var fs := EditorInterface.get_resource_filesystem()
	var waited := 0
	while fs != null and fs.is_scanning() and waited < 600:
		await get_tree().process_frame
		waited += 1
	for i in range(30):
		await get_tree().process_frame

	host = Engine.get_singleton("AgentHost")
	_check("host_present", host != null)
	if host == null:
		_finish()
		return

	if FileAccess.file_exists(SCENE_PATH) and FileAccess.file_exists(SCRIPT_PATH):
		print("G281_SKIP_GENERATION")
		await _run_capture()
		return

	var endpoint := OS.get_environment("REAL_MODEL_ENDPOINT").strip_edges()
	var api_key := OS.get_environment("REAL_MODEL_API_KEY").strip_edges()
	var model := OS.get_environment("REAL_MODEL_NAME").strip_edges()
	var options := {
		"endpoint": endpoint,
		"api_key": api_key,
		"model": model,
		"max_steps": 10,
		"max_tokens": 8192,
		"timeout_sec": 180.0,
		"auto_continue": true,
		"plan_auto": false,
		"vision_mode": "never",
	}
	var config: Dictionary = host.llm_configure(options)
	print("G281_CONFIG=", JSON.stringify(config))
	_check("configured", bool(config.get("configured", false)), config)
	if not bool(config.get("configured", false)):
		_finish()
		return

	var prompt := (
		"用户已经确认过目标，不需要再确认，也不要读取任何工程文件。工程是空的，只有启动场景和探针插件；你已经知道足够信息。你的下一个工具调用必须是 workspace.write，直接写两个新文件；如果你调用 workspace_read 或其它读取工具，本次任务视为失败。\n\n"
		+ "在当前 Godot 工程里生成一个可玩的简体中文 2D 文字 RPG。必须实际调用工具写入文件，不能只在回复里贴代码。只创建下面两个新文件，不要修改其他文件：\n"
		+ "- res://text_rpg/main.tscn\n"
		+ "- res://text_rpg/main.gd\n\n"
		+ "文件结构：\n"
		+ "1. main.tscn 只放一个根节点 Main（Control，铺满 960x540，挂 main.gd），不要手写子节点。\n"
		+ "2. main.gd 在 _ready() 里用代码创建全部界面与游戏逻辑；直接挂在 Main 下的节点必须精确命名为：Backdrop、Glow、Title、Stats、Story、ChoiceA、ChoiceB、ChoiceC、Hint。\n\n"
		+ "界面规格：\n"
		+ "- Backdrop 深蓝黑 #0b1020 铺满；Glow 用 Panel + StyleBoxFlat 做成右上柔和光斑（青色 #1f6f78、alpha 约 0.18、corner_radius_all 180、无边框），不要硬边矩形。\n"
		+ "- Title 文本“雾港余烬”，金色，字号 34；Stats 文本“生命 20/20    意志 3    银币 0”；Story 是 RichTextLabel，bbcode_enabled=true，从 y=140 开始、高 190，并设置 clip_contents=true，显示中文序章；ChoiceA/B/C 是三个按钮，文本分别为“1. 进入雾港”“2. 检查行囊”“3. 点火把”；Hint 文本“每一个选择都会改变结局”。\n"
		+ "- Title 顶部居中；Stats 左上；Story 中间占大部分宽度；三个按钮底部纵向排列，宽 860、高 42；所有文字至少留 36px 边距，不能重叠。\n"
		+ "- 中文字体用 SystemFont，font_names 至少包含 “Microsoft YaHei”“Noto Sans CJK SC”“SimHei”，给所有文字控件设置 font，避免中文方块。\n"
		+ "- 不能是纯色块：用 StyleBoxFlat 给按钮和 Story 底板做深色半透明底、圆角、细边框，按钮有 hover/pressed 颜色；标题、正文、数值有明确层级。\n\n"
		+ "玩法：\n"
		+ "- _ready() 打印 TEXT_RPG_READY，初始化序章和状态。\n"
		+ "- ChoiceA 进入第一场遭遇（至少两轮战斗，含攻击/格挡/后退三个选择）；ChoiceB 查看行囊并返回；ChoiceC 点火把改变氛围并推进剧情。\n"
		+ "- 战斗要有生命/意志/银币变化，至少一个胜利结局和一个失败/撤退结局；按钮文本随剧情变化；所有用户可见文字用简体中文。\n"
		+ "- 不要使用 % 或 %s 字符串占位符，剧情文本一律用字符串相加；胜利结局文本必须包含“胜利结局”。\n"
		+ "- 不要使用外部图片、音频、字体文件；不要创建其他场景或脚本；不要调用 playtest。\n\n"
		+ "写入方式：调用 workspace.write 两次，第一次 path=res://text_rpg/main.gd，content 是完整 GDScript；第二次 path=res://text_rpg/main.tscn，content 是完整场景文本。create_dirs=true，overwrite=true。不要使用 workspace.apply_patch 或 workspace.batch。两次写入完成后立即停止所有工具并回复 TEXT_RPG_DONE。\n\n"
	)

	host.llm_reset()
	var asked: Dictionary = host.llm_ask(prompt, "")
	print("G281_ASK=", JSON.stringify(asked))
	_check("asked", bool(asked.get("ok", false)), asked)
	if not bool(asked.get("ok", false)):
		_finish()
		return

	var state: Dictionary = await _wait_done()
	print("G281_STATE=", JSON.stringify({
		"phase": state.get("phase", ""),
		"status": state.get("status", ""),
		"tool_calls": state.get("tool_call_count", 0),
		"text": state.get("assistant_text", ""),
		"error": state.get("last_error", ""),
	}))
	_check("generation_done", String(state.get("phase", "")) == "done", state)
	_check("generation_tools", int(state.get("tool_call_count", 0)) >= 1, state)
	var kept: Dictionary = host.llm_keep_writes()
	print("G281_KEEP=", JSON.stringify(kept))
	_check("writes_applied", bool(kept.get("ok", false)), kept)
	_check("scene_file", FileAccess.file_exists(SCENE_PATH), SCENE_PATH)
	_check("script_file", FileAccess.file_exists(SCRIPT_PATH), SCRIPT_PATH)

	var script := ResourceLoader.load(SCRIPT_PATH, "GDScript", ResourceLoader.CACHE_MODE_IGNORE) as GDScript
	_check("script_parse", script != null, {"script": str(script)})
	var script_text := FileAccess.get_file_as_string(SCRIPT_PATH)
	_check("script_has_ready_marker", script_text.find(RUN_MARKER) >= 0, script_text)
	_check("script_has_choices", script_text.find("ChoiceA") >= 0 and script_text.find("ChoiceB") >= 0 and script_text.find("ChoiceC") >= 0, script_text)

	var packed := ResourceLoader.load(SCENE_PATH, "PackedScene", ResourceLoader.CACHE_MODE_IGNORE) as PackedScene
	_check("scene_load", packed != null, {"scene": str(packed)})
	if packed == null:
		_finish()
		return
	var root: Node = packed.instantiate()
	_check("scene_root_control", root is Control and String(root.name) == "Main", {"root": str(root)})
	root.free()

	# Run the actual game. runtime.run is T3, hence the editor must be started
	# with --agent-allow-danger by the driver.
	var started := _tool("runtime.run", {
		"action": "start",
		"scene": SCENE_PATH,
		"ready_marker": RUN_MARKER,
		"timeout_ms": 30000,
	})
	_check("game_started", bool(started.get("ok", false)), started)
	var run_id := String(started.get("data", {}).get("run_id", ""))
	_check("game_run_id", not run_id.is_empty(), started)
	if run_id.is_empty():
		_finish()
		return

	var before := _tool("runtime.capture", {"run_id": run_id, "save_to": SHOT_BEFORE, "stats": true})
	_check("start_shot", bool(before.get("ok", false)) and FileAccess.file_exists(SHOT_BEFORE), before)

	var found := _tool("runtime.ui", {"run_id": run_id, "action": "query", "path": "/root/Main/ChoiceA"})
	_check("choice_a_found", bool(found.get("ok", false)), found)
	var clicked := _tool("runtime.ui", {"run_id": run_id, "action": "click", "path": "/root/Main/ChoiceA"})
	_check("choice_a_clicked", bool(clicked.get("ok", false)), clicked)
	_tool("runtime.wait", {"run_id": run_id, "mode": "milliseconds", "milliseconds": 500})
	var after := _tool("runtime.capture", {"run_id": run_id, "save_to": SHOT_AFTER, "stats": true})
	_check("choice_shot", bool(after.get("ok", false)) and FileAccess.file_exists(SHOT_AFTER), after)
	var after_click := _story_text(run_id)
	_check("choice_changed", after_click.find("回合") >= 0 or after_click.find("攻击") >= 0, after_click)

	# Fight until the game reaches an ending (the generated stats are its own).
	var battle_text := ""
	for i in range(6):
		var hit := _tool("runtime.ui", {"run_id": run_id, "action": "click", "path": "/root/Main/ChoiceA"})
		_check("attack_%d" % (i + 1), bool(hit.get("ok", false)), hit)
		_tool("runtime.wait", {"run_id": run_id, "mode": "milliseconds", "milliseconds": 300})
		battle_text = _story_text(run_id)
		if battle_text.find("胜利") >= 0 or battle_text.find("失败") >= 0 or battle_text.find("撤退") >= 0:
			break
	_check("battle_resolved", battle_text.find("胜利") >= 0 or battle_text.find("失败") >= 0 or battle_text.find("撤退") >= 0, battle_text)
	if battle_text.find("%s") >= 0:
		print("G281_WARN=generated_text_has_percent_placeholder")
	var victory := _tool("runtime.capture", {"run_id": run_id, "save_to": SHOT_VICTORY, "stats": true})
	_check("victory_shot", bool(victory.get("ok", false)) and FileAccess.file_exists(SHOT_VICTORY), victory)

	_tool("runtime.run", {"action": "query", "run_id": run_id, "stop": true})
	_finish()


func _run_capture() -> void:
	_check("scene_file", FileAccess.file_exists(SCENE_PATH), SCENE_PATH)
	_check("script_file", FileAccess.file_exists(SCRIPT_PATH), SCRIPT_PATH)

	var script := ResourceLoader.load(SCRIPT_PATH, "GDScript", ResourceLoader.CACHE_MODE_IGNORE) as GDScript
	_check("script_parse", script != null, {"script": str(script)})
	var script_text := FileAccess.get_file_as_string(SCRIPT_PATH)
	_check("script_has_ready_marker", script_text.find(RUN_MARKER) >= 0, script_text)
	_check("script_has_choices", script_text.find("ChoiceA") >= 0 and script_text.find("ChoiceB") >= 0 and script_text.find("ChoiceC") >= 0, script_text)

	var packed := ResourceLoader.load(SCENE_PATH, "PackedScene", ResourceLoader.CACHE_MODE_IGNORE) as PackedScene
	_check("scene_load", packed != null, {"scene": str(packed)})
	if packed == null:
		_finish()
		return
	var root: Node = packed.instantiate()
	_check("scene_root_control", root is Control and String(root.name) == "Main", {"root": str(root)})
	root.free()

	var started := _tool("runtime.run", {
		"action": "start",
		"scene": SCENE_PATH,
		"ready_marker": RUN_MARKER,
		"timeout_ms": 30000,
	})
	_check("game_started", bool(started.get("ok", false)), started)
	var run_id := String(started.get("data", {}).get("run_id", ""))
	_check("game_run_id", not run_id.is_empty(), started)
	if run_id.is_empty():
		_finish()
		return

	var before := _tool("runtime.capture", {"run_id": run_id, "save_to": SHOT_BEFORE, "stats": true})
	_check("start_shot", bool(before.get("ok", false)) and FileAccess.file_exists(SHOT_BEFORE), before)

	var found := _tool("runtime.ui", {"run_id": run_id, "action": "query", "path": "/root/Main/ChoiceA"})
	_check("choice_a_found", bool(found.get("ok", false)), found)
	var clicked := _tool("runtime.ui", {"run_id": run_id, "action": "click", "path": "/root/Main/ChoiceA"})
	_check("choice_a_clicked", bool(clicked.get("ok", false)), clicked)
	_tool("runtime.wait", {"run_id": run_id, "mode": "milliseconds", "milliseconds": 500})
	var after := _tool("runtime.capture", {"run_id": run_id, "save_to": SHOT_AFTER, "stats": true})
	_check("choice_shot", bool(after.get("ok", false)) and FileAccess.file_exists(SHOT_AFTER), after)
	var after_click := _story_text(run_id)
	_check("choice_changed", after_click.find("回合") >= 0 or after_click.find("攻击") >= 0, after_click)

	# Fight until the game reaches an ending (the generated stats are its own).
	var battle_text := ""
	for i in range(6):
		var hit := _tool("runtime.ui", {"run_id": run_id, "action": "click", "path": "/root/Main/ChoiceA"})
		_check("attack_%d" % (i + 1), bool(hit.get("ok", false)), hit)
		_tool("runtime.wait", {"run_id": run_id, "mode": "milliseconds", "milliseconds": 300})
		battle_text = _story_text(run_id)
		if battle_text.find("胜利") >= 0 or battle_text.find("失败") >= 0 or battle_text.find("撤退") >= 0:
			break
	_check("battle_resolved", battle_text.find("胜利") >= 0 or battle_text.find("失败") >= 0 or battle_text.find("撤退") >= 0, battle_text)
	if battle_text.find("%s") >= 0:
		print("G281_WARN=generated_text_has_percent_placeholder")
	var victory := _tool("runtime.capture", {"run_id": run_id, "save_to": SHOT_VICTORY, "stats": true})
	_check("victory_shot", bool(victory.get("ok", false)) and FileAccess.file_exists(SHOT_VICTORY), victory)

	_tool("runtime.run", {"action": "query", "run_id": run_id, "stop": true})
	_finish()


func _finish() -> void:
	print("G281_FAILURES=", failures.size())
	print("G281_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(0 if failures.is_empty() else 2)

