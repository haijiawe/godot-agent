extends CanvasLayer

## G101 UI: real 9-patch textures, OFL fonts, title art, boss bar and result
## summary. Node paths stay stable because runtime.ui addresses them directly.

var game
var theme: Theme
var root: Control
var title_panel: Control
var hud_panel: Control
var pause_panel: Control
var settings_panel: Control
var result_panel: Control
var flash_rect: ColorRect
var hp_bar: ProgressBar
var dash_bar: ProgressBar
var boss_bar: ProgressBar
var boss_panel: PanelContainer
var boss_name_label: Label
var hull_label: Label
var score_label: Label
var wave_label: Label
var timer_label: Label
var objective_label: Label
var mode_label: Label
var hint_label: Label
var session_label: Label
var banner_label: Label
var continue_button: Button
var difficulty_button: Button
var title_high_label: Label
var volume_slider: HSlider
var shake_check: CheckButton
var auto_pause_check: CheckButton
var result_title_label: Label
var result_stats_label: Label
var result_session_label: Label
var pause_title_label: Label
var last_boss_kind: String = ""
var settings_return: String = "title"
var banner_time: float = 0.0
var damage_flash: float = 0.0

func setup(owner_game) -> void:
	game = owner_game
	layer = 10
	process_mode = Node.PROCESS_MODE_ALWAYS
	theme = game.ui_theme
	_build()

func _build() -> void:
	root = Control.new()
	root.name = "Root"
	root.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	root.mouse_filter = Control.MOUSE_FILTER_STOP
	root.theme = theme
	add_child(root)

	_build_title()
	_build_hud()
	_build_pause()
	_build_settings()
	_build_result()

	flash_rect = ColorRect.new()
	flash_rect.name = "Flash"
	flash_rect.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	flash_rect.color = Color(1.0, 0.18, 0.22, 0.0)
	flash_rect.mouse_filter = Control.MOUSE_FILTER_IGNORE
	root.add_child(flash_rect)

func _build_title() -> void:
	title_panel = Control.new()
	title_panel.name = "TitlePanel"
	title_panel.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	title_panel.mouse_filter = Control.MOUSE_FILTER_STOP
	root.add_child(title_panel)

	var art := TextureRect.new()
	art.name = "TitleArt"
	art.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	art.texture = game.texture("title")
	art.expand_mode = TextureRect.EXPAND_IGNORE_SIZE
	art.stretch_mode = TextureRect.STRETCH_KEEP_ASPECT_COVERED
	art.mouse_filter = Control.MOUSE_FILTER_IGNORE
	title_panel.add_child(art)

	var bg := ColorRect.new()
	bg.name = "Backdrop"
	bg.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	bg.mouse_filter = Control.MOUSE_FILTER_IGNORE
	bg.color = Color(0.008, 0.016, 0.035, 0.28)
	title_panel.add_child(bg)

	var center := CenterContainer.new()
	center.name = "Center"
	center.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	title_panel.add_child(center)
	var box := VBoxContainer.new()
	box.name = "Box"
	box.custom_minimum_size = Vector2(520, 0)
	box.alignment = BoxContainer.ALIGNMENT_CENTER
	box.add_theme_constant_override("separation", 9)
	center.add_child(box)

	var title := _label("Title", "NULL SIGNAL", 62, Color("#67e8f9"))
	title.add_theme_font_override("font", game.display_font())
	title.add_theme_constant_override("outline_size", 9)
	title.add_theme_color_override("font_outline_color", Color("#031018"))
	title.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	box.add_child(title)
	var subtitle := _label("Subtitle", "G101  ·  EIGHT WAVES  ·  TWO BOSSES", 18, Color("#7dd3fc"))
	subtitle.add_theme_font_override("font", game.body_bold_font())
	subtitle.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	box.add_child(subtitle)
	title_high_label = _label("HighScore", "HIGH SCORE 000000", 15, Color("#94a3b8"))
	title_high_label.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	box.add_child(title_high_label)

	var spacer := Control.new()
	spacer.custom_minimum_size = Vector2(0, 14)
	box.add_child(spacer)

	continue_button = _button(box, "ContinueButton", "CONTINUE CHECKPOINT", _on_continue, 300)
	_button(box, "StartButton", "START RUN", _on_start, 300)
	difficulty_button = _button(box, "DifficultyButton", "MODE  NORMAL", _on_difficulty, 300)
	_button(box, "TitleSettingsButton", "SETTINGS", _on_settings_from_title, 300)

	var controls := _label("Controls",
		"WASD / STICK      move\n" +
		"SPACE / SHIFT / A dash (i-frames)\n" +
		"AUTO-FIRE         locks nearest hostile\n" +
		"ESC / START       pause", 14, Color("#7c8fa6"))
	controls.add_theme_font_override("font", game.body_font())
	controls.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	controls.add_theme_constant_override("line_spacing", 3)
	box.add_child(controls)
	var version := _label("Version", "G101  ·  BUILD 2026.12  ·  OFL FONTS  ·  PNG/WAV ASSETS", 11, Color("#7089a3"))
	version.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	box.add_child(version)

