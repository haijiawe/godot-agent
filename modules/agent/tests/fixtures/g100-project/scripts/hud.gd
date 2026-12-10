extends CanvasLayer

## All UI is built in code so the slice has no theme/resource dependency.
## Paths are stable because runtime.ui query/click addresses them by node path.

var game
var root: Control
var title_panel: Control
var hud_panel: Control
var pause_panel: Control
var settings_panel: Control
var result_panel: Control
var flash_rect: ColorRect
var hp_bar: ProgressBar
var dash_bar: ProgressBar
var hull_label: Label
var score_label: Label
var wave_label: Label
var timer_label: Label
var objective_label: Label
var hint_label: Label
var banner_label: Label
var continue_button: Button
var title_high_label: Label
var volume_slider: HSlider
var shake_check: CheckButton
var result_title_label: Label
var result_stats_label: Label
var settings_return: String = "title"
var banner_time: float = 0.0
var damage_flash: float = 0.0

func setup(owner_game) -> void:
	game = owner_game
	layer = 10
	process_mode = Node.PROCESS_MODE_ALWAYS
	_build()

func _build() -> void:
	root = Control.new()
	root.name = "Root"
	root.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	root.mouse_filter = Control.MOUSE_FILTER_STOP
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
	var bg := ColorRect.new()
	bg.name = "Backdrop"
	bg.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	bg.mouse_filter = Control.MOUSE_FILTER_IGNORE
	bg.color = Color(0.015, 0.025, 0.055, 0.72)
	title_panel.add_child(bg)
	var center := CenterContainer.new()
	center.name = "Center"
	center.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	title_panel.add_child(center)
	var box := VBoxContainer.new()
	box.name = "Box"
	box.custom_minimum_size = Vector2(460, 0)
	box.alignment = BoxContainer.ALIGNMENT_CENTER
	box.add_theme_constant_override("separation", 10)
	center.add_child(box)

	var title := _label("Title", "NULL SIGNAL", 64, Color("#67e8f9"))
	title.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	box.add_child(title)
	var subtitle := _label("Subtitle", "A PLAYABLE VERTICAL SLICE  ·  G100", 14, Color("#7dd3fc"))
	subtitle.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	box.add_child(subtitle)
	title_high_label = _label("HighScore", "HIGH SCORE 000000", 14, Color("#94a3b8"))
	title_high_label.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	box.add_child(title_high_label)

	var spacer := Control.new()
	spacer.custom_minimum_size = Vector2(0, 18)
	box.add_child(spacer)

	continue_button = _button(box, "ContinueButton", "CONTINUE CHECKPOINT", _on_continue, 280)
	_button(box, "StartButton", "START RUN", _on_start, 280)
	_button(box, "TitleSettingsButton", "SETTINGS", _on_settings_from_title, 280)

	var controls := _label("Controls",
		"WASD / ARROWS   move\n" +
		"SPACE / SHIFT   dash (i-frames)\n" +
		"AUTO-FIRE       locks nearest hostile\n" +
		"ESC             pause", 14, Color("#64748b"))
	controls.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	controls.add_theme_constant_override("line_spacing", 4)
	box.add_child(controls)

