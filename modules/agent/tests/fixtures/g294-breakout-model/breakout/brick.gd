extends Sprite2D
## 砖块：保存行号与存活状态，被击中时闪白并淡出。

const TEXTURES: Array[Texture2D] = [
	preload("res://breakout/art/brick_0.png"),
	preload("res://breakout/art/brick_1.png"),
	preload("res://breakout/art/brick_2.png"),
	preload("res://breakout/art/brick_3.png"),
]

const SIZE := Vector2(120.0, 24.0)

var row: int = 0
var alive: bool = true


func setup(p_row: int, p_texture_index: int) -> void:
	row = p_row
	centered = true
	texture = TEXTURES[clampi(p_texture_index, 0, TEXTURES.size() - 1)]
	alive = true
	visible = true
	modulate = Color.WHITE
	scale = Vector2.ONE


## 砖块的轴对齐包围盒（局部坐标）。
func bounds() -> Rect2:
	return Rect2(position - SIZE * 0.5, SIZE)


## 被球击中：播放碎裂动画并标记死亡。
func smash() -> void:
	if not alive:
		return
	alive = false
	var tween := create_tween()
	tween.tween_property(self, "modulate", Color(2.4, 2.4, 2.4, 1.0), 0.05)
	tween.parallel().tween_property(self, "scale", Vector2(1.3, 1.8), 0.09)
	tween.tween_property(self, "modulate", Color(1.0, 1.0, 1.0, 0.0), 0.14)
	tween.parallel().tween_property(self, "scale", Vector2(0.55, 0.55), 0.14)
	tween.tween_callback(_finish_smash)


func _finish_smash() -> void:
	visible = false
	modulate = Color.WHITE
	scale = Vector2.ONE


## 重开时复位。
func restore() -> void:
	alive = true
	visible = true
	modulate = Color.WHITE
	scale = Vector2.ONE
