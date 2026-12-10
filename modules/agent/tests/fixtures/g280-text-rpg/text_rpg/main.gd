extends Control

const MARGIN := 50.0
const BTN_W := 860.0
const BTN_H := 42.0
const BTN_GAP := 8.0
const BTN_BOTTOM := 490.0
const COLOR_GOLD := Color("#e8c06a")
const COLOR_TEXT := Color("#d8e6f0")

class BackdropLayer extends Control:
	func _ready() -> void:
		resized.connect(queue_redraw)

	func _draw() -> void:
		var w: float = size.x
		var h: float = size.y
		if w <= 0.0:
			w = 960.0
		if h <= 0.0:
			h = 540.0
		draw_rect(Rect2(0.0, 0.0, w, h), Color("#0b1020"))

		var rng := RandomNumberGenerator.new()
		rng.seed = 20260817
		for i in range(170):
			var x: float = rng.randf_range(0.0, w)
			var y: float = rng.randf_range(0.0, h * 0.72)
			var r: float = rng.randf_range(0.5, 1.7)
			var a: float = rng.randf_range(0.12, 0.8)
			draw_circle(Vector2(x, y), r, Color(0.72, 0.86, 1.0, a))

		for i in range(12):
			var x: float = rng.randf_range(30.0, w - 30.0)
			var y: float = rng.randf_range(20.0, h * 0.58)
			draw_circle(Vector2(x, y), 3.4, Color(0.55, 0.85, 1.0, 0.08))
			draw_circle(Vector2(x, y), 1.5, Color(0.9, 0.97, 1.0, 0.85))

		var fog_top: float = h * 0.50
		var strips: int = 100
		for i in range(strips):
			var t: float = float(i) / float(strips - 1)
			var y: float = fog_top + (h - fog_top) * t
			var a: float = pow(t, 1.7) * 0.72
			draw_rect(Rect2(0.0, y, w, (h - fog_top) / float(strips) + 1.2), Color(0.02, 0.035, 0.08, a))

		for i in range(20):
			var t: float = float(i) / 19.0
			var y: float = h * 0.60 + t * h * 0.36
			var a: float = (1.0 - abs(t - 0.45) * 1.6) * 0.014
			if a > 0.0:
				draw_circle(Vector2(w * 0.5, y), w * 0.64, Color(0.42, 0.66, 0.88, a))

		var vsteps: int = 52
		for i in range(vsteps):
			var t: float = float(i) / float(vsteps - 1)
			var a: float = pow(1.0 - t, 2.2) * 0.42
			var d: float = t * 120.0
			var col := Color(0.0, 0.0, 0.0, a)
			var band: float = 120.0 / float(vsteps)
			draw_rect(Rect2(d, 0.0, band, h), col)
			draw_rect(Rect2(w - d - band, 0.0, band, h), col)
			draw_rect(Rect2(0.0, d, w, band), col)
			draw_rect(Rect2(0.0, h - d - band, w, band), col)


class GlowLayer extends Control:
	var intensity: float = 1.0
	var torch: bool = false

	func _ready() -> void:
		resized.connect(queue_redraw)

	func _draw() -> void:
		var w: float = size.x
		var h: float = size.y
		if w <= 0.0:
			w = 960.0
		if h <= 0.0:
			h = 540.0
		var center := Vector2(w * 0.83, h * 0.15)
		var steps: int = 36
		for i in range(steps, 0, -1):
			var t: float = float(i) / float(steps)
			var r: float = 16.0 + t * 250.0
			var a: float = (1.0 - t) * 0.014 * intensity
			draw_circle(center, r, Color(0.30, 0.92, 1.0, a))
		for i in range(14, 0, -1):
			var t: float = float(i) / 14.0
			var r: float = 6.0 + t * 64.0
			var a: float = (1.0 - t) * 0.02 * intensity
			draw_circle(center, r, Color(0.62, 0.97, 1.0, a))

		if torch:
			var c2 := Vector2(w * 0.20, h * 0.80)
			for i in range(28, 0, -1):
				var t: float = float(i) / 28.0
				var r: float = 8.0 + t * 170.0
				var a: float = (1.0 - t) * 0.045
				draw_circle(c2, r, Color(1.0, 0.66, 0.30, a))


