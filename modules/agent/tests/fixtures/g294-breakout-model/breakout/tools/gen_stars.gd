extends RefCounted
## 工具脚本：给深空背景叠加程序化星点与星尘（仅编辑器内运行一次）


func run() -> String:
	var path: String = ProjectSettings.globalize_path("res://breakout/art/bg.png")
	var img: Image = Image.load_from_file(path)
	if img == null:
		return "load failed"

	var rng := RandomNumberGenerator.new()
	rng.seed = 20240611

	# 大星：带十字光晕
	for i in 26:
		var x: int = rng.randi_range(6, img.get_width() - 7)
		var y: int = rng.randi_range(6, img.get_height() - 7)
		var bright: float = rng.randf_range(0.72, 1.0)
		var core := Color(1.0, 0.98, 0.94, bright)
		img.set_pixel(x, y, core)
		var arm := Color(0.85, 0.92, 1.0, bright * 0.45)
		for d in 2:
			img.set_pixel(clampi(x + d + 1, 0, img.get_width() - 1), y, arm)
			img.set_pixel(clampi(x - d - 1, 0, img.get_width() - 1), y, arm)
			img.set_pixel(x, clampi(y + d + 1, 0, img.get_height() - 1), arm)
			img.set_pixel(x, clampi(y - d - 1, 0, img.get_height() - 1), arm)

	# 小星尘：数量多、亮度低
	for i in 320:
		var x: int = rng.randi_range(2, img.get_width() - 3)
		var y: int = rng.randi_range(2, img.get_height() - 3)
		var a: float = rng.randf_range(0.12, 0.55)
		var tint := Color(0.78, 0.86, 1.0, a)
		if rng.randf() < 0.25:
			tint = Color(1.0, 0.88, 0.78, a)
		img.set_pixel(x, y, tint.lerp(img.get_pixel(x, y), 0.15))

	# 顶部与底部压暗，让 HUD 与中央提示更清晰
	var w: int = img.get_width()
	var h: int = img.get_height()
	for y in h:
		var top_fade: float = 0.0
		if y < 64:
			top_fade = (1.0 - float(y) / 64.0) * 0.35
		var bottom_fade: float = 0.0
		if y > h - 90:
			bottom_fade = (float(y) - float(h - 90)) / 90.0 * 0.42
		var dark: float = maxf(top_fade, bottom_fade)
		if dark <= 0.001:
			continue
		for x in w:
			var c: Color = img.get_pixel(x, y)
			img.set_pixel(x, y, c.darkened(dark))

	var err: int = img.save_png(path)
	if err != OK:
		return "save failed: %d" % err
	return "stars ok %dx%d" % [w, h]
