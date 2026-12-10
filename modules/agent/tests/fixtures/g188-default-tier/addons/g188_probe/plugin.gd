@tool
extends EditorPlugin

func _enter_tree() -> void:
	_run.call_deferred()

func _run() -> void:
	for i in range(20):
		await get_tree().process_frame
	var host = Engine.get_singleton("AgentHost")
	if host == null:
		print("G188_FAIL=host_missing")
		get_tree().quit(2)
		return
	var snapshot: Dictionary = host.get_snapshot()
	var tier := String(snapshot.get("tier", ""))
	var tools: Array = snapshot.get("tools", [])
	print("G188_TIER=" + tier)
	print("G188_TOOLS=" + str(tools.size()))
	print("G188_CAPABILITIES=" + str(Array(snapshot.get("capability_names", [])).size()))
	print("G188_RESULT=PASS")
	get_tree().quit(0)