var font: SystemFont
var backdrop
var glow
var title_label: Label
var stats_label: Label
var story: RichTextLabel
var btn_a: Button
var btn_b: Button
var btn_c: Button
var hint_label: Label

var hp: int = 20
var max_hp: int = 20
var will: int = 3
var silver: int = 0
var torch_lit: bool = false
var bag_bread_taken: bool = false
var bag_letter_read: bool = false
var torch_observe_used: bool = false
var enemy_hp: int = 0
var combat_round: int = 0
var guard_buff: bool = false
var game_state: String = "boot"


func _ready() -> void:
	print("TEXT_RPG_READY")
	var win := get_window()
	if win != null:
		win.size = Vector2i(960, 540)
	_create_font()
	_create_backdrop()
	_create_glow()
	_create_title()
	_create_stats()
	_create_story()
	_create_buttons()
	_create_hint()
	_start_game()


func _create_font() -> void:
	font = SystemFont.new()
	font.font_names = PackedStringArray(["Microsoft YaHei", "Noto Sans CJK SC", "SimHei"])


func _create_backdrop() -> void:
	backdrop = BackdropLayer.new()
	backdrop.name = "Backdrop"
	backdrop.mouse_filter = Control.MOUSE_FILTER_IGNORE
	add_child(backdrop)
	backdrop.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)


func _create_glow() -> void:
	glow = GlowLayer.new()
	glow.name = "Glow"
	glow.mouse_filter = Control.MOUSE_FILTER_IGNORE
	add_child(glow)
	glow.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)


func _create_title() -> void:
	title_label = Label.new()
	title_label.name = "Title"
	title_label.text = "雾港余烬"
	title_label.position = Vector2(0.0, 10.0)
	title_label.size = Vector2(960.0, 46.0)
	title_label.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	title_label.vertical_alignment = VERTICAL_ALIGNMENT_CENTER
	title_label.add_theme_font_override("font", font)
	title_label.add_theme_font_size_override("font_size", 34)
	title_label.add_theme_color_override("font_color", COLOR_GOLD)
	title_label.add_theme_color_override("font_shadow_color", Color(0.0, 0.0, 0.0, 0.55))
	title_label.add_theme_constant_override("shadow_offset_x", 2)
	title_label.add_theme_constant_override("shadow_offset_y", 3)
	add_child(title_label)


func _create_stats() -> void:
	stats_label = Label.new()
	stats_label.name = "Stats"
	stats_label.position = Vector2(50.0, 62.0)
	stats_label.size = Vector2(600.0, 26.0)
	stats_label.vertical_alignment = VERTICAL_ALIGNMENT_CENTER
	stats_label.add_theme_font_override("font", font)
	stats_label.add_theme_font_size_override("font_size", 15)
	stats_label.add_theme_color_override("font_color", Color("#9fc4d8"))
	add_child(stats_label)


func _create_story() -> void:
	story = RichTextLabel.new()
	story.name = "Story"
	story.position = Vector2(50.0, 96.0)
	story.size = Vector2(860.0, 244.0)
	story.bbcode_enabled = true
	story.scroll_active = true
	story.scroll_following = false
	story.fit_content = false
	story.add_theme_font_override("normal_font", font)
	story.add_theme_font_override("bold_font", font)
	story.add_theme_font_override("italics_font", font)
	story.add_theme_font_override("mono_font", font)
	story.add_theme_font_size_override("normal_font_size", 18)
	story.add_theme_font_size_override("bold_font_size", 18)
	story.add_theme_font_size_override("italics_font_size", 18)
	story.add_theme_color_override("default_color", COLOR_TEXT)
	var sb := StyleBoxFlat.new()
	sb.bg_color = Color(0.035, 0.055, 0.105, 0.82)
	sb.corner_radius_top_left = 12
	sb.corner_radius_top_right = 12
	sb.corner_radius_bottom_left = 12
	sb.corner_radius_bottom_right = 12
	sb.border_width_left = 1
	sb.border_width_top = 1
	sb.border_width_right = 1
	sb.border_width_bottom = 1
	sb.border_color = Color(0.25, 0.5, 0.65, 0.35)
	sb.content_margin_left = 28.0
	sb.content_margin_right = 28.0
	sb.content_margin_top = 28.0
	sb.content_margin_bottom = 28.0
	story.add_theme_stylebox_override("normal", sb)
	story.add_theme_stylebox_override("focus", StyleBoxEmpty.new())
	add_child(story)


