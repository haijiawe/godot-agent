extends Node2D
## 打砖块（Breakout）主脚本：手动 AABB 碰撞，无物理引擎依赖，状态可脚本化查询。

const SCREEN_SIZE := Vector2(960.0, 540.0)
const PADDLE_SIZE := Vector2(96.0, 14.0)
const PADDLE_Y := 500.0
const PADDLE_SPEED := 420.0
const BALL_RADIUS := 6.0
const BALL_SPEED := 260.0
const BRICK_SIZE := Vector2(120.0, 24.0)
const BRICK_GAP := 8.0
const BRICK_COLS := 6
const BRICK_ROWS := 4
const BRICK_TOP := 70.0
const SCORE_PER_BRICK := 10

const STATE_PLAYING := "playing"
const STATE_WIN := "win"
const STATE_LOSE := "lose"

const ROW_COLORS := [
	Color(0.98, 0.42, 0.45, 1.0),
	Color(0.98, 0.68, 0.32, 1.0),
	Color(0.55, 0.85, 0.52, 1.0),
	Color(0.45, 0.70, 0.98, 1.0),
]

var score: int = 0
var state: String = STATE_PLAYING
var paddle_x: float = (SCREEN_SIZE.x - PADDLE_SIZE.x) * 0.5
var ball_pos: Vector2 = Vector2(SCREEN_SIZE.x * 0.5, PADDLE_Y - 30.0)
var ball_vel: Vector2 = Vector2.ZERO
var bricks: Array[Dictionary] = []

@onready var paddle: ColorRect = $Paddle
@onready var ball: Polygon2D = $Ball
@onready var hud: Label = $Hud
@onready var message: Label = $Message
@onready var hint: Label = $Hint
@onready var bricks_root: Node2D = $Bricks


func _ready() -> void:
	ball.polygon = _circle_polygon(BALL_RADIUS, 28)
	_build_bricks()
	_reset_round()
	_register_commands()


func _process(delta: float) -> void:
	_update_paddle(delta)
	if state == STATE_PLAYING:
		_update_ball(delta)
	elif Input.is_action_just_pressed("ui_accept"):
		restart()
	_sync_visuals()


# ---------------------------------------------------------------- 初始化

func _circle_polygon(radius: float, segments: int) -> PackedVector2Array:
	var points := PackedVector2Array()
	for i in segments:
		var angle := TAU * float(i) / float(segments)
		points.append(Vector2(cos(angle), sin(angle)) * radius)
	return points


func _build_bricks() -> void:
	for child in bricks_root.get_children():
		child.queue_free()
	bricks.clear()
	var total_width := float(BRICK_COLS) * BRICK_SIZE.x + float(BRICK_COLS - 1) * BRICK_GAP
	var left := (SCREEN_SIZE.x - total_width) * 0.5
	for row in BRICK_ROWS:
		for col in BRICK_COLS:
			var rect := Rect2(
				Vector2(
					left + float(col) * (BRICK_SIZE.x + BRICK_GAP),
					BRICK_TOP + float(row) * (BRICK_SIZE.y + BRICK_GAP)
				),
				BRICK_SIZE
			)
			var node := ColorRect.new()
			node.name = "Brick_%d_%d" % [row, col]
			node.color = ROW_COLORS[row % ROW_COLORS.size()]
			node.position = rect.position
			node.size = rect.size
			node.mouse_filter = Control.MOUSE_FILTER_IGNORE
			bricks_root.add_child(node)
			bricks.append({"node": node, "rect": rect})


func _reset_round() -> void:
	score = 0
	state = STATE_PLAYING
	paddle_x = (SCREEN_SIZE.x - PADDLE_SIZE.x) * 0.5
	ball_pos = Vector2(paddle_x + PADDLE_SIZE.x * 0.5, PADDLE_Y - 30.0)
	ball_vel = Vector2(1.0, -1.0).normalized() * BALL_SPEED
	message.text = ""
	hint.text = "← → 移动挡板"
	_sync_visuals()


func restart() -> void:
	_build_bricks()
	_reset_round()


# ---------------------------------------------------------------- 每帧逻辑

func _update_paddle(delta: float) -> void:
	var direction := 0.0
	if Input.is_action_pressed("ui_left"):
		direction -= 1.0
	if Input.is_action_pressed("ui_right"):
		direction += 1.0
	if direction != 0.0:
		paddle_x = clampf(
			paddle_x + direction * PADDLE_SPEED * delta, 0.0, SCREEN_SIZE.x - PADDLE_SIZE.x
		)


func _update_ball(delta: float) -> void:
	# 细分步进，避免高速穿透
	var travel := ball_vel.length() * delta
	var steps := int(ceil(travel / 4.0))
	steps = max(1, min(steps, 96))
	var step_delta := delta / float(steps)
	for _i in steps:
		ball_pos += ball_vel * step_delta
		_handle_collisions()
		if state != STATE_PLAYING:
			return

	if absf(ball_vel.y) < 25.0:
		ball_vel.y = 25.0 * (-1.0 if ball_vel.y < 0.0 else 1.0)
	ball_vel = ball_vel.normalized() * BALL_SPEED

	if ball_pos.y > SCREEN_SIZE.y:
		_set_state(STATE_LOSE)


