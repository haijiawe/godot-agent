extends Node

func _ready() -> void:
	var index := AudioServer.get_bus_index("SFX")
	if index < 0:
		AudioServer.add_bus()
		index = AudioServer.get_bus_count() - 1
		AudioServer.set_bus_name(index, "SFX")
	if AudioServer.get_bus_effect_count(index) == 0:
		var reverb := AudioEffectReverb.new()
		reverb.room_size = 0.5
		reverb.damping = 0.5
		reverb.dry = 0.9
		reverb.wet = 0.4
		AudioServer.add_bus_effect(index, reverb)
	var player := AudioStreamPlayer.new()
	player.name = "SfxPlayer"
	player.bus = "SFX"
	add_child(player)
	print("G260_AUDIO_READY bus=", index, " effects=", AudioServer.get_bus_effect_count(index))