func _create_buttons() -> void:
	btn_a = _make_button("ChoiceA", 348.0)
	btn_b = _make_button("ChoiceB", 398.0)
	btn_c = _make_button("ChoiceC", 448.0)
	btn_a.pressed.connect(_on_button_pressed.bind(btn_a))
	btn_b.pressed.connect(_on_button_pressed.bind(btn_b))
	btn_c.pressed.connect(_on_button_pressed.bind(btn_c))


func _make_button(node_name: String, y: float) -> Button:
	var b := Button.new()
	b.name = node_name
	b.position = Vector2(50.0, y)
	b.size = Vector2(860.0, 42.0)
	b.alignment = HORIZONTAL_ALIGNMENT_LEFT
	b.focus_mode = Control.FOCUS_NONE
	b.add_theme_font_override("font", font)
	b.add_theme_font_size_override("font_size", 17)
	b.add_theme_color_override("font_color", Color("#cfe6f2"))
	b.add_theme_color_override("font_hover_color", Color("#ffffff"))
	b.add_theme_color_override("font_pressed_color", Color("#9fdfea"))
	b.add_theme_color_override("font_disabled_color", Color(0.45, 0.55, 0.62, 0.7))
	b.add_theme_stylebox_override("normal", _make_btn_style(Color(0.06, 0.10, 0.17, 0.85), Color(0.25, 0.45, 0.60, 0.45)))
	b.add_theme_stylebox_override("hover", _make_btn_style(Color(0.11, 0.19, 0.30, 0.95), Color(0.40, 0.85, 0.95, 0.85)))
	b.add_theme_stylebox_override("pressed", _make_btn_style(Color(0.04, 0.08, 0.14, 1.0), Color(0.45, 0.90, 1.0, 1.0)))
	b.add_theme_stylebox_override("focus", StyleBoxEmpty.new())
	b.add_theme_stylebox_override("disabled", _make_btn_style(Color(0.04, 0.06, 0.10, 0.60), Color(0.18, 0.24, 0.30, 0.35)))
	add_child(b)
	return b


func _make_btn_style(bg: Color, border: Color) -> StyleBoxFlat:
	var sb := StyleBoxFlat.new()
	sb.bg_color = bg
	sb.corner_radius_top_left = 8
	sb.corner_radius_top_right = 8
	sb.corner_radius_bottom_left = 8
	sb.corner_radius_bottom_right = 8
	sb.border_width_left = 1
	sb.border_width_top = 1
	sb.border_width_right = 1
	sb.border_width_bottom = 1
	sb.border_color = border
	sb.content_margin_left = 22.0
	sb.content_margin_right = 18.0
	sb.content_margin_top = 8.0
	sb.content_margin_bottom = 8.0
	return sb


func _create_hint() -> void:
	hint_label = Label.new()
	hint_label.name = "Hint"
	hint_label.text = "每一个选择都会改变结局"
	hint_label.position = Vector2(0.0, 500.0)
	hint_label.size = Vector2(960.0, 24.0)
	hint_label.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	hint_label.vertical_alignment = VERTICAL_ALIGNMENT_CENTER
	hint_label.add_theme_font_override("font", font)
	hint_label.add_theme_font_size_override("font_size", 12)
	hint_label.add_theme_color_override("font_color", Color(0.45, 0.58, 0.68, 0.85))
	add_child(hint_label)


func _set_story(text: String) -> void:
	story.text = text
	story.call_deferred("scroll_to_line", 0)


func _refresh_stats() -> void:
	hp = maxi(hp, 0)
	stats_label.text = "生命 %d/%d    意志 %d    银币 %d" % [hp, max_hp, will, silver]


