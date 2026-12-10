extends Node
## 只重新生成深空背景（更饱和的星云 + 星点 + 底部地平线微光）。

const ART := "res://breakout/art"


func run() -> String:
	DirAccess.make_dir_recursive_absolute(ProjectSettings.globalize_path(ART))
	_bg("bg_space.png")
	return "ok"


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
	img.set_pixel(x, y, Color(
		(c.r * a + d.r * inv) / na,
		(c.g * a + d.g * inv) / na,
		(c.b * a + d.b * inv) / na,
		na))


func _star(img: Image, pos: Vector2, radius: float, bright: float, glare: float) -> void:
	var glow_r := radius * 3.2 + 1.5
	for y in range(int(pos.y - glow_r) - 1, int(pos.y + glow_r) + 2):
		for x in range(int(pos.x - glow_r) - 1, int(pos.x + glow_r) + 2):
			if x < 0 or y < 0 or x >= img.get_width() or y >= img.get_height():
				continue
			var dd := Vector2(x + 0.5 - pos.x, y + 0.5 - pos.y).length()
			var core := clampf(0.5 + (radius - dd), 0.0, 1.0)
			var halo := clampf(1.0 - dd / glow_r, 0.0, 1.0)
			halo = halo * halo * 0.35
			var a := clampf(core * bright + halo * bright, 0.0, 1.0)
			if a <= 0.003:
				continue
			_blend(img, x, y, Color(0.82, 0.92, 1.0, a))
	if glare > 0.0:
		var L := int(glare)
		for i in range(-L, L + 1):
			var f := 1.0 - absf(float(i)) / float(L + 1)
			var a := f * f * 0.5 * bright
			if a > 0.003:
				var px := int(pos.x) + i
				var py := int(pos.y)
				if px >= 0 and px < img.get_width() and py >= 0 and py < img.get_height():
					_blend(img, px, py, Color(1, 1, 1, a))


func _bg(file: String) -> void:
	var w := 960
	var h := 540
	var img := Image.create(w, h, false, Image.FORMAT_RGBA8)
	img.fill(Color(0, 0, 0, 0))

	var top := Color(0.055, 0.075, 0.22)
	var bottom := Color(0.012, 0.012, 0.035)
	for y in h:
		var t := float(y) / float(h - 1)
		var c := top.lerp(bottom, pow(t, 0.85))
		for x in w:
			img.set_pixel(x, y, c)

	var blobs := [
		{"c": Vector2(150, 110), "s": 250.0, "col": Color(0.16, 0.34, 1.0), "i": 0.46},
		{"c": Vector2(830, 60), "s": 220.0, "col": Color(0.62, 0.16, 1.0), "i": 0.40},
		{"c": Vector2(520, 470), "s": 300.0, "col": Color(0.05, 0.52, 0.92), "i": 0.26},
		{"c": Vector2(910, 420), "s": 180.0, "col": Color(0.95, 0.18, 0.62), "i": 0.22},
		{"c": Vector2(430, 190), "s": 190.0, "col": Color(0.12, 0.24, 1.0), "i": 0.24},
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
				var f: float = exp(-(dx * dx + dy * dy) * 2.3) * bi
				if f > 0.0008:
					acc += Vector3(bcol.r, bcol.g, bcol.b) * f
					alpha += f
			if alpha > 0.0015:
				var rgb := acc / alpha
				var base := img.get_pixel(x, y)
				var a := clampf(alpha * 1.35, 0.0, 0.92)
				var mixed := base.lerp(Color(rgb.x, rgb.y, rgb.z), a)
				img.set_pixel(x, y, mixed)

	# 底部地平线微光（像场地地面反光）
	for y in range(int(h * 0.72), h):
		var t := float(y - int(h * 0.72)) / float(h - int(h * 0.72))
		var glow := pow(t, 2.2) * 0.30
		if glow <= 0.002:
			continue
		for x in w:
			var nx := absf(x - w * 0.5) / (w * 0.5)
			var band := pow(clampf(1.0 - nx, 0.0, 1.0), 1.3)
			_blend(img, x, y, Color(0.22, 0.60, 1.0, glow * band))

	# 顶部极淡的横向高光
	for y in range(0, 60):
		var t := 1.0 - float(y) / 60.0
		for x in w:
			_blend(img, x, y, Color(0.35, 0.55, 1.0, t * t * 0.035))

	var rng := RandomNumberGenerator.new()
	rng.seed = 20240611
	for i in 360:
		var sx := rng.randf_range(2.0, w - 2.0)
		var sy := rng.randf_range(2.0, h - 2.0)
		_star(img, Vector2(sx, sy), rng.randf_range(0.5, 1.6), rng.randf_range(0.22, 0.9), 0.0)
	for i in 14:
		var sx := rng.randf_range(30.0, w - 30.0)
		var sy := rng.randf_range(30.0, h - 30.0)
		_star(img, Vector2(sx, sy), rng.randf_range(1.3, 2.0), 1.0, rng.randf_range(4.0, 9.0))

	# 暗角
	for y in h:
		for x in w:
			var nx := (x - w * 0.5) / (w * 0.5)
			var ny := (y - h * 0.5) / (h * 0.5)
			var v := clampf(sqrt(nx * nx + ny * ny) / 1.36, 0.0, 1.0)
			var k := 1.0 - 0.42 * v * v * v
			var c := img.get_pixel(x, y)
			img.set_pixel(x, y, Color(c.r * k, c.g * k, c.b * k, 1.0))

	img.save_png(ProjectSettings.globalize_path(ART + "/" + file))
