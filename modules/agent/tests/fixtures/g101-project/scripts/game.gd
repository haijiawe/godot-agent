extends Node2D

## Null Signal — G101 professional-floor slice.
##
## G100 proved the loop was playable with primitive art. G101 keeps the same
## runtime command bridge but moves the content, presentation, save/QA and
## export path to a shippable baseline: eight waves, two bosses, external
## PNG/WAV assets, OFL fonts, telemetry, atomic saves and a platform matrix.

const PlayerScript = preload("res://scripts/player.gd")
const EnemyScript = preload("res://scripts/enemy.gd")
const ProjectileScript = preload("res://scripts/projectile.gd")
const PickupScript = preload("res://scripts/pickup.gd")
const HudScript = preload("res://scripts/hud.gd")

const ARENA := Rect2(48.0, 48.0, 1184.0, 624.0)
const CENTER := Vector2(640.0, 360.0)
const SAVE_PATH := "user://g101_save.json"
const TELEMETRY_PATH := "user://g101_telemetry.jsonl"
const MAX_WAVE := 8
const SPAWN_INTERVAL := 2.0
const SPAWN_BATCH := 2
const INITIAL_SPAWNS := 6
const MAX_ACTIVE := 7

enum Phase { TITLE, PLAYING, PAUSED, VICTORY, DEFEAT }

const DIFFICULTY_ORDER := ["NORMAL", "HARD"]
const DIFFICULTY_SCALES := {
	"NORMAL": {"hp": 0.8, "damage": 0.45, "speed": 0.93},
	"HARD": {"hp": 1.35, "damage": 1.25, "speed": 1.08},
}

var phase: int = Phase.TITLE
var score: int = 0
var high_score: int = 0
var wave: int = 0
var waves_cleared: int = 0
var run_time: float = 0.0
var between_waves: bool = false
var wave_clear_timer: float = 0.0
var difficulty: String = "NORMAL"

var player: Node2D
var camera: Camera2D
var hud: CanvasLayer
var enemies: Array = []
var spawn_queue: Array = []
var spawn_timer: float = 0.0
var projectiles: Array = []
var pickups: Array = []
var particles: Array = []
var floaters: Array = []
var boss = null

var rng := RandomNumberGenerator.new()
var enemy_seq: int = 0
var shake: float = 0.0
var flash: float = 0.0
const MUSIC_ENABLED := true  # Native LOOP_FORWARD WAV music; all tracks loop and switch by bus volume (G104 soak).
var settings := {"volume": 0.7, "shake": true, "auto_pause": true, "difficulty": "NORMAL"}
var autoplay_mode: bool = false
var autoplay_next_dash: float = 0.0
var autoplay_dash_hold: float = 0.0
var autoplay_next_log: float = 10.0
var autoplay_finished: bool = false
var autoplay_strafe: float = 1.0
var autoplay_shots: Dictionary = {}
var autoplay_pending_shot: String = ""
var autoplay_capture_pending: int = 0
var autoplay_shot_at: float = 0.0
var save_path: String = SAVE_PATH
var telemetry_path: String = TELEMETRY_PATH
var metrics: Array = []
var metrics_cap: int = 300
var commands_registered: int = 0
var sfx: Dictionary = {}
var music_player: AudioStreamPlayer
var music_players: Dictionary = {}
var music_track: String = "title"
const MUSIC_VOLUME_DB := -12.0
const MUSIC_MUTE_DB := -80.0
var last_banner: String = ""
var debug_seed: int = 20261203
var kills: int = 0
var damage_taken: float = 0.0
var session_id: String = ""
var telemetry_events: Array = []
var save_health: String = "missing"
var focus_paused: bool = false
var ui_theme: Theme
var ui_styles: Dictionary = {}
var fonts: Dictionary = {}
var textures: Dictionary = {}
var audio_assets: Dictionary = {}
var background_ok: bool = false
var selftest_mode: bool = false

func _ready() -> void:
	# Headless DisplayServer reports 0x0 while the viewport is 1280x720. With
	# canvas_items stretch the final transform becomes singular, so GUI hit
	# testing cannot invert it. Real windows keep the designed stretch.
	if DisplayServer.get_name() == "headless":
		var root_window := get_window()
		if root_window != null:
			root_window.content_scale_mode = Window.CONTENT_SCALE_MODE_DISABLED
	var cli_seed := _user_arg_value("--g101-seed=")
	if cli_seed.is_valid_int():
		debug_seed = int(cli_seed)
	var cli_difficulty := _user_arg_value("--g101-difficulty=")
	rng.seed = debug_seed
	session_id = _new_session_id()
	selftest_mode = _has_user_arg("--g101-selftest")
	autoplay_mode = _has_user_arg("--g101-autoplay")
	_load_assets()
	_build_ui_theme()
	_setup_input()
	_load_meta()
	if not cli_difficulty.is_empty():
		set_difficulty(cli_difficulty)
	_setup_audio()
	_setup_world()
	_setup_ui()
	_register_commands()
	_show_title()
	print("G101_GAME_READY commands=", commands_registered, " wave_cap=", MAX_WAVE,
			" difficulty=", difficulty, " seed=", debug_seed)
	if selftest_mode:
		call_deferred("_run_selftest")
	elif autoplay_mode:
		call_deferred("_begin_autoplay")

func _new_session_id() -> String:
	var unix := int(Time.get_unix_time_from_system())
	return "%d-%06d" % [unix, rng.randi_range(0, 999999)]

func _has_user_arg(needle: String) -> bool:
	for arg in OS.get_cmdline_user_args():
		if str(arg) == needle:
			return true
	for arg in OS.get_cmdline_args():
		if str(arg) == needle:
			return true
	return false

func _user_arg_value(prefix: String) -> String:
	for arg in OS.get_cmdline_user_args():
		var text := str(arg)
		if text.begins_with(prefix):
			return text.substr(prefix.length())
	for arg in OS.get_cmdline_args():
		var text := str(arg)
		if text.begins_with(prefix):
			return text.substr(prefix.length())
	return ""

# ---------------------------------------------------------------------------
# Assets and theme
# ---------------------------------------------------------------------------

func _load_assets() -> void:
	textures["player"] = load("res://assets/sprites/player.png")
	textures["chaser"] = load("res://assets/sprites/enemy_chaser.png")
	textures["spitter"] = load("res://assets/sprites/enemy_spitter.png")
	textures["brute"] = load("res://assets/sprites/enemy_brute.png")
	textures["warden"] = load("res://assets/sprites/enemy_warden.png")
	textures["sentinel"] = load("res://assets/sprites/enemy_sentinel.png")
	textures["projectile_player"] = load("res://assets/sprites/projectile_player.png")
	textures["projectile_enemy"] = load("res://assets/sprites/projectile_enemy.png")
	textures["pickup_repair"] = load("res://assets/sprites/pickup_repair.png")
	textures["pickup_overdrive"] = load("res://assets/sprites/pickup_overdrive.png")
	textures["arena"] = load("res://assets/backgrounds/arena.png")
	textures["title"] = load("res://assets/backgrounds/title.png")
	textures["panel"] = load("res://assets/ui/panel.png")
	textures["button_normal"] = load("res://assets/ui/button_normal.png")
	textures["button_hover"] = load("res://assets/ui/button_hover.png")
	textures["button_pressed"] = load("res://assets/ui/button_pressed.png")
	textures["bar_bg"] = load("res://assets/ui/bar_bg.png")
	textures["bar_fill"] = load("res://assets/ui/bar_fill.png")
	fonts["display"] = load("res://assets/fonts/Orbitron.ttf")
	fonts["body"] = load("res://assets/fonts/Rajdhani-Medium.ttf")
	fonts["body_bold"] = load("res://assets/fonts/Rajdhani-SemiBold.ttf")
	audio_assets["shoot"] = load("res://assets/audio/sfx/shoot.wav")
	audio_assets["hit"] = load("res://assets/audio/sfx/hit.wav")
	audio_assets["hurt"] = load("res://assets/audio/sfx/hurt.wav")
	audio_assets["dash"] = load("res://assets/audio/sfx/dash.wav")
	audio_assets["pickup"] = load("res://assets/audio/sfx/pickup.wav")
	audio_assets["wave"] = load("res://assets/audio/sfx/wave.wav")
	audio_assets["ui"] = load("res://assets/audio/sfx/ui.wav")
	audio_assets["boss_phase"] = load("res://assets/audio/sfx/boss_phase.wav")
	audio_assets["victory"] = load("res://assets/audio/sfx/victory.wav")
	audio_assets["defeat"] = load("res://assets/audio/sfx/defeat.wav")
	if MUSIC_ENABLED:
		audio_assets["music_title"] = load("res://assets/audio/music/title.wav")
		audio_assets["music_combat"] = load("res://assets/audio/music/combat.wav")
		audio_assets["music_boss"] = load("res://assets/audio/music/boss.wav")

