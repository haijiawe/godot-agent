extends Node2D
## 打砖块 Breakout —— 主场景脚本
## 画面 960x540；挡板底部 96x14 @ y≈500；球半径 6；4 行 x 6 列砖块，每块 120x24 间距 8
## 状态机：playing / win / lose；注册 playtest_state 命令供脚本化验收

const SCREEN := Vector2(960.0, 540.0)

# --- 挡板 ---
const PADDLE_SIZE := Vector2(96.0, 14.0)
const PADDLE_Y := 500.0
const PADDLE_SPEED := 420.0

# --- 球 ---
const BALL_RADIUS := 6.0
const BALL_SPEED := 300.0

# --- 砖块 ---
const BRICK_SIZE := Vector2(120.0, 24.0)
const BRICK_GAP := 8.0
const BRICK_COLS := 6
const BRICK_ROWS := 4
const BRICK_TOP := 70.0

# --- 状态 ---
const STATE_PLAYING := "playing"
const STATE_WIN := "win"
const STATE_LOSE := "lose"
const CMD_STATE := "playtest_state"

const SPARK_SCRIPT := "res://breakout/spark_particle.gd"
const TRAIL_SCRIPT := "res://breakout/ball_trail.gd"

var score: int = 0
var bricks_left: int = 0
var state: String = STATE_PLAYING

var paddle_x: float = SCREEN.x * 0.5
var ball_pos := Vector2(SCREEN.x * 0.5, PADDLE_Y - PADDLE_SIZE.y * 0.5 - BALL_RADIUS - 2.0)
var ball_vel := Vector2.ZERO

## 最近一次物理帧的起始时间与帧号，便于脚本化验收确认「帧确实在推进」
var break_frame_start := 0
var frame_index := 0

var grid_x: float = 0.0
var grid_w: float = 0.0

var _bricks: Array[Dictionary] = []
var _flash_time := 0.0
var _ball_feedback := 0.0
var _paddle_feedback := 0.0
var _elapsed := 0.0

# 节点
var _bg: Sprite2D
var _frame_layer: Node2D
var _brick_root: Node2D
var _paddle_glow: Sprite2D
var _paddle: Sprite2D
var _trail: Node2D
var _ball: Sprite2D
var _flash: Sprite2D
var _fx_root: Node2D
var _hud_score: Label
var _hud_hint: Label
var _overlay: Control
var _overlay_title: Label
var _overlay_sub: Label
var _font: Font


func _ready() -> void:
	randomize()
	_font = BreakoutArt.fonts()
	grid_w = float(BRICK_COLS) * BRICK_SIZE.x + float(BRICK_COLS - 1) * BRICK_GAP
	grid_x = (SCREEN.x - grid_w) * 0.5
	_build_world()
	_reset_round()
	_register_command()


func _exit_tree() -> void:
	if Engine.has_singleton("AgentHost"):
		var host: Object = Engine.get_singleton("AgentHost")
		if host.has_method("unregister_command"):
			host.call("unregister_command", CMD_STATE)


# ------------------------------------------------------------------ 构建节点

func _build_world() -> void:
	_bg = Sprite2D.new()
	_bg.name = "Background"
	_bg.texture = BreakoutArt.tex("bg.png")
	_bg.centered = false
	_bg.z_index = -100
	add_child(_bg)

	_frame_layer = Node2D.new()
	_frame_layer.name = "Frame"
	_frame_layer.z_index = -90
	_frame_layer.draw.connect(_draw_frame)
	add_child(_frame_layer)

	_brick_root = Node2D.new()
	_brick_root.name = "Bricks"
	_brick_root.z_index = 0
	add_child(_brick_root)

	_trail = Node2D.new()
	_trail.name = "BallTrail"
	_trail.z_index = 4
	_trail.set_script(load(TRAIL_SCRIPT))
	add_child(_trail)

	_paddle_glow = Sprite2D.new()
	_paddle_glow.name = "PaddleGlow"
	_paddle_glow.texture = BreakoutArt.tex("paddle_glow.png")
	_paddle_glow.z_index = 5
	_paddle_glow.modulate = Color(1, 1, 1, 0.85)
	add_child(_paddle_glow)

	_paddle = Sprite2D.new()
	_paddle.name = "Paddle"
	_paddle.texture = BreakoutArt.tex("paddle.png")
	_paddle.z_index = 6
	add_child(_paddle)

	_ball = Sprite2D.new()
	_ball.name = "Ball"
	_ball.texture = BreakoutArt.tex("ball.png")
	_ball.z_index = 10
	_ball.scale = Vector2.ONE * 0.62
	add_child(_ball)

	_flash = Sprite2D.new()
	_flash.name = "HitFlash"
	_flash.texture = BreakoutArt.tex("spark.png")
	_flash.z_index = 11
	_flash.visible = false
	add_child(_flash)

	_fx_root = Node2D.new()
	_fx_root.name = "FX"
	_fx_root.z_index = 20
	add_child(_fx_root)

	_build_hud()
	_build_overlay()


