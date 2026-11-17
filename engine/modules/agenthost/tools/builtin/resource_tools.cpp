#include "tools/builtin/register_builtin_tools.h"

#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/core_bind.h"
#include "core/io/config_file.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/image.h"
#include "core/io/resource_loader.h"
#include "core/io/resource_uid.h"
#include "core/object/object.h"
#include "core/os/os.h"
#include "core/string/ustring.h"
#include "core/templates/hash_set.h"
#include "core/templates/local_vector.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"

#include "dispatch/tool_registry.h"
#include "event/task_queue.h"
#include "protocol/errors.h"

#include "main/performance.h"

#include "scene/main/scene_tree.h"
#include "scene/main/viewport.h"
// get_root() 返回 Window*，而 scene_tree.h 里 Window 只有前向声明；
// 当成 Viewport* 用需要完整类型，否则 MSVC 报 C2440。
#include "scene/main/window.h"

#include "servers/rendering/rendering_server.h"

#ifdef RD_ENABLED
#include "servers/rendering/rendering_device.h"
#endif

#ifdef TOOLS_ENABLED
#include "core/io/resource_importer.h"
#include "editor/editor_interface.h"
#include "editor/file_system/editor_file_system.h"
#endif

namespace agenthost {

namespace {

// ---------------------------------------------------------------------------
// 硬上限
//
// 这些数字的共同理由是同一个：工具在主线程上跑，而 agent 一次可能对着一棵
// 20 万节点的工程目录按 recursive=true 全量扫。任何"遍历"都必须有界，否则
// 一条请求就能把编辑器的帧率按到地板上（docs/08 §4）。
// ---------------------------------------------------------------------------

// 列目录时最多访问多少个文件条目。超过就置 truncated 并停下。
constexpr int kMaxListVisited = 20000;
// 列目录时最多递归多少层。spec 没有 depth 参数，所以这是实现侧的护栏：
// 真正的工程目录很少有超过 8 层的资源树，超过基本意味着有自引用。
constexpr int kMaxListDepth = 8;
// 最多访问多少个子目录（深度与条目数之外再加一道，防止"一万个空目录"）。
constexpr int kMaxListDirs = 512;
// fs.write 单次最大写入字节数。上限不是随便定的：JSON 帧上限 8MB
// （rpc::kMaxFrameBytes），content 原文进 JSON 还要转义，留一半余量。
constexpr int64_t kMaxWriteBytes = 4 * 1024 * 1024;
// resource.reimport 一次最多提交多少路径。
constexpr int kMaxReimportPaths = 256;
// fs.read 读**二进制**时的硬上限。数值与 kMaxWriteBytes 相同（4 MiB）但理由不同：
// 这里卡的是 base64 膨胀 4/3 之后还要装进 8 MiB 的协议帧。
// 关键点是"二进制绝不能截断"——截断的二进制等于损坏，返回它比返回错误更糟。
constexpr int64_t kMaxBinaryReadBytes = 4 * 1024 * 1024;
// 判定"文本还是二进制"时最多看文件头多少字节。
// 为什么不跟 max_bytes 走：max_bytes 是调用方给的读取预算，可能是 1；
// 用 1 个字节判断编码必然误判（半个汉字、PNG 魔数的前几个字节都看着像 ASCII）。
constexpr int64_t kBinaryProbeBytes = 4096;
// 截图 base64 之外还要留给 JSON 信封（方法名、id、其它字段）的余量。
constexpr int64_t kScreenshotEnvelopeReserve = 8192;
// base64 会膨胀 4/3，最终一帧里 base64 字符串的长度上限就是这个值。
constexpr int64_t kMaxBase64Chars = int64_t(rpc::kMaxFrameBytes) - kScreenshotEnvelopeReserve;

// 自己实现 base64，而不是用 Marshalls 单例。
//
// 理由不是"重复造轮子"，而是两点具体收益：
//   1. 少一个全局单例依赖：Marshalls 是 Object 单例，在极早期/导出包里
//      取不到时会让截图工具整条失败，而这个编码是纯函数，不该有这种失败模式；
//   2. 可以在 test 里直接比对照表，不必起引擎。
// 代价是 30 行代码，且必须自己保证正确性——下面每 3 字节出 4 字符，
// 末组按 RFC 4648 用 '=' 补齐。
// 先把 ASCII 码点攒进字节缓冲，最后一次性转成 String。
// 不逐字符 out += ... 的理由：那是 O(n) 次 String 追加，1MB 的图会变成
// 百万次堆操作；这里只有一次分配 + 一次 utf8 转换。
String _base64_encode(const Vector<uint8_t> &p_data) {
	static const char tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	const int64_t len = p_data.size();
	if (len <= 0) {
		return String();
	}
	Vector<uint8_t> ascii;
	// 4/3 膨胀后的长度一定塞得进 int（真正进到这里的数据受帧上限约束）。
	ascii.resize(int(((len + 2) / 3) * 4));
	const uint8_t *src = p_data.ptr();
	uint8_t *dst = ascii.ptrw();
	int64_t i = 0;
	int64_t o = 0;
	while (i + 3 <= len) {
		const uint32_t n = (uint32_t(src[i]) << 16) | (uint32_t(src[i + 1]) << 8) | uint32_t(src[i + 2]);
		dst[o++] = uint8_t(tbl[(n >> 18) & 0x3F]);
		dst[o++] = uint8_t(tbl[(n >> 12) & 0x3F]);
		dst[o++] = uint8_t(tbl[(n >> 6) & 0x3F]);
		dst[o++] = uint8_t(tbl[n & 0x3F]);
		i += 3;
	}
	const int64_t rem = len - i;
	if (rem == 1) {
		const uint32_t n = uint32_t(src[i]) << 16;
		dst[o++] = uint8_t(tbl[(n >> 18) & 0x3F]);
		dst[o++] = uint8_t(tbl[(n >> 12) & 0x3F]);
		dst[o++] = uint8_t('=');
		dst[o++] = uint8_t('=');
	} else if (rem == 2) {
		const uint32_t n = (uint32_t(src[i]) << 16) | (uint32_t(src[i + 1]) << 8);
		dst[o++] = uint8_t(tbl[(n >> 18) & 0x3F]);
		dst[o++] = uint8_t(tbl[(n >> 12) & 0x3F]);
		dst[o++] = uint8_t(tbl[(n >> 6) & 0x3F]);
		dst[o++] = uint8_t('=');
	}
	return String::utf8(reinterpret_cast<const char *>(ascii.ptr()), int(ascii.size()));
}

// 严格 UTF-8 校验（按 RFC 3629 的完整规则）：拒绝过长编码（overlong）、
// UTF-16 代理区码点、超过 U+10FFFF 的码点，以及所有孤立的续字节。
//
// 为什么不用 String::utf8() 当判据：它遇到非法序列会**静默替换**成 U+FFFD
// 而不报错，于是"任何字节流都能被当成文本读出来"。拿它做二进制检测，
// PNG 会变成一串看似正常的乱码交给 agent，后者会基于幻觉继续推理。
//
// p_allow_trailing_incomplete：样本在文件中间被切开时，末尾可能正好落在
// 一个多字节字符的中段。那是"切的位置"而不是"坏数据"，必须容忍，
// 否则 max_bytes 取到 262144 这种非字符边界时，纯文本会被误判成二进制。
bool _is_valid_utf8(const uint8_t *p_data, int p_len, bool p_allow_trailing_incomplete) {
	int i = 0;
	while (i < p_len) {
		const uint8_t b = p_data[i];
		if (b < 0x80) {
			// ASCII 快路径。
			i++;
			continue;
		}
		int extra = 0;
		uint32_t cp = 0;
		uint32_t min_cp = 0;
		if ((b & 0xE0) == 0xC0) {
			extra = 1;
			cp = uint32_t(b & 0x1F);
			min_cp = 0x80;
		} else if ((b & 0xF0) == 0xE0) {
			extra = 2;
			cp = uint32_t(b & 0x0F);
			min_cp = 0x800;
		} else if ((b & 0xF8) == 0xF0) {
			extra = 3;
			cp = uint32_t(b & 0x07);
			min_cp = 0x10000;
		} else {
			// 0x80..0xBF：孤立的续字节；0xF8..0xFF：RFC 3629 已废弃的 5/6 字节序列。
			return false;
		}
		if (i + extra >= p_len) {
			// 末尾不完整。被预算切开时正常，否则就是坏数据。
			return p_allow_trailing_incomplete;
		}
		for (int k = 1; k <= extra; k++) {
			const uint8_t c = p_data[i + k];
			if ((c & 0xC0) != 0x80) {
				return false;
			}
			cp = (cp << 6) | uint32_t(c & 0x3F);
		}
		// 过长编码：例如 0xC0 0x80 表示 U+0000，必须拒绝。
		if (cp < min_cp || cp > 0x10FFFF) {
			return false;
		}
		if (cp >= 0xD800 && cp <= 0xDFFF) {
			return false;
		}
		i += extra + 1;
	}
	return true;
}

// 文件头样本看起来像二进制吗？判据两条：含 NUL 字节，或者不是合法 UTF-8。
//
// NUL 单独判的理由：在合法 UTF-8 里 NUL 只能是 U+0000，而二进制格式里它极常见
// （PNG 的 IHDR 长度、PE 的对齐填充、任何压缩流）。"编辑器能打开带 NUL 的文件"
// 不等于"它该被当文本返回"——agent 拿到一串看不见的 U+0000 只会浪费 token。
bool _looks_binary(const Vector<uint8_t> &p_probe, bool p_may_be_cut) {
	if (p_probe.is_empty()) {
		return false;
	}
	for (int i = 0; i < p_probe.size(); i++) {
		if (p_probe[i] == 0) {
			return true;
		}
	}
	return !_is_valid_utf8(p_probe.ptr(), int(p_probe.size()), p_may_be_cut);
}

// 截图缩小到小于这个宽度还不达标就放弃（再小也没有视觉价值了）。
constexpr int kScreenshotMinWidth = 64;

// ---------------------------------------------------------------------------
// 路径沙箱
//
// agent 给的路径**必须**被收敛到一个已知根目录之内。这里的威胁模型不是
// "agent 恶意"——而是"agent 幻觉出一个路径"。它会把系统根目录、任意盘符路径、
// ../../ 之类的东西当真，然后我们拿它去开文件。所以拒绝要发生在开文件之前，
// 且拒绝理由要能让人看懂（agent 会读到这条消息并据此改）。
//
// 两层检查，故意冗余：
//   1. 语法层：只认 res:// 与 user://；剥掉前缀后不许有盘符、不许有 ..
//      （用 simplify_path 折叠 a/../b 这类伪装）；
//   2. 落地层：globalize_path 之后再比对绝对路径前缀。第 1 层但凡因为
//      Godot 的路径处理有意外而漏了，第 2 层还能兜住。
// ---------------------------------------------------------------------------

struct ResolvedPath {
	// 回给 agent 看的规范化形式，例如 "res://art/player.png"。
	// 一定回这个而不是绝对路径：绝对路径是本机事实，不该进协议。
	String localized;
	// 磁盘上的绝对路径，只在本进程内用来开文件。
	String absolute;
	bool is_user = false;
};

// 把路径规整成"可比较的绝对形式"：统一分隔符、去尾斜杠、转小写。
// Windows 文件系统大小写不敏感，不做小写化的话 res://Art 与 res://art
// 会被判成两个不同的根，前缀检查就会误拒。
String _canonical_for_compare(const String &p_path) {
	String s = p_path.replace("\\", "/");
	while (s.length() > 1 && s.ends_with("/")) {
		s = s.substr(0, s.length() - 1);
	}
	return s.to_lower();
}

bool _resolve_path(const String &p_input, bool p_allow_user, ResolvedPath &r_out, String &r_reason) {
	const String input = p_input.strip_edges();
	if (input.is_empty()) {
		r_reason = String::utf8("path 不能为空");
		return false;
	}

	// 前缀判断走小写副本，但切分用原文的长度：String::substr 的索引是按字符算的，
	// 而 ASCII 前缀的小写化不改变长度。
	const String lower = input.to_lower();
	String root_scheme;
	String relative;
	bool is_user = false;

	if (lower.begins_with("res://")) {
		root_scheme = "res://";
		relative = input.substr(6);
	} else if (lower.begins_with("user://")) {
		if (!p_allow_user) {
			r_reason = String::utf8("这个工具只接受 res:// 路径（写用户数据请用 fs.* 工具）");
			return false;
		}
		root_scheme = "user://";
		relative = input.substr(7);
		is_user = true;
	} else {
		// 绝对路径与裸相对路径一律拒绝。理由：裸相对路径的基准是"当前工作目录"，
		// 而引擎的工作目录在编辑器里、导出包里、我们的测试里各不相同——
		// 允许它等于允许 agent 在三种环境下改到三个不同的文件。
		r_reason = String::utf8("只接受 res:// 或 user:// 开头的路径；绝对路径与相对路径都不接受");
		return false;
	}

	// 反斜杠先统一：否则 "a\..\..\etc" 在 simplify_path 眼里只是一个长文件名。
	relative = relative.replace("\\", "/");

	// 盘符 / URI 逃逸。"协议前缀 + 盘符"与"协议前缀 + 嵌套 URI"都属于
	// 同一类攻击：在 res:// 里再写一次绝对路径。
	if (relative.contains(":")) {
		r_reason = String::utf8("路径里不允许出现冒号（疑似盘符或 URI）");
		return false;
	}

	// simplify_path 把 "a/../b" 折成 "b"、把 "//" 折成一个，这样 "res://a/../../x"
	// 折叠后必然以 ".." 开头，一次检查就能拦住所有层级混用。
	String simplified = relative.simplify_path();

	if (simplified == ".." || simplified.begins_with("../")) {
		r_reason = String::utf8("路径逃出根目录（含 ..）");
		return false;
	}
	if (simplified.begins_with("/")) {
		// "res:///absolute" 这类：前缀之后多了一个斜杠，等价于写了绝对路径。
		simplified = simplified.substr(1);
	}
	if (simplified == ".") {
		simplified = "";
	}
	// 折叠之后又冒出 scheme，说明 simplify_path 把前缀吃进了正文。
	if (simplified.to_lower().contains("://")) {
		r_reason = String::utf8("路径不合法（含嵌套的协议前缀）");
		return false;
	}

	const String localized = root_scheme + simplified;
	const String absolute = ProjectSettings::get_singleton()->globalize_path(localized);

	if (absolute.is_empty()) {
		r_reason = String::utf8("无法把路径映射到磁盘（项目还没打开？）");
		return false;
	}

	// 第二层：落地后必须仍在根目录之内。
	const String root_abs = is_user
			? OS::get_singleton()->get_user_data_dir()
			: ProjectSettings::get_singleton()->globalize_path("res://");
	const String root_cmp = _canonical_for_compare(root_abs);
	const String abs_cmp = _canonical_for_compare(absolute);
	// 用 root_cmp + "/" 比较，避免"工程 A"被"工程 AB"前缀命中。
	if (abs_cmp != root_cmp && !abs_cmp.begins_with(root_cmp + "/")) {
		r_reason = String::utf8("路径落在项目目录之外");
		return false;
	}

	r_out.localized = localized;
	r_out.absolute = absolute;
	r_out.is_user = is_user;
	return true;
}

// 统一的"路径解析失败 → 错误结果"。
ToolOutcome _path_failure(const String &p_input, const String &p_reason) {
	Dictionary data;
	data["path"] = p_input;
	data["reason"] = p_reason;
	return ToolOutcome::failure(rpc::ErrorCode::PathDenied, p_reason, data);
}

// ---------------------------------------------------------------------------
// 文件元信息小工具
// ---------------------------------------------------------------------------

int64_t _file_size_bytes(const String &p_absolute) {
	Ref<FileAccess> f = FileAccess::open(p_absolute, FileAccess::READ);
	if (f.is_null()) {
		return -1;
	}
	return int64_t(f->get_length());
}

// 有没有 .import 侧车文件 = 这个资源是否被导入过。
//
// 为什么不用 EditorFileSystem 查：那个类只在编辑器构建里存在，而这个工具
// 在 template 构建里也要能回答"它导入过没有"。侧车文件是同一事实的磁盘形态，
// 两种构建里都能直接看，而且不依赖编辑器是否已经扫完文件系统。
bool _has_import_sidecar(const String &p_absolute) {
	return FileAccess::exists(p_absolute + ".import");
}

// .import 侧车文件里的导入设置。读不到就给空字典，不报错：
// "没有导入设置"对未导入的资源来说是正常状态，不是错误。
Dictionary _read_import_settings(const String &p_absolute) {
	Dictionary out;
	if (!_has_import_sidecar(p_absolute)) {
		return out;
	}
	Ref<ConfigFile> cfg;
	cfg.instantiate();
	if (cfg->load(p_absolute + ".import") != OK) {
		return out;
	}
	for (const String &section : { String("remap"), String("params"), String("deps") }) {
		if (!cfg->has_section(section)) {
			continue;
		}
		Dictionary part;
		for (const String &key : cfg->get_section_keys(section)) {
			part[key] = cfg->get_value(section, key);
		}
		out[section] = part;
	}
	return out;
}

// 资源类型。对 .tscn/.gd/.png 这类走 ResourceLoader 的类型识别；
// 对 .txt 之类 ResourceLoader 认不出的文件返回空字符串（不是错误）。
String _resource_type_of(const String &p_localized) {
	if (!ResourceLoader::exists(p_localized)) {
		return String();
	}
	return ResourceLoader::get_resource_type(p_localized);
}

// ---------------------------------------------------------------------------
// AgentHost 的统计
//
// 为什么不 #include "runtime/agent_runtime.h"：runtime/ 是 layer 4，
// tools/builtin/ 是 layer 3，只能 3 → 2。为了拿一段统计数字把依赖方向
// 反过来，会让整个分层失去意义（check-layout.py 也会报）。
//
// 换成运行时按名字取单例：拿不到就返回空字典。副作用是这个工具在
// "AgentHost 不存在"的宿主里也能用，只是 agent 段为空——这正是想要的。
// ---------------------------------------------------------------------------

Dictionary _agent_stats() {
	Dictionary out;
	Engine *engine = Engine::get_singleton();
	if (engine == nullptr) {
		return out;
	}
	Object *host = engine->get_singleton_object(StringName("AgentHost"));
	if (host == nullptr || !host->has_method(StringName("get_stats"))) {
		return out;
	}
	const Variant stats = host->call(StringName("get_stats"));
	if (stats.get_type() == Variant::DICTIONARY) {
		out = stats;
	}
	return out;
}

// ---------------------------------------------------------------------------
// resource.info
// ---------------------------------------------------------------------------

ToolOutcome _tool_resource_info(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	const String input = args["path"];

	ResolvedPath rp;
	String reason;
	if (!_resolve_path(input, false, rp, reason)) {
		return _path_failure(input, reason);
	}

	// 存在性先查。这里刻意**不**用 ResourceLoader::load()：
	// 加载一个 PackedScene 会实例化依赖、触发 _init、可能跑脚本，
	// 而"读元信息"是个纯查询，不该有副作用。
	const int64_t size = _file_size_bytes(rp.absolute);
	if (size < 0) {
		Dictionary data;
		data["path"] = rp.localized;
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("文件不存在：%s"), rp.localized), data);
	}