func _build_ui_theme() -> void:
	ui_theme = Theme.new()
	ui_theme.default_font = fonts.get("body")
	ui_theme.default_font_size = 15
	ui_styles["panel"] = _texture_style("panel", 24, 24, 24, 24, 16, 16, 12, 12)
	ui_styles["button_normal"] = _texture_style("button_normal", 14, 14, 12, 12, 14, 14, 8, 8)
	ui_styles["button_hover"] = _texture_style("button_hover", 14, 14, 12, 12, 14, 14, 8, 8)
	ui_styles["button_pressed"] = _texture_style("button_pressed", 14, 14, 12, 12, 14, 14, 8, 8)
	ui_styles["bar_bg"] = _texture_style("bar_bg", 4, 4, 4, 4, 0, 0, 0, 0)
	ui_styles["bar_fill"] = _texture_style("bar_fill", 4, 4, 4, 4, 0, 0, 0, 0)
	ui_theme.set_stylebox("panel", "PanelContainer", ui_styles["panel"])
	ui_theme.set_stylebox("normal", "Button", ui_styles["button_normal"])
	ui_theme.set_stylebox("hover", "Button", ui_styles["button_hover"])
	ui_theme.set_stylebox("pressed", "Button", ui_styles["button_pressed"])
	ui_theme.set_color("font_color", "Button", Color("#dff7ff"))
	ui_theme.set_color("font_hover_color", "Button", Color("#ffffff"))
	ui_theme.set_color("font_pressed_color", "Button", Color("#a5f3fc"))
	ui_theme.set_font("font", "Button", fonts.get("body_bold"))
	ui_theme.set_font_size("font_size", "Button", 18)
	ui_theme.set_color("font_color", "Label", Color("#dbeafe"))
	ui_theme.set_font("font", "Label", fonts.get("body"))

func _texture_style(key: String, ml: int, mr: int, mt: int, mb: int, cl: int, cr: int, ct: int, cb: int) -> StyleBoxTexture:
	var style := StyleBoxTexture.new()
	style.texture = textures.get(key)
	style.texture_margin_left = float(ml)
	style.texture_margin_right = float(mr)
	style.texture_margin_top = float(mt)
	style.texture_margin_bottom = float(mb)
	style.content_margin_left = float(cl)
	style.content_margin_right = float(cr)
	style.content_margin_top = float(ct)
	style.content_margin_bottom = float(cb)
	return style

func display_font() -> Font:
	return fonts.get("display")

func body_font() -> Font:
	return fonts.get("body")

func body_bold_font() -> Font:
	return fonts.get("body_bold")

func texture(key: String):
	return textures.get(key)

# ---------------------------------------------------------------------------
# World and audio
# ---------------------------------------------------------------------------

func _setup_world() -> void:
	camera = Camera2D.new()
	camera.name = "Camera"
	camera.position = CENTER
	camera.enabled = true
	add_child(camera)

	var bg := Sprite2D.new()
	bg.name = "ArenaBackground"
	bg.texture = textures.get("arena")
	bg.centered = false
	bg.position = Vector2.ZERO
	bg.z_index = -10
	add_child(bg)
	background_ok = bg.texture != null

	player = PlayerScript.new()
	player.name = "Player"
	player.game = self
	player.position = CENTER
	add_child(player)
	player.visible = false
	player.set_physics_process(false)

func _setup_ui() -> void:
	hud = HudScript.new()
	hud.name = "UI"
	add_child(hud)
	hud.setup(self)

func _setup_input() -> void:
	_add_key_action("g101_left", [KEY_A, KEY_LEFT])
	_add_key_action("g101_right", [KEY_D, KEY_RIGHT])
	_add_key_action("g101_up", [KEY_W, KEY_UP])
	_add_key_action("g101_down", [KEY_S, KEY_DOWN])
	_add_key_action("g101_dash", [KEY_SPACE, KEY_SHIFT])
	_add_key_action("g101_pause", [KEY_ESCAPE, KEY_P])
	_add_joy_button("g101_left", JOY_BUTTON_DPAD_LEFT)
	_add_joy_button("g101_right", JOY_BUTTON_DPAD_RIGHT)
	_add_joy_button("g101_up", JOY_BUTTON_DPAD_UP)
	_add_joy_button("g101_down", JOY_BUTTON_DPAD_DOWN)
	_add_joy_button("g101_dash", JOY_BUTTON_A)
	_add_joy_button("g101_dash", JOY_BUTTON_RIGHT_SHOULDER)
	_add_joy_button("g101_pause", JOY_BUTTON_START)
	_add_joy_axis("g101_left", JOY_AXIS_LEFT_X, -1.0)
	_add_joy_axis("g101_right", JOY_AXIS_LEFT_X, 1.0)
	_add_joy_axis("g101_up", JOY_AXIS_LEFT_Y, -1.0)
	_add_joy_axis("g101_down", JOY_AXIS_LEFT_Y, 1.0)

func _ensure_action(action: StringName) -> void:
	if not InputMap.has_action(action):
		InputMap.add_action(action, 0.25)

func _add_key_action(action: StringName, keys: Array) -> void:
	_ensure_action(action)
	for key in keys:
		var ev := InputEventKey.new()
		ev.physical_keycode = key
		ev.keycode = key
		InputMap.action_add_event(action, ev)

func _add_joy_button(action: StringName, button: int) -> void:
	_ensure_action(action)
	var ev := InputEventJoypadButton.new()
	ev.button_index = button
	InputMap.action_add_event(action, ev)

func _add_joy_axis(action: StringName, axis: int, value: float) -> void:
	_ensure_action(action)
	var ev := InputEventJoypadMotion.new()
	ev.axis = axis
	ev.axis_value = value
	InputMap.action_add_event(action, ev)

func _setup_audio() -> void:
	if OS.get_environment("G101_NO_AUDIO") == "1":
		return
	AudioServer.set_bus_volume_db(0, linear_to_db(float(settings["volume"])))
	for key in audio_assets.keys():
		var stream = audio_assets[key]
		if stream == null:
			continue
		if str(key).begins_with("music_") and (not MUSIC_ENABLED or OS.get_environment("G101_NO_MUSIC") == "1"):
			continue
		if str(key).begins_with("music_") and OS.get_environment("G101_ONE_MUSIC") == "1" and key != "music_combat":
			continue
		var node := AudioStreamPlayer.new()
		if str(key).begins_with("music_"):
			node.name = "Music_" + str(key).trim_prefix("music_")
			node.stream = stream
			node.volume_db = MUSIC_MUTE_DB
			_enable_native_loop(stream)
			add_child(node)
			node.play()
			music_players[str(key).trim_prefix("music_")] = node
		else:
			node.name = "Sfx_" + str(key)
			node.stream = stream
			node.volume_db = -3.0
			add_child(node)
			sfx[key] = node
	_play_music("title")

func _enable_native_loop(stream: AudioStream) -> void:
	if not stream is AudioStreamWAV:
		return
	var wav := stream as AudioStreamWAV
	wav.loop_mode = AudioStreamWAV.LOOP_FORWARD
	wav.loop_begin = 0
	wav.loop_end = int(wav.get_length() * wav.mix_rate)

func _play_music(track: String) -> void:
	if not MUSIC_ENABLED or OS.get_environment("G101_NO_MUSIC") == "1":
		return
	if not music_players.has(track):
		if OS.get_environment("G101_ONE_MUSIC") == "1" and music_players.has("combat"):
			track = "combat"
		else:
			return
	music_track = track
	music_player = music_players[track]
	for key in music_players.keys():
		var node: AudioStreamPlayer = music_players[key]
		if node == null or not is_instance_valid(node):
			continue
		node.volume_db = MUSIC_VOLUME_DB if key == track else MUSIC_MUTE_DB

func _service_music_loop() -> void:
	if not MUSIC_ENABLED or OS.get_environment("G101_NO_MUSIC") == "1":
		return
	for key in music_players.keys():
		var node: AudioStreamPlayer = music_players[key]
		if node == null or not is_instance_valid(node):
			continue
		if node.stream != null and not node.playing:
			node.play()

func _play_sfx(name: String) -> void:
	if OS.get_environment("G101_NO_SFX") == "1":
		return
	if not sfx.has(name):
		return
	var node = sfx[name]
	if node is AudioStreamPlayer and not node.playing:
		node.play()

func _stop_audio() -> void:
	for key in music_players.keys():
		var music: AudioStreamPlayer = music_players[key]
		if music != null and is_instance_valid(music):
			music.stop()
			music.stream = null
	music_players.clear()
	music_player = null
	for key in sfx.keys():
		var node = sfx[key]
		if node is AudioStreamPlayer and is_instance_valid(node):
			node.stop()
			node.stream = null
	sfx.clear()
	audio_assets.clear()