func _start_game() -> void:
	hp = 20
	max_hp = 20
	will = 3
	silver = 0
	torch_lit = false
	bag_bread_taken = false
	bag_letter_read = false
	torch_observe_used = false
	enemy_hp = 0
	combat_round = 0
	guard_buff = false
	game_state = "prologue"
	if glow != null:
		glow.intensity = 1.0
		glow.torch = false
		glow.queue_redraw()
	_refresh_stats()
	_show_prologue()


func _show_prologue() -> void:
	game_state = "prologue"
	var text := "[center][color=#e8c06a][font_size=22]序章 · 雾港[/font_size][/color][/center]\n\n"
	text += "海雾漫过石阶，像一层灰色的布。\n"
	text += "你在潮湿的码头上醒来，喉咙里全是铁锈与盐的味道。\n"
	text += "远处的灯塔早已熄灭，只有几点余烬在风里明灭。\n"
	text += "[color=#8fd3e8]你记得自己是谁，却不记得为什么会在这里。[/color]"
	_set_story(text)
	_show_choices([
		{"text": "1. 进入雾港", "cb": Callable(self, "_enter_port")},
		{"text": "2. 检查行囊", "cb": Callable(self, "_show_bag")},
		{"text": "3. 点火把", "cb": Callable(self, "_light_torch")},
	])


func _enter_port() -> void:
	_start_encounter(torch_lit)


func _light_torch() -> void:
	torch_lit = true
	glow.intensity = 2.1
	glow.torch = true
	glow.queue_redraw()
	_show_lit_scene("")


func _show_lit_scene(message: String) -> void:
	game_state = "lit"
	var text := ""
	if message != "":
		text += message + "\n\n"
	text += "[center][color=#e8c06a][font_size=22]火把 · 雾退[/font_size][/color][/center]\n\n"
	text += "火把“噗”地一声亮起，橘色的光把雾气推开一圈。\n"
	text += "你看见石阶上有一串新鲜的脚印，通向港口深处；\n"
	text += "更远处，雾里似乎站着一个人影，一动不动。\n"
	if torch_observe_used:
		text += "[color=#8fd3e8]你已经看清：它在等你先动。[/color]"
	else:
		text += "[color=#8fd3e8]火光照在潮湿的石面上，像一条通往旧事的路。[/color]"
	_set_story(text)

	var choices := []
	choices.append({"text": "1. 循着脚印进入雾港", "cb": Callable(self, "_enter_port_lit")})
	choices.append({"text": "2. 再检查一次行囊", "cb": Callable(self, "_show_bag")})
	if torch_observe_used:
		choices.append({"text": "3. 雾里只剩下风声", "cb": Callable(), "disabled": true})
	else:
		choices.append({"text": "3. 屏息观察雾中人影（意志 +1）", "cb": Callable(self, "_observe_shadow")})
	_show_choices(choices)


func _enter_port_lit() -> void:
	_start_encounter(true)


func _observe_shadow() -> void:
	if torch_observe_used:
		return
	torch_observe_used = true
	will += 1
	_refresh_stats()
	_show_lit_scene("[color=#7fe0a0]你屏住呼吸。人影没有动，雾气却在它身边绕开了一圈。你确认了：它在等你先动。意志 +1。[/color]")


func _show_bag(message: String = "") -> void:
	game_state = "bag"
	var text := ""
	if message != "":
		text += message + "\n\n"
	text += "[center][color=#e8c06a][font_size=22]行囊[/font_size][/color][/center]\n\n"
	text += "你解开湿透的布包，里面躺着三样东西：\n"
	text += "· 一支浸过油脂的火把\n"
	text += "· 一封没有署名的旧信\n"
	text += "· 半块已经发硬的面包\n"
	if bag_letter_read:
		text += "[color=#8fa8b8]旧信已经被你收进衣襟。那行字还在：别相信灯塔里的光。[/color]"
	else:
		text += "[color=#8fd3e8]旧信上只有一行字：“别相信灯塔里的光。”[/color]"
	_set_story(text)

	var choices := []
	if bag_bread_taken:
		choices.append({"text": "1. 面包已经吃完了", "cb": Callable(), "disabled": true})
	else:
		choices.append({"text": "1. 吃掉半块面包（生命 +3）", "cb": Callable(self, "_eat_bread")})
	if bag_letter_read:
		choices.append({"text": "2. 旧信已经收好了", "cb": Callable(), "disabled": true})
	else:
		choices.append({"text": "2. 收好旧信（意志 +1）", "cb": Callable(self, "_read_letter")})
	choices.append({"text": "3. 返回", "cb": Callable(self, "_return_from_bag")})
	_show_choices(choices)


