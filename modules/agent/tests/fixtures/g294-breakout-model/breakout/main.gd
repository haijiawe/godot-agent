extends Node2D
## 打砖块主控：挡板移动、球体物理反弹、砖块判定、HUD 与胜负状态。
##
## 画面固定 960x540；球的运动在 _physics_process 内按小步长手动积分，
## 因此反弹结果稳定可复现，便于自动化验收。

const SCREEN := Vector2(960.0, 540.0)

const PADDLE_SIZE := Vector2(96.0, 14.0)
const PADDLE_Y := 500.0
const PADDLE_SPEED := 420.0

const BALL_RADIUS := 6.0
const BALL_SPEED := 260.0

const BRICK_SIZE := Vector2(120.0, 24.0)
const BRICK_STEP := Vector2(128.0, 34.0)
const BRICK_TOP_LEFT := Vector2(36.0, 92.0)
const BRICK_COLS := 7
const BRICK_ROWS := 5

const HUD_FONT_SIZE := 24
const START_LIVES := 3

const BRICK_SCRIPT := preload("res://breakout/brick.gd")
const BALL_SCRIPT := preload("res://breakout/ball.gd")

var score: int = 0
var bricks_left: int = 0
var ball_pos: Vector2 = Vector2.ZERO
var ball_vel: Vector2 = Vector2.ZERO
var paddle_x: float = 480.0
var lives: int = START_LIVES
var running: bool = true
var won: bool = false

var _paddle: Sprite2D
var _ball: Node2D
var _bricks: Array[Sprite2D] = []
var _hud: Label
var _overlay: Label
var _font: SystemFont


func _ready() -> void:
	_font = SystemFont.new()
	_font.font_names = PackedStringArray([
		"Microsoft YaHei", "Microsoft YaHei UI", "SimHei", "PingFang SC",
		"Noto Sans CJK SC", "Noto Sans SC", "Source Han Sans SC", "sans-serif",
	])
	_build_background()
	_build_bricks()
	_build_paddle()
	_build_ball()
	_build_hud()
	_register_commands()
	reset_ball()
	_update_hud()


func _build_background() -> void:
	var bg := Sprite2D.new()
	bg.name = "Background"
	bg.texture = preload("res://breakout/art/bg.png")
	bg.centered = false
	bg.z_index = -10
	add_child(bg)


func _build_bricks() -> void:
	var layer := Node2D.new()
	layer.name = "Bricks"
	add_child(layer)
	for row in BRICK_ROWS:
		for col in BRICK_COLS:
			var brick: Sprite2D = BRICK_SCRIPT.new()
			brick.name = "Brick_%d_%d" % [row, col]
			brick.position = BRICK_TOP_LEFT + Vector2(
				float(col) * BRICK_STEP.x + BRICK_SIZE.x * 0.5,
				float(row) * BRICK_STEP.y + BRICK_SIZE.y * 0.5
			)
			brick.setup(row, row)
			layer.add_child(brick)
			_bricks.append(brick)
	bricks_left = _bricks.size()


func _build_paddle() -> void:
	_paddle = Sprite2D.new()
	_paddle.name = "Paddle"
	_paddle.texture = preload("res://breakout/art/paddle.png")
	_paddle.position = Vector2(paddle_x, PADDLE_Y)
	_paddle.z_index = 3
	add_child(_paddle)


func _build_ball() -> void:
	_ball = BALL_SCRIPT.new()
	_ball.name = "Ball"
	add_child(_ball)


func _build_hud() -> void:
	_hud = Label.new()
	_hud.name = "Hud"
	_hud.position = Vector2(24, 14)
	_hud.size = Vector2(560, 40)
	_hud.add_theme_font_override("font", _font)
	_hud.add_theme_font_size_override("font_size", HUD_FONT_SIZE)
	_hud.add_theme_color_override("font_color", Color(0.93, 0.97, 1.0))
	_hud.add_theme_color_override("font_shadow_color", Color(0.25, 0.55, 1.0, 0.6))
	_hud.add_theme_constant_override("shadow_offset_x", 2)
	_hud.add_theme_constant_override("shadow_offset_y", 2)
	_hud.z_index = 10
	add_child(_hud)

	_overlay = Label.new()
	_overlay.name = "Overlay"
	_overlay.position = Vector2(0, 232)
	_overlay.size = Vector2(SCREEN.x, 72)
	_overlay.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	_overlay.add_theme_font_override("font", _font)
	_overlay.add_theme_font_size_override("font_size", 32)
	_overlay.add_theme_color_override("font_color", Color(1.0, 0.94, 0.68))
	_overlay.add_theme_color_override("font_shadow_color", Color(0.0, 0.0, 0.0, 0.7))
	_overlay.add_theme_constant_override("shadow_offset_x", 2)
	_overlay.add_theme_constant_override("shadow_offset_y", 3)
	_overlay.text = ""
	_overlay.z_index = 11
	add_child(_overlay)


func _physics_process(delta: float) -> void:
	_move_paddle(delta)
	if running:
		_step_ball(delta)
	_ball.position = ball_pos
	_ball.push_trail()


func _unhandled_input(event: InputEvent) -> void:
	if not running and event.is_action_pressed("ui_accept"):
		restart()


func _move_paddle(delta: float) -> void:
	var dir := 0.0
	if Input.is_action_pressed("ui_left"):
		dir -= 1.0
	if Input.is_action_pressed("ui_right"):
		dir += 1.0
	var half := PADDLE_SIZE.x * 0.5
	paddle_x = clampf(paddle_x + dir * PADDLE_SPEED * delta, half, SCREEN.x - half)
	_paddle.position = Vector2(paddle_x, PADDLE_Y)