	const bool imported = _has_import_sidecar(rp.absolute);
	const String type = _resource_type_of(rp.localized);

	// uid 只有导入过的资源才有。ResourceUID 是全局表，空注册表在极早期
	// （编辑器刚起、还没扫描完）可能拿不到单例，所以做了空指针判断。
	String uid_text;
	const ResourceUID::ID uid = imported ? ResourceLoader::get_resource_uid(rp.localized) : ResourceUID::INVALID_ID;
	if (uid != ResourceUID::INVALID_ID && ResourceUID::get_singleton() != nullptr) {
		uid_text = ResourceUID::get_singleton()->id_to_text(uid);
	}

	const bool want_deps = args.has("dependencies") ? bool(args["dependencies"]) : false;
	Array deps;
	if (want_deps) {
		// get_dependencies 要求资源已被识别；对未导入的原始文件它会打错误日志，
		// 所以先判 imported。空数组比一条误导性的引擎 ERROR 更诚实。
		if (imported) {
			List<String> list;
			ResourceLoader::get_dependencies(rp.localized, &list, false);
			for (const String &dep : list) {
				deps.push_back(dep);
			}
		}
	}

	Dictionary result;
	result["type"] = type;
	result["path"] = rp.localized;
	result["size_bytes"] = size;
	result["imported"] = imported;
	result["uid"] = uid_text;
	result["dependencies"] = deps;
	result["import_settings"] = _read_import_settings(rp.absolute);
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// resource.list
// ---------------------------------------------------------------------------

struct ListState {
	Array entries;
	int visited = 0;
	int dirs = 0;
	int matched = 0;
	bool truncated = false;
};

void _scan_dir(const String &p_dir_abs, const String &p_dir_res, int p_depth,
		bool p_recursive, const String &p_type_filter, int p_limit, ListState &r_state) {
	if (r_state.truncated) {
		return;
	}
	if (p_depth > kMaxListDepth || r_state.dirs >= kMaxListDirs) {
		r_state.truncated = true;
		return;
	}

	Error open_error = OK;
	Ref<DirAccess> da = DirAccess::open(p_dir_abs, &open_error);
	if (da.is_null()) {
		return;
	}
	r_state.dirs++;

	// get_files() 返回的是"当前目录下的名字"，不是完整路径。拼路径时
	// 一律用 path_join：Windows 上它会用本机分隔符，而 res:// 形式必须用正斜杠。
	for (const String &name : da->get_files()) {
		if (r_state.truncated) {
			return;
		}
		// .import / .uid 是引擎自己生成的元数据，不是资源。
		// 列出来只会让 agent 以为它们是可读的资源文件。
		if (name.ends_with(".import") || name.ends_with(".uid")) {
			continue;
		}

		r_state.visited++;
		if (r_state.visited > kMaxListVisited) {
			r_state.truncated = true;
			return;
		}

		const String abs = p_dir_abs.path_join(name);
		const String res = p_dir_res.path_join(name);
		const String type = _resource_type_of(res);

		if (!p_type_filter.is_empty() && type != p_type_filter) {
			continue;
		}

		r_state.matched++;
		if (r_state.entries.size() >= p_limit) {
			// 继续数 matched 而不是立刻返回：只有知道"还有更多"才能置 truncated。
			// 但也不再往深处走，避免为了数数把整棵树扫完。
			r_state.truncated = true;
			return;
		}

		Dictionary entry;
		entry["path"] = res;
		entry["type"] = type;
		entry["size_bytes"] = _file_size_bytes(abs);
		entry["imported"] = _has_import_sidecar(abs);
		r_state.entries.push_back(entry);
	}

	if (!p_recursive) {
		return;
	}

	for (const String &name : da->get_directories()) {
		if (r_state.truncated) {
			return;
		}
		// .godot 是引擎的缓存目录，不包含用户资源；递归进去纯属浪费预算。
		if (name == ".godot") {
			continue;
		}
		_scan_dir(p_dir_abs.path_join(name), p_dir_res.path_join(name), p_depth + 1,
				true, p_type_filter, p_limit, r_state);
	}
}

ToolOutcome _tool_resource_list(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	const String input = args.has("path") ? String(args["path"]) : String("res://");

	ResolvedPath rp;
	String reason;
	if (!_resolve_path(input, false, rp, reason)) {
		return _path_failure(input, reason);
	}

	Error dir_error = OK;
	Ref<DirAccess> probe = DirAccess::open(rp.absolute, &dir_error);
	if (probe.is_null()) {
		Dictionary data;
		data["path"] = rp.localized;
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("目录不存在：%s"), rp.localized), data);
	}

	const String type_filter = args.has("type") ? String(args["type"]) : String();
	const bool recursive = args.has("recursive") ? bool(args["recursive"]) : false;
	const int limit = args.has("limit") ? int(args["limit"]) : 200;

	ListState state;
	_scan_dir(rp.absolute, rp.localized, 0, recursive, type_filter, limit, state);

	// limit 被 dispatch 夹取过也要算截断：agent 请求了 99999 而我们只可能给 5000，
	// 相对它的意图这就是截断（与 scene.tree.get 的判据保持一致）。
	Dictionary result;
	result["entries"] = state.entries;
	result["count"] = state.entries.size();
	result["truncated"] = state.truncated || p_ctx.args_clamped;
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// fs.read
// ---------------------------------------------------------------------------

