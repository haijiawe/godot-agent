extends Control
## 雾港余烬 —— 简体中文 2D 文字 RPG
## 所有界面与游戏逻辑均在 _ready() 中由代码创建。

const MARGIN := 36.0
const BTN_W := 860.0
const BTN_H := 42.0
const BTN_GAP := 10.0

const COLOR_BG := Color("#0b1020")
const COLOR_GLOW := Color(0.20, 0.44, 0.47, 0.34)  # #1f6f78 半透明
const COLOR_GOLD := Color("#ffd24d")
const COLOR_TEXT := Color("#e8f4f4")
const COLOR_ACCENT := Color("#79d5e0")
const COLOR_MUTED := Color("#7fa8b0")

var font: SystemFont

var Backdrop: ColorRect
var Glow: TextureRect
var Title: Label
var Stats: Label
var Story: RichTextLabel
var ChoiceA: Button
var ChoiceB: Button
var ChoiceC: Button
var Hint: Label

# 角色状态
var hp := 20
var max_hp := 20
var will := 3
var coins := 0
var torch_lit := false

# 战斗状态
var enemy_name := ""
var enemy_hp := 0
var enemy_max := 0
var round_num := 0

var current_stage := "prologue"


func _ready() -> void:
	print("TEXT_RPG_READY")
	_build_ui()
	_update_stats()
	_show_prologue()


func _build_ui() -> void:
	font = SystemFont.new()
	font.font_names = PackedStringArray(["Microsoft YaHei", "Noto Sans CJK SC", "SimHei"])

	Backdrop = ColorRect.new()
	Backdrop.name = "Backdrop"
	Backdrop.color = COLOR_BG
	Backdrop.mouse_filter = Control.MOUSE_FILTER_IGNORE
	add_child(Backdrop)

	var glow_gradient := Gradient.new()
	glow_gradient.set_color(0, Color(0.12, 0.43, 0.47, 0.52))
	glow_gradient.set_color(1, Color(0.12, 0.43, 0.47, 0.0))
	var glow_texture := GradientTexture2D.new()
	glow_texture.gradient = glow_gradient
	glow_texture.width = 340
	glow_texture.height = 230
	glow_texture.fill = GradientTexture2D.FILL_RADIAL
	glow_texture.fill_from = Vector2(0.5, 0.5)
	glow_texture.fill_to = Vector2(0.5, 0.0)
	Glow = TextureRect.new()
	Glow.name = "Glow"
	Glow.texture = glow_texture
	Glow.expand_mode = TextureRect.EXPAND_IGNORE_SIZE
	Glow.stretch_mode = TextureRect.STRETCH_SCALE
	Glow.mouse_filter = Control.MOUSE_FILTER_IGNORE
	add_child(Glow)

	Title = Label.new()
	Title.name = "Title"
	Title.text = "雾港余烬"
	Title.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	_apply_font(Title, 34, COLOR_GOLD)
	Title.mouse_filter = Control.MOUSE_FILTER_IGNORE
	add_child(Title)

	Stats = Label.new()
	Stats.name = "Stats"
	Stats.horizontal_alignment = HORIZONTAL_ALIGNMENT_LEFT
	_apply_font(Stats, 18, COLOR_ACCENT)
	Stats.mouse_filter = Control.MOUSE_FILTER_IGNORE
	add_child(Stats)

	Story = RichTextLabel.new()
	Story.name = "Story"
	Story.bbcode_enabled = true
	Story.scroll_active = false
	Story.clip_contents = true
	Story.mouse_filter = Control.MOUSE_FILTER_IGNORE
	Story.add_theme_font_override("normal_font", font)
	Story.add_theme_font_size_override("normal_font_size", 20)
	Story.add_theme_color_override("default_color", COLOR_TEXT)
	var panel := StyleBoxFlat.new()
	panel.bg_color = Color(0.02, 0.04, 0.09, 0.55)
	panel.set_corner_radius_all(10)
	panel.border_color = Color(0.32, 0.55, 0.62, 0.5)
	panel.set_border_width_all(1)
	panel.content_margin_left = 16.0
	panel.content_margin_right = 16.0
	panel.content_margin_top = 12.0
	panel.content_margin_bottom = 12.0
	Story.add_theme_stylebox_override("panel", panel)
	add_child(Story)

	ChoiceA = _make_button("ChoiceA")
	ChoiceB = _make_button("ChoiceB")
	ChoiceC = _make_button("ChoiceC")
	ChoiceA.pressed.connect(_on_choice.bind(0))
	ChoiceB.pressed.connect(_on_choice.bind(1))
	ChoiceC.pressed.connect(_on_choice.bind(2))
	add_child(ChoiceA)
	add_child(ChoiceB)
	add_child(ChoiceC)

	Hint = Label.new()
	Hint.name = "Hint"
	Hint.text = "每一个选择都会改变结局"
	Hint.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	_apply_font(Hint, 16, COLOR_MUTED)
	Hint.mouse_filter = Control.MOUSE_FILTER_IGNORE
	add_child(Hint)

	_layout_ui()