func _build_hud() -> void:
	hud_panel = Control.new()
	hud_panel.name = "Hud"
	hud_panel.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	hud_panel.mouse_filter = Control.MOUSE_FILTER_IGNORE
	root.add_child(hud_panel)

	var left := PanelContainer.new()
	left.name = "Vitals"
	left.position = Vector2(24, 24)
	left.custom_minimum_size = Vector2(318, 0)
	hud_panel.add_child(left)
	var left_margin := MarginContainer.new()
	left_margin.add_theme_constant_override("margin_left", 16)
	left_margin.add_theme_constant_override("margin_right", 16)
	left_margin.add_theme_constant_override("margin_top", 10)
	left_margin.add_theme_constant_override("margin_bottom", 10)
	left.add_child(left_margin)
	var left_box := VBoxContainer.new()
	left_box.add_theme_constant_override("separation", 7)
	left_margin.add_child(left_box)
	hull_label = _label("HullLabel", "HULL 120 / 120", 16, Color("#e2e8f0"))
	left_box.add_child(hull_label)
	hp_bar = _bar("HealthBar", Color("#22d3ee"))
	left_box.add_child(hp_bar)
	dash_bar = _bar("DashBar", Color("#a78bfa"))
	left_box.add_child(dash_bar)
	mode_label = _label("ModeLabel", "MODE  NORMAL", 12, Color("#7dd3fc"))
	left_box.add_child(mode_label)

	var right := PanelContainer.new()
	right.name = "RunStats"
	right.anchor_left = 1.0
	right.anchor_right = 1.0
	right.offset_left = -340.0
	right.offset_right = -24.0
	right.offset_top = 24.0
	right.offset_bottom = 190.0
	right.custom_minimum_size = Vector2(316, 0)
	hud_panel.add_child(right)
	var right_margin := MarginContainer.new()
	right_margin.add_theme_constant_override("margin_left", 16)
	right_margin.add_theme_constant_override("margin_right", 16)
	right_margin.add_theme_constant_override("margin_top", 10)
	right_margin.add_theme_constant_override("margin_bottom", 10)
	right.add_child(right_margin)
	var right_box := VBoxContainer.new()
	right_box.add_theme_constant_override("separation", 4)
	right_margin.add_child(right_box)
	wave_label = _label("WaveLabel", "WAVE 1 / 8", 16, Color("#67e8f9"))
	wave_label.add_theme_font_override("font", game.body_bold_font())
	right_box.add_child(wave_label)
	score_label = _label("ScoreLabel", "SCORE 000000", 22, Color("#f8fafc"))
	score_label.add_theme_font_override("font", game.body_bold_font())
	right_box.add_child(score_label)
	timer_label = _label("TimerLabel", "00:00.0", 14, Color("#94a3b8"))
	right_box.add_child(timer_label)
	objective_label = _label("ObjectiveLabel", "OBJECTIVE  clear the arena", 12, Color("#7dd3fc"))
	right_box.add_child(objective_label)
	session_label = _label("SessionLabel", "", 10, Color("#7089a3"))
	right_box.add_child(session_label)

	boss_panel = PanelContainer.new()
	boss_panel.name = "BossPanel"
	boss_panel.anchor_left = 0.5
	boss_panel.anchor_right = 0.5
	boss_panel.offset_left = -260.0
	boss_panel.offset_right = 260.0
	boss_panel.offset_top = 26.0
	boss_panel.offset_bottom = 96.0
	hud_panel.add_child(boss_panel)
	var boss_margin := MarginContainer.new()
	boss_margin.add_theme_constant_override("margin_left", 16)
	boss_margin.add_theme_constant_override("margin_right", 16)
	boss_margin.add_theme_constant_override("margin_top", 7)
	boss_margin.add_theme_constant_override("margin_bottom", 7)
	boss_panel.add_child(boss_margin)
	var boss_box := VBoxContainer.new()
	boss_box.add_theme_constant_override("separation", 3)
	boss_margin.add_child(boss_box)
	boss_name_label = _label("BossName", "WARDEN", 16, Color("#fda4af"))
	boss_name_label.add_theme_font_override("font", game.display_font())
	boss_name_label.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	boss_box.add_child(boss_name_label)
	boss_bar = _bar("BossHealth", Color("#f43f5e"))
	boss_box.add_child(boss_bar)

	banner_label = _label("Banner", "", 40, Color("#67e8f9"))
	banner_label.add_theme_font_override("font", game.display_font())
	banner_label.anchor_left = 0.0
	banner_label.anchor_right = 1.0
	banner_label.offset_top = 120.0
	banner_label.offset_bottom = 176.0
	banner_label.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	banner_label.modulate.a = 0.0
	hud_panel.add_child(banner_label)

	hint_label = _label("Hint", "WASD move  ·  SPACE dash  ·  fire is automatic", 13, Color("#7c8fa6"))
	hint_label.anchor_left = 0.0
	hint_label.anchor_right = 1.0
	hint_label.anchor_top = 1.0
	hint_label.anchor_bottom = 1.0
	hint_label.offset_top = -36.0
	hint_label.offset_bottom = -8.0
	hint_label.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	hud_panel.add_child(hint_label)

