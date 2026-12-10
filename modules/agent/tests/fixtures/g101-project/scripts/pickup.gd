extends Node2D

## Repair / overdrive pickup. Sprite bobs, then homes in when the player is close.

var game
var kind: String = "repair"
var radius: float = 20.0
var life: float = 18.0
var phase: float = 0.0
var bob: float = 0.0
var sprite: Sprite2D

func _ready() -> void:
	phase = randf_range(0.0, TAU)
	z_index = 2
	sprite = Sprite2D.new()
	sprite.name = "Body"
	sprite.texture = game.texture("pickup_" + kind) if game != null else null
	sprite.scale = Vector2(0.82, 0.82)
	add_child(sprite)
	queue_redraw()

func _process(delta: float) -> void:
	if game == null:
		return
	life -= delta
	bob += delta * 4.0
	if life <= 0.0:
		queue_free()
		return
	if sprite != null:
		sprite.position.y = sin(bob) * 3.0
	if game.player != null and position.distance_to(game.player.position) < 120.0:
		position = position.move_toward(game.player.position, 280.0 * delta)
	if game.player != null and position.distance_to(game.player.position) < radius + game.player.radius:
		if kind == "repair":
			game.player.heal(55.0)
			game.spawn_float_text(position, "+35 HULL", Color("#86efac"))
		else:
			game.player.overdrive = 7.0
			game.spawn_float_text(position, "OVERDRIVE", Color("#fde68a"))
		game.spawn_particles(position, Color("#86efac") if kind == "repair" else Color("#fde68a"), 12, 120.0)
		game._play_sfx("pickup")
		queue_free()
	queue_redraw()

func _draw() -> void:
	var color := Color("#86efac") if kind == "repair" else Color("#fde68a")
	draw_circle(Vector2(0, sin(bob) * 3.0), radius + 8.0, Color(color.r, color.g, color.b, 0.10))
	draw_arc(Vector2(0, sin(bob) * 3.0), radius + 2.0, 0.0, TAU, 20, Color(color.r, color.g, color.b, 0.45), 1.0)


