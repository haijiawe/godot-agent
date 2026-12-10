@tool
extends EditorPlugin


func _enter_tree() -> void:
	print("G18_INFO_MARKER")
	push_warning("G18_WARNING_MARKER")
	printerr("G18_ERROR_MARKER")