func _build_pause() -> void:
	pause_panel = Control.new()
	pause_panel.name = "PausePanel"
	pause_panel.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	pause_panel.mouse_filter = Control.MOUSE_FILTER_STOP
	root.add_child(pause_panel)
	var bg := ColorRect.new()
	bg.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	bg.mouse_filter = Control.MOUSE_FILTER_IGNORE
	bg.color = Color(0.01, 0.02, 0.04, 0.76)
	pause_panel.add_child(bg)
	var center := CenterContainer.new()
	center.name = "Center"
	center.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	pause_panel.add_child(center)
	var panel := PanelContainer.new()
	panel.name = "Panel"
	panel.custom_minimum_size = Vector2(400, 0)
	center.add_child(panel)
	var margin := MarginContainer.new()
	margin.name = "Margin"
	margin.add_theme_constant_override("margin_left", 30)
	margin.add_theme_constant_override("margin_right", 30)
	margin.add_theme_constant_override("margin_top", 26)
	margin.add_theme_constant_override("margin_bottom", 26)
	panel.add_child(margin)
	var box := VBoxContainer.new()
	box.name = "Box"
	box.add_theme_constant_override("separation", 9)
	margin.add_child(box)
	pause_title_label = _label("Title", "PAUSED", 34, Color("#67e8f9"))
	pause_title_label.add_theme_font_override("font", game.display_font())
	pause_title_label.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	box.add_child(pause_title_label)
	_button(box, "ResumeButton", "RESUME", _on_resume, 320)
	_button(box, "PauseSaveButton", "SAVE CHECKPOINT", _on_save, 320)
	_button(box, "PauseSettingsButton", "SETTINGS", _on_settings_from_pause, 320)
	_button(box, "PauseRestartButton", "RESTART RUN", _on_restart, 320)
	_button(box, "PauseTitleButton", "QUIT TO TITLE", _on_title, 320)

