extends RefCounted


func write_godot() -> String:
	var file := FileAccess.open("res://g167_out/godot.txt", FileAccess.WRITE)
	if file == null:
		return "open_failed"
	file.store_string("godot-ok")
	file.close()
	return "godot-ok"
