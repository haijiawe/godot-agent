extends RefCounted
## 工具脚本：探查 AgentHost 的 register_command / list_commands 行为（仅编辑器内排查）


func _probe(args: Dictionary) -> Dictionary:
	return {"ok": true, "echo": args}


func run() -> String:
	var out: Array[String] = []
	out.append("has_singleton=%s" % Engine.has_singleton("AgentHost"))
	if not Engine.has_singleton("AgentHost"):
		return "\n".join(out)
	var host: Object = Engine.get_singleton("AgentHost")

	var r1: Variant = host.call("register_command", StringName("probe_a"), {}, Callable(self, "_probe"))
	out.append("register {} -> %s" % str(r1))

	var r2: Variant = host.call("register_command", StringName("probe_b"), {"description": "probe", "args": []}, Callable(self, "_probe"))
	out.append("register desc/args -> %s" % str(r2))

	var listed: Variant = host.call("list_commands")
	out.append("list_commands type=%s" % typeof(listed))
	var text: String = JSON.stringify(listed)
	if text.length() > 1200:
		text = text.substr(0, 1200)
	out.append("list=" + text)
	return "\n".join(out)
