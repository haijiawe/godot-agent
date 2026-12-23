extends Node3D

signal agent_pulse(value: int)

var player_z := 0.0
var frame_count := 0
var mouse_clicks := 0
var target_clicks := 0
var sub_button_clicks := 0
var mouse_motion_count := 0
var drag_motion_count := 0
var last_mouse_position := Vector2.ZERO
var last_drag_delta := Vector2.ZERO
var held_keys := {}
var key_events: Array[String] = []
var combo_events := 0
var joy_buttons: Array[int] = []
var joy_axes := {}
var commands_registered := false
var pulse_frames := 0

@onready var target: StaticBody3D = $Target


func _ready() -> void:
	$SubViewport/SubButton.pressed.connect(_on_sub_button_pressed)
	var host = Engine.get_singleton("AgentHost")
	if host != null:
		commands_registered = host.register_command(
			"get_state",
			{"args": {}},
			Callable(self, "_get_state")
		)
		host.register_command(
			"reset",
			{"args": {}},
			Callable(self, "_reset")
		)
		host.register_command(
			"pulse_later",
			{"args": {}},
			Callable(self, "_pulse_later")
		)
	print("G68_GAME_READY commands=", commands_registered)


func _on_sub_button_pressed() -> void:
	sub_button_clicks += 1


func _process(delta: float) -> void:
	frame_count += 1
	if held_keys.has(KEY_W):
		player_z -= 2.0 * delta
	if held_keys.has(KEY_S):
		player_z += 2.0 * delta
	$Player.position.z = player_z
	if pulse_frames > 0:
		pulse_frames -= 1
		if pulse_frames == 0:
			agent_pulse.emit(7)


func _input(event: InputEvent) -> void:
	if event is InputEventKey:
		if event.echo:
			return
		var code := int(event.keycode)
		if event.pressed:
			held_keys[code] = true
			key_events.append(OS.get_keycode_string(event.keycode))
			if held_keys.has(KEY_SHIFT) and held_keys.has(KEY_W):
				combo_events += 1
		else:
			held_keys.erase(code)
	elif event is InputEventMouseButton:
		last_mouse_position = event.position
		if event.pressed and event.button_index == MOUSE_BUTTON_LEFT:
			mouse_clicks += 1
			var camera := $Camera3D as Camera3D
			if camera != null:
				var from := camera.project_ray_origin(event.position)
				var to := from + camera.project_ray_normal(event.position) * 100.0
				var query := PhysicsRayQueryParameters3D.create(from, to, 0xFFFFFFFF, [])
				var hit := get_world_3d().direct_space_state.intersect_ray(query)
				if not hit.is_empty() and hit.get("collider") == target:
					target_clicks += 1
	elif event is InputEventMouseMotion:
		mouse_motion_count += 1
		last_mouse_position = event.position
		last_drag_delta = event.relative
		if event.button_mask & MOUSE_BUTTON_MASK_LEFT:
			drag_motion_count += 1
	elif event is InputEventJoypadButton:
		if event.pressed:
			joy_buttons.append(event.button_index)
	elif event is InputEventJoypadMotion:
		joy_axes[str(event.axis)] = event.axis_value


func _get_state(_args: Dictionary) -> Dictionary:
	return {
		"ready": true,
		"commands_registered": commands_registered,
		"frame_count": frame_count,
		"player_z": player_z,
		"mouse_clicks": mouse_clicks,
		"target_clicks": target_clicks,
		"sub_button_clicks": sub_button_clicks,
		"mouse_motion_count": mouse_motion_count,
		"drag_motion_count": drag_motion_count,
		"last_mouse_position": [last_mouse_position.x, last_mouse_position.y],
		"last_drag_delta": [last_drag_delta.x, last_drag_delta.y],
		"held_keys": held_keys.keys(),
		"key_events": key_events,
		"combo_events": combo_events,
		"joy_buttons": joy_buttons,
		"joy_axes": joy_axes,
		"container_probe": _probe_state("HUD/SubContainer/ContainerViewport/Probe"),
		"raw_probe": _probe_state("HUD/SubContainerRaw/RawViewport/RawProbe"),
	}


func _probe_state(path: String) -> Dictionary:
	var probe = get_node_or_null(path)
	if probe == null:
		return {}
	return probe.get_state()


func _pulse_later(_args: Dictionary) -> Dictionary:
	# Leave enough frames between scheduling and the probe's wait registration;
	# 10 frames (62 ms at 160 fps) lost the race on slow CI runners.
	pulse_frames = 120
	return {"scheduled": true}


func _reset(_args: Dictionary) -> Dictionary:
	player_z = 0.0
	$Player.position = Vector3.ZERO
	mouse_clicks = 0
	target_clicks = 0
	sub_button_clicks = 0
	mouse_motion_count = 0
	drag_motion_count = 0
	last_mouse_position = Vector2.ZERO
	last_drag_delta = Vector2.ZERO
	held_keys.clear()
	key_events.clear()
	combo_events = 0
	joy_buttons.clear()
	joy_axes.clear()
	for path in ["HUD/SubContainer/ContainerViewport/Probe", "HUD/SubContainerRaw/RawViewport/RawProbe"]:
		var probe = get_node_or_null(path)
		if probe != null:
			probe.reset()
	return {"reset": true}