func _exit_tree() -> void:
	_clear_entities()
	_stop_audio()
	textures.clear()
	fonts.clear()
	audio_assets.clear()
	sfx.clear()

# ---------------------------------------------------------------------------
# Runtime commands
# ---------------------------------------------------------------------------

func _register_commands() -> void:
	if not Engine.has_singleton("AgentHost"):
		return
	var host = Engine.get_singleton("AgentHost")
	if host == null:
		return
	commands_registered += 1 if host.register_command("g101_state", {"args": {}}, Callable(self, "_cmd_state")) else 0
	commands_registered += 1 if host.register_command("g101_start", {"args": {}}, Callable(self, "_cmd_start")) else 0
	commands_registered += 1 if host.register_command("g101_continue", {"args": {}}, Callable(self, "_cmd_continue")) else 0
	commands_registered += 1 if host.register_command("g101_pause", {"args": {}}, Callable(self, "_cmd_pause")) else 0
	commands_registered += 1 if host.register_command("g101_resume", {"args": {}}, Callable(self, "_cmd_resume")) else 0
	commands_registered += 1 if host.register_command("g101_restart", {"args": {}}, Callable(self, "_cmd_restart")) else 0
	commands_registered += 1 if host.register_command("g101_title", {"args": {}}, Callable(self, "_cmd_title")) else 0
	commands_registered += 1 if host.register_command("g101_spawn", {"args": {"kind": "string", "x": "float", "y": "float"}}, Callable(self, "_cmd_spawn")) else 0
	commands_registered += 1 if host.register_command("g101_damage_enemy", {"args": {"id": "int", "amount": "float"}}, Callable(self, "_cmd_damage_enemy")) else 0
	commands_registered += 1 if host.register_command("g101_clear_wave", {"args": {}}, Callable(self, "_cmd_clear_wave")) else 0
	commands_registered += 1 if host.register_command("g101_force_wave", {"args": {"wave": "int"}}, Callable(self, "_cmd_force_wave")) else 0
	commands_registered += 1 if host.register_command("g101_damage_player", {"args": {"amount": "float", "force": "bool"}}, Callable(self, "_cmd_damage_player")) else 0
	commands_registered += 1 if host.register_command("g101_save", {"args": {}}, Callable(self, "_cmd_save")) else 0
	commands_registered += 1 if host.register_command("g101_load", {"args": {}}, Callable(self, "_cmd_load")) else 0
	commands_registered += 1 if host.register_command("g101_settings", {"args": {"volume": "float", "shake": "bool", "auto_pause": "bool"}}, Callable(self, "_cmd_settings")) else 0
	commands_registered += 1 if host.register_command("g101_metrics", {"args": {"reset": "bool"}}, Callable(self, "_cmd_metrics")) else 0
	commands_registered += 1 if host.register_command("g101_telemetry", {"args": {"reset": "bool"}}, Callable(self, "_cmd_telemetry")) else 0
	commands_registered += 1 if host.register_command("g101_save_health", {"args": {}}, Callable(self, "_cmd_save_health")) else 0
	commands_registered += 1 if host.register_command("g101_set_difficulty", {"args": {"difficulty": "string"}}, Callable(self, "_cmd_set_difficulty")) else 0
	commands_registered += 1 if host.register_command("g101_window", {"args": {"width": "int", "height": "int"}}, Callable(self, "_cmd_window")) else 0
	commands_registered += 1 if host.register_command("g101_focus", {"args": {"focused": "bool"}}, Callable(self, "_cmd_focus")) else 0
	commands_registered += 1 if host.register_command("g101_quit", {"args": {}}, Callable(self, "_cmd_quit")) else 0

func _cmd_state(_args: Dictionary) -> Dictionary:
	return get_state()

func _cmd_start(_args: Dictionary) -> Dictionary:
	start_run(false)
	return get_state()

func _cmd_continue(_args: Dictionary) -> Dictionary:
	start_run(true)
	return get_state()

func _cmd_pause(_args: Dictionary) -> Dictionary:
	pause_game()
	return get_state()

func _cmd_resume(_args: Dictionary) -> Dictionary:
	resume_game()
	return get_state()

func _cmd_restart(_args: Dictionary) -> Dictionary:
	start_run(false)
	return get_state()

func _cmd_title(_args: Dictionary) -> Dictionary:
	_show_title()
	return get_state()

func _cmd_spawn(args: Dictionary) -> Dictionary:
	if phase != Phase.PLAYING:
		return {"ok": false, "error": "not_playing", "state": get_state()}
	var enemy = spawn_enemy(str(args.get("kind", "chaser")), float(args.get("x", CENTER.x)), float(args.get("y", CENTER.y)))
	return {"ok": true, "enemy_id": enemy.enemy_id, "state": get_state()}

func _cmd_damage_enemy(args: Dictionary) -> Dictionary:
	var target_id := int(args.get("id", -1))
	for enemy in enemies.duplicate():
		if is_instance_valid(enemy) and not enemy.dead and int(enemy.enemy_id) == target_id:
			enemy.take_damage(float(args.get("amount", 10.0)))
			return {"ok": true, "id": target_id, "state": get_state()}
	return {"ok": false, "error": "enemy_not_found", "id": target_id, "state": get_state()}

func _cmd_clear_wave(_args: Dictionary) -> Dictionary:
	_clear_wave()
	return {"ok": true, "state": get_state()}

func _cmd_force_wave(args: Dictionary) -> Dictionary:
	if phase != Phase.PLAYING:
		return {"ok": false, "error": "not_playing", "state": get_state()}
	var target := clampi(int(args.get("wave", 1)), 1, MAX_WAVE)
	_clear_entities_only()
	_start_wave(target)
	return {"ok": true, "state": get_state()}

func _cmd_damage_player(args: Dictionary) -> Dictionary:
	var dealt: bool = player.take_damage(float(args.get("amount", 10.0)), bool(args.get("force", false)))
	return {"ok": true, "dealt": dealt, "state": get_state()}

func _cmd_save(_args: Dictionary) -> Dictionary:
	return save_game()

func _cmd_load(_args: Dictionary) -> Dictionary:
	return load_game()

func _cmd_settings(args: Dictionary) -> Dictionary:
	set_master_volume(float(args.get("volume", settings["volume"])))
	set_shake_enabled(bool(args.get("shake", settings["shake"])))
	set_auto_pause_enabled(bool(args.get("auto_pause", settings["auto_pause"])))
	return {"ok": true, "settings": settings.duplicate(true), "state": get_state()}

func _cmd_metrics(args: Dictionary) -> Dictionary:
	if bool(args.get("reset", false)):
		metrics.clear()
	return get_metrics()

func _cmd_telemetry(args: Dictionary) -> Dictionary:
	if bool(args.get("reset", false)):
		telemetry_events.clear()
		var file := FileAccess.open(telemetry_path, FileAccess.WRITE)
		if file != null:
			file.close()
	return get_telemetry()

func _cmd_save_health(_args: Dictionary) -> Dictionary:
	return {
		"ok": true,
		"health": save_health,
		"path": ProjectSettings.globalize_path(save_path),
		"backup_exists": FileAccess.file_exists(save_path + ".bak"),
		"corrupt_exists": FileAccess.file_exists(save_path + ".corrupt"),
	}

func _cmd_set_difficulty(args: Dictionary) -> Dictionary:
	set_difficulty(str(args.get("difficulty", difficulty)))
	return {"ok": true, "difficulty": difficulty, "settings": settings.duplicate(true), "state": get_state()}

func _cmd_window(args: Dictionary) -> Dictionary:
	var width := maxi(320, int(args.get("width", 1280)))
	var height := maxi(240, int(args.get("height", 720)))
	DisplayServer.window_set_size(Vector2i(width, height))
	return {"ok": true, "requested": [width, height], "actual": _window_size(), "state": get_state()}

func _cmd_focus(args: Dictionary) -> Dictionary:
	_on_focus_changed(bool(args.get("focused", true)))
	return {"ok": true, "focused": bool(args.get("focused", true)), "state": get_state()}

func _cmd_quit(_args: Dictionary) -> Dictionary:
	_stop_audio()
	_clear_entities()
	phase = Phase.TITLE
	call_deferred("_quit_after_cleanup")
	return {"ok": true, "graceful": true}

func _quit_after_cleanup() -> void:
	await get_tree().create_timer(0.25).timeout
	await get_tree().process_frame
	OS.delay_msec(300)
	await get_tree().process_frame
	get_tree().quit(0)

# ---------------------------------------------------------------------------
# Title / run lifecycle
# ---------------------------------------------------------------------------