func _make_button(btn_name: String) -> Button:
	var b := Button.new()
	b.name = btn_name
	b.add_theme_font_override("font", font)
	b.add_theme_font_size_override("font_size", 22)
	b.add_theme_color_override("font_color", Color("#dcecf0"))
	b.add_theme_color_override("font_hover_color", COLOR_GOLD)
	b.add_theme_color_override("font_pressed_color", Color("#aef0f6"))
	b.add_theme_color_override("font_focus_color", Color("#dcecf0"))
	var normal := StyleBoxFlat.new()
	normal.bg_color = Color(0.04, 0.07, 0.15, 0.92)
	normal.set_corner_radius_all(8)
	normal.border_color = Color(0.32, 0.55, 0.62, 0.7)
	normal.set_border_width_all(1)
	var hover := StyleBoxFlat.new()
	hover.bg_color = Color(0.08, 0.15, 0.28, 0.96)
	hover.set_corner_radius_all(8)
	hover.border_color = Color(0.55, 0.85, 0.9, 0.95)
	hover.set_border_width_all(1)
	var pressed := StyleBoxFlat.new()
	pressed.bg_color = Color(0.03, 0.2, 0.22, 0.98)
	pressed.set_corner_radius_all(8)
	pressed.border_color = COLOR_ACCENT
	pressed.set_border_width_all(1)
	var focus := StyleBoxFlat.new()
	focus.bg_color = Color(0.04, 0.07, 0.15, 0.92)
	focus.set_corner_radius_all(8)
	focus.border_color = COLOR_ACCENT
	focus.set_border_width_all(2)
	b.add_theme_stylebox_override("normal", normal)
	b.add_theme_stylebox_override("hover", hover)
	b.add_theme_stylebox_override("pressed", pressed)
	b.add_theme_stylebox_override("focus", focus)
	return b


func _apply_font(c: Control, fs: int, col: Color) -> void:
	c.add_theme_font_override("font", font)
	c.add_theme_font_size_override("font_size", fs)
	c.add_theme_color_override("font_color", col)


func _layout_ui() -> void:
	var w := size.x
	var h := size.y
	Backdrop.position = Vector2.ZERO
	Backdrop.size = Vector2(w, h)
	Glow.position = Vector2(maxf(w - 340.0, MARGIN), 0.0)
	Glow.size = Vector2(340.0, 230.0)
	Stats.position = Vector2(MARGIN, MARGIN)
	Stats.size = Vector2(420.0, 30.0)
	Title.position = Vector2((w - 320.0) / 2.0, 84.0)
	Title.size = Vector2(320.0, 48.0)
	Story.position = Vector2(MARGIN, 140.0)
	Story.size = Vector2(w - MARGIN * 2.0, 180.0)
	Hint.position = Vector2(MARGIN, 326.0)
	Hint.size = Vector2(w - MARGIN * 2.0, 26.0)
	var total := BTN_H * 3.0 + BTN_GAP * 2.0
	var by := h - MARGIN - total
	ChoiceA.position = Vector2((w - BTN_W) / 2.0, by)
	ChoiceA.size = Vector2(BTN_W, BTN_H)
	ChoiceB.position = Vector2((w - BTN_W) / 2.0, by + BTN_H + BTN_GAP)
	ChoiceB.size = Vector2(BTN_W, BTN_H)
	ChoiceC.position = Vector2((w - BTN_W) / 2.0, by + (BTN_H + BTN_GAP) * 2.0)
	ChoiceC.size = Vector2(BTN_W, BTN_H)


