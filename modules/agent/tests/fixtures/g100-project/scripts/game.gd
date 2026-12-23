extends Node2D

## Null Signal — G100 playable vertical slice.
##
## The game is intentionally asset-free: every visual is drawn from primitives
## and every sound is synthesized into an AudioStreamWAV at boot. That makes the
## slice reproducible on a clean checkout and keeps the acceptance gate focused
## on gameplay, state, and the runtime command surface rather than on art files.

const PlayerScript = preload("res://scripts/player.gd")
const EnemyScript = preload("res://scripts/enemy.gd")
const ProjectileScript = preload("res://scripts/projectile.gd")
const PickupScript = preload("res://scripts/pickup.gd")
const HudScript = preload("res://scripts/hud.gd")

const ARENA := Rect2(48.0, 48.0, 1184.0, 624.0)
const CENTER := Vector2(640.0, 360.0)
const SAVE_PATH := "user://g100_save.json"
const MAX_WAVE := 3

enum Phase { TITLE, PLAYING, PAUSED, VICTORY, DEFEAT }

var phase: int = Phase.TITLE
var score: int = 0
var high_score: int = 0
var wave: int = 0
var run_time: float = 0.0
var between_waves: bool = false
var wave_clear_timer: float = 0.0

var player: Node2D
var camera: Camera2D
var hud: CanvasLayer
var enemies: Array = []
var projectiles: Array = []
var pickups: Array = []
var particles: Array = []
var floaters: Array = []

var rng := RandomNumberGenerator.new()
var enemy_seq: int = 0
var shake: float = 0.0
var flash: float = 0.0
var settings := {"volume": 0.7, "shake": true}
var save_path: String = SAVE_PATH
var metrics: Array = []
var metrics_cap: int = 240
var commands_registered: int = 0
var sfx: Dictionary = {}
var music_player: AudioStreamPlayer
var last_banner: String = ""
var debug_seed: int = 20261203

func _ready() -> void:
	# A headless DisplayServer reports a 0x0 window while the viewport keeps
	# 1280x720. With canvas_items stretch that makes the final transform
	# singular, so GUI hit-testing cannot invert it. Real windows keep the
	# designed stretch; headless runs use the viewport's native coordinates.
	if DisplayServer.get_name() == "headless":
		var root_window := get_window()
		if root_window != null:
			root_window.content_scale_mode = Window.CONTENT_SCALE_MODE_DISABLED
	rng.seed = debug_seed
	seed(debug_seed)
	_setup_input()
	_load_meta()
	_setup_audio()
	_setup_world()
	_setup_ui()
	_register_commands()
	_show_title()
	print("G100_GAME_READY commands=", commands_registered, " wave_cap=", MAX_WAVE)

func _setup_world() -> void:
	camera = Camera2D.new()
	camera.name = "Camera"
	camera.position = CENTER
	camera.enabled = true
	add_child(camera)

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
	_add_action("g100_left", [KEY_A, KEY_LEFT])
	_add_action("g100_right", [KEY_D, KEY_RIGHT])
	_add_action("g100_up", [KEY_W, KEY_UP])
	_add_action("g100_down", [KEY_S, KEY_DOWN])
	_add_action("g100_dash", [KEY_SPACE, KEY_SHIFT])
	_add_action("g100_pause", [KEY_ESCAPE])

func _add_action(action: StringName, keys: Array) -> void:
	if not InputMap.has_action(action):
		InputMap.add_action(action)
	for key in keys:
		var ev := InputEventKey.new()
		ev.physical_keycode = key
		ev.keycode = key
		InputMap.action_add_event(action, ev)

func _setup_audio() -> void:
	AudioServer.set_bus_volume_db(0, linear_to_db(float(settings["volume"])))
	sfx["shoot"] = _make_tone([880.0, 1320.0], 0.08, 0.22, 22.0)
	sfx["hit"] = _make_tone([180.0, 90.0], 0.12, 0.30, 18.0)
	sfx["hurt"] = _make_tone([90.0, 64.0], 0.24, 0.35, 10.0)
	sfx["dash"] = _make_tone([320.0, 640.0], 0.16, 0.18, 14.0)
	sfx["pickup"] = _make_tone([660.0, 990.0, 1320.0], 0.22, 0.20, 8.0)
	sfx["wave"] = _make_tone([220.0, 330.0, 440.0], 0.45, 0.18, 5.0)
	for key in sfx.keys():
		var player_node := AudioStreamPlayer.new()
		player_node.name = "Sfx_" + str(key)
		player_node.stream = sfx[key]
		player_node.volume_db = -3.0
		add_child(player_node)
		sfx[key] = player_node
	music_player = AudioStreamPlayer.new()
	music_player.name = "Music"
	music_player.stream = _make_music()
	music_player.volume_db = -19.0
	add_child(music_player)
	music_player.play()