func _build_settings() -> void:
	settings_panel = Control.new()
	settings_panel.name = "SettingsPanel"
	settings_panel.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	settings_panel.mouse_filter = Control.MOUSE_FILTER_STOP
	root.add_child(settings_panel)
	var bg := ColorRect.new()
	bg.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	bg.mouse_filter = Control.MOUSE_FILTER_IGNORE
	bg.color = Color(0.01, 0.02, 0.04, 0.80)
	settings_panel.add_child(bg)
	var center := CenterContainer.new()
	center.name = "Center"
	center.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	settings_panel.add_child(center)
	var panel := PanelContainer.new()
	panel.name = "Panel"
	panel.custom_minimum_size = Vector2(450, 0)
	center.add_child(panel)
	var margin := MarginContainer.new()
	margin.name = "Margin"
	margin.add_theme_constant_override("margin_left", 30)
	margin.add_theme_constant_override("margin_right", 30)
	margin.add_theme_constant_override("margin_top", 26)
	margin.add_theme_constant_override("margin_bottom", 26)
	panel.add_child(margin)
	var box := VBoxContainer.new()
	box.name = "Box"
	box.add_theme_constant_override("separation", 11)
	margin.add_child(box)
	var title := _label("Title", "SETTINGS", 30, Color("#67e8f9"))
	title.add_theme_font_override("font", game.display_font())
	title.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	box.add_child(title)
	box.add_child(_label("VolumeLabel", "MASTER VOLUME", 13, Color("#94a3b8")))
	volume_slider = HSlider.new()
	volume_slider.name = "VolumeSlider"
	volume_slider.min_value = 0.0
	volume_slider.max_value = 1.0
	volume_slider.step = 0.01
	volume_slider.value = 0.7
	volume_slider.custom_minimum_size = Vector2(360, 26)
	box.add_child(volume_slider)
	shake_check = CheckButton.new()
	shake_check.name = "ShakeCheck"
	shake_check.text = "SCREEN SHAKE"
	shake_check.button_pressed = true
	box.add_child(shake_check)
	auto_pause_check = CheckButton.new()
	auto_pause_check.name = "AutoPauseCheck"
	auto_pause_check.text = "AUTO-PAUSE ON FOCUS LOSS"
	auto_pause_check.button_pressed = true
	box.add_child(auto_pause_check)
	var note := _label("Note", "Atomic save with .bak recovery. Telemetry is local: user://g101_telemetry.jsonl", 11, Color("#64748b"))
	note.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	box.add_child(note)
	_button(box, "SettingsCloseButton", "BACK", _on_settings_close, 320)
	volume_slider.value_changed.connect(_on_volume_changed)
	shake_check.toggled.connect(_on_shake_toggled)
	auto_pause_check.toggled.connect(_on_auto_pause_toggled)

func _build_result() -> void:
	result_panel = Control.new()
	result_panel.name = "ResultPanel"
	result_panel.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	result_panel.mouse_filter = Control.MOUSE_FILTER_STOP
	root.add_child(result_panel)
	var bg := ColorRect.new()
	bg.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	bg.mouse_filter = Control.MOUSE_FILTER_IGNORE
	bg.color = Color(0.01, 0.02, 0.04, 0.82)
	result_panel.add_child(bg)
	var center := CenterContainer.new()
	center.name = "Center"
	center.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	result_panel.add_child(center)
	var panel := PanelContainer.new()
	panel.name = "Panel"
	panel.custom_minimum_size = Vector2(490, 0)
	center.add_child(panel)
	var margin := MarginContainer.new()
	margin.name = "Margin"
	margin.add_theme_constant_override("margin_left", 34)
	margin.add_theme_constant_override("margin_right", 34)
	margin.add_theme_constant_override("margin_top", 28)
	margin.add_theme_constant_override("margin_bottom", 28)
	panel.add_child(margin)
	var box := VBoxContainer.new()
	box.name = "Box"
	box.add_theme_constant_override("separation", 10)
	margin.add_child(box)
	result_title_label = _label("ResultTitle", "RUN COMPLETE", 34, Color("#67e8f9"))
	result_title_label.add_theme_font_override("font", game.display_font())
	result_title_label.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	box.add_child(result_title_label)
	result_stats_label = _label("ResultStats", "", 16, Color("#cbd5e1"))
	result_stats_label.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	result_stats_label.add_theme_constant_override("line_spacing", 4)
	box.add_child(result_stats_label)
	result_session_label = _label("ResultSession", "", 10, Color("#7089a3"))
	result_session_label.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	box.add_child(result_session_label)
	_button(box, "RetryButton", "RETRY", _on_restart, 320)
	_button(box, "ResultTitleButton", "TITLE", _on_title, 320)

func _label(name: String, text: String, size: int, color: Color) -> Label:
	var label := Label.new()
	label.name = name
	label.text = text
	label.add_theme_font_size_override("font_size", size)
	label.add_theme_color_override("font_color", color)
	label.mouse_filter = Control.MOUSE_FILTER_IGNORE
	return label