func _show_title() -> void:
	phase = Phase.TITLE
	_clear_entities()
	score = 0
	wave = 0
	waves_cleared = 0
	kills = 0
	damage_taken = 0.0
	run_time = 0.0
	between_waves = false
	focus_paused = false
	boss = null
	if player != null:
		player.visible = false
		player.set_physics_process(false)
	_play_music("title")
	if hud != null:
		hud.show_title(has_checkpoint())

func start_run(use_checkpoint: bool = false) -> void:
	_clear_entities()
	phase = Phase.PLAYING
	score = 0
	waves_cleared = 0
	kills = 0
	damage_taken = 0.0
	run_time = 0.0
	wave = 0
	between_waves = false
	wave_clear_timer = 0.0
	focus_paused = false
	boss = null
	player.reset_state(CENTER)
	player.visible = true
	player.set_physics_process(true)
	var checkpoint := {}
	if use_checkpoint:
		var data := _read_save()
		if data.has("checkpoint") and data["checkpoint"] is Dictionary:
			checkpoint = data["checkpoint"]
			if data.has("settings") and data["settings"] is Dictionary:
				difficulty = str(data["settings"].get("difficulty", difficulty))
	if not checkpoint.is_empty():
		score = int(checkpoint.get("score", 0))
		run_time = float(checkpoint.get("run_time", 0.0))
		waves_cleared = int(checkpoint.get("waves_cleared", maxi(0, int(checkpoint.get("wave", 1)) - 1)))
		kills = int(checkpoint.get("kills", 0))
		damage_taken = float(checkpoint.get("damage_taken", 0.0))
		player.hp = clampf(float(checkpoint.get("hp", player.max_hp)), 1.0, player.max_hp)
		player.position = _vec_from_array(checkpoint.get("player", [CENTER.x, CENTER.y]))
		_start_wave(clampi(int(checkpoint.get("wave", 1)), 1, MAX_WAVE))
		_telemetry("run_resume", {"checkpoint_wave": wave})
	else:
		_tel_reset_run_marker()
		_start_wave(1)
		_telemetry("run_start", {"seed": debug_seed, "difficulty": difficulty})
	_play_music("combat")
	if hud != null:
		hud.show_play()

func _begin_autoplay() -> void:
	set_auto_pause_enabled(false)
	start_run(false)
	if player != null:
		player.bot_active = true
	print("G101_AUTOPLAY_START")

func _autoplay_release() -> void:
	if player != null:
		player.bot_active = false
		player.bot_move = Vector2.ZERO
		player.bot_dash = false

func _autoplay_capture(tag: String) -> void:
	if DisplayServer.get_name() == "headless" or autoplay_shots.has(tag):
		return
	if OS.get_environment("G101_NO_SHOTS") == "1":
		return
	autoplay_shots[tag] = true
	autoplay_capture_pending += 1
	await RenderingServer.frame_post_draw
	var image := get_viewport().get_texture().get_image()
	if image != null:
		var path := "user://g101_autoplay_%s.png" % tag
		image.save_png(path)
		print("G101_AUTOPLAY_SHOT=", path)
	image = null
	autoplay_capture_pending -= 1

func _autoplay_step(delta: float) -> void:
	if player == null:
		return
	if wave in [3, 4, 8] and not autoplay_shots.has("wave%d" % wave):
		var tag := "wave%d" % wave
		if autoplay_pending_shot != tag:
			autoplay_pending_shot = tag
			autoplay_shot_at = run_time + 3.0
	if autoplay_pending_shot != "" and run_time >= autoplay_shot_at and not enemies.is_empty():
		_autoplay_capture(autoplay_pending_shot)
		autoplay_pending_shot = ""
	if boss != null and is_instance_valid(boss) and not boss.dead and boss.hp < boss.max_hp * 0.98:
		_autoplay_capture("boss_%s" % boss.kind)
	var px := player.position.x
	var py := player.position.y
	var nearest = null
	var nearest_dist := 1e9
	for enemy in enemies:
		if not is_instance_valid(enemy) or enemy.dead:
			continue
		var d := Vector2(enemy.position.x - px, enemy.position.y - py).length()
		if d < nearest_dist:
			nearest = enemy
			nearest_dist = d
	var threat = null
	var threat_dist := 1e9
	var threat_vel := Vector2.ZERO
	for bullet in projectiles:
		if not is_instance_valid(bullet) or not bullet.hostile:
			continue
		var rel := Vector2(px - bullet.position.x, py - bullet.position.y)
		var d := rel.length()
		if d >= threat_dist:
			continue
		if bullet.direction.dot(rel) <= 0.0:
			continue
		threat = bullet
		threat_dist = d
		threat_vel = bullet.direction * bullet.speed
	var repair = null
	var repair_dist := 1e9
	for item in pickups:
		if not is_instance_valid(item) or item.kind != "repair":
			continue
		var d := Vector2(item.position.x - px, item.position.y - py).length()
		if d < repair_dist:
			repair = item
			repair_dist = d
	var dx := 0.0
	var dy := 0.0
	if threat != null and threat_dist < 130.0:
		var perp := Vector2(-threat_vel.y, threat_vel.x).normalized()
		if perp.dot(Vector2(px - threat.position.x, py - threat.position.y)) < 0.0:
			perp = -perp
		var away := Vector2(px - threat.position.x, py - threat.position.y).normalized() * 0.5
		var move := perp + away
		dx = move.x
		dy = move.y
	elif repair != null and (player.hp < player.max_hp * 0.45 or repair_dist < 240.0):
		dx = repair.position.x - px
		dy = repair.position.y - py
	elif repair != null and repair_dist < maxf(240.0, nearest_dist * 0.9):
		dx = repair.position.x - px
		dy = repair.position.y - py
	elif nearest != null:
		var away := Vector2(px - nearest.position.x, py - nearest.position.y)
		var toward := Vector2(nearest.position.x - px, nearest.position.y - py)
		if nearest_dist < 340.0:
			dx = away.x
			dy = away.y
		else:
			var orbit := Vector2(-(py - 360.0) * autoplay_strafe, (px - 640.0) * autoplay_strafe)
			var move := orbit + toward * 0.25 + Vector2(640.0 - px, 360.0 - py) * 0.2
			dx = move.x
			dy = move.y
	else:
		var angle := run_time * 0.9
		dx = cos(angle)
		dy = sin(angle)
	if px < 125.0:
		dx = 1.0
	elif px > 1155.0:
		dx = -1.0
	if py < 125.0:
		dy = 1.0
	elif py > 595.0:
		dy = -1.0
	var move := Vector2(dx, dy)
	if move.length() > 1.0:
		move = move.normalized()
	player.bot_move = move
	var danger := minf(nearest_dist, threat_dist)
	var dash_radius := 200.0 if player.hp < player.max_hp * 0.5 else 150.0
	player.bot_dash = autoplay_dash_hold > 0.0
	if danger < dash_radius and player.invuln <= 0.0 and run_time >= autoplay_next_dash:
		player.bot_dash = true
		autoplay_dash_hold = 0.08
		autoplay_next_dash = run_time + 1.15
	if autoplay_dash_hold > 0.0:
		autoplay_dash_hold = maxf(0.0, autoplay_dash_hold - delta)
		if autoplay_dash_hold <= 0.0:
			player.bot_dash = false
	if run_time >= autoplay_next_log:
		autoplay_next_log += 10.0
		print("G101_AUTOPLAY_PROGRESS=", JSON.stringify({
			"run_time": snappedf(run_time, 0.1),
			"wave": wave,
			"hp": snappedf(player.hp, 0.1),
			"enemies": enemies.size(),
			"boss": boss.kind if boss != null and is_instance_valid(boss) and not boss.dead else "",
			"score": score,
		}))

func _autoplay_finish() -> void:
	_autoplay_release()
	await get_tree().process_frame
	await get_tree().process_frame
	var result := {
		"victory": phase == Phase.VICTORY,
		"phase": phase_name(),
		"seed": debug_seed,
		"difficulty": difficulty,
		"run_time": snappedf(run_time, 0.1),
		"wave": wave,
		"waves_cleared": waves_cleared,
		"hp": snappedf(player.hp, 0.1) if player != null else 0.0,
		"max_hp": player.max_hp if player != null else 0.0,
		"score": score,
		"kills": kills,
		"damage_taken": snappedf(damage_taken, 0.1),
	}
	var file := FileAccess.open("user://g101_autoplay.json", FileAccess.WRITE)
	if file != null:
		file.store_string(JSON.stringify(result))
		file.close()
	if OS.get_environment("G101_NO_SHOTS") != "1":
		await _autoplay_save_shot()
	print("G101_AUTOPLAY_RESULT=", JSON.stringify(result))
	_stop_audio()
	_clear_entities()
	for i in range(30):
		if autoplay_capture_pending <= 0:
			break
		await get_tree().process_frame
	await RenderingServer.frame_post_draw
	await get_tree().process_frame
	await RenderingServer.frame_post_draw
	await get_tree().process_frame
	OS.delay_msec(300)
	await get_tree().process_frame
	get_tree().quit(0 if phase == Phase.VICTORY else 1)

