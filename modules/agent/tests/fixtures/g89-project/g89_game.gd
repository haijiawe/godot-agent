extends Node3D

var commands_registered := false


func _ready() -> void:
	var host = Engine.get_singleton("AgentHost")
	if host != null:
		commands_registered = host.register_command(
			"g89_state",
			{"args": {}},
			Callable(self, "_state")
		)
	_build_animation()
	_build_audio()
	_build_animation_tree()
	print("G89_GAME_READY commands=", commands_registered)


func _build_animation() -> void:
	var player := AnimationPlayer.new()
	player.name = "Anim"
	var idle := Animation.new()
	idle.length = 1.0
	var idle_track := idle.add_track(Animation.TYPE_VALUE)
	idle.track_set_path(idle_track, ^"Marker:position")
	idle.track_insert_key(idle_track, 0.0, Vector3.ZERO)
	var anim := Animation.new()
	anim.length = 2.0
	var track := anim.add_track(Animation.TYPE_VALUE)
	anim.track_set_path(track, ^"Marker:position")
	anim.track_insert_key(track, 0.0, Vector3.ZERO)
	anim.track_insert_key(track, 2.0, Vector3(4, 0, 0))
	var library := AnimationLibrary.new()
	library.add_animation("Idle", idle)
	library.add_animation("Move", anim)
	player.add_animation_library("", library)
	add_child(player)


func _build_animation_tree() -> void:
	var machine := AnimationNodeStateMachine.new()
	var idle_node := AnimationNodeAnimation.new()
	idle_node.animation = "Idle"
	machine.add_node("Idle", idle_node, Vector2(-160, 0))
	var move_node := AnimationNodeAnimation.new()
	move_node.animation = "Move"
	machine.add_node("Move", move_node, Vector2(160, 0))
	var forward := AnimationNodeStateMachineTransition.new()
	forward.xfade_time = 0.1
	machine.add_transition("Idle", "Move", forward)
	var backward := AnimationNodeStateMachineTransition.new()
	backward.xfade_time = 0.1
	machine.add_transition("Move", "Idle", backward)

	var tree := AnimationTree.new()
	tree.name = "Tree"
	tree.tree_root = machine
	add_child(tree)
	tree.anim_player = NodePath("../Anim")
	tree.active = true

	var blend_tree := AnimationNodeBlendTree.new()
	var idle_leaf := AnimationNodeAnimation.new()
	idle_leaf.animation = "Idle"
	var move_leaf := AnimationNodeAnimation.new()
	move_leaf.animation = "Move"
	var blend := AnimationNodeBlend2.new()
	blend_tree.add_node("Idle", idle_leaf, Vector2(-160, 0))
	blend_tree.add_node("Move", move_leaf, Vector2(-160, 120))
	blend_tree.add_node("Blend2", blend, Vector2(160, 60))
	blend_tree.connect_node("Blend2", 0, "Idle")
	blend_tree.connect_node("Blend2", 1, "Move")

	var params_tree := AnimationTree.new()
	params_tree.name = "ParamTree"
	params_tree.tree_root = blend_tree
	add_child(params_tree)
	params_tree.anim_player = NodePath("../Anim")
	params_tree.active = true


func _build_audio() -> void:
	var player := AudioStreamPlayer.new()
	player.name = "Audio"
	var generator := AudioStreamGenerator.new()
	generator.mix_rate = 22050.0
	generator.buffer_length = 0.1
	player.stream = generator
	add_child(player)


func _state(_args: Dictionary) -> Dictionary:
	var playback = $Tree.get("parameters/playback")
	var current := ""
	if playback != null:
		current = String(playback.get_current_node())
	return {
		"marker": String($Marker.position),
		"anim": String($Anim.current_animation),
		"playing": $Anim.is_playing(),
		"audio_playing": $Audio.is_playing(),
		"tree_active": $Tree.active,
		"tree_current": current,
		"blend": float($ParamTree.get("parameters/Blend2/blend_amount")),
	}
