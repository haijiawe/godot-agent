extends RefCounted
## 工具脚本：回读文件内容摘要（行数、字符数、指定行区间），用于核对写入完整性。


func run(path: String, start_line: int, end_line: int) -> String:
	var f: FileAccess = FileAccess.open(path, FileAccess.READ)
	if f == null:
		return "MISSING %s" % path
	var txt: String = f.get_as_text()
	f.close()
	var lines: PackedStringArray = txt.split("\n")
	var out: Array[String] = []
	out.append("path=%s chars=%d lines=%d" % [path, txt.length(), lines.size()])
	var a: int = maxi(start_line, 1)
	var b: int = mini(end_line, lines.size())
	for i in range(a, b + 1):
		out.append("%03d| %s" % [i, lines[i - 1]])
	return "\n".join(out)
