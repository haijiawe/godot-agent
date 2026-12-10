extends Node2D
## 球的拖尾：记录最近位置，用带发光的贴图逐点淡出

const LIFE := 0.28
const TEX_SIZE := 22.0

var _points: Array[Dictionary] = []
var running := true


func push(point: Vector2) -> void:
	if not running:
		return
	_points.append({"p": point, "age": 0.0})
	if _points.size() > 48:
		_points.pop_front()


func clear_trail() -> void:
	_points.clear()
	queue_redraw()


func _process(delta: float) -> void:
	if _points.is_empty():
		return
	var alive: Array[Dictionary] = []
	for item in _points:
		item["age"] = float(item["age"]) + delta
		if float(item["age"]) < LIFE:
			alive.append(item)
	_points = alive
	queue_redraw()


func _draw() -> void:
	var t := BreakoutArt.tex("ball_trail.png")
	if t == null:
		return
	for i in _points.size():
		var item := _points[i]
		var k := 1.0 - float(item["age"]) / LIFE
		var f := k * (0.35 + 0.65 * float(i) / maxf(1.0, float(_points.size() - 1)))
		var s := TEX_SIZE * (0.35 + 0.65 * f)
		var pos: Vector2 = item["p"]
		draw_texture_rect(t, Rect2(pos - Vector2(s, s) * 0.5, Vector2(s, s)), false,
				Color(0.75, 0.97, 1.0, 0.30 * f))
