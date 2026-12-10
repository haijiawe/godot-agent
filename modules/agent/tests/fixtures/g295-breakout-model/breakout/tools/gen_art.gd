extends Node
## 美术生成工具：用 Image API 画出带圆角/渐变/描边/高光的砖块贴图，以及星空星云图层。
## 仅作为离线生成器使用，运行时不需要。

const ART := "res://breakout/art"


func run() -> String:
	DirAccess.make_dir_recursive_absolute(ProjectSettings.globalize_path(ART))
	var report: Array[String] = []

	# 四行四种色系：青 / 紫 / 粉 / 琥珀
	var palettes := [
		["brick_0.png", Color("9df8ff"), Color("0b6f93"), Color("d9ffff")],
		["brick_1.png", Color("c9a4ff"), Color("43229c"), Color("e8d6ff")],
		["brick_2.png", Color("ff9fd4"), Color("8e1a63"), Color("ffd9ec")],
		["brick_3.png", Color("ffd489"), Color("b8540f"), Color("fff0c9")],
	]
	for p in palettes:
		_brick(String(p[0]), p[1], p[2], p[3])
		report.append(String(p[0]))

	_stars("bg_space.png")
	report.append("bg_space.png")
	return "generated: " + ", ".join(report)


func _sd_rbox(p: Vector2, b: Vector2, r: float) -> float:
	var q := Vector2(absf(p.x) - b.x + r, absf(p.y) - b.y + r)
	return Vector2(maxf(q.x, 0.0), maxf(q.y, 0.0)).length() + minf(maxf(q.x, q.y), 0.0) - r


func _blend(img: Image, x: int, y: int, c: Color) -> void:
	var a := c.a
	if a <= 0.0005:
		return
	var d := img.get_pixel(x, y)
	var na := a + d.a * (1.0 - a)
	if na <= 0.0005:
		img.set_pixel(x, y, Color(0, 0, 0, 0))
		return
	var inv := d.a * (1.0 - a)
	var rgb := Vector3(
		(c.r * a + d.r * inv) / na,
		(c.g * a + d.g * inv) / na,
		(c.b * a + d.b * inv) / na
	)
	img.set_pixel(x, y, Color(rgb.x, rgb.y, rgb.z, na))


func _brick(file: String, top: Color, bottom: Color, rim: Color) -> void:
	var w := 120
	var h := 24
	var hw := 60.0
	var hh := 12.0
	var rad := 6.5
	var img := Image.create(w, h, false, Image.FORMAT_RGBA8)
	img.fill(Color(0, 0, 0, 0))

	for y in h:
		for x in w:
			var p := Vector2(x + 0.5 - hw, y + 0.5 - hh)
			var d := _sd_rbox(p, Vector2(hw, hh), rad)
			var cov := clampf(0.5 - d, 0.0, 1.0)
			if cov <= 0.002:
				continue
			var gy := y + 0.5
			var t := clampf(gy / float(h), 0.0, 1.0)
			var col := top.lerp(bottom, pow(t, 0.8))
			# 顶部高光带
			if gy < 8.0:
				var g := (1.0 - gy / 8.0) * 0.5
				col = col.lerp(Color(1, 1, 1, 1), g * g)
			# 底部暗部
			if gy > h - 7.0:
				var s := (gy - (h - 7.0)) / 7.0 * 0.42
				col = col.lerp(Color(0.02, 0.02, 0.06, 1), s)
			# 中间一道亮带（看起来像有厚度的砖）
			var band := absf(gy - 11.5)
			if band < 1.6:
				col = col.lerp(Color(1, 1, 1, 1), (1.0 - band / 1.6) * 0.16)
			col.a = cov
			img.set_pixel(x, y, col)

	# 描边
	for y in h:
		for x in w:
			var p := Vector2(x + 0.5 - hw, y + 0.5 - hh)
			var d := _sd_rbox(p, Vector2(hw, hh), rad)
			var cov := clampf(0.5 - d, 0.0, 1.0)
			var inner := clampf(0.5 - (d + 1.6), 0.0, 1.0)
			var band := cov - inner
			if band > 0.002:
				var c := rim
				c.a = band * 0.9
				_blend(img, x, y, c)

	# 左上角一小块斜向反光
	for y in 4:
		for x in 10:
			var fx := 1.0 - (x / 10.0)
			var fy := 1.0 - (y / 4.0)
			var a := fx * fy * 0.30
			if a > 0.002:
				_blend(img, 8 + x, 3 + y, Color(1, 1, 1, a))

	img.save_png(ProjectSettings.globalize_path(ART + "/" + file))


