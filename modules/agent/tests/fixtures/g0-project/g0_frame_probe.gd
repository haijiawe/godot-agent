extends SceneTree

var frames := 0

func _initialize() -> void:
	print("FRAME_PROBE_START")
	process_frame.connect(_on_frame)

func _on_frame() -> void:
	frames += 1
	if frames == 120:
		var host = Engine.get_singleton("AgentHost")
		if host != null:
			print("FRAME_PROBE_SNAPSHOT=", JSON.stringify(host.get_snapshot()))
		quit(0)
