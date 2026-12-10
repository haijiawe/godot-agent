extends SceneTree

# Headless smoke test for the generated text RPG: exercise inventory, torch,
# observation, combat, victory/defeat/retreat and restart without a window.

var failures: Array = []


func _initialize() -> void:
	call_deferred("_run")


func _check(name: String, condition: bool, detail: Variant = {}) -> void:
	if condition:
		print("SMOKE=PASS ", name)
	else:
		failures.append(name)
		print("SMOKE=FAIL ", name, " ", JSON.stringify(detail))


func _run() -> void:
	var packed := load("res://text_rpg/main.tscn") as PackedScene
	_check("scene_load", packed != null)
	if packed == null:
		quit(2)
		return
	var main = packed.instantiate()
	root.add_child(main)
	await process_frame
	_check("root_name", String(main.name) == "Main")
	_check("story_ready", main.get_node("Story") != null)
	_check("prologue_buttons", main.btn_a.visible and main.btn_a.text == "1. 进入雾港")

	main._show_bag()
	_check("bag_visible", main.btn_a.text.find("面包") >= 0)
	main._read_letter()
	_check("letter_will", main.will == 4)
	main._eat_bread()
	_check("bread_hp", main.hp == 20)
	main._return_from_bag()
	_check("back_to_prologue", main.game_state == "prologue")

	main._light_torch()
	_check("torch_lit", main.torch_lit)
	_check("torch_state", main.game_state == "lit")
	main._observe_shadow()
	_check("observe_will", main.will == 5)
	main._enter_port_lit()
	_check("combat_state", main.game_state == "combat")
	main._combat_attack()
	main._combat_attack()
	main._combat_attack()
	_check("victory_state", main.game_state == "victory")
	_check("victory_silver", main.silver == 5)
	main._start_game()
	_check("restart", main.game_state == "prologue")

	main._start_encounter(false)
	main._combat_retreat()
	_check("retreat_state", main.game_state == "retreat")

	main._start_encounter(false)
	main.hp = 1
	main._combat_block()
	_check("defeat_state", main.game_state == "defeat")

	main.queue_free()
	await process_frame
	print("SMOKE_FAILURES=", failures.size())
	quit(0 if failures.is_empty() else 2)