func _build_hud() -> void:
	var layer := CanvasLayer.new()
	layer.name = "HUD"
	layer.layer = 10
	add_child(layer)

	_hud_score = _make_label(layer, "ScoreLabel", 22, Color("#EAF7FF"), Vector2(28, 18))
	_hud_score.text = "分数 0 · 砖块 0"

	_hud_hint = _make_label(layer, "HintLabel", 16, Color(0.72, 0.85, 1.0, 0.70), Vector2(28, 512))
	_hud_hint.text = "← → 或 A / D 移动挡板 · 清空全部砖块即胜利"


func _make_label(parent: Node, node_name: String, font_size: int, color: Color, pos: Vector2) -> Label:
	var label := Label.new()
	label.name = node_name
	label.text = ""
	label.position = pos
	label.mouse_filter = Control.MOUSE_FILTER_IGNORE
	if _font != null:
		label.add_theme_font_override("font", _font)
	label.add_theme_font_size_override("font_size", font_size)
	label.add_theme_color_override("font_color", color)
	label.add_theme_color_override("font_outline_color", Color(0.01, 0.04, 0.10, 0.92))
	label.add_theme_constant_override("outline_size", 6)
	label.add_theme_color_override("font_shadow_color", Color(0.25, 0.7, 1.0, 0.35))
	label.add_theme_constant_override("shadow_offset_x", 0)
	label.add_theme_constant_override("shadow_offset_y", 2)
	parent.add_child(label)
	return label


func _build_overlay() -> void:
	var layer := CanvasLayer.new()
	layer.name = "OverlayLayer"
	layer.layer = 20
	add_child(layer)

	_overlay = Control.new()
	_overlay.name = "Overlay"
	_overlay.set_anchors_preset(Control.PRESET_FULL_RECT)
	_overlay.mouse_filter = Control.MOUSE_FILTER_IGNORE
	_overlay.visible = false
	layer.add_child(_overlay)

	var dim := ColorRect.new()
	dim.name = "Dim"
	dim.set_anchors_preset(Control.PRESET_FULL_RECT)
	dim.color = Color(0.02, 0.04, 0.10, 0.60)
	dim.mouse_filter = Control.MOUSE_FILTER_IGNORE
	_overlay.add_child(dim)

	_overlay_title = _make_label(_overlay, "Title", 88, Color("#FFFFFF"), Vector2.ZERO)
	_overlay_title.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	_overlay_title.vertical_alignment = VERTICAL_ALIGNMENT_CENTER
	_overlay_title.size = Vector2(SCREEN.x, 200)
	_overlay_title.position = Vector2(0, 140)
	_overlay_title.add_theme_constant_override("outline_size", 12)
	_overlay_title.add_theme_color_override("font_outline_color", Color(0.02, 0.10, 0.24, 0.95))
	_overlay_title.add_theme_color_override("font_shadow_color", Color(0.3, 0.85, 1.0, 0.55))
	_overlay_title.add_theme_constant_override("shadow_offset_y", 6)

	_overlay_sub = _make_label(_overlay, "Subtitle", 24, Color(0.85, 0.95, 1.0, 0.92), Vector2.ZERO)
	_overlay_sub.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	_overlay_sub.size = Vector2(SCREEN.x, 40)
	_overlay_sub.position = Vector2(0, 352)


func _draw_frame() -> void:
	var pulse := 0.10 + 0.05 * sin(_elapsed * 2.2)
	_frame_layer.draw_rect(Rect2(2, 2, SCREEN.x - 4, SCREEN.y - 4), Color(0.42, 0.85, 1.0, pulse), false, 2.0)
	_frame_layer.draw_line(Vector2(28, 56), Vector2(SCREEN.x - 28, 56), Color(0.40, 0.80, 1.0, 0.18), 1.0)