ToolOutcome _tool_fs_read(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	const String input = args["path"];

	ResolvedPath rp;
	String reason;
	if (!_resolve_path(input, true, rp, reason)) {
		return _path_failure(input, reason);
	}

	Error open_error = OK;
	Ref<FileAccess> f = FileAccess::open(rp.absolute, FileAccess::READ, &open_error);
	if (f.is_null()) {
		Dictionary data;
		data["path"] = rp.localized;
		data["error"] = int(open_error);
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("读不到文件：%s"), rp.localized), data);
	}

	const int64_t total = int64_t(f->get_length());
	const int max_bytes = args.has("max_bytes") ? int(args["max_bytes"]) : 262144;

	// 第一步：判文本还是二进制。用固定的文件头样本，而不是"按 max_bytes 读到的那段"。
	// max_bytes 是调用方的预算，可能小到 1 字节；拿 1 个字节判编码必然误判。
	const int64_t probe_len = MIN(total, kBinaryProbeBytes);
	Vector<uint8_t> probe;
	if (probe_len > 0) {
		probe = f->get_buffer(probe_len);
	}
	// 样本被切开时允许末尾有不完整的多字节序列（见 _is_valid_utf8 的说明）。
	const bool binary = _looks_binary(probe, total > probe_len);

	if (binary) {
		// 二进制走 base64 完整返回。三条边界，顺序有讲究：
		//   1. 先卡 4 MiB 硬上限（受 base64 膨胀 + 8 MiB 帧约束），超了没救；
		//   2. 再卡调用方的 max_bytes 预算——二进制不能截断，所以只能让它提高预算；
		//   3. 最后才读全量。
		// 为什么 2 要报错而不是"偷偷读全量"：max_bytes 的语义就是上限，
		// 悄悄越过它会让 agent 以为自己控制住了返回体积。
		if (total > kMaxBinaryReadBytes) {
			Dictionary data;
			data["path"] = rp.localized;
			data["size_bytes"] = total;
			data["max_bytes"] = kMaxBinaryReadBytes;
			return ToolOutcome::failure(rpc::ErrorCode::QuotaExceeded,
					String::utf8("二进制文件超过 4 MiB 上限，无法完整返回（截断的二进制等于损坏）"), data);
		}
		if (total > int64_t(max_bytes)) {
			Dictionary data;
			data["path"] = rp.localized;
			data["size_bytes"] = total;
			data["max_bytes_param"] = int64_t(max_bytes);
			data["required_max_bytes"] = total;
			data["hint"] = String::utf8("二进制必须整体返回；把 max_bytes 提高到不小于 size_bytes 再试");
			return ToolOutcome::failure(rpc::ErrorCode::QuotaExceeded,
					vformat(String::utf8("二进制文件 %d 字节，超过本次 max_bytes=%d；请提高 max_bytes"),
							total, int64_t(max_bytes)),
					data);
		}

		f->seek(0);
		Vector<uint8_t> all;
		if (total > 0) {
			all = f->get_buffer(total);
		}
		f->close();
		if (int64_t(all.size()) != total) {
			// 读的时候文件被改小 / 读失败。不能把短的那段当完整数据发出去。
			Dictionary data;
			data["path"] = rp.localized;
			data["size_bytes"] = total;
			data["read_bytes"] = int64_t(all.size());
			return ToolOutcome::failure(rpc::ErrorCode::InternalError,
					String::utf8("读取过程中文件长度变化，未能完整读取"), data);
		}

		Dictionary result;
		result["content"] = _base64_encode(all);
		result["bytes"] = total;
		// 二进制永远不是"截断的成功"：要么完整，要么上面已经报错。
		result["truncated"] = false;
		result["encoding"] = String("base64");
		return ToolOutcome::success(result);
	}

	// 文本：按 max_bytes 截断是安全的（前 N 字节仍然可读），
	// 与二进制截断的后果完全不同，所以这里允许 truncated=true。
	int64_t to_read = total;
	if (int64_t(max_bytes) < to_read) {
		to_read = int64_t(max_bytes);
	}

	Vector<uint8_t> buffer;
	if (to_read > 0) {
		f->seek(0);
		buffer = f->get_buffer(to_read);
	}
	f->close();

	const bool truncated = total > int64_t(buffer.size());

	int64_t offset = 0;
	// UTF-8 BOM 剥掉：留着的话 agent 看到的第一个字符是不可见的 U+FEFF，
	// 它写回去时会变成双重 BOM。
	if (buffer.size() >= 3 && buffer[0] == 0xEF && buffer[1] == 0xBB && buffer[2] == 0xBF) {
		offset = 3;
	}

	String content;
	if (buffer.size() > offset) {
		content = String::utf8(reinterpret_cast<const char *>(buffer.ptr() + offset), int(buffer.size() - offset));
	}

	Dictionary result;
	result["content"] = content;
	result["bytes"] = int64_t(buffer.size());
	result["truncated"] = truncated;
	// 这里写 utf8 而不是 utf-8：与 encoding=base64 同一套取值风格，
	// 且 spec 的 returns 与假服务端都用这个拼法，避免客户端做两套比较。
	result["encoding"] = String("utf8");
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// fs.write
// ---------------------------------------------------------------------------

