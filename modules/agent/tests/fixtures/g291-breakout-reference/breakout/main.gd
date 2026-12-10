extends Node2D

## Reference product for G291's acceptance chain. This is NOT an agent deliverable:
## it exists so the driver's file/scene/playtest/capture checks can be proven green
## before a real model runs. The agent's own product replaces it in the live run.

const W := 960.0
const H := 540.0
const PADDLE_SIZE := Vector2(96.0, 14.0)
const PADDLE_Y := 500.0
const PADDLE_SPEED := 300.0
const BALL_RADIUS := 6.0
const BALL_SPEED := 260.0
const BRICK_COLS := 6
const BRICK_ROWS := 4
const BRICK_SIZE := Vector2(120.0, 24.0)
const BRICK_GAP := 8.0
const BRICK_TOP := 70.0

var paddle: ColorRect
var ball: ColorRect
var hud: Label
var message: Label
var bricks: Array = []
var score := 0
var bricks_left := 0
var game_state := "playing"
var ball_velocity := Vector2(-BALL_SPEED, -BALL_SPEED)


func _ready() -> void:
	var background := ColorRect.new()
	background.color = Color(0.05, 0.06, 0.10)
	background.size = Vector2(W, H)
	background.mouse_filter = Control.MOUSE_FILTER_IGNORE
	add_child(background)

	_build_bricks()

	paddle = ColorRect.new()
	paddle.color = Color(0.24, 0.78, 1.0)
	paddle.size = PADDLE_SIZE
	paddle.position = Vector2((W - PADDLE_SIZE.x) * 0.5, PADDLE_Y)
	paddle.mouse_filter = Control.MOUSE_FILTER_IGNORE
	add_child(paddle)

	ball = ColorRect.new()
	ball.color = Color(0.98, 0.92, 0.35)
	ball.size = Vector2(BALL_RADIUS * 2.0, BALL_RADIUS * 2.0)
	ball.position = Vector2(W * 0.5 - BALL_RADIUS, PADDLE_Y - 40.0)
	ball.mouse_filter = Control.MOUSE_FILTER_IGNORE
	add_child(ball)

	hud = Label.new()
	hud.position = Vector2(24.0, 16.0)
	hud.add_theme_font_size_override("font_size", 22)
	hud.add_theme_color_override("font_color", Color(0.92, 0.96, 1.0))
	add_child(hud)

	message = Label.new()
	message.size = Vector2(W, 80.0)
	message.position = Vector2(0.0, 240.0)
	message.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	message.vertical_alignment = VERTICAL_ALIGNMENT_CENTER
	message.add_theme_font_size_override("font_size", 48)
	message.add_theme_color_override("font_color", Color(1.0, 0.9, 0.45))
	message.visible = false
	add_child(message)

	_build_hud()
	_register_commands()


func _build_bricks() -> void:
	var total_width := float(BRICK_COLS) * BRICK_SIZE.x + float(BRICK_COLS - 1) * BRICK_GAP
	var left := (W - total_width) * 0.5
	for row in range(BRICK_ROWS):
		for col in range(BRICK_COLS):
			var brick := ColorRect.new()
			var tint := 0.35 + float(row) * 0.12
			brick.color = Color(tint, 0.45 + float(col) * 0.05, 0.85 - float(row) * 0.1)
			brick.size = BRICK_SIZE
			brick.position = Vector2(left + float(col) * (BRICK_SIZE.x + BRICK_GAP), BRICK_TOP + float(row) * (BRICK_SIZE.y + BRICK_GAP))
			brick.mouse_filter = Control.MOUSE_FILTER_IGNORE
			add_child(brick)
			bricks.append(brick)
			bricks_left += 1


func _build_hud() -> void:
	hud.text = "分数 %d · 砖块 %d" % [score, bricks_left]


func _process(delta: float) -> void:
	if game_state != "playing":
		return
	var direction := 0.0
	if Input.is_action_pressed("ui_right"):
		direction += 1.0
	if Input.is_action_pressed("ui_left"):
		direction -= 1.0
	paddle.position.x = clampf(paddle.position.x + direction * PADDLE_SPEED * delta, 0.0, W - PADDLE_SIZE.x)

	var center := ball.position + Vector2(BALL_RADIUS, BALL_RADIUS)
	center += ball_velocity * delta
	if center.x < BALL_RADIUS:
		center.x = BALL_RADIUS
		ball_velocity.x = absf(ball_velocity.x)
	elif center.x > W - BALL_RADIUS:
		center.x = W - BALL_RADIUS
		ball_velocity.x = -absf(ball_velocity.x)
	if center.y < BALL_RADIUS:
		center.y = BALL_RADIUS
		ball_velocity.y = absf(ball_velocity.y)

	if center.y + BALL_RADIUS >= PADDLE_Y and ball_velocity.y > 0.0:
		if center.x >= paddle.position.x - BALL_RADIUS and center.x <= paddle.position.x + PADDLE_SIZE.x + BALL_RADIUS:
			center.y = PADDLE_Y - BALL_RADIUS
			ball_velocity.y = -absf(ball_velocity.y)
			var offset := (center.x - (paddle.position.x + PADDLE_SIZE.x * 0.5)) / (PADDLE_SIZE.x * 0.5)
			ball_velocity.x = clampf(ball_velocity.x + offset * 120.0, -BALL_SPEED * 1.4, BALL_SPEED * 1.4)

	for i in range(bricks.size()):
		var brick: ColorRect = bricks[i]
		if not brick.visible:
			continue
		var rect := Rect2(brick.position, brick.size)
		if rect.grow(BALL_RADIUS).has_point(center):
			brick.visible = false
			bricks_left -= 1
			score += 10
			ball_velocity.y = -ball_velocity.y
			_build_hud()
			break

	if center.y + BALL_RADIUS > H:
		game_state = "lose"
		_show_message("失败")
		return
	if bricks_left <= 0:
		game_state = "win"
		_show_message("胜利")
		return

	ball.position = center - Vector2(BALL_RADIUS, BALL_RADIUS)


func _show_message(text: String) -> void:
	message.text = text
	message.visible = true
	_build_hud()


func _register_commands() -> void:
	if not Engine.has_singleton("AgentHost"):
		return
	var host = Engine.get_singleton("AgentHost")
	if host == null:
		return
	host.register_command("playtest_state", {"args": {}}, Callable(self, "_cmd_state"))


func _cmd_state(_args: Dictionary) -> Dictionary:
	return {
		"score": score,
		"bricks_left": bricks_left,
		"paddle_x": paddle.position.x,
		"ball_x": ball.position.x + BALL_RADIUS,
		"ball_y": ball.position.y + BALL_RADIUS,
		"state": game_state,
	}