func _autoplay_save_shot() -> void:
	await RenderingServer.frame_post_draw
	var image := get_viewport().get_texture().get_image()
	if image != null:
		image.save_png("user://g101_autoplay.png")
	image = null

func pause_game() -> void:
	if phase != Phase.PLAYING:
		return
	phase = Phase.PAUSED
	if hud != null:
		hud.show_pause()

func resume_game() -> void:
	if phase != Phase.PAUSED:
		return
	phase = Phase.PLAYING
	focus_paused = false
	if hud != null:
		hud.show_play()

func _start_wave(n: int) -> void:
	wave = clampi(n, 1, MAX_WAVE)
	between_waves = false
	wave_clear_timer = 0.0
	boss = null
	_play_sfx("wave")
	if wave == MAX_WAVE:
		_play_music("boss")
		_show_banner("WARDEN SIGNAL", Color("#fda4af"))
	else:
		_play_music("combat")
		_show_banner("WAVE %d / %d" % [wave, MAX_WAVE], Color("#67e8f9"))
	_telemetry("wave_start", {"enemies": _wave_total(wave), "queued": maxi(0, _wave_total(wave) - INITIAL_SPAWNS)})
	spawn_queue.clear()
	spawn_timer = SPAWN_INTERVAL
	var initial_left := 8 if wave == 1 else INITIAL_SPAWNS
	for group in _wave_defs(wave):
		var kind := str(group["kind"])
		var count := int(group["count"])
		for i in range(count):
			var pos := _edge_spawn_position()
			if kind == "sentinel":
				pos = Vector2(CENTER.x, 170.0)
			elif kind == "warden":
				pos = Vector2(CENTER.x, 190.0)
			if bool(kind in ["sentinel", "warden"]):
				var boss_enemy = spawn_enemy(kind, pos.x, pos.y)
				if bool(boss_enemy.is_boss):
					boss = boss_enemy
			elif initial_left > 0:
				spawn_enemy(kind, pos.x, pos.y)
				initial_left -= 1
			else:
				spawn_queue.append({"kind": kind, "pos": [pos.x, pos.y]})

func _wave_total(n: int) -> int:
	var total := 0
	for group in _wave_defs(n):
		total += int(group["count"])
	return total

func _update_spawns(delta: float) -> void:
	if spawn_queue.is_empty():
		return
	if _alive_enemies() >= MAX_ACTIVE:
		return
	spawn_timer -= delta
	if spawn_timer > 0.0:
		return
	spawn_timer = SPAWN_INTERVAL
	for _i in range(SPAWN_BATCH):
		if spawn_queue.is_empty():
			break
		if _alive_enemies() >= MAX_ACTIVE:
			break
		var item: Dictionary = spawn_queue.pop_front()
		spawn_enemy(str(item["kind"]), float(item["pos"][0]), float(item["pos"][1]))

func _wave_defs(n: int) -> Array:
	match n:
		1:
			return [{"kind": "chaser", "count": 8}]
		2:
			return [{"kind": "chaser", "count": 10}, {"kind": "spitter", "count": 3}]
		3:
			return [{"kind": "chaser", "count": 6}, {"kind": "brute", "count": 3}, {"kind": "spitter", "count": 3}]
		4:
			return [{"kind": "sentinel", "count": 1}, {"kind": "chaser", "count": 4}, {"kind": "spitter", "count": 2}]
		5:
			return [{"kind": "chaser", "count": 10}, {"kind": "spitter", "count": 4}, {"kind": "brute", "count": 2}]
		6:
			return [{"kind": "chaser", "count": 8}, {"kind": "spitter", "count": 4}, {"kind": "brute", "count": 4}]
		7:
			return [{"kind": "sentinel", "count": 1}, {"kind": "chaser", "count": 8}, {"kind": "spitter", "count": 4}]
		_:
			return [{"kind": "warden", "count": 1}, {"kind": "chaser", "count": 8}, {"kind": "spitter", "count": 4}]

func _edge_spawn_position() -> Vector2:
	var side := rng.randi_range(0, 3)
	var margin := 70.0
	var x := rng.randf_range(ARENA.position.x + 80.0, ARENA.end.x - 80.0)
	var y := rng.randf_range(ARENA.position.y + 80.0, ARENA.end.y - 80.0)
	match side:
		0:
			y = ARENA.position.y - margin
		1:
			y = ARENA.end.y + margin
		2:
			x = ARENA.position.x - margin
		_:
			x = ARENA.end.x + margin
	return Vector2(x, y)

func spawn_enemy(kind: String, x: float, y: float) -> Node2D:
	var enemy = EnemyScript.new()
	enemy.name = "Enemy_%d" % (enemy_seq + 1)
	enemy.game = self
	enemy.enemy_id = enemy_seq
	enemy_seq += 1
	enemy.kind = kind
	enemy.position = Vector2(x, y)
	enemy.z_index = 3
	add_child(enemy)
	enemies.append(enemy)
	return enemy

func spawn_projectile(pos: Vector2, dir: Vector2, damage: float, hostile: bool, speed: float = 780.0) -> Node2D:
	var bullet = ProjectileScript.new()
	bullet.game = self
	bullet.position = pos
	bullet.direction = dir.normalized()
	bullet.speed = speed
	bullet.damage = damage
	bullet.hostile = hostile
	bullet.z_index = 4
	add_child(bullet)
	projectiles.append(bullet)
	return bullet

func spawn_pickup(pos: Vector2, kind: String) -> Node2D:
	var pickup = PickupScript.new()
	pickup.game = self
	pickup.kind = kind
	pickup.position = pos
	pickup.z_index = 2
	add_child(pickup)
	pickups.append(pickup)
	return pickup

func spawn_particles(pos: Vector2, color: Color, count: int = 10, speed: float = 150.0) -> void:
	for i in range(count):
		var angle := rng.randf_range(0.0, TAU)
		var velocity := Vector2(cos(angle), sin(angle)) * rng.randf_range(speed * 0.3, speed)
		particles.append({
			"pos": pos,
			"vel": velocity,
			"life": rng.randf_range(0.25, 0.6),
			"max_life": 0.6,
			"size": rng.randf_range(1.5, 3.6),
			"color": color,
		})

func spawn_float_text(pos: Vector2, text: String, color: Color) -> void:
	floaters.append({"pos": pos, "text": text, "life": 0.8, "max_life": 0.8, "color": color})

func get_nearest_enemy(from: Vector2, max_dist: float = 560.0):
	var best = null
	var best_dist := max_dist
	for enemy in enemies:
		if not is_instance_valid(enemy) or enemy.dead:
			continue
		var d := from.distance_to(enemy.position)
		if d < best_dist:
			best = enemy
			best_dist = d
	return best

func _alive_enemies() -> int:
	var count := 0
	for enemy in enemies:
		if is_instance_valid(enemy) and not enemy.dead:
			count += 1
	return count

func _clear_wave() -> void:
	spawn_queue.clear()
	spawn_timer = 0.0
	for enemy in enemies.duplicate():
		if is_instance_valid(enemy) and not enemy.dead:
			on_enemy_killed(enemy)

func _clear_entities_only() -> void:
	for enemy in enemies:
		if is_instance_valid(enemy):
			enemy.queue_free()
	for bullet in projectiles:
		if is_instance_valid(bullet):
			bullet.queue_free()
	for pickup in pickups:
		if is_instance_valid(pickup):
			pickup.queue_free()
	enemies.clear()
	spawn_queue.clear()
	spawn_timer = 0.0
	projectiles.clear()
	pickups.clear()
	particles.clear()
	floaters.clear()
	boss = null

func _clear_entities() -> void:
	_clear_entities_only()
	shake = 0.0
	flash = 0.0
	if camera != null:
		camera.offset = Vector2.ZERO

func on_enemy_killed(enemy) -> void:
	if enemy == null or enemy.dead:
		return
	enemy.dead = true
	kills += 1
	var gained := int(enemy.points) * maxi(1, wave)
	score += gained
	spawn_particles(enemy.position, enemy.body_color, 14, 190.0)
	spawn_float_text(enemy.position + Vector2(0, -18), "+%d" % gained, Color("#fef08a"))
	_play_sfx("hit")
	if enemy.is_boss:
		shake = 22.0
		flash = 0.65
		spawn_particles(enemy.position, enemy.body_color, 52, 360.0)
		spawn_pickup(enemy.position + Vector2(-24, 0), "repair")
		spawn_pickup(enemy.position + Vector2(24, 0), "overdrive")
		_telemetry("boss_killed", {"kind": enemy.kind, "wave": wave})
		if boss == enemy:
			boss = null
	elif rng.randf() < 0.22:
		spawn_pickup(enemy.position, "overdrive" if rng.randf() < 0.35 else "repair")
	enemies.erase(enemy)
	enemy.queue_free()

