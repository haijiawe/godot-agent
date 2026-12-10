extends Node2D

## Enemy archetypes. All four share one deterministic steering model:
## seek/keep-distance, separation, contact damage, and telegraphed shots.

var game
var enemy_id: int = 0
var kind: String = "chaser"
var hp: float = 70.0
var max_hp: float = 70.0
var radius: float = 14.0
var speed: float = 95.0
var damage: float = 8.0
var points: int = 100
var body_color: Color = Color("#fb7185")
var shoot_timer: float = 0.0
var contact_timer: float = 0.0
var hit_flash: float = 0.0
var dead: bool = false
var strafe_dir: float = 1.0
var spin: float = 0.0

func _ready() -> void:
	_apply_kind()
	queue_redraw()

func _apply_kind() -> void:
	match kind:
		"spitter":
			max_hp = 90.0
			radius = 16.0
			speed = 72.0
			damage = 8.0
			points = 160
			body_color = Color("#c084fc")
			shoot_timer = randf_range(0.7, 1.4)
		"brute":
			max_hp = 230.0
			radius = 26.0
			speed = 55.0
			damage = 16.0
			points = 300
			body_color = Color("#fb923c")
		"warden":
			max_hp = 1600.0
			radius = 38.0
			speed = 42.0
			damage = 20.0
			points = 1000
			body_color = Color("#f43f5e")
			shoot_timer = 1.4
		_:
			max_hp = 70.0
			radius = 14.0
			speed = 96.0
			damage = 8.0
			points = 100
			body_color = Color("#fb7185")
	hp = max_hp
	strafe_dir = 1.0 if randf() > 0.5 else -1.0

func _physics_process(delta: float) -> void:
	if game == null or not game.is_playing() or dead:
		return
	var to_player: Vector2 = game.player.position - position
	var dist := to_player.length()
	var dir := to_player.normalized() if dist > 0.001 else Vector2.RIGHT
	var desired := dir

	if kind == "spitter":
		if dist > 245.0:
			desired = dir
		elif dist < 175.0:
			desired = -dir
		else:
			desired = dir.rotated(PI * 0.5 * strafe_dir)
		shoot_timer -= delta
		if shoot_timer <= 0.0 and dist < 430.0:
			shoot_timer = 1.7
			game.spawn_projectile(position + dir * 22.0, dir, 12.0, true, 300.0)
			game._play_sfx("shoot")
	elif kind == "warden":
		desired = dir
		shoot_timer -= delta
		if shoot_timer <= 0.0:
			shoot_timer = 2.2
			for i in range(10):
				var angle := TAU * float(i) / 10.0
				game.spawn_projectile(position, Vector2(cos(angle), sin(angle)), 12.0, true, 235.0)
			game.spawn_particles(position, Color("#fda4af"), 24, 200.0)
			game._play_sfx("hit")
	elif kind == "brute":
		desired = dir
		if dist < 320.0 and hit_flash <= 0.0:
			desired = dir

	var separation := Vector2.ZERO
	for other in game.enemies:
		if other == self or not is_instance_valid(other) or other.dead:
			continue
		var away: Vector2 = position - other.position
		var d := away.length()
		if d > 0.001 and d < radius + other.radius + 10.0:
			separation += away.normalized() * (1.0 - d / (radius + other.radius + 10.0))
	desired = (desired + separation * 1.4).normalized()

	position += desired * speed * delta
	position.x = clampf(position.x, game.ARENA.position.x + radius, game.ARENA.end.x - radius)
	position.y = clampf(position.y, game.ARENA.position.y + radius, game.ARENA.end.y - radius)

	if dist < radius + game.player.radius and contact_timer <= 0.0:
		if game.player.take_damage(damage):
			contact_timer = 0.55
	contact_timer = maxf(0.0, contact_timer - delta)
	hit_flash = maxf(0.0, hit_flash - delta)
	spin += delta * (2.4 if kind == "warden" else 1.1)
	queue_redraw()

func take_damage(amount: float) -> bool:
	if dead:
		return false
	hp = maxf(0.0, hp - amount)
	hit_flash = 0.12
	game.spawn_particles(position, body_color, 5, 90.0)
	if hp <= 0.0:
		# on_enemy_killed() owns the dead flag: it awards score and then marks
		# the enemy dead. Setting dead here first made the callback return early
		# and silently dropped every kill's score.
		game.on_enemy_killed(self)
	return true

func get_state() -> Dictionary:
	return {
		"id": enemy_id,
		"kind": kind,
		"hp": hp,
		"max_hp": max_hp,
		"pos": [position.x, position.y],
		"radius": radius,
		"points": points,
	}

func _draw() -> void:
	var color := Color("#ffffff") if hit_flash > 0.0 else body_color
	draw_circle(Vector2.ZERO, radius + 7.0, Color(color.r, color.g, color.b, 0.08))
	match kind:
		"chaser":
			var pts := PackedVector2Array([
				Vector2(0, -radius), Vector2(radius, 0),
				Vector2(0, radius), Vector2(-radius, 0),
			])
			draw_colored_polygon(pts, color)
		"spitter":
			var tri := PackedVector2Array([
				Vector2(0, -radius * 1.2), Vector2(radius, radius * 0.8),
				Vector2(-radius, radius * 0.8),
			])
			draw_colored_polygon(tri, color)
			draw_circle(Vector2(0, -2), 4.0, Color("#1b0b2e"))
		"brute":
			_draw_ngon(6, radius, color, spin * 0.35)
			draw_circle(Vector2.ZERO, radius * 0.42, Color("#3b1606"))
		"warden":
			_draw_ngon(8, radius, color, spin * 0.5)
			_draw_ngon(8, radius * 0.55, Color("#1b0710"), -spin * 0.8)
			draw_arc(Vector2.ZERO, radius + 12.0, spin, spin + PI * 1.4, 24, Color(1.0, 0.55, 0.65, 0.7), 2.0)
	if hp < max_hp:
		var w := radius * 2.0
		var y := -radius - 12.0
		draw_rect(Rect2(-w * 0.5, y, w, 3.0), Color(0.1, 0.05, 0.08, 0.8))
		draw_rect(Rect2(-w * 0.5, y, w * (hp / max_hp), 3.0), Color("#fda4af"))

func _draw_ngon(sides: int, r: float, color: Color, rotation_value: float) -> void:
	var pts := PackedVector2Array()
	for i in range(sides):
		var angle := rotation_value + TAU * float(i) / float(sides) - PI * 0.5
		pts.append(Vector2(cos(angle), sin(angle)) * r)
	draw_colored_polygon(pts, color)