func _star(img: Image, pos: Vector2, radius: float, bright: float, glare: float) -> void:
	var glow_r := radius * 3.2 + 1.5
	var x0 := int(pos.x - glow_r) - 1
	var x1 := int(pos.x + glow_r) + 2
	var y0 := int(pos.y - glow_r) - 1
	var y1 := int(pos.y + glow_r) + 2
	for y in range(y0, y1):
		for x in range(x0, x1):
			if x < 0 or y < 0 or x >= img.get_width() or y >= img.get_height():
				continue
			var dd := Vector2(x + 0.5 - pos.x, y + 0.5 - pos.y).length()
			var core := clampf(0.5 + (radius - dd), 0.0, 1.0)
			var halo := clampf(1.0 - dd / glow_r, 0.0, 1.0)
			halo = halo * halo * 0.35
			var a := clampf(core * bright + halo * bright, 0.0, 1.0)
			if a <= 0.003:
				continue
			var tint := Color(0.80, 0.90, 1.0, 1.0)
			_blend(img, x, y, Color(tint.r, tint.g, tint.b, a))
	if glare > 0.0:
		var L := int(glare)
		for i in range(-L, L + 1):
			var f := 1.0 - absf(float(i)) / float(L + 1)
			var a := f * f * 0.55 * bright
			if a > 0.003:
				var px := int(pos.x) + i
				var py := int(pos.y)
				if px >= 0 and px < img.get_width() and py >= 0 and py < img.get_height():
					_blend(img, px, py, Color(1, 1, 1, a))
				if py >= 0 and py < img.get_height() and px >= 0 and px < img.get_width():
					_blend(img, px, int(pos.y), Color(1, 1, 1, a * 0.8))


func _stars(file: String) -> void:
	var w := 960
	var h := 540
	var img := Image.create(w, h, false, Image.FORMAT_RGBA8)
	img.fill(Color(0, 0, 0, 0))

	var blobs := [
		{"c": Vector2(170, 120), "s": 250.0, "col": Color(0.20, 0.42, 1.0), "i": 0.30},
		{"c": Vector2(810, 70), "s": 210.0, "col": Color(0.62, 0.24, 0.95), "i": 0.26},
		{"c": Vector2(540, 500), "s": 290.0, "col": Color(0.10, 0.52, 0.80), "i": 0.20},
		{"c": Vector2(900, 430), "s": 170.0, "col": Color(0.90, 0.28, 0.62), "i": 0.13},
		{"c": Vector2(470, 210), "s": 180.0, "col": Color(0.16, 0.30, 0.85), "i": 0.16},
	]
	for y in h:
		for x in w:
			var px := float(x)
			var py := float(y)
			var acc := Vector3.ZERO
			var alpha := 0.0
			for i in blobs.size():
				var b: Dictionary = blobs[i]
				var bc: Vector2 = b["c"]
				var bs: float = b["s"]
				var bi: float = b["i"]
				var bcol: Color = b["col"]
				var dx := (px - bc.x) / bs
				var dy := (py - bc.y) / bs
				var f: float = exp(-(dx * dx + dy * dy) * 2.4) * bi
				if f > 0.0008:
					acc += Vector3(bcol.r, bcol.g, bcol.b) * f
					alpha += f
			if alpha > 0.0015:
				var rgb := acc / alpha
				var a := clampf(alpha * 1.15, 0.0, 0.7)
				img.set_pixel(x, y, Color(rgb.x, rgb.y, rgb.z, a))

	var rng := RandomNumberGenerator.new()
	rng.seed = 20240611
	for i in 340:
		var sx := rng.randf_range(2.0, w - 2.0)
		var sy := rng.randf_range(2.0, h - 2.0)
		var r := rng.randf_range(0.5, 1.6)
		var br := rng.randf_range(0.20, 0.85)
		_star(img, Vector2(sx, sy), r, br, 0.0)
	for i in 12:
		var sx := rng.randf_range(30.0, w - 30.0)
		var sy := rng.randf_range(30.0, h - 30.0)
		_star(img, Vector2(sx, sy), rng.randf_range(1.3, 1.9), 1.0, rng.randf_range(4.0, 8.0))

	# 暗角
	for y in h:
		for x in w:
			var nx := (x - w * 0.5) / (w * 0.5)
			var ny := (y - h * 0.5) / (h * 0.5)
			var v := clampf(sqrt(nx * nx + ny * ny) / 1.32, 0.0, 1.0)
			var k := 1.0 - 0.6 * v * v * v
			var c := img.get_pixel(x, y)
			if c.a > 0.0:
				img.set_pixel(x, y, Color(c.r * k, c.g * k, c.b * k, c.a))

	img.save_png(ProjectSettings.globalize_path(ART + "/" + file))
