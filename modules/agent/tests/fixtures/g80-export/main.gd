extends Node

func _ready() -> void:
	var marker := FileAccess.open("user://export_ok.txt", FileAccess.WRITE)
	if marker != null:
		marker.store_string("EXPORTED_GAME_OK")
		marker.close()
	print("EXPORTED_GAME_OK")
	get_tree().quit()
