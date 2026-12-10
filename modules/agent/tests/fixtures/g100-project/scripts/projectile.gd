extends Node2D

## Lightweight projectile. Collision is a distance check against the opposite
## team; the game keeps no physics bodies for bullets, which keeps 60 fps cheap.

var game
var direction: Vector2 = Vector2.RIGHT
var speed: float = 760.0
var damage: float = 26.0
var hostile: bool = false
var radius: float = 6.0
var life: float = 1.8
var color: Color = Color("#fde68a")

func _ready() -> void:
	color = Color("#f87171") if hostile else Color("#fde68a")
	z_index = 4
	queue_redraw()

func _physics_process(delta: float) -> void:
	if game == null:
		return
	life -= delta
	if life <= 0.0:
		queue_free()
		return
	var previous := position
	position += direction * speed * delta
	if not game.ARENA.grow(30.0).has_point(position):
		queue_free()
		return
	if hostile:
		if game.player != null and _segment_hits(previous, position, game.player.position, radius + game.player.radius):
			game.player.take_damage(damage)
			game.spawn_particles(position, color, 6, 100.0)
			queue_free()
	else:
		for enemy in game.enemies:
			if not is_instance_valid(enemy) or enemy.dead:
				continue
			if _segment_hits(previous, position, enemy.position, radius + enemy.radius):
				enemy.take_damage(damage)
				game.spawn_particles(position, color, 4, 80.0)
				queue_free()
				return

func _segment_hits(from: Vector2, to: Vector2, center: Vector2, hit_radius: float) -> bool:
	var segment := to - from
	var length_sq := segment.length_squared()
	if length_sq <= 0.0001:
		return from.distance_to(center) <= hit_radius
	var t := clampf((center - from).dot(segment) / length_sq, 0.0, 1.0)
	return from.lerp(to, t).distance_to(center) <= hit_radius

func _draw() -> void:
	var tail := -direction.normalized() * 12.0
	draw_line(tail, direction.normalized() * 4.0, Color(color.r, color.g, color.b, 0.25), 6.0)
	draw_line(tail, direction.normalized() * 4.0, color, 2.5)
	draw_circle(Vector2.ZERO, radius, color)
	draw_circle(Vector2.ZERO, radius * 0.45, Color("#ffffff"))