func _handle_collisions() -> void:
	# 左右墙
	if ball_pos.x - BALL_RADIUS < 0.0:
		ball_pos.x = BALL_RADIUS
		ball_vel.x = absf(ball_vel.x)
	elif ball_pos.x + BALL_RADIUS > SCREEN_SIZE.x:
		ball_pos.x = SCREEN_SIZE.x - BALL_RADIUS
		ball_vel.x = -absf(ball_vel.x)
	# 顶部
	if ball_pos.y - BALL_RADIUS < 0.0:
		ball_pos.y = BALL_RADIUS
		ball_vel.y = absf(ball_vel.y)

	var ball_rect := Rect2(
		ball_pos - Vector2.ONE * BALL_RADIUS, Vector2.ONE * (BALL_RADIUS * 2.0)
	)

	# 挡板
	var paddle_rect := Rect2(Vector2(paddle_x, PADDLE_Y), PADDLE_SIZE)
	if ball_vel.y > 0.0 and ball_rect.intersects(paddle_rect):
		var offset := (ball_pos.x - (paddle_x + PADDLE_SIZE.x * 0.5)) / (PADDLE_SIZE.x * 0.5)
		offset = clampf(offset, -0.92, 0.92)
		ball_vel = Vector2(offset, -1.0).normalized() * BALL_SPEED
		ball_pos.y = PADDLE_Y - BALL_RADIUS - 0.5
		return

	# 砖块：每次细分步最多消一块
	for i in range(bricks.size() - 1, -1, -1):
		var brick_rect: Rect2 = bricks[i]["rect"]
		if not ball_rect.intersects(brick_rect):
			continue
		var overlap_x := (
			minf(ball_rect.end.x, brick_rect.end.x) - maxf(ball_rect.position.x, brick_rect.position.x)
		)
		var overlap_y := (
			minf(ball_rect.end.y, brick_rect.end.y) - maxf(ball_rect.position.y, brick_rect.position.y)
		)
		var center := brick_rect.get_center()
		if overlap_x < overlap_y:
			var sx := signf(ball_pos.x - center.x)
			if sx == 0.0:
				sx = 1.0
			ball_pos.x += sx * (overlap_x + 0.01)
			ball_vel.x = -ball_vel.x
		else:
			var sy := signf(ball_pos.y - center.y)
			if sy == 0.0:
				sy = -1.0
			ball_pos.y += sy * (overlap_y + 0.01)
			ball_vel.y = -ball_vel.y
		_remove_brick(i)
		score += SCORE_PER_BRICK
		if bricks.is_empty():
			_set_state(STATE_WIN)
		return


func _remove_brick(index: int) -> void:
	var node: Node = bricks[index]["node"]
	if is_instance_valid(node):
		node.queue_free()
	bricks.remove_at(index)


func _set_state(new_state: String) -> void:
	if state != STATE_PLAYING:
		return
	state = new_state
	if state == STATE_WIN:
		message.text = "胜利"
		message.add_theme_color_override("font_color", Color(0.55, 1.0, 0.62, 1.0))
	elif state == STATE_LOSE:
		message.text = "失败"
		message.add_theme_color_override("font_color", Color(1.0, 0.45, 0.45, 1.0))
	hint.text = "按空格重新开始"


func _sync_visuals() -> void:
	paddle.position = Vector2(paddle_x, PADDLE_Y)
	ball.position = ball_pos
	hud.text = "分数 %d · 砖块 %d" % [score, bricks.size()]


# ---------------------------------------------------------------- 脚本化验收命令

func _register_commands() -> void:
	if not Engine.has_singleton("AgentHost"):
		print("[breakout] AgentHost 不可用，跳过命令注册")
		return
	var host: Object = Engine.get_singleton("AgentHost")
	if host == null or not host.has_method("register_command"):
		print("[breakout] AgentHost 缺少 register_command")
		return
	var schema := {
		"description": "读取打砖块当前状态",
		"args": {"type": "object", "properties": {}},
	}
	var ok_state: bool = host.register_command(
		&"playtest_state", schema, Callable(self, "_cmd_playtest_state")
	)
	var ok_reset: bool = host.register_command(
		&"playtest_reset", schema, Callable(self, "_cmd_playtest_reset")
	)
	print("[breakout] 注册命令 playtest_state=%s playtest_reset=%s" % [ok_state, ok_reset])


func _cmd_playtest_state(_args: Dictionary = {}) -> Dictionary:
	return {
		"score": score,
		"bricks_left": bricks.size(),
		"paddle_x": paddle_x,
		"ball_x": ball_pos.x,
		"ball_y": ball_pos.y,
		"state": state,
	}


func _cmd_playtest_reset(_args: Dictionary = {}) -> Dictionary:
	restart()
	return _cmd_playtest_state()
