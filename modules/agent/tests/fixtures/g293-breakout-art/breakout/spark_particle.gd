extends Node2D
## 砖块碎裂的小方块粒子

var velocity := Vector2.ZERO
var gravity := 1250.0
var life := 0.0
var max_life := 0.7
var spin := 0.0
var size := 5.0
var tint := Color.WHITE
var tex: Texture2D = null


func setup(start: Vector2, vel: Vector2, color: Color, px_size: float, lifetime: float) -> void:
	position = start
	velocity = vel
	tint = color
	size = px_size
	max_life = lifetime
	life = 0.0
	spin = randf_range(-10.0, 10.0)
	rotation = randf_range(0.0, TAU)


func _process(delta: float) -> void:
	life += delta
	if life >= max_life:
		queue_free()
		return
	velocity.y += gravity * delta
	velocity *= 1.0 - 1.6 * delta
	position += velocity * delta
	rotation += spin * delta
	queue_redraw()


func _draw() -> void:
	if tex == null:
		tex = BreakoutArt.tex("spark.png")
	var k := 1.0 - life / max_life
	var c := tint
	c.a = k
	var s := size * (0.4 + 0.6 * k)
	if tex != null:
		draw_texture_rect(tex, Rect2(-s * 0.5, -s * 0.5, s, s), false, c)
	else:
		draw_rect(Rect2(-s * 0.5, -s * 0.5, s, s), c)
