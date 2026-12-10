extends Node2D

## Repair / overdrive pickup. Bobs in place, then home in on the player when close.

var game
var kind: String = "repair"
var radius: float = 18.0
var life: float = 14.0
var phase: float = 0.0
var bob: float = 0.0

func _ready() -> void:
	phase = randf_range(0.0, TAU)
	queue_redraw()

func _process(delta: float) -> void:
	if game == null:
		return
	life -= delta
	bob += delta * 4.0
	if life <= 0.0:
		queue_free()
		return
	if game.player != null and position.distance_to(game.player.position) < 110.0:
		position = position.move_toward(game.player.position, 260.0 * delta)
	if game.player != null and position.distance_to(game.player.position) < radius + game.player.radius:
		if kind == "repair":
			game.player.heal(28.0)
			game.spawn_float_text(position, "+28 HULL", Color("#86efac"))
		else:
			game.player.overdrive = 6.0
			game.spawn_float_text(position, "OVERDRIVE", Color("#fde68a"))
		game.spawn_particles(position, Color("#86efac") if kind == "repair" else Color("#fde68a"), 12, 120.0)
		game._play_sfx("pickup")
		queue_free()
	queue_redraw()

func _draw() -> void:
	var color := Color("#86efac") if kind == "repair" else Color("#fde68a")
	var y := sin(bob) * 3.0
	draw_circle(Vector2(0, y), radius + 7.0, Color(color.r, color.g, color.b, 0.10))
	if kind == "repair":
		draw_rect(Rect2(-3.0, y - 10.0, 6.0, 20.0), color)
		draw_rect(Rect2(-10.0, y - 3.0, 20.0, 6.0), color)
	else:
		var pts := PackedVector2Array([
			Vector2(0, y - 12.0), Vector2(9.0, y), Vector2(0, y + 12.0), Vector2(-9.0, y),
		])
		draw_colored_polygon(pts, color)
	draw_arc(Vector2(0, y), radius + 2.0, 0.0, TAU, 20, Color(color.r, color.g, color.b, 0.45), 1.0)
