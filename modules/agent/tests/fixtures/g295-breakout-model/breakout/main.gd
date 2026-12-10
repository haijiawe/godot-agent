extends Node2D
## 打砖块主控脚本：挡板 / 球 / 砖块 / 状态机 / 验收命令。

# ---- 尺寸与规则常量（像素、秒） ----
const VIEW_W := 960.0
const VIEW_H := 540.0

const PADDLE_W := 96.0
const PADDLE_H := 14.0
const PADDLE_Y := 500.0
const PADDLE_SPEED := 460.0

const BALL_RADIUS := 6.0
const BALL_SPEED := 320.0

const BRICK_ROWS := 4
const BRICK_COLS := 6
const BRICK_W := 120.0
const BRICK_H := 24.0
const BRICK_GAP := 8.0
const BRICK_TOP := 70.0
const SCORE_PER_BRICK := 10

const ART := "res://breakout/art/"

# ---- 运行时状态 ----
var score: int = 0
var bricks_left: int = 0
var state: String = "playing"

var paddle_x: float = VIEW_W * 0.5
var ball_pos: Vector2 = Vector2(VIEW_W * 0.5, PADDLE_Y - PADDLE_H * 0.5 - BALL_RADIUS - 4.0)
var ball_dir: Vector2 = Vector2(1.0, -1.0).normalized()

var bricks: Array = []          # [{rect: Rect2, node: Sprite2D, row: int, color: Color}]
var shake: float = 0.0

var _spark_tex: Texture2D
var _glow_tex: Texture2D
var _brick_tex: Array[Texture2D] = []

@onready var world: Node2D = $World
@onready var trail: Node2D = $World/Trail
@onready var bricks_root: Node2D = $World/Bricks
@onready var fx_root: Node2D = $World/FX
@onready var paddle_glow: Sprite2D = $World/PaddleGlow
@onready var paddle: Sprite2D = $World/Paddle
@onready var ball: Sprite2D = $World/Ball
@onready var score_label: Label = $HUD/ScoreLabel
@onready var message_label: Label = $HUD/MessageLabel
@onready var hint_label: Label = $HUD/HintLabel


func _ready() -> void:
	_spark_tex = load(ART + "spark.png")
	_glow_tex = load(ART + "glow.png")
	for i in BRICK_ROWS:
		_brick_tex.append(load(ART + "brick_%d.png" % i))
	_register_commands()
	_start_new_game()


# ---------------------------------------------------------------- 初始化

func _start_new_game() -> void:
	score = 0
	state = "playing"
	paddle_x = VIEW_W * 0.5
	ball_pos = Vector2(VIEW_W * 0.5, PADDLE_Y - PADDLE_H * 0.5 - BALL_RADIUS - 4.0)
	ball_dir = Vector2(1.0, -1.0).normalized()   # 斜 45° 出发
	shake = 0.0
	message_label.visible = false
	hint_label.visible = false
	message_label.modulate = Color(1, 1, 1, 1)
	message_label.scale = Vector2.ONE
	_build_bricks()
	_sync_visuals()
	if trail.has_method("reset"):
		trail.reset(ball_pos)
	_update_hud()


func _build_bricks() -> void:
	for child in bricks_root.get_children():
		child.queue_free()
	bricks.clear()

	var total_w: float = BRICK_COLS * BRICK_W + (BRICK_COLS - 1) * BRICK_GAP
	var start_x: float = (VIEW_W - total_w) * 0.5
	bricks_left = 0
	for row in BRICK_ROWS:
		for col in BRICK_COLS:
			var x: float = start_x + col * (BRICK_W + BRICK_GAP)
			var y: float = BRICK_TOP + row * (BRICK_H + BRICK_GAP)
			var spr := Sprite2D.new()
			spr.texture = _brick_tex[row]
			spr.centered = true
			spr.position = Vector2(x + BRICK_W * 0.5, y + BRICK_H * 0.5)
			bricks_root.add_child(spr)
			bricks.append({
				"rect": Rect2(x, y, BRICK_W, BRICK_H),
				"node": spr,
				"row": row,
				"color": _row_color(row),
			})
			bricks_left += 1


func _row_color(row: int) -> Color:
	match row:
		0: return Color(0.55, 0.97, 1.0)
		1: return Color(0.76, 0.60, 1.0)
		2: return Color(1.0, 0.62, 0.83)
		_: return Color(1.0, 0.83, 0.48)


# ---------------------------------------------------------------- 每帧更新

func _physics_process(delta: float) -> void:
	var step: float = minf(delta, 1.0 / 30.0)
	_update_paddle(step)
	if state == "playing":
		_move_ball(step)
	_update_shake(step)
	_sync_visuals()
	_poll_restart()