ToolOutcome _tool_fs_write(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	const String input = args["path"];
	const String content = args["content"];

	ResolvedPath rp;
	String reason;
	if (!_resolve_path(input, true, rp, reason)) {
		return _path_failure(input, reason);
	}

	const Vector<uint8_t> bytes = content.to_utf8_buffer();
	if (int64_t(bytes.size()) > kMaxWriteBytes) {
		Dictionary data;
		data["path"] = rp.localized;
		data["bytes"] = int64_t(bytes.size());
		data["max_bytes"] = kMaxWriteBytes;
		return ToolOutcome::failure(rpc::ErrorCode::QuotaExceeded,
				String::utf8("单次写入超过 4 MiB 上限（协议帧上限 8 MiB，还要留转义余量）"), data);
	}

	const bool existed = FileAccess::exists(rp.absolute);

	// 覆盖已有文件要用户签字。令牌由 dispatcher 签发并校验（docs/07 §6 确认门），
	// 工具这一侧只回答"这次要覆盖哪个文件"——回 -32012 时必须给出
	// data.confirm_request，否则 dispatcher 判工具实现错误（-32603）。
	//
	// dry_run 不拦：预演不落盘，拦住反而让 agent 没法先问风险。
	if (existed && !p_ctx.dry_run && !p_ctx.confirmed) {
		Dictionary data;
		data["path"] = rp.localized;
		data["existed"] = true;
		data["bytes"] = int64_t(bytes.size());
		data["confirm_request"] = vformat(String::utf8("覆盖已存在的文件 %s（原有内容会被整份替换，且这一步不进撤销栈）"),
				rp.localized);
		data["fix"] = String::utf8("确认要覆盖，就按协议把 data.confirm_token 原样放进下一次 tools.call 的 params.confirm（30 秒内有效，参数不能改）");
		return ToolOutcome::failure(rpc::ErrorCode::ConfirmationRequired,
				vformat(String::utf8("文件 %s 已存在，覆盖需要确认"), rp.localized), data);
	}

	if (p_ctx.dry_run) {
		// dry_run 的语义是"只回答会发生什么"，所以一个字节都不许落盘。
		Dictionary result;
		result["bytes_written"] = int64_t(0);
		result["would_write_bytes"] = int64_t(bytes.size());
		result["path"] = rp.localized;
		result["created"] = !existed;
		return ToolOutcome::success(result);
	}

	Error open_error = OK;
	Ref<FileAccess> f = FileAccess::open(rp.absolute, FileAccess::WRITE, &open_error);
	if (f.is_null()) {
		// 最常见的原因不是权限而是父目录不存在（FileAccess 只建文件不建目录）。
		Dictionary data;
		data["path"] = rp.localized;
		data["error"] = int(open_error);
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("无法写入 %s（父目录不存在或没有写权限）"), rp.localized), data);
	}
	f->store_buffer(bytes);
	f->close();

	Dictionary result;
	result["bytes_written"] = int64_t(bytes.size());
	result["path"] = rp.localized;
	result["created"] = !existed;
	return ToolOutcome::success(result);
}