func _eat_bread() -> void:
	if bag_bread_taken:
		return
	bag_bread_taken = true
	hp = mini(max_hp, hp + 3)
	_refresh_stats()
	_show_bag("[color=#7fe0a0]你把面包咽下去，胃里终于有了一点暖意。生命 +3。[/color]")


func _read_letter() -> void:
	if bag_letter_read:
		return
	bag_letter_read = true
	will += 1
	_refresh_stats()
	_show_bag("[color=#7fe0a0]你把旧信折好，贴身收进衣襟。那行字像一根刺，扎在记忆深处。意志 +1。[/color]")


func _return_from_bag() -> void:
	if torch_lit:
		_show_lit_scene("")
	else:
		_show_prologue()


func _start_encounter(with_torch: bool) -> void:
	game_state = "combat"
	enemy_hp = 14
	combat_round = 1
	guard_buff = false
	var text := "[center][color=#e8c06a][font_size=22]第一场遭遇 · 雾中人影[/font_size][/color][/center]\n\n"
	text += "你刚踏入港口，雾就合拢在身后。\n"
	text += "一个人形的轮廓从雾里浮出来，没有脸，只有两点微弱的冷光。\n"
	if with_torch or torch_lit:
		text += "[color=#ffcf7a]火把的光逼得它后退半步，你看见它的“身体”是由无数细小的灰烬组成的。[/color]\n"
	else:
		text += "[color=#8fd3e8]它离你越来越近，你只能听见自己心跳的声音。[/color]\n"
	text += "\n[color=#9fc4d8]敌人生命：%d[/color]" % enemy_hp
	_set_story(text)
	_show_combat_choices()


func _show_combat_choices() -> void:
	var atk_text := ""
	var block_text := ""
	var back_text := ""
	match combat_round:
		1:
			atk_text = "1. 攻击（挥出短刃）"
			block_text = "2. 格挡（稳住呼吸）"
			back_text = "3. 后退（退回石阶）"
		2:
			atk_text = "1. 攻击（刺向雾核）"
			block_text = "2. 格挡（护住要害）"
			back_text = "3. 后退（退向灯塔）"
		3:
			atk_text = "1. 攻击（最后一击）"
			block_text = "2. 格挡（咬牙撑住）"
			back_text = "3. 后退（离开雾港）"
		_:
			atk_text = "1. 攻击（拼尽全力）"
			block_text = "2. 格挡（稳住阵脚）"
			back_text = "3. 后退（转身逃走）"
	_show_choices([
		{"text": atk_text, "cb": Callable(self, "_combat_attack")},
		{"text": block_text, "cb": Callable(self, "_combat_block")},
		{"text": back_text, "cb": Callable(self, "_combat_retreat")},
	])


func _combat_attack() -> void:
	if game_state != "combat":
		return
	var had_guard := guard_buff
	guard_buff = false
	var dmg := 5
	if torch_lit:
		dmg += 2
	if had_guard:
		dmg += 2
	enemy_hp -= dmg
	var msg := "[color=#ffcf7a]你挥出短刃，刃尖划过雾中的人影。[/color]（造成 %d 点伤害）\n" % dmg
	if enemy_hp <= 0:
		_show_victory()
		return
	var counter := 3
	if had_guard:
		counter = 1
	hp -= counter
	msg += "[color=#ff8f8f]灰烬反扑，你被擦中。[/color]（生命 -%d）\n" % counter
	_refresh_stats()
	if hp <= 0:
		_show_defeat()
		return
	combat_round += 1
	msg += "\n[color=#9fc4d8]敌人生命：%d　　你的生命：%d[/color]" % [enemy_hp, hp]
	_set_story(msg)
	_show_combat_choices()