func _set_options(a: String, b: String, c: String) -> void:
	ChoiceA.text = a
	ChoiceB.text = b
	ChoiceC.text = c


func _update_stats() -> void:
	Stats.text = "生命 %d/%d    意志 %d    银币 %d" % [hp, max_hp, will, coins]


func _show_prologue() -> void:
	current_stage = "prologue"
	var text := ""
	if not torch_lit:
		text = "你在一艘搁浅的货船上醒来，海雾浓得像一层棉被，四周只有船板吱呀作响。\n\n" \
			+ "远处，雾港酒馆的灯火在雾气里摇晃。你摸了摸口袋：三枚银币、一根受潮的火把、一柄生锈的短刀。\n\n" \
			+ "[color=#79d5e0]雾港不大，但每一个选择都会改变结局。[/color]"
	else:
		text = "受潮的火把在你手里安静地燃烧，橘红的光撕开浓雾，照亮栈道上暗红的血迹。\n\n" \
			+ "你看见了通往酒馆的路，也看清了暗处那个佝偻的影子。他握着锈刀，堵在窄巷前。\n\n" \
			+ "[color=#ffd24d]火光之下，你出手会更稳。[/color]"
	Story.text = text
	_set_options("1. 进入雾港", "2. 检查行囊", "3. 点火把")


func _do_bag() -> void:
	current_stage = "prologue"
	Story.text = "你翻遍行囊：一根受潮的火把、一柄生锈的短刀、半块硬得像石头的干粮。\n\n" \
		+ "[color=#7fa8b0]没有值钱的东西——但至少短刀还能用，干粮还能啃。你收起行囊，回到甲板。[/color]"
	_set_options("1. 进入雾港", "2. 检查行囊", "3. 点火把")


func _do_torch() -> void:
	if torch_lit:
		current_stage = "prologue"
		Story.text = "火把已经燃着。你把它举高，火光在雾里辟出一小块清晰的世界。\n\n" \
			+ "[color=#7fa8b0]船下的水声忽然停了——雾港在等你的决定。[/color]"
		_set_options("1. 进入雾港", "2. 检查行囊", "3. 点火把")
		return
	torch_lit = true
	will = min(will + 1, 9)
	_update_stats()
	current_stage = "prologue"
	Story.text = "你划燃火绒，受潮的火把发出嘶嘶声，随即亮起橘红的光。浓雾在光芒中退缩，露出湿滑的栈道和暗红的血迹。\n\n" \
		+ "[color=#ffd24d]意志 +1[/color] 你感到精神一振。雾气在火光外涌动，像是被什么惊动了。"
	_set_options("1. 进入雾港", "2. 检查行囊", "3. 点火把")


func _enter_combat() -> void:
	enemy_name = "守港人"
	enemy_hp = 12
	enemy_max = 12
	round_num = 0
	current_stage = "combat"
	_next_round("")


func _next_round(extra: String) -> void:
	round_num += 1
	var lines := PackedStringArray()
	if extra != "":
		lines.append(extra)
	lines.append("—— 第 %d 回合 ——" % round_num)
	lines.append("%s 的血量：%d/%d" % [enemy_name, enemy_hp, enemy_max])
	lines.append("你的生命：%d/%d    意志：%d" % [hp, max_hp, will])
	if torch_lit:
		lines.append("[color=#7fa8b0]火把的光让你出手更稳（攻击伤害 +1）。[/color]")
	Story.text = "\n".join(lines)
	_set_options("攻击", "格挡", "后退")


func _do_attack() -> void:
	var dmg := randi_range(3, 6)
	if torch_lit:
		dmg += 1
	var crit := false
	if will > 0 and randf() < 0.35:
		dmg += 3
		will -= 1
		crit = true
	enemy_hp = maxi(0, enemy_hp - dmg)
	_update_stats()
	var msg := "你挥刀斩出，命中 %d 点。" % dmg
	if crit:
		msg += "\n你燃烧意志，打出重击！（意志 -1）"
	if enemy_hp <= 0:
		_victory()
		return
	var ed := randi_range(2, 4)
	hp = maxi(0, hp - ed)
	_update_stats()
	msg += "\n%s 反扑，你受到 %d 点伤害。" % [enemy_name, ed]
	if hp <= 0:
		_defeat()
		return
	_next_round(msg)


