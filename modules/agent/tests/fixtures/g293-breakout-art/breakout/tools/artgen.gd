extends SceneTree
## 程序化生成打砖块全部美术贴图（深空背景 / 四色砖块 / 胶囊挡板 / 发光球 / 拖尾 / 粒子）
## 用法：godot --headless --script res://breakout/tools/artgen.gd

const ART := "res://breakout/art/"

var _rng := RandomNumberGenerator.new()

func _init() -> void:
	_rng.seed = 20240607
	DirAccess.make_dir_recursive_absolute(ART.trim_suffix("/"))
	_bg()
	_brick("brick_cyan.png", Color("#7DEBFF"), Color("#0C7FA8"), Color("#04303F"), Color("#EAFFFF"))
	_brick("brick_teal.png", Color("#6FF0C0"), Color("#0E8C74"), Color("#043A32"), Color("#DFFFF4"))
	_brick("brick_violet.png", Color("#B79CFF"), Color("#4B2FBF"), Color("#1D1046"), Color("#F0EAFF"))
	_brick("brick_pink.png", Color("#FF9AC8"), Color("#B3165F"), Color("#44021F"), Color("#FFE6F2"))
	_paddle()
	_paddle_glow()
	_ball()
	_trail()
	_spark()
	print("[artgen] all textures written")
	quit()

# ---------------------------------------------------------------- 基础工具

func _new_img(w: int, h: int) -> Image:
	var img := Image.create(w, h, false, Image.FORMAT_RGBA8)
	img.fill(Color(0, 0, 0, 0))
	return img

func _px(img: Image, x: int, y: int, c: Color) -> void:
	if x < 0 or y < 0 or x >= img.get_width() or y >= img.get_height():
		return
	if c.a >= 0.996:
		img.set_pixel(x, y, c)
	elif c.a > 0.0:
		var d := img.get_pixel(x, y)
		img.set_pixel(x, y, d.blend(c))

func _save(img: Image, name: String) -> void:
	var err := img.save_png(ART + name)
	if err != OK:
		printerr("[artgen] failed ", name, " err=", err)
	else:
		print("[artgen] wrote ", name)

func _seg_dist(px: float, py: float, ax: float, ay: float, bx: float, by: float) -> float:
	var abx := bx - ax
	var aby := by - ay
	var den := abx * abx + aby * aby
	var t := 0.0
	if den > 0.0001:
		t = ((px - ax) * abx + (py - ay) * aby) / den
	t = clampf(t, 0.0, 1.0)
	var qx := ax + abx * t
	var qy := ay + aby * t
	return Vector2(px - qx, py - qy).length()

## 抗锯齿圆角矩形，支持垂直渐变
func _rrect(img: Image, x0: float, y0: float, w: float, h: float, r: float, c_top: Color, c_bot: Color) -> void:
	r = maxf(r, 0.5)
	var xmax := int(ceil(x0 + w)) + 1
	var ymax := int(ceil(y0 + h)) + 1
	for py in range(int(floor(y0)) - 1, ymax):
		var cy := float(py) + 0.5
		var dy := 0.0
		if cy < y0 + r:
			dy = y0 + r - cy
		elif cy > y0 + h - r:
			dy = cy - (y0 + h - r)
		var tv := clampf((cy - y0) / maxf(h, 0.001), 0.0, 1.0)
		var col := c_top.lerp(c_bot, tv)
		for px in range(int(floor(x0)) - 1, xmax):
			var cx := float(px) + 0.5
			var dx := 0.0
			if cx < x0 + r:
				dx = x0 + r - cx
			elif cx > x0 + w - r:
				dx = cx - (x0 + w - r)
			var d := sqrt(dx * dx + dy * dy)
			if d <= r - 1.0:
				_px(img, px, py, col)
			elif d < r:
				var c := col
				c.a *= clampf(r - d, 0.0, 1.0)
				_px(img, px, py, c)

