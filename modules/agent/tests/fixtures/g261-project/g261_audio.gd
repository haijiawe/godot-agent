extends Node

const TONE_HZ := 440.0

var _generator: AudioStreamGenerator
var _playback: AudioStreamGeneratorPlayback
var _phase := 0.0

func _ready() -> void:
	var index := AudioServer.get_bus_index("SFX")
	if index < 0:
		AudioServer.add_bus()
		index = AudioServer.get_bus_count() - 1
		AudioServer.set_bus_name(index, "SFX")
	if AudioServer.get_bus_effect_count(index) == 0:
		var reverb := AudioEffectReverb.new()
		reverb.room_size = 0.4
		reverb.wet = 0.2
		reverb.dry = 0.9
		AudioServer.add_bus_effect(index, reverb)
	_generator = AudioStreamGenerator.new()
	_generator.mix_rate = 22050.0
	_generator.buffer_length = 0.2
	var player := AudioStreamPlayer.new()
	player.name = "Tone"
	player.bus = "SFX"
	player.stream = _generator
	add_child(player)
	player.play()
	_playback = player.get_stream_playback() as AudioStreamGeneratorPlayback
	print("G261_AUDIO_READY bus=", index, " effects=", AudioServer.get_bus_effect_count(index), " playback=", _playback != null)

func _process(_delta: float) -> void:
	if _playback == null:
		return
	var frames := _playback.get_frames_available()
	while frames > 0:
		_phase = fmod(_phase + TAU * TONE_HZ / _generator.mix_rate, TAU)
		var sample := sin(_phase) * 0.3
		_playback.push_frame(Vector2(sample, sample))
		frames -= 1
