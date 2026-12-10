extends RefCounted
## 工具脚本：程序化生成平滑深空背景（渐变 + 柔和星云 + 星点 + 暗角）


func _falloff(t: float) -> float:
	var v: float = clampf(1.0 - t, 0.0, 1.0)
	return v * v * (3.0 - 2.0 * v)


func run() -> String:
	var w: int = 960
	var h: int = 540
	var img := Image.create(w, h, false, Image.FORMAT_RGBA8)

	var top := Color(0.055, 0.035, 0.13)
	var mid := Color(0.035, 0.03, 0.10)
	var bottom := Color(0.012, 0.015, 0.035)

	var neb_a := Color(0.30, 0.16, 0.62)
	var neb_b := Color(0.10, 0.46, 0.52)
	var neb_c := Color(0.55, 0.20, 0.42)

	for y in h:
		var t: float = float(y) / float(h - 1)
		var base: Color
		if t < 0.55:
			base = top.lerp(mid, t / 0.55)
		else:
			base = mid.lerp(bottom, (t - 0.55) / 0.45)
		for x in w:
			var col := base

			# 星云 A：右上大团
			var da: float = sqrt(pow((x - 640.0) / 430.0, 2.0) + pow((y - 130.0) / 250.0, 2.0))
			col = col.lerp(neb_a, _falloff(da) * 0.42)

			# 星云 B：左下冷色
			var db: float = sqrt(pow((x - 200.0) / 330.0, 2.0) + pow((y - 400.0) / 210.0, 2.0))
			col = col.lerp(neb_b, _falloff(db) * 0.30)

			# 星云 C：中部暖紫点缀
			var dc: float = sqrt(pow((x - 470.0) / 260.0, 2.0) + pow((y - 300.0) / 170.0, 2.0))
			col = col.lerp(neb_c, _falloff(dc) * 0.14)

			# 暗角
			var vx: float = (float(x) - 480.0) / 480.0
			var vy: float = (float(y) - 270.0) / 270.0
			var vig: float = clampf(1.0 - 0.55 * (vx * vx + vy * vy), 0.0, 1.0)
			col = Color(col.r * vig, col.g * vig, col.b * vig, 1.0)

			img.set_pixel(x, y, col)

	var rng := RandomNumberGenerator.new()
	rng.seed = 77123

	# 星点：不同亮度与大小
	for i in 420:
		var sx: int = rng.randi_range(0, w - 1)
		var sy: int = rng.randi_range(0, h - 1)
		var b: float = rng.randf_range(0.18, 0.95)
		var tint := Color(0.85 + rng.randf() * 0.15, 0.88 + rng.randf() * 0.12, 1.0, b)
		img.set_pixel(sx, sy, img.get_pixel(sx, sy).lerp(tint, b))

	# 亮星：十字星芒
	for i in 22:
		var cx: int = rng.randi_range(10, w - 11)
		var cy: int = rng.randi_range(10, h - 11)
		var core := Color(1.0, 0.99, 0.96, 1.0)
		img.set_pixel(cx, cy, core)
		for d in range(1, 4):
			var a: float = 0.5 - 0.13 * float(d)
			var arm := Color(0.80, 0.90, 1.0, maxf(a, 0.0))
			img.set_pixel(clampi(cx + d, 0, w - 1), cy, arm)
			img.set_pixel(clampi(cx - d, 0, w - 1), cy, arm)
			img.set_pixel(cx, clampi(cy + d, 0, h - 1), arm)
			img.set_pixel(cx, clampi(cy - d, 0, h - 1), arm)

	img.generate_mipmaps()
	var path: String = ProjectSettings.globalize_path("res://breakout/art/bg.png")
	var err: int = img.save_png(path)
	return "bg %s err=%d" % [str(img.get_size()), err]