func _combat_block() -> void:
	if game_state != "combat":
		return
	guard_buff = true
	will += 1
	hp -= 1
	_refresh_stats()
	if hp <= 0:
		_show_defeat()
		return
	combat_round += 1
	var msg := "[color=#8fd3e8]你压低重心，把短刃横在身前。[/color]\n"
	msg += "灰烬撞在刃面上，发出细碎的爆裂声。（生命 -1，意志 +1）\n"
	msg += "[color=#7fe0a0]下一次攻击将更沉重。[/color]\n"
	msg += "\n[color=#9fc4d8]敌人生命：%d　　你的生命：%d[/color]" % [enemy_hp, hp]
	_set_story(msg)
	_show_combat_choices()


func _combat_retreat() -> void:
	if game_state != "combat":
		return
	_show_retreat_ending()


func _show_victory() -> void:
	game_state = "victory"
	silver += 5
	_refresh_stats()
	var text := "[center][color=#e8c06a][font_size=24]胜利结局 · 雾散[/font_size][/color][/center]\n\n"
	text += "短刃刺入雾核的瞬间，人影像被风吹散的灰，无声地塌了下去。\n"
	text += "雾港的灯塔忽然亮了一瞬，又归于黑暗。你低下头，看见地上躺着五枚湿冷的银币。\n\n"
	text += "[color=#7fe0a0]银币 +5[/color]\n"
	text += "[color=#8fd3e8]你活了下来。至少今晚，雾港没有再夺走一个人。[/color]"
	_set_story(text)
	_show_choices([
		{"text": "再走一次", "cb": Callable(self, "_start_game")},
	])


func _show_defeat() -> void:
	game_state = "defeat"
	hp = 0
	_refresh_stats()
	var text := "[center][color=#e88a8a][font_size=24]失败结局 · 余烬熄灭[/font_size][/color][/center]\n\n"
	text += "你跪倒在湿冷的石板上，火把滚落，光在水洼里碎成几片。\n"
	text += "雾中的人影俯下身来，你听见它用你自己的声音说：“别怕，很快就结束了。”\n\n"
	text += "[color=#8fa8b8]你的故事停在了雾港的入口。[/color]"
	_set_story(text)
	_show_choices([
		{"text": "再走一次", "cb": Callable(self, "_start_game")},
	])


func _show_retreat_ending() -> void:
	game_state = "retreat"
	var text := "[center][color=#e8c06a][font_size=24]撤退结局 · 退回雾里[/font_size][/color][/center]\n\n"
	text += "你转身就跑，短刃在手里抖得厉害。雾在身后合拢，脚步声很快被吞没。\n"
	text += "你回到了醒来时的石阶，火把还在，行囊还在，仿佛什么都没发生过。\n"
	text += "只是从那天起，你再也听不见海的声音。\n\n"
	text += "[color=#8fa8b8]你活了下来，但雾港记住了你的背影。[/color]"
	_set_story(text)
	_show_choices([
		{"text": "再走一次", "cb": Callable(self, "_start_game")},
	])


func _show_choices(choices: Array) -> void:
	var buttons: Array = [btn_a, btn_b, btn_c]
	var count: int = mini(choices.size(), 3)
	var total_h: float = float(count) * BTN_H + float(maxi(count - 1, 0)) * BTN_GAP
	var start_y: float = BTN_BOTTOM - total_h
	for i in range(3):
		var b: Button = buttons[i]
		if i < count:
			var c = choices[i]
			b.visible = true
			b.text = str(c.get("text", ""))
			b.disabled = bool(c.get("disabled", false))
			b.set_meta("cb", c.get("cb", Callable()))
			b.position = Vector2(MARGIN, start_y + float(i) * (BTN_H + BTN_GAP))
			b.size = Vector2(BTN_W, BTN_H)
		else:
			b.visible = false
			b.set_meta("cb", Callable())


func _on_button_pressed(b: Button) -> void:
	if b.disabled:
		return
	var cb = b.get_meta("cb", Callable())
	if cb.is_valid():
		cb.call()