// 异步导入每片多少个文件。选 8 的理由：单片耗时要在 2000us 的任务预算内，
// 而单文件导入在冷缓存下就可能上百微秒；8 个是"大多数文件类型能一片过完"的量级。
static const int kReimportChunkSize = 8;

// 全工程重导入一次最多处理多少个文件。默认值刻意比上限低很多：默认场景是
// "导入缓存看起来坏了，刷一遍"，而一口气把两万个文件全排上队会让编辑器在
// 接下来的几分钟里一直有后台负担。要全量就显式把 limit 抬上去。
static const int64_t kReimportAllDefaultLimit = 2000;
static const int64_t kReimportAllMaxLimit = 20000;

// 异步导入的任务状态。由 TaskQueue 负责释放（见 event/task_queue.h 的
// TaskUserFreeFn）——提交方在一次 tools.call 里就返回了，活不到任务结束。
struct _ReimportTaskState {
	Vector<String> paths;
	int reimported = 0;
};

#ifdef TOOLS_ENABLED
bool _reimport_step(void *p_user, int p_index, String &r_error) {
	_ReimportTaskState *state = static_cast<_ReimportTaskState *>(p_user);
	if (state == nullptr) {
		r_error = String::utf8("任务状态丢失");
		return false;
	}

	EditorFileSystem *efs = EditorFileSystem::get_singleton();
	if (efs == nullptr) {
		// 编辑器文件系统在退出/切工程期间会短暂消失。这只是"现在不行"，
		// 但任务里没有重试机制，所以按失败结束并说清楚原因。
		r_error = String::utf8("编辑器文件系统还没就绪（首帧扫描未完成，或正在切换工程）");
		return false;
	}

	const int begin = p_index * kReimportChunkSize;
	const int end = MIN(begin + kReimportChunkSize, int(state->paths.size()));
	PackedStringArray chunk;
	for (int i = begin; i < end; i++) {
		chunk.push_back(state->paths[i]);
	}
	efs->reimport_files(chunk);
	state->reimported += int(chunk.size());
	return end < state->paths.size();
}

void _reimport_state_free(void *p_user) {
	memdelete(static_cast<_ReimportTaskState *>(p_user));
}

// 把整棵资源树里"真的被导入过"的文件收集起来。
//
// 为什么要自己走树：EditorFileSystem 只提供按目录查询，没有"列出全部可导入
// 文件"的接口。
//
// 判据是"有没有导入器认这个文件"，用 ResourceFormatImporter::get_importer_by_file()。
// 不要用 get_file_import_is_valid()：那个字段对 TextFile/OtherFile 也返回 true
// （见 editor_file_system.cpp:1315 与 :1535 的
// `(type == "TextFile" || type == "OtherFile") ? true : ...`），于是 .tscn/.log/.gd
// 这些根本不需要导入的文件也会被算进来——实测一个空工程收集到的是
// `res://main.tscn` 和 `res://engine.log`，重导入它们毫无意义。
//
// 也不要用"旁边有没有 .import 文件"：那个旁文件只有**导入过一次之后**才存在，
// 于是刚写进工程的资源永远进不了这个列表（实测写一个 .svg 进去，等 10 秒也没有
// .import），而"新资源还没导入过"恰恰是最需要 reimport 的场景。
static void _collect_importable_recursive(EditorFileSystemDirectory *p_dir, Vector<String> &r_out, int p_max) {
	if (p_dir == nullptr || int(r_out.size()) >= p_max) {
		return;
	}
	const int files = p_dir->get_file_count();
	for (int i = 0; i < files; i++) {
		if (int(r_out.size()) >= p_max) {
			return;
		}
		const String path = p_dir->get_file_path(i);
		ResourceFormatImporter *importer = ResourceFormatImporter::get_singleton();
		if (importer == nullptr) {
			continue;
		}
		if (importer->get_importer_by_file(path).is_null()) {
			continue;
		}
		r_out.push_back(path);
	}
	const int dirs = p_dir->get_subdir_count();
	for (int i = 0; i < dirs; i++) {
		if (int(r_out.size()) >= p_max) {
			return;
		}
		_collect_importable_recursive(p_dir->get_subdir(i), r_out, p_max);
	}
}
#endif // TOOLS_ENABLED

// ---------------------------------------------------------------------------
// resource.reimport
// ---------------------------------------------------------------------------

ToolOutcome _tool_resource_reimport(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	const Array paths = args["paths"];

	if (paths.is_empty()) {
		Dictionary data;
		data["param"] = "paths";
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("paths 不能是空数组"), data);
	}
	if (paths.size() > kMaxReimportPaths) {
		Dictionary data;
		data["count"] = paths.size();
		data["max"] = kMaxReimportPaths;
		return ToolOutcome::failure(rpc::ErrorCode::QuotaExceeded,
				String::utf8("单次最多重导入 256 个路径"), data);
	}

	// 先把全部路径过一遍沙箱再动手：不允许"前 3 个合法、第 4 个越界"
	// 这种部分成功——它会留下一个说不清的中间状态。
	Vector<String> localized;
	for (int i = 0; i < paths.size(); i++) {
		const Variant &item = paths[i];
		if (item.get_type() != Variant::STRING) {
			Dictionary data;
			data["param"] = "paths";
			data["index"] = i;
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("paths 的元素必须是字符串"), data);
		}
		const String raw = item;
		ResolvedPath rp;
		String reason;
		if (!_resolve_path(raw, false, rp, reason)) {
			return _path_failure(raw, reason);
		}
		if (!FileAccess::exists(rp.absolute)) {
			Dictionary data;
			data["path"] = rp.localized;
			data["index"] = i;
			return ToolOutcome::failure(rpc::ErrorCode::NotFound,
					vformat(String::utf8("路径不存在：%s"), rp.localized), data);
		}
		localized.push_back(rp.localized);
	}

	const bool async_requested = bool(args.get("async", false));

	// 计划阶段：dry_run 只报"会重导入哪些"，不碰文件系统。
	Array planned;
	for (const String &p : localized) {
		planned.push_back(p);
	}

	if (p_ctx.dry_run) {
		Dictionary result;
		// dry_run 刻意**没有** task_id / queued：预演不起任务，回一个 task_id
		// 会让 agent 去等一个永远不会来的 task.finished（specs/tools/scene.toml
		// 头部全局约定第 3 条：没有的字段就别出现）。
		result["would_reimport"] = planned;
		result["count"] = planned.size();
		return ToolOutcome::success(result);
	}

	// 异步分支：立刻返回 task_id，导入被切片、每帧推进一片。
	//
	// 注意它放在 dry_run 之后：dry_run 是"只看不动"，无论 async 与否都不该
	// 起任务——否则 dry_run 会留下一个真的在跑的任务，那是最糟的组合。
	if (async_requested) {
#ifndef TOOLS_ENABLED
		// 模板构建没有编辑器文件系统，也就没有"分帧导入"这回事。
		return ToolOutcome::failure(rpc::ErrorCode::Unsupported,
				String::utf8("resource.reimport 需要编辑器构建（template 构建没有导入器）"), Dictionary());
#else
		// 没有队列就没有异步。这时**必须**退回来，不能假装排上了队：
		// 调用方拿到 task_id 会去等 task.finished，而它永远不会来。
		if (p_ctx.tasks == nullptr) {
			return ToolOutcome::failure(rpc::ErrorCode::Unsupported,
					String::utf8("本进程没有异步任务队列（模板构建或未注入），请用 async=false 同步导入"),
					Dictionary());
		}

		_ReimportTaskState *state = memnew(_ReimportTaskState);
		state->paths = localized;

		const int chunks = (int(localized.size()) + kReimportChunkSize - 1) / kReimportChunkSize;
		String error;
		const String task_id = p_ctx.tasks->submit("resource.reimport", chunks, &_reimport_step,
				state, error, &_reimport_state_free);
		if (task_id.is_empty()) {
			// submit 失败时**不**接管 state（约定：失败返回空 id 且不释放 user），
			// 所以这里必须自己收——否则每被拒一次就漏一份路径数组。
			memdelete(state);
			Dictionary data;
			data["count"] = localized.size();
			data["fix"] = String::utf8("等已有任务结束后重试，或改用 async=false 同步导入");
			return ToolOutcome::failure(rpc::ErrorCode::QuotaExceeded, error, data);
		}

		Dictionary result;
		result["task_id"] = task_id;
		result["queued"] = true;
		result["count"] = localized.size();
		// chunks 与 task.progress 的 total 同源：agent 不必自己算"还有几帧"。
		result["chunks"] = chunks;
		return ToolOutcome::success(result);
#endif // TOOLS_ENABLED
	}