func _button(parent: Node, name: String, text: String, callback: Callable, width: float = 280) -> Button:
	var button := Button.new()
	button.name = name
	button.text = text
	button.custom_minimum_size = Vector2(width, 46)
	button.add_theme_font_size_override("font_size", 18)
	button.add_theme_font_override("font", game.body_bold_font())
	button.size_flags_horizontal = Control.SIZE_SHRINK_CENTER
	button.pressed.connect(callback)
	parent.add_child(button)
	return button

func _bar(name: String, color: Color) -> ProgressBar:
	var bar := ProgressBar.new()
	bar.name = name
	bar.custom_minimum_size = Vector2(286, 13)
	bar.min_value = 0.0
	bar.max_value = 100.0
	bar.value = 100.0
	bar.show_percentage = false
	bar.add_theme_stylebox_override("background", game.ui_styles["bar_bg"])
	var fill := StyleBoxFlat.new()
	fill.bg_color = color
	fill.set_corner_radius_all(2)
	bar.add_theme_stylebox_override("fill", fill)
	return bar

func _format_time(seconds: float) -> String:
	var total := maxf(0.0, seconds)
	var minutes := int(total / 60.0)
	var secs := int(total) % 60
	var tenths := int((total - floor(total)) * 10.0)
	return "%02d:%02d.%d" % [minutes, secs, tenths]

func refresh_difficulty() -> void:
	if difficulty_button != null:
		difficulty_button.text = "MODE  " + str(game.difficulty)
	if mode_label != null:
		mode_label.text = "MODE  " + str(game.difficulty)

func show_title(save_exists: bool) -> void:
	title_panel.visible = true
	hud_panel.visible = false
	pause_panel.visible = false
	settings_panel.visible = false
	result_panel.visible = false
	continue_button.disabled = not save_exists
	continue_button.visible = save_exists
	title_high_label.text = "HIGH SCORE %06d" % game.high_score
	refresh_difficulty()
	title_panel.modulate = Color.WHITE

func show_play() -> void:
	title_panel.visible = false
	hud_panel.visible = true
	pause_panel.visible = false
	settings_panel.visible = false
	result_panel.visible = false
	boss_panel.visible = false
	hud_panel.modulate = Color.WHITE
	refresh_difficulty()

func show_pause() -> void:
	title_panel.visible = false
	hud_panel.visible = true
	pause_panel.visible = true
	settings_panel.visible = false
	result_panel.visible = false
	pause_title_label.text = "AUTO-PAUSED" if game.focus_paused else "PAUSED"

func show_result(win: bool, state: Dictionary) -> void:
	title_panel.visible = false
	hud_panel.visible = true
	pause_panel.visible = false
	settings_panel.visible = false
	result_panel.visible = true
	result_title_label.text = "SIGNAL SECURED" if win else "SIGNAL LOST"
	result_title_label.add_theme_color_override("font_color", Color("#86efac") if win else Color("#fb7185"))
	result_stats_label.text = "MODE  %s\nSCORE  %d\nWAVE  %d / %d\nTIME  %s\nKILLS  %d    DAMAGE TAKEN  %d" % [
		str(state.get("difficulty", "NORMAL")),
		int(state.get("score", 0)), int(state.get("wave", 0)), int(state.get("wave_cap", 8)),
		_format_time(float(state.get("run_time", 0.0))),
		int(state.get("kills", 0)), int(round(float(state.get("damage_taken", 0.0))))
	]
	result_session_label.text = "TELEMETRY SAVED LOCALLY"

func open_settings(return_to: String) -> void:
	settings_return = return_to
	settings_panel.visible = true
	volume_slider.set_value_no_signal(float(game.settings["volume"]))
	shake_check.set_pressed_no_signal(bool(game.settings["shake"]))
	auto_pause_check.set_pressed_no_signal(bool(game.settings["auto_pause"]))
	if return_to == "pause":
		pause_panel.visible = false
	else:
		title_panel.visible = false
		hud_panel.visible = false

func close_settings() -> void:
	settings_panel.visible = false
	if settings_return == "pause":
		pause_panel.visible = true
		hud_panel.visible = true
	else:
		title_panel.visible = true
		hud_panel.visible = false

