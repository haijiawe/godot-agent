@tool
extends EditorPlugin


func _enter_tree() -> void:
	DirAccess.make_dir_recursive_absolute("user://logs")
	var file := FileAccess.open("user://logs/godot.log", FileAccess.WRITE)
	if file == null:
		printerr("G19_FILE_OPEN_FAILED")
		return
	file.store_string("G19_FILE_ALPHA first line\n")
	file.store_string("\u001b[31mG19_FILE_RED colored line\u001b[0m\n")
	file.store_string("G19_FILE_CRLF windows line\r\n")
	file.store_string("G19_FILE_BETA last line\n")
	file.close()
	print("G19_FILE_FIXTURE_READY")