func _make_tone(freqs: Array, duration: float, volume: float, decay: float) -> AudioStreamWAV:
	var rate := 22050
	var count := int(duration * rate)
	var data := PackedByteArray()
	data.resize(count * 2)
	for i in range(count):
		var t := float(i) / float(rate)
		var env := exp(-t * decay)
		var sample := 0.0
		for f in freqs:
			sample += sin(TAU * float(f) * t)
		sample = sample / float(freqs.size()) * env * volume
		data.encode_s16(i * 2, int(clampf(sample, -1.0, 1.0) * 32767.0))
	var wav := AudioStreamWAV.new()
	wav.format = AudioStreamWAV.FORMAT_16_BITS
	wav.mix_rate = rate
	wav.stereo = false
	wav.data = data
	return wav

func _make_music() -> AudioStreamWAV:
	var rate := 22050
	var duration := 8.0
	var count := int(duration * rate)
	var data := PackedByteArray()
	data.resize(count * 2)
	var chords := [
		[110.0, 164.81, 220.0, 329.63],
		[98.0, 146.83, 196.0, 293.66],
		[87.31, 130.81, 174.61, 261.63],
		[98.0, 146.83, 196.0, 293.66],
	]
	for i in range(count):
		var t := float(i) / float(rate)
		var chord_index := int(t / 2.0) % chords.size()
		var chord: Array = chords[chord_index]
		var local_t := fmod(t, 2.0)
		var env := minf(1.0, local_t * 8.0) * exp(-local_t * 1.4)
		var sample := 0.0
		for f in chord:
			sample += sin(TAU * float(f) * t) * 0.22
			sample += sin(TAU * float(f) * 2.0 * t) * 0.06
		var pulse := sin(TAU * 0.25 * t) * 0.03
		sample = (sample * env + pulse) * 0.6
		data.encode_s16(i * 2, int(clampf(sample, -1.0, 1.0) * 32767.0))
	var wav := AudioStreamWAV.new()
	wav.format = AudioStreamWAV.FORMAT_16_BITS
	wav.mix_rate = rate
	wav.stereo = false
	wav.data = data
	wav.loop_mode = AudioStreamWAV.LOOP_FORWARD
	wav.loop_begin = 0
	wav.loop_end = count
	return wav

func _play_sfx(name: String) -> void:
	if not sfx.has(name):
		return
	var node = sfx[name]
	if node is AudioStreamPlayer:
		node.play()

func _register_commands() -> void:
	var host = Engine.get_singleton("AgentHost")
	if host == null:
		return
	commands_registered += 1 if host.register_command("g100_state", {"args": {}}, Callable(self, "_cmd_state")) else 0
	commands_registered += 1 if host.register_command("g100_start", {"args": {}}, Callable(self, "_cmd_start")) else 0
	commands_registered += 1 if host.register_command("g100_continue", {"args": {}}, Callable(self, "_cmd_continue")) else 0
	commands_registered += 1 if host.register_command("g100_pause", {"args": {}}, Callable(self, "_cmd_pause")) else 0
	commands_registered += 1 if host.register_command("g100_resume", {"args": {}}, Callable(self, "_cmd_resume")) else 0
	commands_registered += 1 if host.register_command("g100_restart", {"args": {}}, Callable(self, "_cmd_restart")) else 0
	commands_registered += 1 if host.register_command("g100_title", {"args": {}}, Callable(self, "_cmd_title")) else 0
	commands_registered += 1 if host.register_command("g100_spawn", {"args": {"kind": "string", "x": "float", "y": "float"}}, Callable(self, "_cmd_spawn")) else 0
	commands_registered += 1 if host.register_command("g100_clear_wave", {"args": {}}, Callable(self, "_cmd_clear_wave")) else 0
	commands_registered += 1 if host.register_command("g100_force_wave", {"args": {"wave": "int"}}, Callable(self, "_cmd_force_wave")) else 0
	commands_registered += 1 if host.register_command("g100_damage_player", {"args": {"amount": "float", "force": "bool"}}, Callable(self, "_cmd_damage_player")) else 0
	commands_registered += 1 if host.register_command("g100_save", {"args": {}}, Callable(self, "_cmd_save")) else 0
	commands_registered += 1 if host.register_command("g100_load", {"args": {}}, Callable(self, "_cmd_load")) else 0
	commands_registered += 1 if host.register_command("g100_settings", {"args": {"volume": "float", "shake": "bool"}}, Callable(self, "_cmd_settings")) else 0
	commands_registered += 1 if host.register_command("g100_metrics", {"args": {"reset": "bool"}}, Callable(self, "_cmd_metrics")) else 0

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
	return {"ok": true, "settings": settings.duplicate(true), "state": get_state()}