## 胶囊（线段 + 半径），用于挡板
func _capsule(img: Image, ax: float, ay: float, bx: float, by: float, r: float, c_top: Color, c_bot: Color) -> void:
	var y0 := int(floor(minf(ay, by) - r)) - 1
	var y1 := int(ceil(maxf(ay, by) + r)) + 1
	var x0 := int(floor(minf(ax, bx) - r)) - 1
	var x1 := int(ceil(maxf(ax, bx) + r)) + 1
	for py in range(y0, y1 + 1):
		for px in range(x0, x1 + 1):
			var d := _seg_dist(float(px) + 0.5, float(py) + 0.5, ax, ay, bx, by)
			var tv := clampf((float(py) + 0.5 - (ay - r)) / (2.0 * r), 0.0, 1.0)
			var col := c_top.lerp(c_bot, tv)
			if d <= r - 1.0:
				_px(img, px, py, col)
			elif d < r:
				var c := col
				c.a *= clampf(r - d, 0.0, 1.0)
				_px(img, px, py, c)

## 软椭圆（叠加混合），用于光晕/高光
func _ellipse_soft(img: Image, cx: float, cy: float, rx: float, ry: float, col: Color, power: float = 1.8) -> void:
	for py in range(int(floor(cy - ry)) - 1, int(ceil(cy + ry)) + 2):
		for px in range(int(floor(cx - rx)) - 1, int(ceil(cx + rx)) + 2):
			var nx := (float(px) + 0.5 - cx) / rx
			var ny := (float(py) + 0.5 - cy) / ry
			var d := sqrt(nx * nx + ny * ny)
			if d >= 1.0:
				continue
			var c := col
			c.a *= pow(1.0 - d, power)
			_px(img, px, py, c)

## 圆形硬边 + 抗锯齿
func _disc(img: Image, cx: float, cy: float, r: float, col: Color) -> void:
	for py in range(int(floor(cy - r)) - 1, int(ceil(cy + r)) + 2):
		for px in range(int(floor(cx - r)) - 1, int(ceil(cx + r)) + 2):
			var d := Vector2(float(px) + 0.5 - cx, float(py) + 0.5 - cy).length()
			if d <= r - 1.0:
				_px(img, px, py, col)
			elif d < r:
				var c := col
				c.a *= clampf(r - d, 0.0, 1.0)
				_px(img, px, py, c)

# ---------------------------------------------------------------- 深空背景

func _bg() -> void:
	var w := 960
	var h := 540
	var img := _new_img(w, h)
	var c_top := Color("#05070f")
	var c_mid := Color("#0a1030")
	var c_bot := Color("#141a45")
	for y in range(h):
		var t := float(y) / float(h - 1)
		var base: Color
		if t < 0.55:
			base = c_top.lerp(c_mid, t / 0.55)
		else:
			base = c_mid.lerp(c_bot, (t - 0.55) / 0.45)
		for x in range(w):
			img.set_pixel(x, y, base)

	# 低分辨率星云，双线性放大后叠加，得到柔和的紫/蓝云气
	var lw := 56
	var lh := 32
	var neb := Image.create(lw, lh, false, Image.FORMAT_RGBA8)
	for y in range(lh):
		for x in range(lw):
			var nx := float(x) / float(lw)
			var ny := float(y) / float(lh)
			var v := sin(nx * 6.1 + ny * 2.2) * 0.5 + sin(nx * 2.4 - ny * 5.3 + 1.7) * 0.45 + sin((nx + ny) * 8.7 + 3.1) * 0.28
			v = clampf(v * 0.55 + 0.45, 0.0, 1.0)
			var purple := Color("#5B2E8F")
			var teal := Color("#0E4A63")
			var col := teal.lerp(purple, v * 1.15)
			col.a = clampf(v * 0.75, 0.0, 1.0) * 0.55
			neb.set_pixel(x, y, col)
	neb.resize(w, h, Image.INTERPOLATE_BILINEAR)
	neb.convert(Image.FORMAT_RGBA8)
	img.blend_rect(neb, Rect2i(0, 0, w, h), Vector2i(0, 0))

	# 底部中央的青色地光，衬托挡板
	for y in range(360, h):
		for x in range(240, 720):
			var nx := (float(x) - 480.0) / 250.0
			var ny := (float(y) - 545.0) / 195.0
			var d := sqrt(nx * nx + ny * ny)
			if d < 1.0:
				var c := Color(0.22, 0.78, 1.0, 0.16 * pow(1.0 - d, 2.4))
				_px(img, x, y, c)

	# 星点（多数冷白，少数暖金），大星带十字光芒
	for i in range(320):
		var x := _rng.randi_range(2, w - 3)
		var y := _rng.randi_range(2, h - 3)
		var bright := _rng.randf()
		var col: Color = Color("#FFFFFF")
		if _rng.randf() < 0.14:
			col = Color("#FFD9A8")
		elif _rng.randf() < 0.35:
			col = Color("#A9D8FF")
		var a := 0.16 + bright * 0.8
		col.a = a
		_px(img, x, y, col)
		if bright > 0.72:
			var arm := 2 + int(bright * 3.0)
			for k in range(1, arm):
				var fade := col
				fade.a = a * (1.0 - float(k) / float(arm)) * 0.55
				_px(img, x + k, y, fade)
				_px(img, x - k, y, fade)
				_px(img, x, y + k, fade)
				_px(img, x, y - k, fade)
			_ellipse_soft(img, float(x) + 0.5, float(y) + 0.5, 5.0, 5.0, Color(0.7, 0.85, 1.0, 0.16), 2.2)

	# 暗角，让中央更聚焦
	for y in range(h):
		for x in range(w):
			var nx := (float(x) - 480.0) / 480.0
			var ny := (float(y) - 270.0) / 270.0
			var d := clampf(sqrt(nx * nx + ny * ny) / 1.42, 0.0, 1.0)
			if d > 0.35:
				var k := (d - 0.35) / 0.65
				_px(img, x, y, Color(0.0, 0.0, 0.0, k * k * 0.42))

	_save(img, "bg.png")