func on_boss_phase(enemy) -> void:
	if enemy == null or phase != Phase.PLAYING:
		return
	shake = 24.0
	flash = 0.8
	_play_sfx("boss_phase")
	_show_banner("PHASE BREAK", Color("#fbbf24"))
	spawn_particles(enemy.position, Color("#fbbf24"), 40, 300.0)
	for i in range(3):
		var pos := _edge_spawn_position()
		spawn_enemy("chaser", pos.x, pos.y)
	for i in range(2):
		var pos := _edge_spawn_position()
		spawn_enemy("brute", pos.x, pos.y)
	# Phase break is the one guaranteed recovery window in the final fight.
	spawn_pickup(Vector2(640.0, 604.0), "repair")
	_telemetry("boss_phase", {"kind": enemy.kind, "wave": wave})

func on_player_damaged(amount: float) -> void:
	shake = 10.0
	flash = 0.42
	damage_taken += maxf(0.0, amount)
	_play_sfx("hurt")
	_telemetry("player_hit", {"amount": amount, "hp": player.hp})
	if hud != null:
		hud.pulse()

func on_player_died() -> void:
	if phase != Phase.PLAYING:
		return
	phase = Phase.DEFEAT
	player.set_physics_process(false)
	if score > high_score:
		high_score = score
	_write_save(false)
	_play_music("title")
	_play_sfx("defeat")
	_telemetry("run_defeat", {"wave": wave, "score": score})
	if hud != null:
		hud.show_result(false, get_state())

func _victory() -> void:
	if phase != Phase.PLAYING:
		return
	phase = Phase.VICTORY
	if score > high_score:
		high_score = score
	_write_save(false)
	_play_music("title")
	_play_sfx("victory")
	_telemetry("run_victory", {"wave": wave, "score": score, "run_time": run_time})
	if hud != null:
		hud.show_result(true, get_state())

func _update_wave(delta: float) -> void:
	if between_waves:
		wave_clear_timer -= delta
		if wave_clear_timer <= 0.0:
			if wave >= MAX_WAVE:
				_victory()
			else:
				_start_wave(wave + 1)
		return
	_update_spawns(delta)
	if wave > 0 and spawn_queue.is_empty() and _alive_enemies() == 0:
		between_waves = true
		waves_cleared += 1
		wave_clear_timer = 2.0
		_show_banner("WAVE CLEAR", Color("#86efac"))
		_play_sfx("pickup")
		player.heal(30.0 if difficulty == "NORMAL" else 15.0)
		_telemetry("wave_clear", {"wave": wave, "hp": player.hp, "run_time": run_time})
		if wave % 2 == 0 and wave < MAX_WAVE:
			save_game()
			_show_banner("CHECKPOINT  //  WAVE %d" % wave, Color("#86efac"))

func _show_banner(text: String, color: Color) -> void:
	last_banner = text
	if hud != null:
		hud.show_banner(text, color)

# ---------------------------------------------------------------------------
# Frame loop
# ---------------------------------------------------------------------------

func _notification(what: int) -> void:
	if what == NOTIFICATION_APPLICATION_FOCUS_OUT:
		if phase == Phase.PLAYING and bool(settings.get("auto_pause", true)):
			_on_focus_changed(false)

func _on_focus_changed(focused: bool) -> void:
	if focused:
		focus_paused = false
		return
	if phase == Phase.PLAYING:
		focus_paused = true
		pause_game()
		_telemetry("focus_pause", {"wave": wave})

func _process(delta: float) -> void:
	_prune_nodes()
	_service_music_loop()
	if Input.is_action_just_pressed("g101_pause"):
		if phase == Phase.PLAYING:
			pause_game()
		elif phase == Phase.PAUSED:
			resume_game()
	if phase == Phase.PLAYING:
		run_time += delta
		_update_wave(delta)
		_record_metric(delta)
		if autoplay_mode:
			_autoplay_step(delta)
	if autoplay_mode and not autoplay_finished and phase in [Phase.VICTORY, Phase.DEFEAT]:
		autoplay_finished = true
		call_deferred("_autoplay_finish")
	_update_effects(delta)
	if hud != null and player != null:
		hud.update_state(self)
	queue_redraw()

func _prune_nodes() -> void:
	var live_projectiles: Array = []
	for bullet in projectiles:
		if is_instance_valid(bullet):
			live_projectiles.append(bullet)
	projectiles = live_projectiles
	var live_pickups: Array = []
	for pickup in pickups:
		if is_instance_valid(pickup):
			live_pickups.append(pickup)
	pickups = live_pickups
	var live_enemies: Array = []
	for enemy in enemies:
		if is_instance_valid(enemy) and not enemy.dead:
			live_enemies.append(enemy)
	enemies = live_enemies
	if boss != null and (not is_instance_valid(boss) or boss.dead):
		boss = null

func _update_effects(delta: float) -> void:
	var live_particles: Array = []
	for p in particles:
		p["life"] = float(p["life"]) - delta
		if p["life"] > 0.0:
			p["pos"] = p["pos"] + p["vel"] * delta
			p["vel"] = p["vel"] * 0.92
			live_particles.append(p)
	particles = live_particles
	var live_floaters: Array = []
	for f in floaters:
		f["life"] = float(f["life"]) - delta
		if f["life"] > 0.0:
			f["pos"] = f["pos"] + Vector2(0.0, -26.0 * delta)
			live_floaters.append(f)
	floaters = live_floaters
	shake = move_toward(shake, 0.0, 38.0 * delta)
	flash = maxf(0.0, flash - delta * 1.8)
	if camera != null:
		if bool(settings["shake"]) and shake > 0.05:
			camera.offset = Vector2(rng.randf_range(-shake, shake), rng.randf_range(-shake, shake))
		else:
			camera.offset = Vector2.ZERO
	if hud != null:
		hud.set_flash(flash)

func _record_metric(_delta: float) -> void:
	if metrics.size() >= metrics_cap:
		metrics.pop_front()
	metrics.append(Performance.get_monitor(Performance.TIME_PROCESS) * 1000.0)

func get_metrics() -> Dictionary:
	if metrics.is_empty():
		return {"count": 0, "avg_ms": 0.0, "p95_ms": 0.0, "p99_ms": 0.0, "max_ms": 0.0, "fps": Engine.get_frames_per_second(), "memory_mb": Performance.get_monitor(Performance.MEMORY_STATIC) / 1048576.0}
	var sorted := metrics.duplicate()
	sorted.sort()
	var total := 0.0
	for value in sorted:
		total += float(value)
	var p95_index := clampi(int(floor(float(sorted.size() - 1) * 0.95)), 0, sorted.size() - 1)
	var p99_index := clampi(int(floor(float(sorted.size() - 1) * 0.99)), 0, sorted.size() - 1)
	return {
		"count": sorted.size(),
		"avg_ms": total / float(sorted.size()),
		"p95_ms": float(sorted[p95_index]),
		"p99_ms": float(sorted[p99_index]),
		"max_ms": float(sorted[sorted.size() - 1]),
		"fps": Engine.get_frames_per_second(),
		"memory_mb": Performance.get_monitor(Performance.MEMORY_STATIC) / 1048576.0,
	}

func _draw() -> void:
	if not background_ok:
		draw_rect(Rect2(0, 0, 1280, 720), Color("#050912"))
		for x in range(0, 1281, 64):
			draw_line(Vector2(x, 0), Vector2(x, 720), Color(0.18, 0.32, 0.46, 0.12), 1.0)
		for y in range(0, 721, 64):
			draw_line(Vector2(0, y), Vector2(1280, y), Color(0.18, 0.32, 0.46, 0.12), 1.0)
	for p in particles:
		var alpha: float = clampf(float(p["life"]) / float(p["max_life"]), 0.0, 1.0)
		var c: Color = p["color"]
		c.a = alpha
		draw_circle(p["pos"], float(p["size"]), c)
	for f in floaters:
		var alpha: float = clampf(float(f["life"]) / float(f["max_life"]), 0.0, 1.0)
		var c: Color = f["color"]
		c.a = alpha
		draw_string(fonts.get("body_bold"), f["pos"], str(f["text"]), HORIZONTAL_ALIGNMENT_LEFT, -1, 18, c)

func _window_size() -> Array:
	var size := DisplayServer.window_get_size()
	if size.x <= 0 or size.y <= 0:
		var rect := get_viewport().get_visible_rect().size
		return [int(rect.x), int(rect.y)]
	return [size.x, size.y]