func _cmd_metrics(args: Dictionary) -> Dictionary:
	if bool(args.get("reset", false)):
		metrics.clear()
	return get_metrics()

func _show_title() -> void:
	phase = Phase.TITLE
	_clear_entities()
	score = 0
	wave = 0
	run_time = 0.0
	between_waves = false
	if player != null:
		player.visible = false
		player.set_physics_process(false)
	if hud != null:
		hud.show_title(FileAccess.file_exists(save_path))

func start_run(use_checkpoint: bool = false) -> void:
	_clear_entities()
	phase = Phase.PLAYING
	score = 0
	run_time = 0.0
	wave = 0
	between_waves = false
	wave_clear_timer = 0.0
	player.reset_state(CENTER)
	player.visible = true
	player.set_physics_process(true)
	var checkpoint := {}
	if use_checkpoint:
		var data := _read_save()
		if data.has("checkpoint") and data["checkpoint"] is Dictionary:
			checkpoint = data["checkpoint"]
	if not checkpoint.is_empty():
		score = int(checkpoint.get("score", 0))
		run_time = float(checkpoint.get("run_time", 0.0))
		player.hp = clampf(float(checkpoint.get("hp", player.max_hp)), 1.0, player.max_hp)
		player.position = _vec_from_array(checkpoint.get("player", [CENTER.x, CENTER.y]))
		_start_wave(clampi(int(checkpoint.get("wave", 1)), 1, MAX_WAVE))
	else:
		_start_wave(1)
	if hud != null:
		hud.show_play()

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
	if hud != null:
		hud.show_play()

func _start_wave(n: int) -> void:
	wave = clampi(n, 1, MAX_WAVE)
	between_waves = false
	wave_clear_timer = 0.0
	_play_sfx("wave")
	_show_banner("WAVE %d" % wave, Color("#67e8f9"))
	for group in _wave_defs(wave):
		var kind := str(group["kind"])
		var count := int(group["count"])
		for i in range(count):
			var pos := _edge_spawn_position()
			spawn_enemy(kind, pos.x, pos.y)

func _wave_defs(n: int) -> Array:
	if n <= 1:
		return [{"kind": "chaser", "count": 7}]
	if n == 2:
		return [{"kind": "chaser", "count": 9}, {"kind": "spitter", "count": 3}]
	return [
		{"kind": "chaser", "count": 4},
		{"kind": "brute", "count": 2},
		{"kind": "spitter", "count": 2},
		{"kind": "warden", "count": 1},
	]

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

func spawn_projectile(pos: Vector2, dir: Vector2, damage: float, hostile: bool, speed: float = 760.0) -> Node2D:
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

func get_nearest_enemy(from: Vector2, max_dist: float = 520.0):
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
	projectiles.clear()
	pickups.clear()
	particles.clear()
	floaters.clear()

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
	var gained := int(enemy.points) * maxi(1, wave)
	score += gained
	spawn_particles(enemy.position, enemy.body_color, 14, 190.0)
	spawn_float_text(enemy.position + Vector2(0, -18), "+%d" % gained, Color("#fef08a"))
	_play_sfx("hit")
	if enemy.kind == "warden":
		shake = 18.0
		flash = 0.55
		spawn_particles(enemy.position, Color("#fb7185"), 42, 340.0)
	if rng.randf() < 0.20:
		spawn_pickup(enemy.position, "overdrive" if rng.randf() < 0.38 else "repair")
	enemies.erase(enemy)
	enemy.queue_free()