# ---------------------------------------------------------------- 砖块

func _brick(name: String, c_top: Color, c_bot: Color, c_edge: Color, c_accent: Color) -> void:
	var w := 120
	var h := 24
	var img := _new_img(w, h)

	# 外描边（深色）→ 形成霓虹砖块的硬边轮廓
	_rrect(img, 0.0, 0.0, float(w), float(h), 6.0, c_edge, c_edge.lightened(0.12))
	# 主体渐变
	_rrect(img, 1.5, 1.5, float(w) - 3.0, float(h) - 3.0, 5.0, c_top, c_bot)
	# 顶部玻璃高光
	_rrect(img, 4.0, 2.5, float(w) - 8.0, 8.0, 4.0, Color(1, 1, 1, 0.20), Color(1, 1, 1, 0.02))
	_rrect(img, 6.0, 3.0, float(w) - 12.0, 3.5, 1.75, Color(1, 1, 1, 0.30), Color(1, 1, 1, 0.0))
	# 底部内阴影
	_rrect(img, 3.0, float(h) - 8.0, float(w) - 6.0, 6.5, 3.0, Color(0, 0, 0, 0.0), Color(0, 0, 0, 0.30))
	# 左侧强调条
	_rrect(img, 4.0, 5.0, 3.5, float(h) - 10.0, 1.75, c_accent, c_accent.darkened(0.18))
	# 右侧小光点
	_ellipse_soft(img, float(w) - 8.0, float(h) * 0.5, 3.2, 3.2, Color(1, 1, 1, 0.35), 1.6)
	# 斜向specular 划痕
	var sx := 14.0
	while sx < float(w) - 16.0:
		var yy := 5.0 + _rng.randf() * 2.5
		var seg := 5 + int(_rng.randf() * 5.0)
		for k in range(seg):
			_px(img, int(sx) + k, int(yy - float(k) * 0.35), Color(1, 1, 1, 0.10))
		sx += 26.0
	# 内圈亮边（内侧描边，强化轮廓）
	_rrect(img, 2.0, 2.0, float(w) - 4.0, float(h) - 4.0, 4.5, Color(c_accent.r, c_accent.g, c_accent.b, 0.10), Color(c_accent.r, c_accent.g, c_accent.b, 0.03))

	_save(img, name)

# ---------------------------------------------------------------- 挡板