#ifdef TOOLS_ENABLED
	EditorFileSystem *efs = EditorFileSystem::get_singleton();
	if (efs == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("编辑器文件系统还没就绪（首帧扫描未完成）"), Dictionary());
	}

	// 同步阻塞。reimport_files() 返回时导入已经做完——这是实现事实，
	// 所以 spec 的 async 必须是 false（M1–M3 阶段不允许有假 async：
	// 声称异步却阻塞主线程，会让调用方按"稍后轮询"来设计，最后超时）。
	// 与其藏起来，不如把阻塞时长如实报出去：agent 可以据此决定
	// "这次调用值不值"，人也能看出卡顿是谁造成的。
	const uint64_t t0 = OS::get_singleton()->get_ticks_usec();
	efs->reimport_files(localized);
	const uint64_t t1 = OS::get_singleton()->get_ticks_usec();

	Dictionary result;
	result["reimported"] = localized.size();
	// 用小数表示：几十微秒的导入也是真阻塞，取整成 0 会让人以为没干活。
	result["blocked_ms"] = double(t1 - t0) / 1000.0;
	return ToolOutcome::success(result);
#else
	return ToolOutcome::failure(rpc::ErrorCode::Unsupported,
			String::utf8("resource.reimport 需要编辑器构建（template 构建没有导入器）"), Dictionary());
#endif
}

// ---------------------------------------------------------------------------
// resource.reimport_all
// ---------------------------------------------------------------------------

// 全工程强制重导入。
//
// 与 resource.reimport 的区别：那个要你先把路径凑齐，这个自己走资源树。
// 存在意义是"导入缓存看起来坏了"这种场景——比如 .godot 目录被删、换机器、
// 或者导入器升级之后，一条命令把所有带导入器的资源刷一遍，比让模型去猜
// 哪些文件需要重导入可靠得多。
//
// 为什么必须异步：真实工程动辄几千个可导入文件，同步跑会把编辑器卡死几十秒，
// 而主线程卡住时连 agent 自己的请求都进不来——调用方等不到返回，只能超时。
// 所以这里没有 async 开关，它**总是**分帧推进。
ToolOutcome _tool_resource_reimport_all(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	int64_t limit = kReimportAllDefaultLimit;
	if (args.has("limit")) {
		const Variant raw = args["limit"];
		if (raw.get_type() != Variant::INT && raw.get_type() != Variant::FLOAT) {
			Dictionary data;
			data["param"] = "limit";
			data["fix"] = String::utf8("limit 给整数，例如 2000");
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("limit 必须是整数"), data);
		}
		limit = int64_t(raw);
	}
	if (limit <= 0) {
		Dictionary data;
		data["param"] = "limit";
		data["fix"] = String::utf8("limit 给个正数；想全量就把 limit 设成上限 20000");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("limit 必须大于 0"), data);
	}
	const int cap = int(MIN<int64_t>(limit, kReimportAllMaxLimit));

#ifndef TOOLS_ENABLED
	return ToolOutcome::failure(rpc::ErrorCode::Unsupported,
			String::utf8("resource.reimport_all 需要编辑器构建（template 构建没有导入器）"), Dictionary());
#else
	EditorFileSystem *efs = EditorFileSystem::get_singleton();
	if (efs == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("编辑器文件系统还没就绪（首帧扫描未完成，或正在切换工程）"),
				Dictionary());
	}

	Vector<String> collected;
	_collect_importable_recursive(efs->get_filesystem(), collected, cap);

	if (collected.is_empty()) {
		Dictionary result;
		result["count"] = 0;
		result["queued"] = false;
		result["note"] = String::utf8("这台工程的资源树里没有可导入的文件（.tscn/.gd 之类不需要导入）");
		return ToolOutcome::success(result);
	}

	if (p_ctx.dry_run) {
		Dictionary result;
		const int sample = MIN(20, int(collected.size()));
		Array preview;
		for (int i = 0; i < sample; i++) {
			preview.push_back(collected[i]);
		}
		result["count"] = collected.size();
		result["would_reimport"] = preview;
		result["truncated_preview"] = int(collected.size()) > sample;
		return ToolOutcome::success(result);
	}

	if (p_ctx.tasks == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::Unsupported,
				String::utf8("本进程没有异步任务队列（模板构建或未注入）"),
				Dictionary());
	}

	_ReimportTaskState *state = memnew(_ReimportTaskState);
	state->paths = collected;

	const int chunks = (int(collected.size()) + kReimportChunkSize - 1) / kReimportChunkSize;
	String error;
	const String task_id = p_ctx.tasks->submit("resource.reimport_all", chunks, &_reimport_step,
			state, error, &_reimport_state_free);
	if (task_id.is_empty()) {
		// submit 失败不接管 state（约定），自己收。
		memdelete(state);
		Dictionary data;
		data["count"] = collected.size();
		data["fix"] = String::utf8("等已有任务结束后重试，或先用 limit 调小批次");
		return ToolOutcome::failure(rpc::ErrorCode::QuotaExceeded, error, data);
	}

	Dictionary result;
	result["task_id"] = task_id;
	result["queued"] = true;
	result["count"] = collected.size();
	result["chunks"] = chunks;
	return ToolOutcome::success(result);
#endif // TOOLS_ENABLED
}

// ---------------------------------------------------------------------------
// engine.info
// ---------------------------------------------------------------------------

Dictionary _agent_endpoint_summary() {
	Dictionary out;
	const Dictionary stats = _agent_stats();
	if (stats.is_empty()) {
		return out;
	}
	// 只挑"端口/协议/会话"这层，不把整份统计塞进来：
	// engine.info 是身份查询，细粒度性能数字在 engine.stats。
	const char *const keys[] = { "listening", "listen_port", "protocol_version", "sessions", "tools" };
	for (const char *key : keys) {
		if (stats.has(key)) {
			out[key] = stats[key];
		}
	}
	return out;
}

ToolOutcome _tool_engine_info(ToolContext &p_ctx) {
	Engine *engine = Engine::get_singleton();
	if (engine == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::InternalError,
				String::utf8("Engine 单例不可用"), Dictionary());
	}

	const Dictionary version_info = engine->get_version_info();

	// version 给一行可读串，build 给结构化的构建身份。
	// 分开的理由：agent 判断"能不能用某个 4.8 特性"要看 major/minor（结构化），
	// 而它写日志、回消息时要用一行串（可读）。两者都留，比让控制面拼字符串好。
	String version_string = version_info.has("string") ? String(version_info["string"]) : String();

	Dictionary build;
	const char *const build_keys[] = { "build", "hash", "timestamp", "hex", "status" };
	for (const char *key : build_keys) {
		if (version_info.has(key)) {
			build[key] = version_info[key];
		}
	}

	const bool is_editor = engine->is_editor_hint();

	Dictionary result;
	result["version"] = version_string;
	result["mode"] = is_editor ? String("editor") : String("runtime");
	result["platform"] = OS::get_singleton() != nullptr ? OS::get_singleton()->get_name() : String();
	result["arch"] = engine->get_architecture_name();
	result["editor"] = is_editor;
	result["project_path"] = ProjectSettings::get_singleton()->globalize_path("res://");
	result["agents"] = _agent_endpoint_summary();
	result["build"] = build;
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// engine.stats
// ---------------------------------------------------------------------------

Dictionary _stats_frame() {
	Dictionary out;
	Performance *perf = Performance::get_singleton();
	if (perf == nullptr) {
		return out;
	}
	// 单位写进键名：Performance 的 TIME_* 是秒，memory 是字节，
	// 不加单位的数字在 agent 手里一定被误读成毫秒。
	out["fps"] = perf->get_monitor(Performance::TIME_FPS);
	out["process_time_s"] = perf->get_monitor(Performance::TIME_PROCESS);
	out["physics_process_time_s"] = perf->get_monitor(Performance::TIME_PHYSICS_PROCESS);
	return out;
}