# ------------------------------------------------------------------ 回合 / 砖块

func _reset_round() -> void:
	for brick in _bricks:
		var sprite: Node = brick["node"]
		if is_instance_valid(sprite):
			sprite.queue_free()
	_bricks.clear()

	score = 0
	state = STATE_PLAYING
	_elapsed = 0.0
	_overlay.visible = false
	if _trail.has_method("clear_trail"):
		_trail.call("clear_trail")

	for row in BRICK_ROWS:
		for col in BRICK_COLS:
			var pos := Vector2(
				grid_x + float(col) * (BRICK_SIZE.x + BRICK_GAP) + BRICK_SIZE.x * 0.5,
				BRICK_TOP + float(row) * (BRICK_SIZE.y + BRICK_GAP) + BRICK_SIZE.y * 0.5
			)
			var sprite := Sprite2D.new()
			sprite.name = "Brick_%d_%d" % [row, col]
			sprite.texture = BreakoutArt.brick_tex(row)
			sprite.centered = true
			sprite.position = pos
			sprite.z_index = 0
			_brick_root.add_child(sprite)
			_bricks.append({
				"node": sprite,
				"rect": Rect2(pos - BRICK_SIZE * 0.5, BRICK_SIZE),
				"row": row,
				"alive": true,
			})
	bricks_left = _bricks.size()

	paddle_x = SCREEN.x * 0.5
	_place_ball_on_paddle()
	_launch_ball()
	_refresh_hud()


func _place_ball_on_paddle() -> void:
	ball_pos = Vector2(paddle_x, PADDLE_Y - PADDLE_SIZE.y * 0.5 - BALL_RADIUS - 2.0)
	ball_vel = Vector2.ZERO
	_sync_sprites()


func _launch_ball() -> void:
	ball_vel = Vector2(1.0, -1.0).normalized() * BALL_SPEED


# ------------------------------------------------------------------ 主循环

func _physics_process(delta: float) -> void:
	break_frame_start = Time.get_ticks_msec()
	frame_index += 1
	var dt := minf(delta, 0.05)
	_elapsed += dt

	if state == STATE_PLAYING:
		_update_paddle(dt)
		_move_ball(dt)

	_update_visuals(dt)
	_refresh_hud()


func _update_paddle(dt: float) -> void:
	var axis := Input.get_axis("ui_left", "ui_right")
	if axis != 0.0:
		paddle_x += axis * PADDLE_SPEED * dt
	var half := PADDLE_SIZE.x * 0.5
	paddle_x = clampf(paddle_x, half, SCREEN.x - half)


func _move_ball(delta: float) -> void:
	if ball_vel == Vector2.ZERO:
		return
	var travel := ball_vel.length() * delta
	var steps := maxi(1, int(ceil(travel / 4.0)))
	var dt := delta / float(steps)
	for _i in steps:
		if state != STATE_PLAYING:
			return
		ball_pos += ball_vel * dt
		_resolve_walls()
		_resolve_paddle()
		_resolve_bricks()
		_check_fail()


func _resolve_walls() -> void:
	if ball_pos.x - BALL_RADIUS <= 0.0:
		ball_pos.x = BALL_RADIUS
		ball_vel.x = absf(ball_vel.x)
		_hit_feedback(0.5)
	elif ball_pos.x + BALL_RADIUS >= SCREEN.x:
		ball_pos.x = SCREEN.x - BALL_RADIUS
		ball_vel.x = -absf(ball_vel.x)
		_hit_feedback(0.5)

	if ball_pos.y - BALL_RADIUS <= 0.0:
		ball_pos.y = BALL_RADIUS
		ball_vel.y = absf(ball_vel.y)
		_hit_feedback(0.5)


