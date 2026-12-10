extends RefCounted
## 工具脚本：查询 AgentHost 暴露的方法签名（仅编辑器内排查用）


func run() -> String:
	if not ClassDB.class_exists("AgentHost"):
		return "AgentHost class missing"
	var out: Array[String] = []
	for m in ClassDB.class_get_method_list("AgentHost", true):
		var name: String = m.get("name", "")
		if name.contains("command") or name.contains("register"):
			var args: Array[String] = []
			for a in m.get("args", []):
				args.append("%s:%s" % [a.get("name", ""), a.get("type", 0)])
			out.append("%s(%s) -> %s" % [name, ", ".join(args), str(m.get("return", {}).get("type", 0))])
	return "\n".join(out)