func _do_block() -> void:
	var ed := randi_range(2, 4)
	var taken := maxi(1, int(ceil(ed * 0.5)))
	hp = maxi(0, hp - taken)
	_update_stats()
	var msg := "你举刀格挡，%s 的锈刀砍在刀背上，你只受了 %d 点擦伤。" % [enemy_name, taken]
	if hp <= 0:
		_defeat()
		return
	_next_round(msg)


func _do_retreat() -> void:
	if randf() < 0.5:
		_retreat_ending()
		return
	var ed := randi_range(2, 3)
	hp = maxi(0, hp - ed)
	_update_stats()
	var msg := "你刚想后退，%s 一把拽住你的衣领，你挨了一记（-%d 生命）。退路被堵死了！" % [enemy_name, ed]
	if hp <= 0:
		_defeat()
		return
	_next_round(msg)


func _victory() -> void:
	current_stage = "victory"
	coins += 5
	will += 1
	_update_stats()
	Story.text = ("[color=#ffd24d]【胜利】[/color]\n\n%s 轰然倒地，锈刀滚进泥水里。你从他腰间解下一只沉甸甸的钱袋。\n\n" \
		+ "[color=#79d5e0]银币 +5    意志 +1[/color]") % enemy_name
	_set_options("1. 重新开始", "2. 查看结局", "3. 推开酒馆的门")


func _defeat() -> void:
	current_stage = "defeat"
	Story.text = "[color=#ff6b6b]【失败】[/color]\n\n你力竭倒下，倒在雾港冰冷的泥水里。守港人的影子缓缓罩下来……\n\n" \
		+ "[color=#7fa8b0]结局：失败[/color]"
	_set_options("1. 重新开始", "2. 查看结局", "3. 闭上眼睛")


func _retreat_ending() -> void:
	current_stage = "retreat"
	Story.text = "[color=#8fa8b8]【撤退】[/color]\n\n你转身逃回搁浅的货船，雾港的咆哮在身后渐渐远去。你什么都没得到，只有满身疲惫和一颗发凉的心。\n\n" \
		+ "[color=#7fa8b0]结局：撤退[/color]"
	_set_options("1. 重新开始", "2. 查看结局", "3. 望向雾港")


func _epilogue() -> void:
	current_stage = "epilogue"
	Story.text = "[color=#ffd24d]【尾声】[/color]\n\n酒馆里炉火正旺，有人在唱一支雾港的老歌。你攥着钱袋在门口站了一会儿——\n\n" \
		+ "[color=#79d5e0]属于你的故事，才刚刚开始。[/color]"
	_set_options("1. 重新开始", "2. 回味尾声", "3. 记住这一刻")


func _reprint_current() -> void:
	match current_stage:
		"victory":
			Story.text = "[color=#ffd24d]【胜利】[/color]\n\n%s 轰然倒地。你推开酒馆的门——雾港的秘密，才刚刚开始。" % enemy_name
		"defeat":
			Story.text = "[color=#ff6b6b]【失败】[/color]\n\n你力竭倒下，倒在雾港冰冷的泥水里。结局：失败"
		"retreat":
			Story.text = "[color=#8fa8b8]【撤退】[/color]\n\n你转身逃回搁浅的货船。结局：撤退"
		"epilogue":
			Story.text = "[color=#ffd24d]【尾声】[/color]\n\n酒馆里炉火正旺。属于你的故事，才刚刚开始。"


func _restart() -> void:
	hp = max_hp
	will = 3
	coins = 0
	torch_lit = false
	enemy_hp = 0
	enemy_max = 0
	round_num = 0
	_update_stats()
	_show_prologue()


func _on_choice(i: int) -> void:
	match current_stage:
		"prologue":
			match i:
				0:
					_enter_combat()
				1:
					_do_bag()
				2:
					_do_torch()
		"combat":
			match i:
				0:
					_do_attack()
				1:
					_do_block()
				2:
					_do_retreat()
		"victory":
			match i:
				0:
					_restart()
				1:
					_reprint_current()
				2:
					_epilogue()
		"defeat", "retreat":
			match i:
				0:
					_restart()
				1:
					_reprint_current()
				2:
					_reprint_current()
		"epilogue":
			match i:
				0:
					_restart()
				1:
					_reprint_current()
				2:
					_reprint_current()