func update_state(owner_game) -> void:
	if owner_game == null or owner_game.player == null:
		return
	var p = owner_game.player
	hp_bar.max_value = p.max_hp
	hp_bar.value = p.hp
	hull_label.text = "HULL %d / %d" % [int(round(p.hp)), int(round(p.max_hp))]
	if p.hp < p.max_hp * 0.35:
		hull_label.add_theme_color_override("font_color", Color("#fb7185"))
	else:
		hull_label.add_theme_color_override("font_color", Color("#e2e8f0"))
	dash_bar.value = 100.0 * (1.0 - clampf(p.dash_cooldown / 1.15, 0.0, 1.0))
	wave_label.text = "WAVE %d / %d" % [owner_game.wave, owner_game.MAX_WAVE]
	score_label.text = "SCORE %d" % owner_game.score
	timer_label.text = _format_time(owner_game.run_time)
	mode_label.text = "MODE  " + str(owner_game.difficulty)
	session_label.visible = false
	var b = owner_game.boss
	if b != null and is_instance_valid(b) and not b.dead:
		boss_panel.visible = true
		if b.kind != last_boss_kind:
			last_boss_kind = b.kind
			var boss_color := Color("#facc15") if b.kind == "sentinel" else Color("#f43f5e")
			var boss_fill := StyleBoxFlat.new()
			boss_fill.bg_color = boss_color
			boss_fill.set_corner_radius_all(2)
			boss_bar.add_theme_stylebox_override("fill", boss_fill)
			boss_name_label.add_theme_color_override("font_color", boss_color)
		boss_name_label.text = "SENTINEL  //  MINI-BOSS" if b.kind == "sentinel" else "WARDEN  //  FINAL SIGNAL"
		boss_bar.max_value = b.max_hp
		boss_bar.value = b.hp
	else:
		boss_panel.visible = false
		last_boss_kind = ""
	var phase: String = str(owner_game.phase_name())
	if phase == "victory":
		objective_label.text = "OBJECTIVE  signal secured"
	elif phase == "defeat":
		objective_label.text = "OBJECTIVE  signal lost"
	elif owner_game.between_waves:
		objective_label.text = "OBJECTIVE  next wave incoming"
	elif b != null and is_instance_valid(b) and not b.dead:
		objective_label.text = "OBJECTIVE  break the boss"
	elif owner_game.wave >= owner_game.MAX_WAVE:
		objective_label.text = "OBJECTIVE  destroy the Warden"
	else:
		objective_label.text = "OBJECTIVE  clear the arena"
	hint_label.visible = owner_game.phase_name() == "playing" and owner_game.run_time < 14.0

func show_banner(text: String, color: Color) -> void:
	banner_label.text = text
	banner_label.add_theme_color_override("font_color", color)
	banner_label.modulate.a = 1.0
	banner_time = 1.8

func pulse() -> void:
	damage_flash = 0.18
	if hud_panel != null:
		hud_panel.modulate = Color(1.0, 0.72, 0.72, 1.0)

func set_flash(value: float) -> void:
	if flash_rect == null:
		return
	flash_rect.color.a = clampf(value * 0.36, 0.0, 0.40)

func _process(delta: float) -> void:
	if banner_label != null and banner_time > 0.0:
		banner_time -= delta
		banner_label.modulate.a = clampf(banner_time / 0.55, 0.0, 1.0)
	if damage_flash > 0.0:
		damage_flash = maxf(0.0, damage_flash - delta)
		if damage_flash <= 0.0 and hud_panel != null:
			hud_panel.modulate = Color.WHITE

func _on_start() -> void:
	game._play_sfx("ui")
	game.start_run(false)

func _on_continue() -> void:
	game._play_sfx("ui")
	game.start_run(true)

func _on_difficulty() -> void:
	game._play_sfx("ui")
	game.cycle_difficulty()

func _on_resume() -> void:
	game.resume_game()

func _on_save() -> void:
	game.save_game()
	show_banner("CHECKPOINT SAVED", Color("#86efac"))

func _on_restart() -> void:
	game.start_run(false)

func _on_title() -> void:
	game._show_title()

func _on_settings_from_title() -> void:
	open_settings("title")

func _on_settings_from_pause() -> void:
	open_settings("pause")

func _on_settings_close() -> void:
	close_settings()

func _on_volume_changed(value: float) -> void:
	game.set_master_volume(value)

func _on_shake_toggled(value: bool) -> void:
	game.set_shake_enabled(value)

func _on_auto_pause_toggled(value: bool) -> void:
	game.set_auto_pause_enabled(value)