func get_state() -> Dictionary:
	var enemy_states: Array = []
	for enemy in enemies:
		if is_instance_valid(enemy) and not enemy.dead:
			enemy_states.append(enemy.get_state())
	var projectile_states: Array = []
	for bullet in projectiles:
		if is_instance_valid(bullet):
			projectile_states.append({
				"pos": [bullet.position.x, bullet.position.y],
				"vel": [bullet.direction.x * bullet.speed, bullet.direction.y * bullet.speed],
				"hostile": bullet.hostile,
				"radius": bullet.radius,
			})
	var pickup_states: Array = []
	for item in pickups:
		if is_instance_valid(item):
			pickup_states.append({
				"kind": item.kind,
				"pos": [item.position.x, item.position.y],
			})
	return {
		"phase": phase_name(),
		"seed": debug_seed,
		"score": score,
		"high_score": high_score,
		"wave": wave,
		"wave_cap": MAX_WAVE,
		"waves_cleared": waves_cleared,
		"kills": kills,
		"damage_taken": damage_taken,
		"difficulty": difficulty,
		"hp": player.hp if player != null else 0.0,
		"max_hp": player.max_hp if player != null else 0.0,
		"player": [player.position.x, player.position.y] if player != null else [0.0, 0.0],
		"player_velocity": [player.velocity.x, player.velocity.y] if player != null else [0.0, 0.0],
		"dash_cooldown": player.dash_cooldown if player != null else 0.0,
		"dash_active": player.dash_time > 0.0 if player != null else false,
		"invulnerable": player.invuln > 0.0 if player != null else false,
		"overdrive": player.overdrive if player != null else 0.0,
		"enemies": enemy_states,
		"projectiles": projectile_states,
		"enemy_count": enemy_states.size(),
		"wave_pending": spawn_queue.size(),
		"projectile_count": projectiles.size(),
		"pickup_count": pickups.size(),
		"pickups": pickup_states,
		"run_time": run_time,
		"between_waves": between_waves,
		"boss": boss.get_state() if boss != null and is_instance_valid(boss) and not boss.dead else {},
		"boss_active": boss != null and is_instance_valid(boss) and not boss.dead,
		"save_exists": FileAccess.file_exists(save_path),
		"checkpoint_exists": has_checkpoint(),
		"save_health": save_health,
		"save_path": ProjectSettings.globalize_path(save_path),
		"telemetry_path": ProjectSettings.globalize_path(telemetry_path),
		"telemetry_count": _telemetry_count(),
		"session_id": session_id,
		"settings": settings.duplicate(true),
		"camera_offset": [camera.offset.x, camera.offset.y] if camera != null else [0.0, 0.0],
		"last_banner": last_banner,
		"focus_paused": focus_paused,
		"window_size": _window_size(),
		"background_asset": background_ok,
		"commands": commands_registered,
	}

func phase_name() -> String:
	match phase:
		Phase.TITLE:
			return "title"
		Phase.PLAYING:
			return "playing"
		Phase.PAUSED:
			return "paused"
		Phase.VICTORY:
			return "victory"
		Phase.DEFEAT:
			return "defeat"
	return "unknown"

func is_playing() -> bool:
	return phase == Phase.PLAYING

func enemy_hp_scale() -> float:
	return float(DIFFICULTY_SCALES.get(difficulty, DIFFICULTY_SCALES["NORMAL"])["hp"])

func enemy_damage_scale() -> float:
	return float(DIFFICULTY_SCALES.get(difficulty, DIFFICULTY_SCALES["NORMAL"])["damage"])

func enemy_speed_scale() -> float:
	return float(DIFFICULTY_SCALES.get(difficulty, DIFFICULTY_SCALES["NORMAL"])["speed"])

func cycle_difficulty() -> String:
	set_difficulty("HARD" if difficulty == "NORMAL" else "NORMAL")
	if hud != null:
		hud.refresh_difficulty()
	return difficulty

func set_difficulty(value: String) -> void:
	var upper := value.to_upper()
	if not DIFFICULTY_ORDER.has(upper):
		upper = "NORMAL"
	difficulty = upper
	settings["difficulty"] = difficulty
	_persist_meta()

func set_master_volume(value: float) -> void:
	settings["volume"] = clampf(value, 0.0, 1.0)
	AudioServer.set_bus_volume_db(0, linear_to_db(float(settings["volume"])))
	_persist_meta()

func set_shake_enabled(value: bool) -> void:
	settings["shake"] = value
	_persist_meta()

func set_auto_pause_enabled(value: bool) -> void:
	settings["auto_pause"] = value
	_persist_meta()

# ---------------------------------------------------------------------------
# Save: atomic-ish write, backup, corruption recovery
# ---------------------------------------------------------------------------

func _persist_meta() -> void:
	var data := {"version": 1, "high_score": high_score, "settings": settings.duplicate(true)}
	var old := _read_save()
	if not old.is_empty() and old.has("checkpoint"):
		data["checkpoint"] = old["checkpoint"]
	_write_data(data)

func save_game() -> Dictionary:
	var data := {"version": 1, "high_score": high_score, "settings": settings.duplicate(true)}
	var checkpoint := {}
	if phase == Phase.PLAYING or phase == Phase.PAUSED:
		checkpoint = {
			"hp": player.hp,
			"score": score,
			"wave": wave,
			"waves_cleared": waves_cleared,
			"kills": kills,
			"damage_taken": damage_taken,
			"player": [player.position.x, player.position.y],
			"run_time": run_time,
		}
		data["checkpoint"] = checkpoint
	var ok := _write_data(data)
	return {"ok": ok, "path": ProjectSettings.globalize_path(save_path), "exists": FileAccess.file_exists(save_path), "checkpoint": checkpoint, "health": save_health, "state": get_state()}

func load_game() -> Dictionary:
	var data := _read_save()
	if data.is_empty():
		return {"ok": false, "error": "no_save", "health": save_health, "path": ProjectSettings.globalize_path(save_path)}
	high_score = int(data.get("high_score", high_score))
	var saved_settings = data.get("settings", {})
	if saved_settings is Dictionary:
		settings["volume"] = clampf(float(saved_settings.get("volume", settings["volume"])), 0.0, 1.0)
		settings["shake"] = bool(saved_settings.get("shake", settings["shake"]))
		settings["auto_pause"] = bool(saved_settings.get("auto_pause", settings["auto_pause"]))
		difficulty = str(saved_settings.get("difficulty", difficulty)).to_upper()
		if not DIFFICULTY_ORDER.has(difficulty):
			difficulty = "NORMAL"
		settings["difficulty"] = difficulty
		AudioServer.set_bus_volume_db(0, linear_to_db(float(settings["volume"])))
	if data.has("checkpoint") and data["checkpoint"] is Dictionary:
		var health_after := save_health
		start_run(true)
		return {"ok": true, "restored": true, "health": health_after, "state": get_state()}
	if hud != null:
		hud.show_title(has_checkpoint())
	return {"ok": true, "restored": false, "health": save_health, "state": get_state()}

func has_checkpoint() -> bool:
	var data := _read_save()
	return data.has("checkpoint") and data["checkpoint"] is Dictionary

func _write_save(include_checkpoint: bool) -> void:
	var data := {"version": 1, "high_score": high_score, "settings": settings.duplicate(true)}
	if include_checkpoint and player != null:
		data["checkpoint"] = {
			"hp": player.hp,
			"score": score,
			"wave": wave,
			"waves_cleared": waves_cleared,
			"kills": kills,
			"damage_taken": damage_taken,
			"player": [player.position.x, player.position.y],
			"run_time": run_time,
		}
	_write_data(data)

func _write_data(data: Dictionary) -> bool:
	var tmp_path := save_path + ".tmp"
	var file := FileAccess.open(tmp_path, FileAccess.WRITE)
	if file == null:
		push_error("cannot write G101 save tmp: %s" % tmp_path)
		return false
	file.store_string(JSON.stringify(data))
	file.flush()
	file.close()
	var current := _read_json(save_path)
	if not current.is_empty() and _validate_save(current):
		_copy_file(save_path, save_path + ".bak")
	var global_tmp := ProjectSettings.globalize_path(tmp_path)
	var global_save := ProjectSettings.globalize_path(save_path)
	if FileAccess.file_exists(save_path):
		DirAccess.remove_absolute(global_save)
	var err := DirAccess.rename_absolute(global_tmp, global_save)
	if err != OK:
		push_error("cannot commit G101 save: %s" % err)
		return false
	save_health = "ok"
	return true

func _read_json(path: String) -> Dictionary:
	if not FileAccess.file_exists(path):
		return {}
	var file := FileAccess.open(path, FileAccess.READ)
	if file == null:
		return {}
	var text := file.get_as_text()
	file.close()
	var json := JSON.new()
	if json.parse(text) != OK:
		return {}
	var parsed = json.data
	return parsed if parsed is Dictionary else {}

