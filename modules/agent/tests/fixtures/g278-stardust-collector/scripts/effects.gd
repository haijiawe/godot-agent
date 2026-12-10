extends Node2D
## Lightweight code-drawn sparks, trails and collect rings. No textures, no
## particle material, so the effect layer stays readable in a small fixture.

var particles: Array[Dictionary] = []
var rings: Array[Dictionary] = []
var rng := RandomNumberGenerator.new()


func _ready() -> void:
	z_index = 20
	rng.randomize()


func burst(pos: Vector2, color: Color, count: int = 18, power: float = 1.0) -> void:
	for i in count:
		var angle := rng.randf_range(0.0, TAU)
		var speed := rng.randf_range(50.0, 190.0) * power
		var life := rng.randf_range(0.45, 0.95)
		particles.append({
			"pos": pos,
			"vel": Vector2(cos(angle), sin(angle)) * speed,
			"life": life,
			"max_life": life,
			"radius": rng.randf_range(1.6, 3.8),
			"color": color,
		})
	rings.append({
		"pos": pos,
		"life": 0.55,
		"max_life": 0.55,
		"radius": 9.0,
		"color": color,
	})


func trail(pos: Vector2, color: Color) -> void:
	var life := rng.randf_range(0.18, 0.34)
	particles.append({
		"pos": pos + Vector2(rng.randf_range(-4.0, 4.0), rng.randf_range(-2.0, 6.0)),
		"vel": Vector2(rng.randf_range(-10.0, 10.0), rng.randf_range(22.0, 48.0)),
		"life": life,
		"max_life": life,
		"radius": rng.randf_range(1.2, 2.6),
		"color": color,
	})


func _process(delta: float) -> void:
	var next_particles: Array[Dictionary] = []
	for p in particles:
		var life: float = float(p["life"]) - delta
		if life > 0.0:
			p["life"] = life
			p["pos"] = Vector2(p["pos"]) + Vector2(p["vel"]) * delta
			p["vel"] = Vector2(p["vel"]) * 0.955
			p["radius"] = float(p["radius"]) * 0.985
			next_particles.append(p)
	particles = next_particles

	var next_rings: Array[Dictionary] = []
	for r in rings:
		var life: float = float(r["life"]) - delta
		if life > 0.0:
			r["life"] = life
			next_rings.append(r)
	rings = next_rings
	queue_redraw()


func _draw() -> void:
	for p in particles:
		var alpha := clampf(float(p["life"]) / float(p["max_life"]), 0.0, 1.0)
		var color: Color = p["color"]
		var pos: Vector2 = p["pos"]
		var radius: float = p["radius"]
		draw_circle(pos, radius * 3.0, Color(color.r, color.g, color.b, alpha * 0.08))
		draw_circle(pos, radius * 1.7, Color(color.r, color.g, color.b, alpha * 0.22))
		draw_circle(pos, radius, Color(color.r, color.g, color.b, alpha))

	for r in rings:
		var alpha := clampf(float(r["life"]) / float(r["max_life"]), 0.0, 1.0)
		var color: Color = r["color"]
		var pos: Vector2 = r["pos"]
		var radius: float = float(r["radius"]) + (1.0 - alpha) * 52.0
		draw_arc(pos, radius, 0.0, TAU, 48, Color(color.r, color.g, color.b, alpha * 0.7), 2.2, true)