Dictionary _stats_memory() {
	Dictionary out;
	Performance *perf = Performance::get_singleton();
	if (perf == nullptr) {
		return out;
	}
	out["static_bytes"] = perf->get_monitor(Performance::MEMORY_STATIC);
	out["static_max_bytes"] = perf->get_monitor(Performance::MEMORY_STATIC_MAX);
	out["message_buffer_max_bytes"] = perf->get_monitor(Performance::MEMORY_MESSAGE_BUFFER_MAX);
	out["video_mem_bytes"] = perf->get_monitor(Performance::RENDER_VIDEO_MEM_USED);
	out["texture_mem_bytes"] = perf->get_monitor(Performance::RENDER_TEXTURE_MEM_USED);
	out["buffer_mem_bytes"] = perf->get_monitor(Performance::RENDER_BUFFER_MEM_USED);
	return out;
}

Dictionary _stats_objects() {
	Dictionary out;
	Performance *perf = Performance::get_singleton();
	if (perf == nullptr) {
		return out;
	}
	out["object_count"] = perf->get_monitor(Performance::OBJECT_COUNT);
	out["resource_count"] = perf->get_monitor(Performance::OBJECT_RESOURCE_COUNT);
	out["node_count"] = perf->get_monitor(Performance::OBJECT_NODE_COUNT);
	out["orphan_node_count"] = perf->get_monitor(Performance::OBJECT_ORPHAN_NODE_COUNT);
	return out;
}

ToolOutcome _tool_engine_stats(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	// include 是"只要这几段"。给空 = 全给；给了但不认识 = 报错。
	// 为什么不静默忽略：agent 传错了段名却收到空字典，会以为"这台机器没数据"。
	HashSet<String> wanted;
	bool all = true;
	if (args.has("include")) {
		const Array list = args["include"];
		if (list.size() > 0) {
			all = false;
			for (int i = 0; i < list.size(); i++) {
				const Variant &item = list[i];
				if (item.get_type() != Variant::STRING) {
					Dictionary data;
					data["param"] = "include";
					data["index"] = i;
					return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
							String::utf8("include 的元素必须是字符串"), data);
				}
				const String name = item;
				if (name != "frame" && name != "memory" && name != "objects" && name != "agent") {
					Dictionary data;
					data["param"] = "include";
					data["name"] = name;
					Array allowed;
					allowed.push_back(String("frame"));
					allowed.push_back(String("memory"));
					allowed.push_back(String("objects"));
					allowed.push_back(String("agent"));
					data["allowed"] = allowed;
					return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
							vformat(String::utf8("include 不认识段 \"%s\""), name), data);
				}
				wanted.insert(name);
			}
		}
	}

	Dictionary result;
	if (all || wanted.has("frame")) {
		result["frame"] = _stats_frame();
	}
	if (all || wanted.has("memory")) {
		result["memory"] = _stats_memory();
	}
	if (all || wanted.has("objects")) {
		result["objects"] = _stats_objects();
	}
	if (all || wanted.has("agent")) {
		result["agent"] = _agent_stats();
	}
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// render.screenshot
//
// 这是"agent 能不能自己看见结果"的关键工具（docs/14 的硬规则：UX 写操作
// 必须回传截图或状态快照）。所以它的失败原因必须说清楚——agent 拿不到图
// 时最需要知道的是"是 headless 没有渲染，还是视口还没画第一帧"。
// ---------------------------------------------------------------------------

// 把图缩到不超过 p_max_width。返回是否真的缩过。
bool _fit_width(Ref<Image> &r_img, int p_max_width) {
	if (r_img.is_null() || r_img->get_width() <= p_max_width) {
		return false;
	}
	const int new_w = p_max_width;
	const int new_h = MAX(1, r_img->get_height() * new_w / r_img->get_width());
	r_img->resize(new_w, new_h, Image::INTERPOLATE_BILINEAR);
	return true;
}

Vector<uint8_t> _encode_image(const Ref<Image> &p_img, const String &p_format) {
	if (p_format == "jpeg") {
		// 0.85：视觉自查够用，体积大约是同图 PNG 的 1/3。
		return p_img->save_jpg_to_buffer(0.85f);
	}
	if (p_format == "webp") {
		// lossy=false 走无损；透明通道在截图场景里比体积重要。
		return p_img->save_webp_to_buffer(false, 0.85f);
	}
	return p_img->save_png_to_buffer();
}

ToolOutcome _tool_render_screenshot(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	const String viewport_kind = args.has("viewport") ? String(args["viewport"]) : String("editor");
	const String format = args.has("format") ? String(args["format"]) : String("png");
	const int max_width = args.has("max_width") ? int(args["max_width"]) : 1280;

	const bool is_editor = Engine::get_singleton()->is_editor_hint();

	Viewport *viewport = nullptr;

#ifdef TOOLS_ENABLED
	if (viewport_kind == "editor") {
		EditorInterface *ei = EditorInterface::get_singleton();
		if (ei != nullptr) {
			// 3D 主视口优先：编辑器默认视图是 3D，agent 十有八九想看它。
			// 拿不到（例如启动在 2D 主屏）再退到 2D。
			viewport = ei->get_editor_viewport_3d(0);
			if (viewport == nullptr) {
				viewport = ei->get_editor_viewport_2d();
			}
		}
	}
#endif

	if (viewport_kind == "game" && is_editor) {
		// 编辑器内嵌的游戏窗口不是这里的 root viewport（root 是编辑器本身），
		// 而 EditorInterface 没有对外暴露"正在运行的游戏视口"。
		// 与其返回一张"整个编辑器界面"冒充游戏画面，不如明确说做不到——
		// agent 拿到错的图会做出完全错误的判断。
		return ToolOutcome::failure(rpc::ErrorCode::Unsupported,
				String::utf8("编辑器里还没有独立游戏视口可截（内嵌游戏窗口未接入）；请在非编辑器运行模式截 game 视口"),
				Dictionary());
	}

	if (viewport == nullptr && !is_editor) {
		// 纯运行模式：root window 就是游戏视口。
		SceneTree *tree = SceneTree::get_singleton();
		if (tree != nullptr) {
			viewport = tree->get_root();
		}
	}

	if (viewport == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				is_editor
						? String::utf8("拿不到编辑器视口（编辑器还没建好主界面？）")
						: String::utf8("拿不到根视口（SceneTree 还没就绪？）"),
				Dictionary());
	}

	Ref<ViewportTexture> texture = viewport->get_texture();
	if (texture.is_null()) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("视口还没有可读的纹理：headless 运行（--headless）没有渲染输出，截不了图"),
				Dictionary());
	}

	Ref<Image> image = texture->get_image();
	if (image.is_null() || image->is_empty()) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("视口纹理是空的：可能还没画过第一帧"), Dictionary());
	}

	// HDR 2D 的视口纹理会是线性空间，直接存盘会偏暗。编辑器自己的截图
	// （editor_node.cpp:4153-4158）也是这么处理的。
#ifdef RD_ENABLED
	{
		RenderingDevice *rd = RD::get_singleton();
		if (rd != nullptr && RenderingServer::get_singleton()->viewport_is_using_hdr_2d(viewport->get_viewport_rid())) {
			image->linear_to_srgb();
		}
	}
