extends Node
## 生成球、挡板、粒子等贴图（径向渐变/胶囊，Image API 精确控制 alpha）。

const ART := "res://breakout/art"


func run() -> String:
	DirAccess.make_dir_recursive_absolute(ProjectSettings.globalize_path(ART))
	_ball("ball.png")
	_paddle("paddle.png")
	_spark("spark.png")
	_trail("trail.png")
	_glow("glow.png")
	return "ok"


func _blend(img: Image, x: int, y: int, c: Color) -> void:
	var a := c.a
	if a <= 0.0005:
		return
	if x < 0 or y < 0 or x >= img.get_width() or y >= img.get_height():
		return
	var d := img.get_pixel(x, y)
	var na := a + d.a * (1.0 - a)
	if na <= 0.0005:
		img.set_pixel(x, y, Color(0, 0, 0, 0))
		return
	var inv := d.a * (1.0 - a)
	img.set_pixel(x, y, Color(
		(c.r * a + d.r * inv) / na,
		(c.g * a + d.g * inv) / na,
		(c.b * a + d.b * inv) / na,
		na))


## 球：外发光 + 白色核心（半径 6px）+ 高光
func _ball(file: String) -> void:
	var s := 64
	var c := 32.0
	var img := Image.create(s, s, false, Image.FORMAT_RGBA8)
	img.fill(Color(0, 0, 0, 0))
	var core := 6.0
	for y in s:
		for x in s:
			var d := Vector2(x + 0.5 - c, y + 0.5 - c).length()
			var col := Color(0, 0, 0, 0)
			# 外发光
			if d > core - 1.5:
				var g := clampf(1.0 - (d - core) / 14.0, 0.0, 1.0)
				g = pow(g, 2.3) * 0.75
				col = Color(0.42, 0.80, 1.0, g)
			# 核心
			var cov := clampf(core + 0.5 - d, 0.0, 1.0)
			if cov > 0.002:
				var t := clampf(d / core, 0.0, 1.0)
				var base := Color(0.93, 0.99, 1.0, 1.0).lerp(Color(0.35, 0.72, 1.0, 1.0), t * t)
				base.a = cov
				_blend(img, x, y, base)
			elif col.a > 0.002:
				_blend(img, x, y, col)
	# 高光点
	for y in s:
		for x in s:
			var d := Vector2(x + 0.5 - (c - 2.0), y + 0.5 - (c - 2.2)).length()
			var a := clampf(1.0 - d / 2.4, 0.0, 1.0) * 0.85
			if a > 0.004:
				_blend(img, x, y, Color(1, 1, 1, a))
	img.save_png(ProjectSettings.globalize_path(ART + "/" + file))


## 挡板：96x14 圆角胶囊，青白渐变，顶部亮边，底部暖色描边
func _paddle(file: String) -> void:
	var w := 96
	var h := 14
	var hw := 48.0
	var hh := 7.0
	var rad := 7.0
	var img := Image.create(w, h, false, Image.FORMAT_RGBA8)
	img.fill(Color(0, 0, 0, 0))

	var sd := func(px: float, py: float, r: float) -> float:
		var q := Vector2(absf(px - hw) - hw + r, absf(py - hh) - hh + r)
		return Vector2(maxf(q.x, 0.0), maxf(q.y, 0.0)).length() + minf(maxf(q.x, q.y), 0.0) - r

	for y in h:
		for x in w:
			var d: float = sd.call(x + 0.5, y + 0.5, rad)
			var cov := clampf(0.5 - d, 0.0, 1.0)
			if cov <= 0.002:
				continue
			var t := clampf((y + 0.5) / float(h), 0.0, 1.0)
			var col := Color(0.72, 0.97, 1.0, 1.0).lerp(Color(0.10, 0.48, 0.85, 1.0), pow(t, 0.75))
			col = col.lerp(Color(0.55, 0.85, 1.0, 1.0), (1.0 - absf(t - 0.34) / 0.34) * 0.35)
			col.a = cov
			_blend(img, x, y, col)

	# 顶部亮边
	for y in h:
		for x in w:
			var d: float = sd.call(x + 0.5, y + 0.5, rad)
			var outer := clampf(0.5 - d, 0.0, 1.0)
			var inner := clampf(0.5 - (d + 1.7), 0.0, 1.0)
			var band := outer - inner
			if band > 0.002:
				var glow := clampf(1.0 - (y + 0.5) / 9.0, 0.0, 1.0)
				var col := Color(0.62, 0.95, 1.0, 1.0).lerp(Color(1, 1, 1, 1), glow)
				col.a = band * 0.95
				_blend(img, x, y, col)

	# 高光横条
	for y in h:
		for x in w:
			var d: float = sd.call(x + 0.5, y + 0.5, rad)
			if d > -1.0:
				continue
			var a := clampf(1.0 - absf((y + 0.5) - 3.2) / 1.6, 0.0, 1.0)
			var edge := clampf(1.0 - absf((x + 0.5) - hw) / (hw - 2.0), 0.0, 1.0)
			a = a * 0.42 * pow(edge, 0.35)
			if a > 0.004:
				_blend(img, x, y, Color(1, 1, 1, a))

	img.save_png(ProjectSettings.globalize_path(ART + "/" + file))


## 碎砖粒子：14x14 圆角小方块带高光（白色，靠 modulate 上色）
func _spark(file: String) -> void:
	var s := 14
	var img := Image.create(s, s, false, Image.FORMAT_RGBA8)
	img.fill(Color(0, 0, 0, 0))
	for y in s:
		for x in s:
			var q := Vector2(absf(x + 0.5 - 7.0) - 4.6, absf(y + 0.5 - 7.0) - 4.6)
			var d := Vector2(maxf(q.x, 0.0), maxf(q.y, 0.0)).length() + minf(maxf(q.x, q.y), 0.0) - 2.0
			var cov := clampf(0.5 - d, 0.0, 1.0)
			if cov <= 0.002:
				continue
			var t := clampf((y + 0.5) / float(s), 0.0, 1.0)
			var col := Color(1, 1, 1, 1).lerp(Color(0.78, 0.86, 1.0, 1.0), t)
			col.a = cov
			_blend(img, x, y, col)
	img.save_png(ProjectSettings.globalize_path(ART + "/" + file))


## 拖尾小光点：32x32 柔和径向
func _trail(file: String) -> void:
	var s := 32
	var c := 16.0
	var img := Image.create(s, s, false, Image.FORMAT_RGBA8)
	img.fill(Color(0, 0, 0, 0))
	for y in s:
		for x in s:
			var d := Vector2(x + 0.5 - c, y + 0.5 - c).length()
			var a := clampf(1.0 - d / 15.0, 0.0, 1.0)
			a = pow(a, 2.0)
			if a > 0.003:
				img.set_pixel(x, y, Color(0.65, 0.92, 1.0, a))
	img.save_png(ProjectSettings.globalize_path(ART + "/" + file))


## 通用柔光（命中闪光）
func _glow(file: String) -> void:
	var s := 64
	var c := 32.0
	var img := Image.create(s, s, false, Image.FORMAT_RGBA8)
	img.fill(Color(0, 0, 0, 0))
	for y in s:
		for x in s:
			var d := Vector2(x + 0.5 - c, y + 0.5 - c).length()
			var a := clampf(1.0 - d / 31.0, 0.0, 1.0)
			a = pow(a, 2.6)
			if a > 0.003:
				img.set_pixel(x, y, Color(1, 1, 1, a))
	img.save_png(ProjectSettings.globalize_path(ART + "/" + file))
