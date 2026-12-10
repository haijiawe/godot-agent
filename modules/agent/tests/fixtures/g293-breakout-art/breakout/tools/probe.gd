extends RefCounted
## 临时探针：打印 AgentHost 单例的方法签名，用来确认 register_command 的参数

func probe() -> Array:
	if not Engine.has_singleton("AgentHost"):
		return ["NO_SINGLETON"]
	var host: Object = Engine.get_singleton("AgentHost")
	var out: Array = []
	for m in host.get_method_list():
		var args: Array = []
		for a in m.get("args", []):
			args.append("%s:%s" % [a.get("name", ""), a.get("type", 0)])
		out.append("%s(%s)" % [m.get("name", ""), ", ".join(args)])
	return out
