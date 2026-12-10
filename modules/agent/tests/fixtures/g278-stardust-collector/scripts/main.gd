extends Node2D
## 星尘收集者 —— a small, complete 2D collect game used as the quality
## showcase for G278. All art is local SVG; all UI text is Chinese.

const TOTAL_COINS := 5
const PLAYER_SPEED := 270.0
const PICKUP_RADIUS := 46.0
const PLAY_BOUNDS := Rect2(68, 112, 824, 360)
const READY_MARKER := "STARDUST_READY"

@onready var player: Sprite2D = $Player
@onready var coins_root: Node2D = $Coins
@onready var effects: Node2D = $Effects
@onready var hud: Label = $UI/Hud
@onready var hint: Label = $UI/Hint
@onready var win_panel: Control = $UI/WinPanel
@onready var win_title: Label = $UI/WinPanel/WinTitle
@onready var win_sub: Label = $UI/WinPanel/WinSub

var coins: Array[Sprite2D] = []
var coin_bases: Array[Vector2] = []
var collected := 0
var won := false
var elapsed := 0.0
var trail_timer := 0.0
var ui_font: SystemFont


func _ready() -> void:
	ui_font = SystemFont.new()
	ui_font.font_names = PackedStringArray([
		"Microsoft YaHei UI", "Microsoft YaHei", "Noto Sans CJK SC",
		"Source Han Sans SC", "PingFang SC", "sans-serif",
	])
	ui_font.font_weight = 600

	_apply_font($UI/Title, 30, 5)
	_apply_font(hud, 22, 4)
	_apply_font(hint, 16, 3)
	_apply_font($UI/WinPanel/WinKicker, 18, 3)
	_apply_font(win_title, 48, 7)
	_apply_font(win_sub, 21, 3)

	for child in coins_root.get_children():
		if child is Sprite2D:
			coins.append(child)
			coin_bases.append(child.position)
	collected = 0
	won = false
	win_panel.visible = false
	player.position = Vector2(480, 438)
	_update_hud()
	_register_commands()
	print(READY_MARKER)


func _apply_font(label: Label, size: int, outline: int) -> void:
	label.add_theme_font_override("font", ui_font)
	label.add_theme_font_size_override("font_size", size)
	label.add_theme_color_override("font_color", Color("#f3fbff"))
	label.add_theme_color_override("font_outline_color", Color(0.015, 0.03, 0.09, 0.9))
	label.add_theme_constant_override("outline_size", outline)


func _register_commands() -> void:
	if not Engine.has_singleton("AgentHost"):
		return
	var host: Object = Engine.get_singleton("AgentHost")
	host.register_command("stardust_state", {"args": {}}, Callable(self, "_cmd_state"))
	host.register_command("stardust_collect", {"args": {}}, Callable(self, "_cmd_collect"))
	host.register_command("stardust_reset", {"args": {}}, Callable(self, "_cmd_reset"))


func _process(delta: float) -> void:
	elapsed += delta
	_animate_idle()

	if not won:
		var direction := Input.get_vector("ui_left", "ui_right", "ui_up", "ui_down")
		if direction.length_squared() > 0.0:
			player.position += direction * PLAYER_SPEED * delta
			player.position.x = clampf(player.position.x, PLAY_BOUNDS.position.x,
					PLAY_BOUNDS.position.x + PLAY_BOUNDS.size.x)
			player.position.y = clampf(player.position.y, PLAY_BOUNDS.position.y,
					PLAY_BOUNDS.position.y + PLAY_BOUNDS.size.y)
			trail_timer -= delta
			if trail_timer <= 0.0:
				trail_timer = 0.055
				effects.trail(player.position + Vector2(0, 28), Color("#7ff5ff"))
		player.rotation = lerpf(player.rotation, direction.x * 0.10, 0.13)
		_check_pickups()

	_update_coins()


func _animate_idle() -> void:
	player.offset = Vector2(0, sin(elapsed * 3.4) * 3.0)
	player.scale = Vector2.ONE * (1.0 + sin(elapsed * 2.3) * 0.012)


func _update_coins() -> void:
	for i in coins.size():
		var coin := coins[i]
		if not coin.visible:
			continue
		var bob := sin(elapsed * 2.1 + float(i) * 0.9) * 7.0
		coin.position = coin_bases[i] + Vector2(0, bob)
		coin.rotation += 0.9 * get_process_delta_time()
		coin.scale = Vector2.ONE * (1.0 + sin(elapsed * 2.8 + float(i)) * 0.045)


func _check_pickups() -> void:
	for coin in coins:
		if coin.visible and player.position.distance_to(coin.position) <= PICKUP_RADIUS:
			_collect(coin)
			break


func _collect(coin: Sprite2D) -> void:
	if not coin.visible:
		return
	coin.visible = false
	collected += 1
	effects.burst(coin.position, Color("#ffd65b"), 22, 1.0)
	effects.burst(coin.position, Color("#fff4c2"), 8, 0.55)
	_update_hud()
	if collected >= TOTAL_COINS:
		_win()


func _collect_next() -> Dictionary:
	for coin in coins:
		if coin.visible:
			_collect(coin)
			break
	return _state()


func _win() -> void:
	if won:
		return
	won = true
	win_panel.visible = true
	win_title.text = "收集完成！"
	win_sub.text = "按 R 再来一次"
	effects.burst(Vector2(480, 270), Color("#7ff5ff"), 40, 1.8)
	effects.burst(Vector2(480, 270), Color("#ffd65b"), 26, 1.15)


func _restart() -> void:
	collected = 0
	won = false
	win_panel.visible = false
	player.position = Vector2(480, 438)
	player.rotation = 0.0
	for i in coins.size():
		coins[i].visible = true
		coins[i].position = coin_bases[i]
	_update_hud()


func _update_hud() -> void:
	hud.text = "星币 %d / %d" % [collected, TOTAL_COINS]
	hint.text = "方向键移动 · 收集全部星币" if not won else "星尘已点亮"


func _state() -> Dictionary:
	return {
		"collected": collected,
		"total": TOTAL_COINS,
		"hud": hud.text,
		"won": won,
		"player_x": player.position.x,
		"player_y": player.position.y,
		"coin_alive": coins.any(func(c: Sprite2D) -> bool: return c.visible),
	}


func _cmd_state(_args: Dictionary) -> Dictionary:
	return _state()


func _cmd_collect(_args: Dictionary) -> Dictionary:
	return _collect_next()


func _cmd_reset(_args: Dictionary) -> Dictionary:
	_restart()
	return _state()


func _unhandled_input(event: InputEvent) -> void:
	if event is InputEventKey and event.pressed and not event.echo and event.keycode == KEY_R:
		_restart()