func _paddle() -> void:
	var w := 96
	var h := 14
	var img := _new_img(w, h)
	# 外壳（暗边）
	_capsule(img, 7.0, 7.0, float(w) - 7.0, 7.0, 7.0, Color("#0A2233"), Color("#061420"))
	# 主体
	_capsule(img, 7.0, 6.6, float(w) - 7.0, 6.6, 5.6, Color("#8DF3FF"), Color("#1B6FCB"))
	# 中部亮带（玻璃质感）
	_capsule(img, 9.0, 5.4, float(w) - 9.0, 5.4, 2.4, Color(0.85, 0.99, 1.0, 0.75), Color(0.35, 0.78, 1.0, 0.25))
	# 顶部一线高光
	_capsule(img, 12.0, 3.2, float(w) - 12.0, 3.2, 1.2, Color(1, 1, 1, 0.95), Color(1, 1, 1, 0.45))
	# 底部内阴影
	_capsule(img, 11.0, 11.1, float(w) - 11.0, 11.1, 1.7, Color(0.02, 0.10, 0.22, 0.55), Color(0.02, 0.06, 0.16, 0.30))
	# 两端能量点
	_disc(img, 6.4, 7.0, 2.1, Color(0.85, 1.0, 1.0, 0.85))
	_disc(img, float(w) - 6.4, 7.0, 2.1, Color(0.85, 1.0, 1.0, 0.85))
	_save(img, "paddle.png")

func _paddle_glow() -> void:
	var w := 148
	var h := 44
	var img := _new_img(w, h)
	var cx := float(w) * 0.5
	var cy := float(h) * 0.5
	for py in range(h):
		for px in range(w):
			var d := _seg_dist(float(px) + 0.5, float(py) + 0.5, 22.0, cy, float(w) - 22.0, cy)
			var k := clampf(1.0 - d / 21.0, 0.0, 1.0)
			if k <= 0.0:
				continue
			var a := pow(k, 2.6) * 0.55
			_px(img, px, py, Color(0.35, 0.88, 1.0, a))
	_save(img, "paddle_glow.png")

# ---------------------------------------------------------------- 球 / 拖尾 / 粒子

func _ball() -> void:
	var s := 36
	var img := _new_img(s, s)
	var c := float(s) * 0.5
	# 外发光
	for py in range(s):
		for px in range(s):
			var d := Vector2(float(px) + 0.5 - c, float(py) + 0.5 - c).length()
			var k := clampf(1.0 - d / 17.0, 0.0, 1.0)
			if k <= 0.0:
				continue
			_px(img, px, py, Color(0.42, 0.95, 1.0, pow(k, 2.8) * 0.90))
	# 球芯：中心白，边缘青
	for py in range(s):
		for px in range(s):
			var d := Vector2(float(px) + 0.5 - c, float(py) + 0.5 - c).length()
			if d > 6.6:
				continue
			var t := clampf(d / 6.0, 0.0, 1.0)
			var col := Color("#FFFFFF").lerp(Color("#54DCF6"), pow(t, 1.7))
			if d > 6.0:
				col.a = clampf(6.6 - d, 0.0, 1.0)
			_px(img, px, py, col)
	# 镜面高光
	_ellipse_soft(img, c - 2.0, c - 2.2, 2.7, 2.3, Color(1, 1, 1, 0.95), 1.4)
	_save(img, "ball.png")

func _trail() -> void:
	var s := 22
	var img := _new_img(s, s)
	var c := float(s) * 0.5
	for py in range(s):
		for px in range(s):
			var d := Vector2(float(px) + 0.5 - c, float(py) + 0.5 - c).length()
			var k := clampf(1.0 - d / (float(s) * 0.5), 0.0, 1.0)
			if k <= 0.0:
				continue
			_px(img, px, py, Color(0.62, 0.96, 1.0, pow(k, 2.2) * 0.85))
	_save(img, "ball_trail.png")

func _spark() -> void:
	var s := 14
	var img := _new_img(s, s)
	_rrect(img, 2.0, 2.0, float(s) - 4.0, float(s) - 4.0, 3.0, Color(1, 1, 1, 1.0), Color(0.86, 0.96, 1.0, 0.85))
	_ellipse_soft(img, float(s) * 0.5, float(s) * 0.5, 7.0, 7.0, Color(1, 1, 1, 0.45), 2.0)
	_save(img, "spark.png")