func _update_paddle(delta: float) -> void:
	var axis: float = Input.get_action_strength("ui_right") - Input.get_action_strength("ui_left")
	if axis != 0.0:
		paddle_x += axis * PADDLE_SPEED * delta
	paddle_x = clampf(paddle_x, PADDLE_W * 0.5, VIEW_W - PADDLE_W * 0.5)


func _move_ball(delta: float) -> void:
	ball_dir = ball_dir.normalized()
	var remaining: float = BALL_SPEED * delta
	var guard: int = 0
	while remaining > 0.0 and state == "playing" and guard < 32:
		guard += 1
		var step: float = minf(3.0, remaining)
		remaining -= step
		ball_pos += ball_dir * step
		_bounce_walls()
		_bounce_bricks()
		_bounce_paddle()
		if ball_pos.y > VIEW_H:
			_lose()
			return
	if trail.has_method("push"):
		trail.push(ball_pos)


func _bounce_walls() -> void:
	if ball_pos.x - BALL_RADIUS < 0.0:
		ball_pos.x = BALL_RADIUS
		if ball_dir.x < 0.0:
			ball_dir.x = -ball_dir.x
		_small_shake(1.6)
	elif ball_pos.x + BALL_RADIUS > VIEW_W:
		ball_pos.x = VIEW_W - BALL_RADIUS
		if ball_dir.x > 0.0:
			ball_dir.x = -ball_dir.x
		_small_shake(1.6)
	if ball_pos.y - BALL_RADIUS < 0.0:
		ball_pos.y = BALL_RADIUS
		if ball_dir.y < 0.0:
			ball_dir.y = -ball_dir.y
		_small_shake(1.6)


func _bounce_bricks() -> void:
	for i in bricks.size():
		var b: Dictionary = bricks[i]
		var rect: Rect2 = b["rect"]
		var closest := Vector2(
			clampf(ball_pos.x, rect.position.x, rect.end.x),
			clampf(ball_pos.y, rect.position.y, rect.end.y)
		)
		var delta_v: Vector2 = ball_pos - closest
		if delta_v.length() >= BALL_RADIUS:
			continue
		var normal: Vector2
		if delta_v.length() > 0.001:
			normal = delta_v.normalized()
		else:
			# 球心落入砖块内部：沿最小穿透轴推出
			var left: float = ball_pos.x - rect.position.x
			var right: float = rect.end.x - ball_pos.x
			var up: float = ball_pos.y - rect.position.y
			var down: float = rect.end.y - ball_pos.y
			var m: float = minf(minf(left, right), minf(up, down))
			if m == left:
				normal = Vector2.LEFT
			elif m == right:
				normal = Vector2.RIGHT
			elif m == up:
				normal = Vector2.UP
			else:
				normal = Vector2.DOWN
		if ball_dir.dot(normal) < 0.0:
			ball_dir = ball_dir.bounce(normal)
		ball_pos = closest + normal * (BALL_RADIUS + 0.6)
		_break_brick(i, closest, b["color"])
		return


func _bounce_paddle() -> void:
	if ball_dir.y <= 0.0:
		return
	var rect := Rect2(paddle_x - PADDLE_W * 0.5, PADDLE_Y - PADDLE_H * 0.5, PADDLE_W, PADDLE_H)
	var closest := Vector2(
		clampf(ball_pos.x, rect.position.x, rect.end.x),
		clampf(ball_pos.y, rect.position.y, rect.end.y)
	)
	var delta_v: Vector2 = ball_pos - closest
	if delta_v.length() >= BALL_RADIUS or ball_pos.y > rect.end.y + BALL_RADIUS:
		return
	if delta_v.y > 0.0 and ball_pos.y > rect.end.y:
		return   # 从下方穿过，不算命中
	var offset: float = clampf((ball_pos.x - paddle_x) / (PADDLE_W * 0.5), -1.0, 1.0)
	var angle: float = offset * 1.02        # 最大约 58°
	ball_dir = Vector2(sin(angle), -cos(angle)).normalized()
	ball_pos.y = rect.position.y - BALL_RADIUS - 0.6
	_paddle_feedback()
	_small_shake(2.4)
	_spawn_flash(Vector2(ball_pos.x, rect.position.y), Color(0.55, 0.95, 1.0), 1.5)


# ---------------------------------------------------------------- 砖块 / 胜负

func _break_brick(index: int, _hit_point: Vector2, color: Color) -> void:
	var b: Dictionary = bricks[index]
	var spr: Sprite2D = b["node"]
	bricks.remove_at(index)
	bricks_left -= 1
	score += SCORE_PER_BRICK
	_spawn_burst(spr.position, color)
	_spawn_flash(spr.position, color, 2.0)
	spr.queue_free()
	_small_shake(3.2)
	_update_hud()
	if bricks_left <= 0:
		_win()


func _win() -> void:
	state = "win"
	_show_message("胜利", Color(0.62, 1.0, 0.78))
	_spawn_flash(Vector2(VIEW_W * 0.5, 220.0), Color(0.6, 1.0, 0.8), 6.0)