func on_player_damaged(_amount: float) -> void:
	shake = 10.0
	flash = 0.42
	_play_sfx("hurt")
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
	if hud != null:
		hud.show_result(false, get_state())

func _victory() -> void:
	if phase != Phase.PLAYING:
		return
	phase = Phase.VICTORY
	if score > high_score:
		high_score = score
	_write_save(false)
	_play_sfx("wave")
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
	if wave > 0 and _alive_enemies() == 0:
		between_waves = true
		wave_clear_timer = 1.5
		_show_banner("WAVE CLEAR", Color("#86efac"))
		if wave < MAX_WAVE:
			_play_sfx("pickup")

func _show_banner(text: String, color: Color) -> void:
	last_banner = text
	if hud != null:
		hud.show_banner(text, color)

func _process(delta: float) -> void:
	_prune_nodes()
	if Input.is_action_just_pressed("g100_pause"):
		if phase == Phase.PLAYING:
			pause_game()
		elif phase == Phase.PAUSED:
			resume_game()
	if phase == Phase.PLAYING:
		run_time += delta
		_update_wave(delta)
		_record_metric(delta)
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
		return {"count": 0, "avg_ms": 0.0, "p95_ms": 0.0, "max_ms": 0.0, "fps": Engine.get_frames_per_second()}
	var sorted := metrics.duplicate()
	sorted.sort()
	var total := 0.0
	for value in sorted:
		total += float(value)
	var p95_index := clampi(int(floor(float(sorted.size() - 1) * 0.95)), 0, sorted.size() - 1)
	return {
		"count": sorted.size(),
		"avg_ms": total / float(sorted.size()),
		"p95_ms": float(sorted[p95_index]),
		"max_ms": float(sorted[sorted.size() - 1]),
		"fps": Engine.get_frames_per_second(),
	}

func _draw() -> void:
	draw_rect(Rect2(0, 0, 1280, 720), Color("#050912"))
	for x in range(0, 1281, 64):
		draw_line(Vector2(x, 0), Vector2(x, 720), Color(0.18, 0.32, 0.46, 0.12), 1.0)
	for y in range(0, 721, 64):
		draw_line(Vector2(0, y), Vector2(1280, y), Color(0.18, 0.32, 0.46, 0.12), 1.0)
	draw_rect(ARENA, Color(0.16, 0.36, 0.52, 0.55), false, 2.0)
	draw_rect(ARENA.grow(-8.0), Color(0.10, 0.23, 0.36, 0.30), false, 1.0)
	for corner in [ARENA.position, Vector2(ARENA.end.x, ARENA.position.y), ARENA.end, Vector2(ARENA.position.x, ARENA.end.y)]:
		draw_circle(corner, 4.0, Color("#67e8f9"))
	for p in particles:
		var alpha: float = clampf(float(p["life"]) / float(p["max_life"]), 0.0, 1.0)
		var c: Color = p["color"]
		c.a = alpha
		draw_circle(p["pos"], float(p["size"]), c)
	for f in floaters:
		var alpha: float = clampf(float(f["life"]) / float(f["max_life"]), 0.0, 1.0)
		var c: Color = f["color"]
		c.a = alpha
		draw_string(ThemeDB.fallback_font, f["pos"], str(f["text"]), HORIZONTAL_ALIGNMENT_LEFT, -1, 18, c)