func _resolve_paddle() -> void:
	if ball_vel.y <= 0.0:
		return
	var top := PADDLE_Y - PADDLE_SIZE.y * 0.5
	var bottom := PADDLE_Y + PADDLE_SIZE.y * 0.5
	var half := PADDLE_SIZE.x * 0.5
	if ball_pos.y + BALL_RADIUS < top:
		return
	if ball_pos.y - BALL_RADIUS > bottom:
		return
	if ball_pos.x < paddle_x - half - BALL_RADIUS or ball_pos.x > paddle_x + half + BALL_RADIUS:
		return

	# 按落点偏移决定反弹角度，幅度限制在 24°..52°，绝不出现垂直死循环
	var offset := clampf((ball_pos.x - paddle_x) / (half + BALL_RADIUS), -1.0, 1.0)
	var dir_sign := signf(offset)
	if dir_sign == 0.0:
		dir_sign = 1.0 if randf() < 0.5 else -1.0
	var ang := dir_sign * deg_to_rad(lerpf(24.0, 52.0, absf(offset)))
	var speed := maxf(ball_vel.length(), BALL_SPEED)
	ball_pos.y = top - BALL_RADIUS - 0.5
	ball_vel = Vector2(sin(ang), -cos(ang)) * speed
	_hit_feedback(1.0)
	_paddle_feedback = 1.0


func _resolve_bricks() -> void:
	var ball_rect := Rect2(ball_pos - Vector2(BALL_RADIUS, BALL_RADIUS), Vector2(BALL_RADIUS, BALL_RADIUS) * 2.0)
	for brick in _bricks:
		if not bool(brick["alive"]):
			continue
		var rect: Rect2 = brick["rect"]
		if not rect.intersects(ball_rect):
			continue
		_destroy_brick(brick)
		_bounce_off_rect(rect)
		return


func _bounce_off_rect(rect: Rect2) -> void:
	# 用最小穿透轴决定反弹方向
	var overlap_left := (ball_pos.x + BALL_RADIUS) - rect.position.x
	var overlap_right := (rect.position.x + rect.size.x) - (ball_pos.x - BALL_RADIUS)
	var overlap_top := (ball_pos.y + BALL_RADIUS) - rect.position.y
	var overlap_bottom := (rect.position.y + rect.size.y) - (ball_pos.y - BALL_RADIUS)
	var min_x := minf(overlap_left, overlap_right)
	var min_y := minf(overlap_top, overlap_bottom)
	if min_x < min_y:
		ball_vel.x = -ball_vel.x
		ball_pos.x += (BALL_RADIUS - min_x + 0.5) * (1.0 if overlap_left < overlap_right else -1.0)
	else:
		ball_vel.y = -ball_vel.y
		ball_pos.y += (BALL_RADIUS - min_y + 0.5) * (1.0 if overlap_top < overlap_bottom else -1.0)
	_hit_feedback(1.0)


func _destroy_brick(brick: Dictionary) -> void:
	brick["alive"] = false
	var sprite: Node = brick["node"]
	var center: Vector2 = (brick["rect"] as Rect2).get_center()
	var tint := _row_color(int(brick["row"]))
	if sprite != null and is_instance_valid(sprite):
		sprite.queue_free()
	score += 10
	bricks_left = maxi(0, bricks_left - 1)
	_spawn_burst(center, tint, 10)
	_flash_time = 0.09
	if _flash != null:
		_flash.visible = true
		_flash.position = ball_pos
		_flash.scale = Vector2.ONE * 2.4
	if bricks_left <= 0:
		_set_state(STATE_WIN)


func _row_color(row: int) -> Color:
	match row:
		0:
			return Color("#7DEBFF")
		1:
			return Color("#6FF0C0")
		2:
			return Color("#B79CFF")
		_:
			return Color("#FF9AC8")


func _spawn_burst(center: Vector2, color: Color, count: int) -> void:
	if _fx_root == null:
		return
	var script := load(SPARK_SCRIPT)
	for i in count:
		var p: Node2D = Node2D.new()
		p.set_script(script)
		_fx_root.add_child(p)
		var ang := randf_range(0.0, TAU)
		var spd := randf_range(60.0, 240.0)
		var vel := Vector2(cos(ang), sin(ang)) * spd + Vector2(0.0, -60.0)
		var tint := color.lerp(Color.WHITE, randf_range(0.0, 0.55))
		p.call("setup", center + Vector2(randf_range(-46.0, 46.0), randf_range(-8.0, 8.0)), vel, tint,
				randf_range(3.5, 7.0), randf_range(0.45, 0.85))


func _check_fail() -> void:
	if ball_pos.y > SCREEN.y:
		_set_state(STATE_LOSE)