func _validate_save(data: Dictionary) -> bool:
	if int(data.get("version", 0)) != 1:
		return false
	if data.has("settings") and not (data["settings"] is Dictionary):
		return false
	if data.has("checkpoint"):
		var cp = data["checkpoint"]
		if not (cp is Dictionary):
			return false
		if not cp.has("wave") or not cp.has("hp") or not cp.has("player"):
			return false
		if not (cp["player"] is Array) or cp["player"].size() < 2:
			return false
	return true

func _read_save() -> Dictionary:
	var main := _read_json(save_path)
	if not main.is_empty() and _validate_save(main):
		if save_health != "recovered":
			save_health = "ok"
		return main
	var backup := _read_json(save_path + ".bak")
	if not backup.is_empty() and _validate_save(backup):
		save_health = "recovered"
		_copy_file(save_path + ".bak", save_path)
		return backup
	if FileAccess.file_exists(save_path):
		save_health = "corrupt"
		var global_save := ProjectSettings.globalize_path(save_path)
		var global_corrupt := ProjectSettings.globalize_path(save_path + ".corrupt")
		if FileAccess.file_exists(save_path + ".corrupt"):
			DirAccess.remove_absolute(global_corrupt)
		DirAccess.rename_absolute(global_save, global_corrupt)
	elif FileAccess.file_exists(save_path + ".bak"):
		save_health = "corrupt"
	else:
		save_health = "missing"
	return {}

func _copy_file(from_path: String, to_path: String) -> void:
	var src := FileAccess.open(from_path, FileAccess.READ)
	if src == null:
		return
	var bytes := src.get_buffer(src.get_length())
	src.close()
	var dst := FileAccess.open(to_path, FileAccess.WRITE)
	if dst == null:
		return
	dst.store_buffer(bytes)
	dst.flush()
	dst.close()

func _load_meta() -> void:
	var data := _read_save()
	if data.is_empty():
		return
	high_score = int(data.get("high_score", 0))
	var saved_settings = data.get("settings", {})
	if saved_settings is Dictionary:
		settings["volume"] = clampf(float(saved_settings.get("volume", settings["volume"])), 0.0, 1.0)
		settings["shake"] = bool(saved_settings.get("shake", settings["shake"]))
		settings["auto_pause"] = bool(saved_settings.get("auto_pause", settings["auto_pause"]))
		difficulty = str(saved_settings.get("difficulty", difficulty)).to_upper()
		if not DIFFICULTY_ORDER.has(difficulty):
			difficulty = "NORMAL"
		settings["difficulty"] = difficulty

func _vec_from_array(value) -> Vector2:
	if value is Array and value.size() >= 2:
		return Vector2(float(value[0]), float(value[1]))
	return CENTER

# ---------------------------------------------------------------------------
# Telemetry
# ---------------------------------------------------------------------------

func _tel_reset_run_marker() -> void:
	pass

func _telemetry(event_name: String, extra: Dictionary = {}) -> void:
	var row := {
		"ts": Time.get_unix_time_from_system(),
		"session": session_id,
		"event": event_name,
		"difficulty": difficulty,
		"wave": wave,
		"run_time": run_time,
		"hp": player.hp if player != null else 0.0,
		"score": score,
		"kills": kills,
	}
	for key in extra.keys():
		row[key] = extra[key]
	var line := JSON.stringify(row)
	var file := FileAccess.open(telemetry_path, FileAccess.READ_WRITE)
	if file == null:
		file = FileAccess.open(telemetry_path, FileAccess.WRITE)
	if file == null:
		return
	file.seek_end()
	file.store_line(line)
	file.close()
	telemetry_events.append(row)
	while telemetry_events.size() > 200:
		telemetry_events.pop_front()

func _telemetry_count() -> int:
	if not FileAccess.file_exists(telemetry_path):
		return 0
	var file := FileAccess.open(telemetry_path, FileAccess.READ)
	if file == null:
		return 0
	var count := 0
	while not file.eof_reached():
		var line := file.get_line()
		if not line.strip_edges().is_empty():
			count += 1
	file.close()
	return count

func get_telemetry() -> Dictionary:
	return {
		"ok": true,
		"path": ProjectSettings.globalize_path(telemetry_path),
		"count": _telemetry_count(),
		"events": telemetry_events.duplicate(true),
		"human_verified": false,
		"note": "agent/bot sessions only unless a human playtest imports this file",
	}

# ---------------------------------------------------------------------------
# Exported-build self test (no AgentHost required)
# ---------------------------------------------------------------------------

func _ck(report: Dictionary, name: String, condition: bool, detail = null) -> void:
	report["checks"].append({"name": name, "ok": condition, "detail": detail})
	if not condition:
		report["ok"] = false
		report["errors"].append(name)

func _run_selftest() -> void:
	await get_tree().process_frame
	var report := {"ok": true, "checks": [], "errors": [], "version": "g101", "exe": OS.get_executable_path()}
	_ck(report, "player_texture", textures.get("player") is Texture2D and textures["player"].get_width() == 96)
	_ck(report, "arena_texture", textures.get("arena") is Texture2D and textures["arena"].get_width() == 1280)
	_ck(report, "title_texture", textures.get("title") is Texture2D)
	_ck(report, "panel_texture", textures.get("panel") is Texture2D)
	_ck(report, "display_font", fonts.get("display") is Font)
	_ck(report, "body_font", fonts.get("body") is Font)
	var music_ok := audio_assets.get("music_combat") is AudioStreamWAV
	if MUSIC_ENABLED and OS.get_environment("G101_NO_MUSIC") != "1":
		var music_wav := audio_assets.get("music_combat") as AudioStreamWAV
		music_ok = music_ok and music_wav.loop_mode == AudioStreamWAV.LOOP_FORWARD
	_ck(report, "music_stream", music_ok)
	_ck(report, "sfx_stream", audio_assets.get("shoot") is AudioStreamWAV)
	_ck(report, "background_loaded", background_ok)
	_ck(report, "ui_start_path", hud != null and hud.get_node_or_null("Root/TitlePanel/Center/Box/StartButton") != null)
	_ck(report, "ui_retry_path", hud != null and hud.get_node_or_null("Root/ResultPanel/Center/Panel/Margin/Box/RetryButton") != null)
	_ck(report, "gamepad_left", _action_has_joy("g101_left"))
	_ck(report, "gamepad_dash", _action_has_joy("g101_dash"))
	_ck(report, "eight_waves", MAX_WAVE == 8)
	start_run(false)
	await get_tree().process_frame
	_ck(report, "run_playing", phase == Phase.PLAYING)
	_ck(report, "wave_one_enemies", _alive_enemies() >= 8)
	force_wave_for_test(4)
	await get_tree().process_frame
	_ck(report, "wave_four_sentinel", _has_kind("sentinel"))
	force_wave_for_test(8)
	await get_tree().process_frame
	_ck(report, "wave_eight_warden", _has_kind("warden"))
	_ck(report, "boss_tracked", boss != null and boss.is_boss)
	var before_cycle := difficulty
	var cycled := cycle_difficulty()
	_ck(report, "difficulty_cycle", cycled != before_cycle and DIFFICULTY_ORDER.has(cycled))
	cycle_difficulty()
	save_game()
	save_game()
	_ck(report, "save_written", FileAccess.file_exists(save_path))
	_ck(report, "save_backup", FileAccess.file_exists(save_path + ".bak"))
	var corrupt := FileAccess.open(save_path, FileAccess.WRITE)
	if corrupt != null:
		corrupt.store_string("{ broken")
		corrupt.close()
	var recovered := _read_save()
	_ck(report, "save_recovered", not recovered.is_empty() and save_health == "recovered", save_health)
	_ck(report, "telemetry_written", _telemetry_count() > 0)
	var out := FileAccess.open("user://g101_selftest.json", FileAccess.WRITE)
	if out != null:
		out.store_string(JSON.stringify(report))
		out.close()
	print("G101_SELFTEST_PASS " if report["ok"] else "G101_SELFTEST_FAIL ", JSON.stringify(report))
	_clear_entities()
	_stop_audio()
	textures.clear()
	fonts.clear()
	await get_tree().create_timer(0.25).timeout
	await get_tree().process_frame
	await get_tree().process_frame
	get_tree().quit(0 if report["ok"] else 1)

func _action_has_joy(action: StringName) -> bool:
	for ev in InputMap.action_get_events(action):
		if ev is InputEventJoypadButton or ev is InputEventJoypadMotion:
			return true
	return false

func _has_kind(kind: String) -> bool:
	for enemy in enemies:
		if is_instance_valid(enemy) and not enemy.dead and enemy.kind == kind:
			return true
	return false

func force_wave_for_test(n: int) -> void:
	_clear_entities_only()
	_start_wave(n)