func get_state() -> Dictionary:
	var enemy_states: Array = []
	for enemy in enemies:
		if is_instance_valid(enemy) and not enemy.dead:
			enemy_states.append(enemy.get_state())
	var projectile_states: Array = []
	for projectile in projectiles:
		if is_instance_valid(projectile):
			projectile_states.append({
				"pos": [projectile.position.x, projectile.position.y],
				"direction": [projectile.direction.x, projectile.direction.y],
				"speed": projectile.speed,
				"hostile": projectile.hostile,
			})
	var pickup_states: Array = []
	for pickup in pickups:
		if is_instance_valid(pickup):
			pickup_states.append({
				"pos": [pickup.position.x, pickup.position.y],
				"kind": pickup.kind,
			})
	return {
		"phase": phase_name(),
		"score": score,
		"high_score": high_score,
		"wave": wave,
		"wave_cap": MAX_WAVE,
		"hp": player.hp if player != null else 0.0,
		"max_hp": player.max_hp if player != null else 0.0,
		"player": [player.position.x, player.position.y] if player != null else [0.0, 0.0],
		"player_velocity": [player.velocity.x, player.velocity.y] if player != null else [0.0, 0.0],
		"dash_cooldown": player.dash_cooldown if player != null else 0.0,
		"dash_active": player.dash_time > 0.0 if player != null else false,
		"invulnerable": player.invuln > 0.0 if player != null else false,
		"overdrive": player.overdrive if player != null else 0.0,
		"enemies": enemy_states,
		"enemy_count": enemy_states.size(),
		"projectiles": projectile_states,
		"projectile_count": projectiles.size(),
		"pickups": pickup_states,
		"pickup_count": pickups.size(),
		"run_time": run_time,
		"between_waves": between_waves,
		"save_exists": FileAccess.file_exists(save_path),
		"save_path": ProjectSettings.globalize_path(save_path),
		"settings": settings.duplicate(true),
		"metrics": get_metrics(),
		"camera_offset": [camera.offset.x, camera.offset.y] if camera != null else [0.0, 0.0],
		"last_banner": last_banner,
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

func set_master_volume(value: float) -> void:
	settings["volume"] = clampf(value, 0.0, 1.0)
	AudioServer.set_bus_volume_db(0, linear_to_db(float(settings["volume"])))
	_persist_meta()

func set_shake_enabled(value: bool) -> void:
	settings["shake"] = value
	_persist_meta()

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
			"player": [player.position.x, player.position.y],
			"run_time": run_time,
		}
		data["checkpoint"] = checkpoint
	_write_data(data)
	return {"ok": true, "path": ProjectSettings.globalize_path(save_path), "exists": true, "checkpoint": checkpoint, "state": get_state()}

func load_game() -> Dictionary:
	var data := _read_save()
	if data.is_empty():
		return {"ok": false, "error": "no_save", "path": ProjectSettings.globalize_path(save_path)}
	high_score = int(data.get("high_score", high_score))
	var saved_settings = data.get("settings", {})
	if saved_settings is Dictionary:
		settings["volume"] = clampf(float(saved_settings.get("volume", settings["volume"])), 0.0, 1.0)
		settings["shake"] = bool(saved_settings.get("shake", settings["shake"]))
		AudioServer.set_bus_volume_db(0, linear_to_db(float(settings["volume"])))
	if data.has("checkpoint") and data["checkpoint"] is Dictionary:
		start_run(true)
		return {"ok": true, "restored": true, "state": get_state()}
	if hud != null:
		hud.show_title(FileAccess.file_exists(save_path))
	return {"ok": true, "restored": false, "state": get_state()}

func _write_save(include_checkpoint: bool) -> void:
	var data := {"version": 1, "high_score": high_score, "settings": settings.duplicate(true)}
	if include_checkpoint and player != null:
		data["checkpoint"] = {
			"hp": player.hp,
			"score": score,
			"wave": wave,
			"player": [player.position.x, player.position.y],
			"run_time": run_time,
		}
	_write_data(data)

func _write_data(data: Dictionary) -> void:
	var file := FileAccess.open(save_path, FileAccess.WRITE)
	if file == null:
		push_error("cannot write G100 save: %s" % save_path)
		return
	file.store_string(JSON.stringify(data))
	file.close()

func _read_save() -> Dictionary:
	if not FileAccess.file_exists(save_path):
		return {}
	var file := FileAccess.open(save_path, FileAccess.READ)
	if file == null:
		return {}
	var parsed = JSON.parse_string(file.get_as_text())
	file.close()
	return parsed if parsed is Dictionary else {}

func _load_meta() -> void:
	var data := _read_save()
	if data.is_empty():
		return
	high_score = int(data.get("high_score", 0))
	var saved_settings = data.get("settings", {})
	if saved_settings is Dictionary:
		settings["volume"] = clampf(float(saved_settings.get("volume", settings["volume"])), 0.0, 1.0)
		settings["shake"] = bool(saved_settings.get("shake", settings["shake"]))

func _vec_from_array(value) -> Vector2:
	if value is Array and value.size() >= 2:
		return Vector2(float(value[0]), float(value[1]))
	return CENTER