func _step_ball(delta: float) -> void:
	var remaining := delta
	while remaining > 0.0:
		var step := minf(remaining, 1.0 / 300.0)
		remaining -= step
		ball_pos += ball_vel * step
		_resolve_collisions()
		if not running:
			return


func _resolve_collisions() -> void:
	if ball_pos.x < BALL_RADIUS:
		ball_pos.x = BALL_RADIUS
		ball_vel.x = absf(ball_vel.x)
	elif ball_pos.x > SCREEN.x - BALL_RADIUS:
		ball_pos.x = SCREEN.x - BALL_RADIUS
		ball_vel.x = -absf(ball_vel.x)

	if ball_pos.y < BALL_RADIUS:
		ball_pos.y = BALL_RADIUS
		ball_vel.y = absf(ball_vel.y)

	_check_paddle()
	_check_bricks()

	if ball_pos.y > SCREEN.y + BALL_RADIUS * 3.0:
		_lose_ball()


func _check_paddle() -> void:
	if ball_vel.y <= 0.0:
		return
	var paddle_rect := Rect2(
		Vector2(paddle_x - PADDLE_SIZE.x * 0.5, PADDLE_Y - PADDLE_SIZE.y * 0.5),
		PADDLE_SIZE
	)
	var ball_rect := Rect2(
		ball_pos - Vector2(BALL_RADIUS, BALL_RADIUS),
		Vector2(BALL_RADIUS * 2.0, BALL_RADIUS * 2.0)
	)
	if not ball_rect.intersects(paddle_rect):
		return
	ball_pos.y = paddle_rect.position.y - BALL_RADIUS
	var offset := clampf((ball_pos.x - paddle_x) / (PADDLE_SIZE.x * 0.5), -1.0, 1.0)
	var angle := deg_to_rad(60.0) * offset
	ball_vel = Vector2(sin(angle), -cos(angle)).normalized() * BALL_SPEED


func _check_bricks() -> void:
	var ball_rect := Rect2(
		ball_pos - Vector2(BALL_RADIUS, BALL_RADIUS),
		Vector2(BALL_RADIUS * 2.0, BALL_RADIUS * 2.0)
	)
	for brick in _bricks:
		if not brick.alive:
			continue
		var brick_rect: Rect2 = brick.bounds()
		if not brick_rect.intersects(ball_rect):
			continue
		var overlap_x: float = minf(ball_rect.end.x, brick_rect.end.x) - maxf(ball_rect.position.x, brick_rect.position.x)
		var overlap_y: float = minf(ball_rect.end.y, brick_rect.end.y) - maxf(ball_rect.position.y, brick_rect.position.y)
		if overlap_x < overlap_y:
			ball_vel.x = -ball_vel.x
			ball_pos.x += signf(ball_pos.x - brick_rect.get_center().x) * overlap_x
		else:
			ball_vel.y = -ball_vel.y
			ball_pos.y += signf(ball_pos.y - brick_rect.get_center().y) * overlap_y
		_smash_brick(brick)
		return


func _smash_brick(brick: Sprite2D) -> void:
	brick.smash()
	score += 10
	bricks_left = maxi(0, bricks_left - 1)
	_update_hud()
	if bricks_left == 0:
		won = true
		running = false
		_overlay.text = "全部击碎！按 Enter 再来一局"


func _lose_ball() -> void:
	lives -= 1
	if lives <= 0:
		running = false
		_overlay.text = "游戏结束 · 按 Enter 重开"
	else:
		reset_ball()
	_update_hud()


func reset_ball() -> void:
	ball_pos = Vector2(paddle_x, PADDLE_Y - PADDLE_SIZE.y * 0.5 - BALL_RADIUS - 2.0)
	ball_vel = Vector2(1.0, -1.0).normalized() * BALL_SPEED
	if _ball != null:
		_ball.position = ball_pos
		_ball.clear_trail()


func restart() -> void:
	score = 0
	lives = START_LIVES
	won = false
	running = true
	_overlay.text = ""
	for brick in _bricks:
		brick.restore()
	bricks_left = _bricks.size()
	paddle_x = SCREEN.x * 0.5
	_paddle.position = Vector2(paddle_x, PADDLE_Y)
	reset_ball()
	_update_hud()


func _update_hud() -> void:
	if _hud != null:
		_hud.text = "分数 %d · 砖块 %d" % [score, bricks_left]


# --- 自动化验收用的游戏内命令 -------------------------------------------------

func _register_commands() -> void:
	if not Engine.has_singleton("AgentHost"):
		return
	var host: Object = Engine.get_singleton("AgentHost")
	if host == null:
		return
	host.register_command(&"breakout_state", {"desc": "读取打砖块当前状态"}, _cmd_state)
	host.register_command(&"breakout_restart", {"desc": "重开一局"}, _cmd_restart)


func _cmd_state(_args: Dictionary) -> Dictionary:
	return {
		"score": score,
		"bricks": bricks_left,
		"ball_x": ball_pos.x,
		"ball_y": ball_pos.y,
		"ball_vx": ball_vel.x,
		"ball_vy": ball_vel.y,
		"ball_speed": ball_vel.length(),
		"paddle_x": paddle_x,
		"lives": lives,
		"running": running,
		"won": won,
		"hud": _hud.text if _hud != null else "",
	}


func _cmd_restart(_args: Dictionary) -> Dictionary:
	restart()
	return _cmd_state({})
