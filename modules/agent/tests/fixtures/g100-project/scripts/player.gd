extends Node2D

## Player controller: movement, auto-aim fire, dash with i-frames, damage.

var game
var hp: float = 100.0
var max_hp: float = 100.0
var radius: float = 16.0
var speed: float = 280.0
var vel: Vector2 = Vector2.ZERO
var velocity: Vector2 = Vector2.ZERO
var aim_dir: Vector2 = Vector2.RIGHT
var fire_timer: float = 0.0
var fire_rate: float = 0.22
var damage: float = 26.0
var dash_time: float = 0.0
var dash_cooldown: float = 0.0
var invuln: float = 0.0
var overdrive: float = 0.0
var dash_latch: bool = false
var dash_dir: Vector2 = Vector2.RIGHT
var trail: Array = []
var muzzle_flash: float = 0.0
var hit_flash: float = 0.0
var trail_timer: float = 0.0

func reset_state(pos: Vector2) -> void:
	position = pos
	hp = max_hp
	vel = Vector2.ZERO
	velocity = Vector2.ZERO
	aim_dir = Vector2.RIGHT
	fire_timer = 0.0
	dash_time = 0.0
	dash_cooldown = 0.0
	invuln = 0.0
	overdrive = 0.0
	dash_latch = false
	trail.clear()
	muzzle_flash = 0.0
	hit_flash = 0.0

func _physics_process(delta: float) -> void:
	if game == null or not game.is_playing():
		return
	var input := Vector2(
		Input.get_action_strength("g100_right") - Input.get_action_strength("g100_left"),
		Input.get_action_strength("g100_down") - Input.get_action_strength("g100_up")
	)
	if input.length() > 1.0:
		input = input.normalized()
	velocity = input * speed

	var target = game.get_nearest_enemy(position, 520.0)
	if target != null:
		aim_dir = (target.position - position).normalized()
	elif input.length() > 0.1:
		aim_dir = input.normalized()

	fire_timer -= delta
	if target != null and fire_timer <= 0.0:
		fire_timer = fire_rate * (0.45 if overdrive > 0.0 else 1.0)
		game.spawn_projectile(position + aim_dir * 20.0, aim_dir, damage, false, 780.0)
		game.spawn_particles(position + aim_dir * 24.0, Color("#fde68a"), 3, 80.0)
		game._play_sfx("shoot")
		muzzle_flash = 0.06

	var pressed := Input.is_action_pressed("g100_dash")
	if pressed and not dash_latch and dash_cooldown <= 0.0:
		dash_time = 0.16
		dash_cooldown = 1.15
		invuln = maxf(invuln, 0.28)
		dash_dir = input.normalized() if input.length() > 0.1 else aim_dir
		game._play_sfx("dash")
		game.spawn_particles(position, Color("#67e8f9"), 12, 170.0)
	dash_latch = pressed

	if dash_time > 0.0:
		dash_time -= delta
		position += dash_dir * 780.0 * delta
		trail_timer -= delta
		if trail_timer <= 0.0:
			trail_timer = 0.025
			trail.append({"pos": position, "life": 0.22})
	else:
		position += velocity * delta

	position.x = clampf(position.x, game.ARENA.position.x + radius, game.ARENA.end.x - radius)
	position.y = clampf(position.y, game.ARENA.position.y + radius, game.ARENA.end.y - radius)

	dash_cooldown = maxf(0.0, dash_cooldown - delta)
	invuln = maxf(0.0, invuln - delta)
	overdrive = maxf(0.0, overdrive - delta)
	muzzle_flash = maxf(0.0, muzzle_flash - delta)
	hit_flash = maxf(0.0, hit_flash - delta)

	var live_trail: Array = []
	for mark in trail:
		mark["life"] = float(mark["life"]) - delta
		if mark["life"] > 0.0:
			live_trail.append(mark)
	trail = live_trail
	queue_redraw()

func take_damage(amount: float, force: bool = false) -> bool:
	if not force and invuln > 0.0:
		return false
	if not force and game != null and not game.is_playing():
		return false
	hp = maxf(0.0, hp - amount)
	invuln = 0.72
	hit_flash = 0.18
	if game != null:
		game.on_player_damaged(amount)
		if hp <= 0.0:
			game.on_player_died()
	return true

func heal(amount: float) -> void:
	hp = minf(max_hp, hp + amount)

func get_state() -> Dictionary:
	return {
		"hp": hp,
		"max_hp": max_hp,
		"pos": [position.x, position.y],
		"velocity": [velocity.x, velocity.y],
		"dash_cooldown": dash_cooldown,
		"dash_active": dash_time > 0.0,
		"invulnerable": invuln > 0.0,
		"overdrive": overdrive,
	}

func _draw() -> void:
	for mark in trail:
		var alpha: float = clampf(float(mark["life"]) / 0.22, 0.0, 1.0)
		draw_circle(mark["pos"] - position, 11.0 * alpha, Color(0.20, 0.85, 1.0, alpha * 0.20))
	draw_circle(Vector2.ZERO, radius + 11.0, Color(0.16, 0.82, 1.0, 0.07))
	draw_arc(Vector2.ZERO, radius + 7.0, 0.0, TAU, 28, Color(0.35, 0.92, 1.0, 0.45), 1.5)
	var forward := aim_dir.normalized()
	var side := Vector2(-forward.y, forward.x)
	var points := PackedVector2Array([
		forward * 22.0,
		-forward * 11.0 + side * 13.0,
		-forward * 6.0,
		-forward * 11.0 - side * 13.0,
	])
	var body := Color("#67e8f9") if hit_flash <= 0.0 else Color("#ffffff")
	draw_colored_polygon(points, body)
	draw_circle(Vector2.ZERO, 5.0, Color("#04131d"))
	if muzzle_flash > 0.0:
		draw_circle(forward * 25.0, 7.0, Color(1.0, 0.92, 0.45, 0.85))
	if invuln > 0.0:
		draw_arc(Vector2.ZERO, radius + 3.0, 0.0, TAU, 30, Color(0.75, 0.95, 1.0, 0.75), 2.0)
