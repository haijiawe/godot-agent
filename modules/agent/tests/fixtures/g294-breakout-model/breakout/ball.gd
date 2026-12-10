extends Node2D
## 球：位置由 main 驱动，自身负责贴图、光晕与拖尾表现。

const RADIUS: float = 6.0

var velocity: Vector2 = Vector2.ZERO

var _sprite: Sprite2D
var _glow: Sprite2D
var _trail: Line2D
var _points: PackedVector2Array = PackedVector2Array()


func _ready() -> void:
	z_index = 4

	_glow = Sprite2D.new()
	_glow.name = "Glow"
	_glow.texture = preload("res://breakout/art/ball.png")
	_glow.modulate = Color(0.55, 0.82, 1.0, 0.35)
	_glow.scale = Vector2(2.6, 2.6)
	add_child(_glow)

	_trail = Line2D.new()
	_trail.name = "Trail"
	_trail.width = 5.0
	_trail.default_color = Color(0.55, 0.85, 1.0, 0.32)
	_trail.joint_mode = Line2D.LINE_JOINT_ROUND
	_trail.begin_cap_mode = Line2D.LINE_CAP_ROUND
	_trail.end_cap_mode = Line2D.LINE_CAP_ROUND
	_trail.z_index = -1
	add_child(_trail)

	_sprite = Sprite2D.new()
	_sprite.name = "Core"
	_sprite.texture = preload("res://breakout/art/ball.png")
	add_child(_sprite)


## 记录一次轨迹采样（世界坐标转成相对本节点的局部坐标）。
func push_trail(limit: int = 12) -> void:
	_points.push_front(global_position)
	while _points.size() > limit:
		_points.remove_at(_points.size() - 1)
	var local: PackedVector2Array = PackedVector2Array()
	for p in _points:
		local.append(p - global_position)
	_trail.points = local


func clear_trail() -> void:
	_points.clear()
	_trail.clear_points()
