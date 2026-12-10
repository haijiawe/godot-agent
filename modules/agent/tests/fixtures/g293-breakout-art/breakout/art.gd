class_name BreakoutArt
extends RefCounted
## 统一的美术资源访问入口（带缓存，避免每帧 load）

const DIR := "res://breakout/art/"

const BRICK_FILES: Array[String] = [
	"brick_cyan.png",
	"brick_teal.png",
	"brick_violet.png",
	"brick_pink.png",
]

static var _tex_cache: Dictionary = {}
static var _font_cache: Dictionary = {}


static func tex(file_name: String) -> Texture2D:
	if _tex_cache.has(file_name):
		return _tex_cache[file_name]
	var path := DIR + file_name
	var res: Texture2D = null
	if ResourceLoader.exists(path):
		res = load(path) as Texture2D
	_tex_cache[file_name] = res
	return res


static func brick_tex(row: int) -> Texture2D:
	return tex(BRICK_FILES[clampi(row, 0, BRICK_FILES.size() - 1)])


static func fonts() -> Font:
	if _font_cache.has("ui"):
		return _font_cache["ui"]
	var path := DIR + "ui_font.tres"
	var res: Font = null
	if ResourceLoader.exists(path):
		res = load(path) as Font
	_font_cache["ui"] = res
	return res
