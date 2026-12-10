extends Node2D

## Enemy archetypes. One deterministic steering model, five silhouettes:
## chaser / spitter / brute / sentinel (mini-boss) / warden (final boss).

var game
var enemy_id: int = 0
var kind: String = "chaser"
var hp: float = 70.0
var max_hp: float = 190.0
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
var is_boss: bool = false
var phase_two: bool = false
var enraged: bool = false
var sprite: Sprite2D
var base_speed: float = 95.0

func _ready() -> void:
	_apply_kind()
	_setup_sprite()
	queue_redraw()

func _apply_kind() -> void:
	match kind:
		"spitter":
			max_hp = 250.0
			radius = 16.0
			base_speed = 74.0
			damage = 9.0
			points = 160
			body_color = Color("#c084fc")
			shoot_timer = randf_range(0.7, 1.4)
		"brute":
			max_hp = 900.0
			radius = 26.0
			base_speed = 58.0
			damage = 16.0
			points = 300
			body_color = Color("#fb923c")
		"sentinel":
			max_hp = 4500.0
			radius = 30.0
			base_speed = 52.0
			damage = 18.0
			points = 900
			body_color = Color("#facc15")
			shoot_timer = 1.2
			is_boss = true
		"warden":
			max_hp = 12000.0
			radius = 38.0
			base_speed = 44.0
			damage = 22.0
			points = 2000
			body_color = Color("#f43f5e")
			shoot_timer = 1.6
			is_boss = true
		_:
			max_hp = 190.0
			radius = 14.0
			base_speed = 98.0
			damage = 8.0
			points = 100
			body_color = Color("#fb7185")
	if game != null:
		max_hp *= game.enemy_hp_scale()
		damage *= game.enemy_damage_scale()
		base_speed *= game.enemy_speed_scale()
	hp = max_hp
	speed = base_speed
	strafe_dir = 1.0 if randf() > 0.5 else -1.0

func _setup_sprite() -> void:
	sprite = Sprite2D.new()
	sprite.name = "Body"
	sprite.texture = game.texture(kind) if game != null else null
	var texture_scale := 0.52
	match kind:
		"spitter":
			texture_scale = 0.62
		"brute":
			texture_scale = 0.92
		"sentinel":
			texture_scale = 0.88
		"warden":
			texture_scale = 1.06
	sprite.scale = Vector2(texture_scale, texture_scale)
	add_child(sprite)

func _physics_process(delta: float) -> void:
	if game == null or not game.is_playing() or dead:
		return
	var to_player: Vector2 = game.player.position - position
	var dist := to_player.length()
	var dir := to_player.normalized() if dist > 0.001 else Vector2.RIGHT
	var desired := dir

	if kind == "spitter":
		if dist > 255.0:
			desired = dir
		elif dist < 175.0:
			desired = -dir
		else:
			desired = dir.rotated(PI * 0.5 * strafe_dir)
		shoot_timer -= delta
		if shoot_timer <= 0.0 and dist < 470.0:
			shoot_timer = 1.65
			game.spawn_projectile(position + dir * 22.0, dir, damage, true, 320.0)
			game._play_sfx("shoot")
	elif kind == "sentinel":
		desired = dir if dist > 280.0 else (-dir if dist < 180.0 else dir.rotated(PI * 0.5 * strafe_dir))
		shoot_timer -= delta
		if shoot_timer <= 0.0:
			shoot_timer = 1.55 if enraged else 1.9
			var shots := 8 if enraged else 3
			var spread := 0.18 if shots > 3 else 0.22
			for i in range(shots):
				var angle := (TAU * float(i) / float(shots)) if shots > 3 else (float(i) - 1.0) * spread
				game.spawn_projectile(position, dir.rotated(angle), damage, true, 260.0)
			game.spawn_particles(position, body_color, 16, 180.0)
			game._play_sfx("hit")
	elif kind == "warden":
		desired = dir
		shoot_timer -= delta
		if shoot_timer <= 0.0:
			shoot_timer = 1.35 if phase_two else 2.1
			var shots := 12 if phase_two else 10
			for i in range(shots):
				var angle := TAU * float(i) / float(shots) + spin * 0.2
				game.spawn_projectile(position, Vector2(cos(angle), sin(angle)), damage, true, 245.0 + (40.0 if phase_two else 0.0))
			game.spawn_particles(position, Color("#fda4af"), 24, 220.0)
			game._play_sfx("hit")
	elif kind == "brute":
		desired = dir
		if dist < 330.0:
			desired = dir

	var separation := Vector2.ZERO
	for other in game.enemies.duplicate():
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
	if sprite != null:
		match kind:
			"chaser":
				sprite.rotation = desired.angle() + PI * 0.5
			"spitter":
				sprite.rotation = dir.angle() + PI * 0.5
			"brute":
				sprite.rotation = spin * 0.35
			"sentinel":
				sprite.rotation = spin * 0.55
			"warden":
				sprite.rotation = spin * 0.45
		sprite.modulate = Color.WHITE if hit_flash <= 0.0 else Color(1.8, 1.8, 1.8, 1.0)
	queue_redraw()

func take_damage(amount: float) -> bool:
	if dead:
		return false
	hp = maxf(0.0, hp - amount)
	hit_flash = 0.12
	game.spawn_particles(position, body_color, 5, 90.0)
	if is_boss and kind == "warden" and not phase_two and hp <= max_hp * 0.5:
		phase_two = true
		speed = base_speed * 1.2
		game.on_boss_phase(self)
		return true
	if kind == "sentinel" and not enraged and hp <= max_hp * 0.5:
		enraged = true
		shoot_timer = 0.1
		game.spawn_particles(position, Color("#fde047"), 26, 240.0)
		game._play_sfx("boss_phase")
	if hp <= 0.0:
		# on_enemy_killed() owns the dead flag: it awards score and then marks
		# the enemy dead. Setting dead here first made the callback return early.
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
		"boss": is_boss,
		"phase_two": phase_two,
		"enraged": enraged,
	}

func _draw() -> void:
	if shoot_timer < 0.28 and (kind == "sentinel" or kind == "warden" or kind == "spitter"):
		draw_arc(Vector2.ZERO, radius + 12.0, 0.0, TAU, 24, Color(body_color.r, body_color.g, body_color.b, 0.35), 2.0)
	if hp < max_hp and not is_boss:
		var w := radius * 2.0
		var y := -radius - 14.0
		draw_rect(Rect2(-w * 0.5, y, w, 3.0), Color(0.1, 0.05, 0.08, 0.8))
		draw_rect(Rect2(-w * 0.5, y, w * (hp / max_hp), 3.0), Color("#fda4af"))