func _build_hud() -> void:
	hud_panel = Control.new()
	hud_panel.name = "Hud"
	hud_panel.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	hud_panel.mouse_filter = Control.MOUSE_FILTER_IGNORE
	root.add_child(hud_panel)

	var left := PanelContainer.new()
	left.name = "Vitals"
	left.position = Vector2(24, 24)
	left.custom_minimum_size = Vector2(300, 0)
	left.add_theme_stylebox_override("panel", _panel_style(Color(0.035, 0.06, 0.10, 0.88), Color(0.16, 0.55, 0.70, 0.55)))
	hud_panel.add_child(left)
	var left_margin := MarginContainer.new()
	left_margin.add_theme_constant_override("margin_left", 14)
	left_margin.add_theme_constant_override("margin_right", 14)
	left_margin.add_theme_constant_override("margin_top", 10)
	left_margin.add_theme_constant_override("margin_bottom", 10)
	left.add_child(left_margin)
	var left_box := VBoxContainer.new()
	left_box.add_theme_constant_override("separation", 6)
	left_margin.add_child(left_box)
	hull_label = _label("HullLabel", "HULL 100 / 100", 15, Color("#e2e8f0"))
	left_box.add_child(hull_label)
	hp_bar = _bar("HealthBar", Color("#22d3ee"))
	left_box.add_child(hp_bar)
	dash_bar = _bar("DashBar", Color("#a78bfa"))
	left_box.add_child(dash_bar)

	var right := PanelContainer.new()
	right.name = "RunStats"
	right.anchor_left = 1.0
	right.anchor_right = 1.0
	right.anchor_top = 0.0
	right.anchor_bottom = 0.0
	right.offset_left = -330.0
	right.offset_right = -24.0
	right.offset_top = 24.0
	right.offset_bottom = 160.0
	right.custom_minimum_size = Vector2(306, 0)
	right.add_theme_stylebox_override("panel", _panel_style(Color(0.035, 0.06, 0.10, 0.88), Color(0.16, 0.55, 0.70, 0.55)))
	hud_panel.add_child(right)
	var right_margin := MarginContainer.new()
	right_margin.add_theme_constant_override("margin_left", 14)
	right_margin.add_theme_constant_override("margin_right", 14)
	right_margin.add_theme_constant_override("margin_top", 10)
	right_margin.add_theme_constant_override("margin_bottom", 10)
	right.add_child(right_margin)
	var right_box := VBoxContainer.new()
	right_box.add_theme_constant_override("separation", 4)
	right_margin.add_child(right_box)
	wave_label = _label("WaveLabel", "WAVE 1 / 3", 15, Color("#67e8f9"))
	right_box.add_child(wave_label)
	score_label = _label("ScoreLabel", "SCORE 000000", 20, Color("#f8fafc"))
	right_box.add_child(score_label)
	timer_label = _label("TimerLabel", "00:00.0", 13, Color("#94a3b8"))
	right_box.add_child(timer_label)
	objective_label = _label("ObjectiveLabel", "OBJECTIVE  clear the arena", 12, Color("#7dd3fc"))
	right_box.add_child(objective_label)

	banner_label = _label("Banner", "", 38, Color("#67e8f9"))
	banner_label.anchor_left = 0.0
	banner_label.anchor_right = 1.0
	banner_label.anchor_top = 0.0
	banner_label.anchor_bottom = 0.0
	banner_label.offset_left = 0.0
	banner_label.offset_right = 0.0
	banner_label.offset_top = 96.0
	banner_label.offset_bottom = 150.0
	banner_label.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	banner_label.modulate.a = 0.0
	hud_panel.add_child(banner_label)

	hint_label = _label("Hint", "WASD move   ·   SPACE dash   ·   fire is automatic", 13, Color("#64748b"))
	hint_label.anchor_left = 0.0
	hint_label.anchor_right = 1.0
	hint_label.anchor_top = 1.0
	hint_label.anchor_bottom = 1.0
	hint_label.offset_left = 0.0
	hint_label.offset_right = 0.0
	hint_label.offset_top = -34.0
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
	bg.color = Color(0.01, 0.02, 0.04, 0.74)
	pause_panel.add_child(bg)
	var center := CenterContainer.new()
	center.name = "Center"
	center.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	pause_panel.add_child(center)
	var panel := PanelContainer.new()
	panel.name = "Panel"
	panel.custom_minimum_size = Vector2(380, 0)
	panel.add_theme_stylebox_override("panel", _panel_style(Color(0.035, 0.06, 0.10, 0.97), Color(0.16, 0.55, 0.70, 0.75)))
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
	var title := _label("Title", "PAUSED", 34, Color("#67e8f9"))
	title.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	box.add_child(title)
	_button(box, "ResumeButton", "RESUME", _on_resume, 300)
	_button(box, "PauseSaveButton", "SAVE CHECKPOINT", _on_save, 300)
	_button(box, "PauseSettingsButton", "SETTINGS", _on_settings_from_pause, 300)
	_button(box, "PauseRestartButton", "RESTART RUN", _on_restart, 300)
	_button(box, "PauseTitleButton", "QUIT TO TITLE", _on_title, 300)