func _set_state(new_state: String) -> void:
	if state == new_state:
		return
	state = new_state
	ball_vel = Vector2.ZERO
	if _trail.has_method("clear_trail"):
		_trail.call("clear_trail")
	if new_state == STATE_WIN:
		_show_overlay("胜利", "全部 %d 块砖已清空 · 得分 %d" % [_bricks.size(), score])
	elif new_state == STATE_LOSE:
		_show_overlay("失败", "球落出了底线 · 得分 %d" % score)


func _show_overlay(title: String, subtitle: String) -> void:
	if _overlay == null:
		return
	_overlay.visible = true
	_overlay_title.text = title
	_overlay_sub.text = subtitle
	if title == "胜利":
		_overlay_title.add_theme_color_override("font_color", Color("#CFFBFF"))
		_overlay_title.add_theme_color_override("font_shadow_color", Color(0.35, 0.95, 1.0, 0.70))
	else:
		_overlay_title.add_theme_color_override("font_color", Color("#FFD9E6"))
		_overlay_title.add_theme_color_override("font_shadow_color", Color(1.0, 0.35, 0.55, 0.70))


func _hit_feedback(strength: float) -> void:
	_ball_feedback = maxf(_ball_feedback, strength)


func _update_visuals(dt: float) -> void:
	if _paddle != null:
		_paddle.position = Vector2(paddle_x, PADDLE_Y)
		var squash := 1.0 + 0.18 * _paddle_feedback
		_paddle.scale = Vector2(squash, 1.0 / squash)
	if _paddle_glow != null:
		_paddle_glow.position = Vector2(paddle_x, PADDLE_Y)
		_paddle_glow.modulate = Color(1, 1, 1, 0.70 + 0.30 * _paddle_feedback)

	if _ball != null:
		_ball.position = ball_pos
		var pulse := 1.0 + 0.35 * _ball_feedback
		_ball.scale = Vector2.ONE * 0.62 * pulse
		var whiten := clampf(_ball_feedback, 0.0, 1.0)
		_ball.modulate = Color(1, 1, 1).lerp(Color(1.7, 1.9, 2.1), whiten * 0.6)

	if _trail.has_method("push") and state == STATE_PLAYING and ball_vel != Vector2.ZERO:
		_trail.call("push", ball_pos)

	if _flash != null:
		if _flash_time > 0.0:
			_flash_time = maxf(0.0, _flash_time - dt)
			_flash.visible = true
			_flash.position = ball_pos
			var k := _flash_time / 0.09
			_flash.scale = Vector2.ONE * (2.4 + (1.0 - k) * 2.6)
			_flash.modulate = Color(1, 1, 1, 0.55 * k)
		else:
			_flash.visible = false

	_ball_feedback = maxf(0.0, _ball_feedback - dt * 6.0)
	_paddle_feedback = maxf(0.0, _paddle_feedback - dt * 5.0)

	if _frame_layer != null:
		_frame_layer.queue_redraw()


func _sync_sprites() -> void:
	if _paddle != null:
		_paddle.position = Vector2(paddle_x, PADDLE_Y)
	if _paddle_glow != null:
		_paddle_glow.position = Vector2(paddle_x, PADDLE_Y)
	if _ball != null:
		_ball.position = ball_pos


func _refresh_hud() -> void:
	if _hud_score != null:
		_hud_score.text = "分数 %d · 砖块 %d" % [score, bricks_left]


func _unhandled_input(event: InputEvent) -> void:
	if event.is_action_pressed("ui_accept") and (state == STATE_WIN or state == STATE_LOSE):
		_reset_round()


# ------------------------------------------------------------------ 验收命令

func _register_command() -> void:
	if not Engine.has_singleton("AgentHost"):
		push_warning("[breakout] AgentHost singleton missing, playtest_state not registered")
		return
	var host: Object = Engine.get_singleton("AgentHost")
	if not host.has_method("register_command"):
		return
	var schema := {
		"description": "读取打砖块当前状态（分数/剩余砖块/挡板/球/状态机）",
		"args": {},
	}
	host.call("register_command", CMD_STATE, schema, Callable(self, "_cmd_playtest_state"))


func _cmd_playtest_state(_args: Dictionary = {}) -> Dictionary:
	return {
		"score": int(score),
		"bricks_left": int(bricks_left),
		"paddle_x": float(paddle_x),
		"ball_x": float(ball_pos.x),
		"ball_y": float(ball_pos.y),
		"state": String(state),
	}