func _lose() -> void:
	state = "lose"
	ball_pos.y = minf(ball_pos.y, VIEW_H + 12.0)
	_show_message("失败", Color(1.0, 0.66, 0.72))
	_spawn_burst(Vector2(ball_pos.x, VIEW_H - 8.0), Color(1.0, 0.55, 0.6))


func _show_message(text: String, color: Color) -> void:
	message_label.text = text
	message_label.add_theme_color_override("font_color", color)
	message_label.visible = true
	message_label.modulate = Color(1, 1, 1, 0)
	message_label.scale = Vector2(0.82, 0.82)
	var tw := create_tween()
	tw.set_parallel(true)
	tw.tween_property(message_label, "modulate:a", 1.0, 0.22)
	tw.tween_property(message_label, "scale", Vector2.ONE, 0.30).set_trans(Tween.TRANS_BACK).set_ease(Tween.EASE_OUT)
	hint_label.visible = true
	hint_label.modulate = Color(1, 1, 1, 0)
	create_tween().tween_property(hint_label, "modulate:a", 0.85, 0.5)


func _poll_restart() -> void:
	if state != "playing" and Input.is_action_just_pressed("ui_accept"):
		_start_new_game()


# ---------------------------------------------------------------- 视觉

func _sync_visuals() -> void:
	paddle.position.x = paddle_x
	paddle_glow.position.x = paddle_x
	ball.position = ball_pos
	if state == "playing":
		ball.visible = true
	elif state == "lose":
		ball.visible = false


func _update_shake(delta: float) -> void:
	if shake <= 0.0:
		world.position = Vector2.ZERO
		return
	shake = maxf(0.0, shake - delta * 26.0)
	world.position = Vector2(randf_range(-shake, shake), randf_range(-shake, shake))


func _small_shake(amount: float) -> void:
	shake = minf(7.0, maxf(shake, amount))


func _paddle_feedback() -> void:
	paddle.modulate = Color(1.55, 1.7, 1.8)
	var tw := create_tween()
	tw.tween_property(paddle, "modulate", Color(1, 1, 1), 0.16)
	paddle.scale = Vector2(1.0, 1.35)
	var tw2 := create_tween()
	tw2.tween_property(paddle, "scale", Vector2.ONE, 0.18).set_trans(Tween.TRANS_BACK).set_ease(Tween.EASE_OUT)


func _spawn_burst(pos: Vector2, color: Color) -> void:
	if _spark_tex == null:
		return
	var p := CPUParticles2D.new()
	p.texture = _spark_tex
	p.position = pos
	p.amount = 16
	p.lifetime = 0.55
	p.one_shot = true
	p.explosiveness = 1.0
	p.direction = Vector2(0, -1)
	p.spread = 180.0
	p.initial_velocity_min = 70.0
	p.initial_velocity_max = 250.0
	p.gravity = Vector2(0, 620)
	p.scale_amount_min = 0.45
	p.scale_amount_max = 1.05
	p.angular_velocity_min = -420.0
	p.angular_velocity_max = 420.0
	p.damping_min = 10.0
	p.damping_max = 40.0
	p.color = color
	p.emitting = true
	fx_root.add_child(p)
	get_tree().create_timer(1.3).timeout.connect(p.queue_free)


func _spawn_flash(pos: Vector2, color: Color, size: float) -> void:
	if _glow_tex == null:
		return
	var s := Sprite2D.new()
	s.texture = _glow_tex
	s.position = pos
	s.modulate = Color(color.r, color.g, color.b, 0.85)
	s.scale = Vector2(size, size) * 0.35
	fx_root.add_child(s)
	var tw := create_tween()
	tw.set_parallel(true)
	tw.tween_property(s, "scale", Vector2(size, size) * 1.4, 0.24)
	tw.tween_property(s, "modulate:a", 0.0, 0.24)
	tw.chain().tween_callback(s.queue_free)


func _update_hud() -> void:
	score_label.text = "分数 %d · 砖块 %d" % [score, bricks_left]


# ---------------------------------------------------------------- 验收命令

func _register_commands() -> void:
	if not Engine.has_singleton("AgentHost"):
		return
	var host: Object = Engine.get_singleton("AgentHost")
	if host == null:
		return
	var schema := {
		"description": "读取打砖块游戏状态",
		"args": {},
	}
	@warning_ignore("unsafe_method_access")
	host.register_command("playtest_state", schema, Callable(self, "_cmd_playtest_state"))


func _cmd_playtest_state(_args: Dictionary = {}) -> Dictionary:
	return {
		"score": score,
		"bricks_left": bricks_left,
		"paddle_x": float(paddle_x),
		"ball_x": float(ball_pos.x),
		"ball_y": float(ball_pos.y),
		"state": state,
	}