func _build_settings() -> void:
	settings_panel = Control.new()
	settings_panel.name = "SettingsPanel"
	settings_panel.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	settings_panel.mouse_filter = Control.MOUSE_FILTER_STOP
	root.add_child(settings_panel)
	var bg := ColorRect.new()
	bg.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	bg.mouse_filter = Control.MOUSE_FILTER_IGNORE
	bg.color = Color(0.01, 0.02, 0.04, 0.78)
	settings_panel.add_child(bg)
	var center := CenterContainer.new()
	center.name = "Center"
	center.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	settings_panel.add_child(center)
	var panel := PanelContainer.new()
	panel.name = "Panel"
	panel.custom_minimum_size = Vector2(430, 0)
	panel.add_theme_stylebox_override("panel", _panel_style(Color(0.035, 0.06, 0.10, 0.98), Color(0.16, 0.55, 0.70, 0.75)))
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
	box.add_theme_constant_override("separation", 12)
	margin.add_child(box)
	var title := _label("Title", "SETTINGS", 30, Color("#67e8f9"))
	title.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	box.add_child(title)
	box.add_child(_label("VolumeLabel", "MASTER VOLUME", 13, Color("#94a3b8")))
	volume_slider = HSlider.new()
	volume_slider.name = "VolumeSlider"
	volume_slider.min_value = 0.0
	volume_slider.max_value = 1.0
	volume_slider.step = 0.01
	volume_slider.value = 0.7
	volume_slider.custom_minimum_size = Vector2(340, 26)
	box.add_child(volume_slider)
	shake_check = CheckButton.new()
	shake_check.name = "ShakeCheck"
	shake_check.text = "SCREEN SHAKE"
	shake_check.button_pressed = true
	box.add_child(shake_check)
	var note := _label("Note", "Settings and high score persist in user://g100_save.json", 11, Color("#64748b"))
	note.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	box.add_child(note)
	_button(box, "SettingsCloseButton", "BACK", _on_settings_close, 300)
	volume_slider.value_changed.connect(_on_volume_changed)
	shake_check.toggled.connect(_on_shake_toggled)

func _build_result() -> void:
	result_panel = Control.new()
	result_panel.name = "ResultPanel"
	result_panel.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	result_panel.mouse_filter = Control.MOUSE_FILTER_STOP
	root.add_child(result_panel)
	var bg := ColorRect.new()
	bg.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	bg.mouse_filter = Control.MOUSE_FILTER_IGNORE
	bg.color = Color(0.01, 0.02, 0.04, 0.80)
	result_panel.add_child(bg)
	var center := CenterContainer.new()
	center.name = "Center"
	center.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	result_panel.add_child(center)
	var panel := PanelContainer.new()
	panel.name = "Panel"
	panel.custom_minimum_size = Vector2(460, 0)
	panel.add_theme_stylebox_override("panel", _panel_style(Color(0.035, 0.06, 0.10, 0.98), Color(0.16, 0.55, 0.70, 0.75)))
	center.add_child(panel)
	var margin := MarginContainer.new()
	margin.name = "Margin"
	margin.add_theme_constant_override("margin_left", 34)
	margin.add_theme_constant_override("margin_right", 34)
	margin.add_theme_constant_override("margin_top", 30)
	margin.add_theme_constant_override("margin_bottom", 30)
	panel.add_child(margin)
	var box := VBoxContainer.new()
	box.name = "Box"
	box.add_theme_constant_override("separation", 12)
	margin.add_child(box)
	result_title_label = _label("ResultTitle", "RUN COMPLETE", 36, Color("#67e8f9"))
	result_title_label.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	box.add_child(result_title_label)
	result_stats_label = _label("ResultStats", "", 15, Color("#cbd5e1"))
	result_stats_label.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	box.add_child(result_stats_label)
	_button(box, "RetryButton", "RETRY", _on_restart, 300)
	_button(box, "ResultTitleButton", "TITLE", _on_title, 300)

func _panel_style(bg: Color, border: Color) -> StyleBoxFlat:
	var style := StyleBoxFlat.new()
	style.bg_color = bg
	style.border_color = border
	style.set_border_width_all(1)
	style.set_corner_radius_all(8)
	style.content_margin_left = 12
	style.content_margin_right = 12
	style.content_margin_top = 8
	style.content_margin_bottom = 8
	return style

func _label(name: String, text: String, size: int, color: Color) -> Label:
	var label := Label.new()
	label.name = name
	label.text = text
	label.add_theme_font_size_override("font_size", size)
	label.add_theme_color_override("font_color", color)
	label.mouse_filter = Control.MOUSE_FILTER_IGNORE
	return label

