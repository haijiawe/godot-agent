extends Node

func _ready() -> void:
	print("G81_GAME_READY")
	var marker := FileAccess.open("user://g81_agent_game.txt", FileAccess.WRITE)
	if marker != null:
		marker.store_string("G81_GAME_READY")
		marker.close()
