extends Node2D

## A deliberately small playable slice for playtest.run.
## Arrow keys move the square; three coins and the goal are checked every frame.
## The game registers playtest_state/reset so the scenario can assert state
## without screenshots or model judgement.

const SPEED := 180.0
const PLAYER_START := Vector2(80.0, 168.0)
const PLAYER_SIZE := Vector2(24.0, 24.0)
const GOAL_X := 560.0
const COIN_RADIUS := 20.0

var player: ColorRect
var hud: Label
var goal: ColorRect
var coin_rects: Array = []
var coin_taken := [false, false, false]
var elapsed := 0.0
var at_goal := false
var done := false

const COIN_POSITIONS := [200.0, 320.0, 440.0]


func _ready() -> void:
	var background := ColorRect.new()
	background.color = Color(0.06, 0.08, 0.13)
	background.size = Vector2(640, 360)
	background.mouse_filter = Control.MOUSE_FILTER_IGNORE
	add_child(background)

	goal = ColorRect.new()
	goal.color = Color(0.24, 0.78, 0.42)
	goal.position = Vector2(GOAL_X, 140.0)
	goal.size = Vector2(32.0, 80.0)
	goal.mouse_filter = Control.MOUSE_FILTER_IGNORE
	add_child(goal)

	for x in COIN_POSITIONS:
		var coin := ColorRect.new()
		coin.color = Color(0.96, 0.78, 0.22)
		coin.position = Vector2(float(x) - 8.0, 176.0)
		coin.size = Vector2(16.0, 16.0)
		coin.mouse_filter = Control.MOUSE_FILTER_IGNORE
		add_child(coin)
		coin_rects.append(coin)

	player = ColorRect.new()
	player.color = Color(0.22, 0.68, 0.98)
	player.position = PLAYER_START
	player.size = PLAYER_SIZE
	player.mouse_filter = Control.MOUSE_FILTER_IGNORE
	add_child(player)

	hud = Label.new()
	hud.position = Vector2(16.0, 16.0)
	hud.add_theme_font_size_override("font_size", 18)
	hud.add_theme_color_override("font_color", Color(0.92, 0.95, 1.0))
	add_child(hud)

	_register_commands()
	_refresh_hud()


func _process(delta: float) -> void:
	if done:
		return
	elapsed += delta
	var direction := 0.0
	if Input.is_action_pressed("ui_right"):
		direction += 1.0
	if Input.is_action_pressed("ui_left"):
		direction -= 1.0
	player.position.x = clampf(player.position.x + direction * SPEED * delta, 0.0, 640.0 - PLAYER_SIZE.x)

	for i in range(COIN_POSITIONS.size()):
		if coin_taken[i]:
			continue
		if absf(player.position.x + PLAYER_SIZE.x * 0.5 - float(COIN_POSITIONS[i])) <= COIN_RADIUS:
			coin_taken[i] = true
			coin_rects[i].visible = false

	at_goal = player.position.x + PLAYER_SIZE.x * 0.5 >= GOAL_X
	if at_goal and _coin_count() == COIN_POSITIONS.size():
		done = true
	_refresh_hud()


func _coin_count() -> int:
	var count := 0
	for taken in coin_taken:
		if taken:
			count += 1
	return count


func _refresh_hud() -> void:
	if hud == null:
		return
	hud.text = "金币 %d/%d   x=%d   到达终点：%s" % [
		_coin_count(), COIN_POSITIONS.size(), int(player.position.x), "是" if at_goal else "否",
	]


func _register_commands() -> void:
	if not Engine.has_singleton("AgentHost"):
		return
	var host = Engine.get_singleton("AgentHost")
	if host == null:
		return
	host.register_command("playtest_state", {"args": {}}, Callable(self, "_cmd_state"))
	host.register_command("playtest_reset", {"args": {}}, Callable(self, "_cmd_reset"))


func _cmd_state(_args: Dictionary) -> Dictionary:
	return {
		"x": player.position.x,
		"coins": _coin_count(),
		"at_goal": at_goal,
		"done": done,
		"elapsed_ms": int(elapsed * 1000.0),
	}


func _cmd_reset(_args: Dictionary) -> Dictionary:
	player.position = PLAYER_START
	elapsed = 0.0
	at_goal = false
	done = false
	for i in range(COIN_POSITIONS.size()):
		coin_taken[i] = false
		coin_rects[i].visible = true
	_refresh_hud()
	return _cmd_state({})