func _button(parent: Node, name: String, text: String, callback: Callable, width: float = 260) -> Button:
	var button := Button.new()
	button.name = name
	button.text = text
	button.custom_minimum_size = Vector2(width, 44)
	button.add_theme_font_size_override("font_size", 17)
	button.add_theme_color_override("font_color", Color("#dff7ff"))
	button.add_theme_color_override("font_hover_color", Color("#ffffff"))
	var normal := StyleBoxFlat.new()
	normal.bg_color = Color(0.055, 0.12, 0.18, 0.95)
	normal.border_color = Color(0.18, 0.62, 0.78, 0.75)
	normal.set_border_width_all(1)
	normal.set_corner_radius_all(6)
	var hover: StyleBoxFlat = normal.duplicate()
	hover.bg_color = Color(0.08, 0.20, 0.29, 1.0)
	normal.content_margin_left = 14
	normal.content_margin_right = 14
	hover.content_margin_left = 14
	hover.content_margin_right = 14
	button.add_theme_stylebox_override("normal", normal)
	button.add_theme_stylebox_override("hover", hover)
	button.add_theme_stylebox_override("pressed", hover)
	button.pressed.connect(callback)
	parent.add_child(button)
	return button

func _bar(name: String, color: Color) -> ProgressBar:
	var bar := ProgressBar.new()
	bar.name = name
	bar.custom_minimum_size = Vector2(268, 12)
	bar.min_value = 0.0
	bar.max_value = 100.0
	bar.value = 100.0
	bar.show_percentage = false
	var bg := StyleBoxFlat.new()
	bg.bg_color = Color(0.02, 0.04, 0.07, 0.9)
	bg.set_corner_radius_all(3)
	var fill := StyleBoxFlat.new()
	fill.bg_color = color
	fill.set_corner_radius_all(3)
	bar.add_theme_stylebox_override("background", bg)
	bar.add_theme_stylebox_override("fill", fill)
	return bar

func _format_time(seconds: float) -> String:
	var total := maxf(0.0, seconds)
	var minutes := int(total / 60.0)
	var secs := int(total) % 60
	var tenths := int((total - floor(total)) * 10.0)
	return "%02d:%02d.%d" % [minutes, secs, tenths]

func show_title(save_exists: bool) -> void:
	title_panel.visible = true
	hud_panel.visible = false
	pause_panel.visible = false
	settings_panel.visible = false
	result_panel.visible = false
	continue_button.disabled = not save_exists
	title_high_label.text = "HIGH SCORE %06d" % game.high_score
	title_panel.modulate = Color.WHITE

func show_play() -> void:
	title_panel.visible = false
	hud_panel.visible = true
	pause_panel.visible = false
	settings_panel.visible = false
	result_panel.visible = false
	hud_panel.modulate = Color.WHITE

func show_pause() -> void:
	title_panel.visible = false
	hud_panel.visible = true
	pause_panel.visible = true
	settings_panel.visible = false
	result_panel.visible = false

func show_result(win: bool, state: Dictionary) -> void:
	title_panel.visible = false
	hud_panel.visible = true
	pause_panel.visible = false
	settings_panel.visible = false
	result_panel.visible = true
	result_title_label.text = "SIGNAL SECURED" if win else "SIGNAL LOST"
	result_title_label.add_theme_color_override("font_color", Color("#86efac") if win else Color("#fb7185"))
	result_stats_label.text = "SCORE  %06d\nWAVE  %d / %d\nTIME  %s" % [
		int(state.get("score", 0)), int(state.get("wave", 0)), int(state.get("wave_cap", 3)),
		_format_time(float(state.get("run_time", 0.0)))
	]

func open_settings(return_to: String) -> void:
	settings_return = return_to
	settings_panel.visible = true
	volume_slider.set_value_no_signal(float(game.settings["volume"]))
	shake_check.set_pressed_no_signal(bool(game.settings["shake"]))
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
	score_label.text = "SCORE %06d" % owner_game.score
	timer_label.text = _format_time(owner_game.run_time)
	if owner_game.between_waves:
		objective_label.text = "OBJECTIVE  next wave incoming"
	elif owner_game.wave == owner_game.MAX_WAVE:
		objective_label.text = "OBJECTIVE  destroy the Warden"
	else:
		objective_label.text = "OBJECTIVE  clear the arena"
	hint_label.visible = owner_game.phase_name() == "playing" and owner_game.run_time < 12.0

func show_banner(text: String, color: Color) -> void:
	banner_label.text = text
	banner_label.add_theme_color_override("font_color", color)
	banner_label.modulate.a = 1.0
	banner_time = 1.5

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
	game.start_run(false)

func _on_continue() -> void:
	game.start_run(true)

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