#endif

	bool downscaled = _fit_width(image, max_width);
	Vector<uint8_t> bytes = _encode_image(image, format);

	// base64 会膨胀 4/3，再加上 JSON 信封的余量。超了就把图缩小再编一次：
	// 宁可给 agent 一张小图，也不要让它收到一条"帧太大"的错误——
	// 后者它没法自己解决，而小图它照样能看懂场景。
	while (int64_t(bytes.size()) * 4 / 3 + kScreenshotEnvelopeReserve > int64_t(rpc::kMaxFrameBytes) &&
			image->get_width() > kScreenshotMinWidth) {
		const int next_width = MAX(kScreenshotMinWidth, image->get_width() * 7 / 10);
		const int next_height = MAX(1, image->get_height() * next_width / image->get_width());
		image->resize(next_width, next_height, Image::INTERPOLATE_BILINEAR);
		bytes = _encode_image(image, format);
		downscaled = true;
	}

	// 上限判定放在编码之前估值（bytes * 4/3），编完再精确校验一次：
	// 估算是为了少做一次几十毫秒的编码，精校验是为了不把超限帧发出去。
	if (int64_t(bytes.size()) * 4 / 3 + kScreenshotEnvelopeReserve > int64_t(rpc::kMaxFrameBytes)) {
		Dictionary data;
		data["bytes"] = int64_t(bytes.size());
		data["max_frame_bytes"] = int64_t(rpc::kMaxFrameBytes);
		return ToolOutcome::failure(rpc::ErrorCode::QuotaExceeded,
				String::utf8("缩到最小宽度后仍超过单帧上限；请指定更小的 max_width 或换 jpeg"), data);
	}

	const String base64 = _base64_encode(bytes);

	if (int64_t(base64.length()) > kMaxBase64Chars) {
		Dictionary data;
		data["bytes"] = int64_t(bytes.size());
		data["max_frame_bytes"] = int64_t(rpc::kMaxFrameBytes);
		return ToolOutcome::failure(rpc::ErrorCode::QuotaExceeded,
				String::utf8("缩到最小宽度后仍超过单帧上限；请指定更小的 max_width 或换 jpeg"), data);
	}

	Dictionary result;
	// __bin__ 是协议里给二进制旁路预留的流 id（docs/05 §12）。M2 还没实现旁路，
	// 所以这里恒为空串，真正的负载在 base64 字段。等旁路接上后：
	// 大图只回 __bin__，小图仍回 base64。
	result["__bin__"] = String();
	result["base64"] = base64;
	result["width"] = image->get_width();
	result["height"] = image->get_height();
	result["format"] = format;
	result["bytes"] = int64_t(bytes.size());
	result["downscaled"] = downscaled;
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// 声明表
//
// 每个参数的 name/type/required/default/min/max 都必须与
// specs/tools/resource.toml 完全一致——这份表同时是 tools.schema 的来源，
// 改一边不改另一边，agent 看到的 schema 就开始骗它。
//
// 注意：dry_run 不在任何一张表里。它是**协议级**参数，由 dispatcher 统一
// 校验并填进 ToolContext::dry_run，工具不该自己再声明一遍。
// ---------------------------------------------------------------------------

const ParamSpec kResourceInfoParams[] = {
	{ "path", "path", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"res:// 下的资源路径，如 res://art/player.png" },
	{ "dependencies", "bool", false, dv_bool(false), INT64_MIN, INT64_MAX, false, nullptr,
			"true = 列出该资源引用的其它资源" },
};

const ParamSpec kResourceListParams[] = {
	{ "path", "path", false, dv_str("res://"), INT64_MIN, INT64_MAX, false, nullptr,
			"起始目录" },
	{ "type", "string", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"只列这种类型，如 Texture2D、PackedScene" },
	{ "recursive", "bool", false, dv_bool(false), INT64_MIN, INT64_MAX, false, nullptr,
			"是否递归子目录" },
	{ "limit", "int", false, dv_int(200), 1, 5000, true, nullptr,
			"最多返回条数。超出则 truncated=true（唯一不报错的超界参数）" },
};

const ParamSpec kFsReadParams[] = {
	{ "path", "path", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"res:// 或 user:// 下的路径" },
	{ "max_bytes", "int", false, dv_int(262144), 1, 4194304, false, nullptr,
			"读取上限。文本超出则截断（truncated=true）；二进制必须完整返回，超出则报 quota_exceeded" },
};

const ParamSpec kFsWriteParams[] = {
	{ "path", "path", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"目标路径（res:// 或 user://）" },
	{ "content", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"要写入的完整文本（UTF-8）" },
};

const ParamSpec kResourceReimportParams[] = {
	// 原来的 force 是装饰性参数：EditorFileSystem::reimport_files()
	// 总是重新走导入器，"跳过未变化文件"由导入器自己按 .md5 判断，
	// 我们没有任何方式让它更强。留一个不起作用的参数等于骗调用方。
	{ "paths", "array", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"要重新导入的路径列表（res:// 下，元素为 string）" },
	// async 是**真的**异步：立刻返回 task_id，导入被切成小片、每帧推进一片，
	// 进度走 task.progress / task.finished 事件。默认 false = 老行为（同步阻塞）。
	// 之所以两者都留：同步路径有它的用处（脚本里"改完源文件立刻读回结果"），
	// 而大工程里一次导入几百毫秒，帧就掉下去了。
	{ "async", "bool", false, dv_bool(false), INT64_MIN, INT64_MAX, false, nullptr,
			"true = 立刻返回 task_id 并分帧推进（进度见 task.progress/task.finished）；false（默认）= 同步阻塞，返回时导入已完成" },
};


const ParamSpec kResourceReimportAllParams[] = {
	// 只留一个"这批最多干多少"的旋钮。没有 async 开关：这条命令本身就不可能
	// 同步跑完（见实现处的注释），给了开关反而会有人传 false 把编辑器卡死。
	{ "limit", "int", false, dv_int(2000), 1, 20000, false, nullptr,
			"一次最多处理多少个可导入文件（上限 20000）。默认 2000；工程比这个大就分批调" },
};

const ParamSpec kEngineStatsParams[] = {
	{ "include", "array", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"只取这些段：frame, memory, objects, agent。省略则全给" },
};

const ParamSpec kScreenshotParams[] = {
	{ "viewport", "enum", false, dv_str("editor"), INT64_MIN, INT64_MAX, false,
			"editor|game",
			"截编辑器视口还是运行中的游戏视口" },
	{ "format", "enum", false, dv_str("png"), INT64_MIN, INT64_MAX, false,
			"png|jpeg|webp",
			"编码格式。jpeg 最小，png 无损，webp 两者兼顾" },
	{ "max_width", "int", false, dv_int(1280), 64, 3840, false, nullptr,
			"超过就等比缩小（省 token 也省传输）" },
};

const ToolDef kResourceTools[] = {
	{ "resource.info", "resource", "resource.read",
			"读资源元信息：类型、大小、依赖、是否已导入、导入设置。不返回内容本身",
			"T1", false, false, false, kResourceInfoParams, 2, &_tool_resource_info },
	{ "resource.list", "resource", "resource.read",
			"列目录下的资源。可按类型过滤，返回路径与类型（不含内容）",
			"T1", false, false, false, kResourceListParams, 4, &_tool_resource_list },
	{ "fs.read", "resource", "fs.read",
			"读项目内文件。文本返回原文（encoding=utf8），二进制返回 base64（encoding=base64，完整返回不截断）",
			"T1", false, false, false, kFsReadParams, 2, &_tool_fs_read },
	{ "fs.write", "resource", "fs.write",
			"写文本文件。危险：不进 undo 栈，覆盖已有文件需确认。优先用 resource.* 工具",
			"T2", false, true, false, kFsWriteParams, 2, &_tool_fs_write },
	{ "resource.reimport", "resource", "resource.write",
			"重新导入资源（改了源文件后让引擎刷新）。默认同步阻塞，async=true 则返回 task_id 分帧推进",
			"T2", false, true, true, kResourceReimportParams, 2, &_tool_resource_reimport },
	{ "resource.reimport_all", "resource", "resource.write",
			"全工程强制重导入（自己走资源树，不需要给路径）。总是异步：立刻回 task_id，进度见 task.progress/task.finished",
			"T2", false, true, true, kResourceReimportAllParams, 1, &_tool_resource_reimport_all },
	{ "engine.info", "engine", "engine.read",
			"引擎版本、运行模式、平台、启动参数、agent 监听端口",
			"T1", false, false, false, nullptr, 0, &_tool_engine_info },
	{ "engine.stats", "engine", "engine.read",
			"性能统计：帧时间、内存、对象数、agent 请求统计",
			"T1", false, false, false, kEngineStatsParams, 1, &_tool_engine_stats },
	{ "render.screenshot", "render", "render.read",
			"截当前视口。返回 base64 图片（二进制旁路尚未启用）。用于 agent 视觉自查",
			"T2", false, false, true, kScreenshotParams, 3, &_tool_render_screenshot },
};

} // namespace

void register_resource_tools(ToolRegistry &r_registry) {
	for (const ToolDef &def : kResourceTools) {
		r_registry.add(def);
	}
}

} // namespace agenthost