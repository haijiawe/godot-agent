extends Node2D
## 球后拖尾：保存最近若干位置，用柔光贴图叠加绘制。

const MAX_POINTS := 18

var _tex: Texture2D
var _points: Array[Vector2] = []


func _ready() -> void:
	_tex = load("res://breakout/art/trail.png")
	z_index = -1


func reset(pos: Vector2) -> void:
	_points.clear()
	_points.append(pos)
	queue_redraw()


func push(pos: Vector2) -> void:
	_points.append(pos)
	while _points.size() > MAX_POINTS:
		_points.pop_front()
	queue_redraw()


func _draw() -> void:
	if _tex == null or _points.size() < 2:
		return
	var n: int = _points.size()
	for i in n:
		var t: float = float(i + 1) / float(n)
		var size: float = 24.0 * lerp(0.28, 1.0, t)
		var alpha: float = 0.40 * pow(t, 1.7)
		var col := Color(0.60, 0.90, 1.0, alpha)
		var p: Vector2 = _points[i]
		draw_texture_rect(_tex, Rect2(p - Vector2(size, size) * 0.5, Vector2(size, size)), false, col)
