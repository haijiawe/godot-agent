/**************************************************************************/
/*  tool_search_index.cpp                                                 */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#include "llm/tool_search_index.h"

#include "core/templates/sort_array.h"
#include "core/variant/dictionary.h"
#include "core/variant/variant.h"

#include <cmath>

namespace agent {

namespace {

constexpr double kNameWeight = 3.0;
constexpr double kCapabilityWeight = 2.0;
constexpr double kSummaryWeight = 1.5;
constexpr double kParamWeight = 1.0;
constexpr double kBM25K1 = 1.2;
constexpr double kBM25B = 0.75;

// Small bilingual alias table: a Chinese query word contributes its English
// equivalent so "音频效果器" can reach audio.* without the summary repeating
// Chinese. Pairs are lowercase ASCII targets.
struct AliasEntry {
	const char *zh;
	const char *en;
};

const AliasEntry kAliases[] = {
	{ "音频", "audio" },
	{ "声音", "audio" },
	{ "动画", "animation" },
	{ "场景", "scene" },
	{ "节点", "node" },
	{ "资源", "resource" },
	{ "脚本", "script" },
	{ "代码", "script" },
	{ "材质", "material" },
	{ "着色器", "shader" },
	{ "贴图", "texture" },
	{ "纹理", "texture" },
	{ "图片", "image" },
	{ "图像", "image" },
	{ "截图", "capture screenshot" },
	{ "物理", "physics" },
	{ "碰撞", "physics shape" },
	{ "导航", "navigation" },
	{ "寻路", "navigation path" },
	{ "粒子", "particle" },
	{ "灯光", "light" },
	{ "光照", "light" },
	{ "相机", "camera" },
	{ "网格", "mesh" },
	{ "瓦片", "tilemap" },
	{ "关卡", "tilemap level" },
	{ "地形", "terrain" },
	{ "主题", "theme" },
	{ "皮肤", "theme" },
	{ "本地化", "localization" },
	{ "翻译", "localization translation" },
	{ "日志", "log" },
	{ "调试", "debug" },
	{ "断点", "breakpoint debug" },
	{ "性能", "profile performance" },
	{ "剖析", "profile" },
	{ "输入", "input" },
	{ "按键", "input key" },
	{ "鼠标", "input mouse" },
	{ "界面", "ui control" },
	{ "控件", "ui control" },
	{ "任务", "task" },
	{ "计划", "plan task" },
	{ "测试", "test" },
	{ "导出", "export" },
	{ "打包", "export" },
	{ "工程", "project" },
	{ "项目", "project" },
	{ "设置", "settings" },
	{ "配置", "settings config" },
	{ "文件", "file workspace" },
	{ "目录", "file workspace" },
	{ "搜索", "search" },
	{ "读取", "read" },
	{ "写入", "write" },
	{ "保存", "save" },
	{ "删除", "delete" },
	{ "重命名", "rename relocate" },
	{ "多帧", "frame" },
	{ "帧", "frame" },
	{ "运行时", "runtime" },
	{ "游戏", "runtime game" },
	{ "编辑器", "editor" },
	{ "命令", "command" },
	{ "终端", "exec command" },
	{ "技能", "skill" },
	{ "手册", "playbook" },
	{ "团队", "team agent" },
	{ "子代理", "agent spawn team" },
	{ "反射", "classdb engine" },
	{ "引擎", "engine" },
	{ "版本", "version info" },
	{ "类", "classdb" },
	{ "信号", "signal" },
	{ "属性", "property object" },
	{ "动画树", "animation tree" },
	{ "骨架", "skeleton bone" },
	{ "曲线", "curve" },
	{ "画布", "canvas" },
	{ "字体", "font" },
	{ "视频", "video" },
	{ "网络", "network http" },
	{ "请求", "http fetch net" },
	{ "记忆", "memory" },
	{ "定时", "schedule cron" },
	{ "目标", "goal" },
	{ "导入", "import" },
	{ "引用", "reference" },
	{ "历史", "git history" },
	{ "提交", "git commit" },
	{ "重做", "undo redo" },
	{ "撤销", "undo" },
	{ "模板", "template" },
	{ "多设备", "multiplayer" },
	{ "多人", "multiplayer" },
	{ "手柄", "joypad input" },
	{ "键盘", "key input" },
	nullptr,
};

const char *kStopWords[] = {
	"a",
	"an",
	"the",
	"to",
	"of",
	"in",
	"on",
	"for",
	"and",
	"or",
	"is",
	"it",
	"with",
	"by",
	"from",
	"that",
	"this",
	"as",
	"at",
	"be",
	"are",
	"if",
	"when",
	"not",
	"no",
	"into",
	"its",
	"their",
	"than",
	"then",
	nullptr,
};

bool _is_ascii_alnum(char32_t p_c) {
	return (p_c >= 'a' && p_c <= 'z') || (p_c >= '0' && p_c <= '9');
}

bool _is_stop_word(const String &p_token) {
	for (int i = 0; kStopWords[i] != nullptr; i++) {
		if (p_token == kStopWords[i]) {
			return true;
		}
	}
	return false;
}

struct HitLess {
	bool operator()(const ToolSearchHit &a, const ToolSearchHit &b) const {
		if (a.score != b.score) {
			return a.score > b.score;
		}
		return a.order < b.order;
	}
};

} // namespace

void ToolSearchIndex::tokenize(const String &p_text, Vector<String> &r_tokens) {
	const String lower = p_text.to_lower();
	String current;
	const int length = lower.length();
	for (int i = 0; i <= length; i++) {
		const char32_t c = i < length ? lower.unicode_at(i) : char32_t(' ');
		if (_is_ascii_alnum(c)) {
			current += String::chr(c);
			continue;
		}
		if (current.length() >= 2 && !_is_stop_word(current)) {
			r_tokens.push_back(current);
		}
		current = String();
	}
	// Chinese characters are not ASCII alnum: map whole query words through the
	// alias table instead of tokenizing them character by character. The key is
	// wrapped in String() because find(const char *) compares raw bytes, not
	// UTF-8 code points.
	for (int a = 0; kAliases[a].zh != nullptr; a++) {
		if (p_text.find(String::utf8(kAliases[a].zh)) >= 0) {
			Vector<String> alias_tokens;
			tokenize(String(kAliases[a].en), alias_tokens);
			for (int t = 0; t < alias_tokens.size(); t++) {
				if (!r_tokens.has(alias_tokens[t])) {
					r_tokens.push_back(alias_tokens[t]);
				}
			}
		}
	}
}

void ToolSearchIndex::build(const Array &p_defs) {
	docs.clear();
	postings.clear();
	idf.clear();
	avg_length = 1.0;

	for (int i = 0; i < p_defs.size(); i++) {
		if (p_defs[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary def = p_defs[i];
		Doc doc;
		doc.name = String(def.get("name", ""));
		if (doc.name.is_empty()) {
			continue;
		}
		doc.summary = String(def.get("summary", ""));
		doc.capability = String(def.get("capability", ""));
		doc.order = docs.size();
		const int dot = doc.name.find(".");
		doc.family = dot > 0 ? doc.name.substr(0, dot) : doc.name;
		if (def.get("params", Variant()).get_type() == Variant::ARRAY) {
			doc.params = def.get("params", Array());
		}

		Vector<String> tokens;
		tokenize(doc.name, tokens);
		for (int t = 0; t < tokens.size(); t++) {
			doc.tf[tokens[t]] += kNameWeight;
		}
		tokens.clear();
		tokenize(doc.capability, tokens);
		for (int t = 0; t < tokens.size(); t++) {
			doc.tf[tokens[t]] += kCapabilityWeight;
		}
		tokens.clear();
		tokenize(doc.summary, tokens);
		for (int t = 0; t < tokens.size(); t++) {
			doc.tf[tokens[t]] += kSummaryWeight;
		}
		for (int p = 0; p < doc.params.size(); p++) {
			if (doc.params[p].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary param = doc.params[p];
			tokens.clear();
			tokenize(String(param.get("name", "")), tokens);
			for (int t = 0; t < tokens.size(); t++) {
				doc.tf[tokens[t]] += kParamWeight;
			}
			tokens.clear();
			tokenize(String(param.get("description", "")), tokens);
			for (int t = 0; t < tokens.size(); t++) {
				doc.tf[tokens[t]] += kParamWeight;
			}
		}
		double length = 0.0;
		for (const KeyValue<String, double> &E : doc.tf) {
			length += E.value;
		}
		doc.length = MAX(1, int(length + 0.5));
		docs.push_back(doc);
	}

	double total_length = 0.0;
	for (int d = 0; d < docs.size(); d++) {
		total_length += double(docs[d].length);
		for (const KeyValue<String, double> &E : docs[d].tf) {
			postings[E.key].push_back(d);
		}
	}
	if (!docs.is_empty()) {
		avg_length = MAX(1.0, total_length / double(docs.size()));
	}
	const double n = double(docs.size());
	for (const KeyValue<String, Vector<int>> &E : postings) {
		const double df = double(E.value.size());
		idf[E.key] = std::log(1.0 + (n - df + 0.5) / (df + 0.5));
	}
}

void ToolSearchIndex::search(const String &p_query, Vector<ToolSearchHit> &r_hits) const {
	r_hits.clear();
	if (docs.is_empty()) {
		return;
	}
	const String query = p_query.strip_edges().to_lower();
	Vector<String> query_tokens;
	if (!query.is_empty()) {
		tokenize(query, query_tokens);
	}

	const bool family_query = query_tokens.size() == 1 && query.find(" ") < 0 && query.find(".") < 0;
	HashMap<int, double> scores;
	if (!query_tokens.is_empty()) {
		for (int t = 0; t < query_tokens.size(); t++) {
			const String &token = query_tokens[t];
			if (!postings.has(token)) {
				continue;
			}
			const double token_idf = idf.has(token) ? idf[token] : 1.0;
			const Vector<int> &hits = postings[token];
			for (int h = 0; h < hits.size(); h++) {
				const Doc &doc = docs[hits[h]];
				const double tf = doc.tf.has(token) ? doc.tf[token] : 0.0;
				if (tf <= 0.0) {
					continue;
				}
				const double norm = kBM25B * (double(doc.length) / avg_length);
				const double denom = tf + kBM25K1 * (1.0 - kBM25B + norm);
				scores[hits[h]] += token_idf * (tf * (kBM25K1 + 1.0)) / denom;
			}
		}
	}

	Vector<ToolSearchHit> candidates;
	for (int d = 0; d < docs.size(); d++) {
		const Doc &doc = docs[d];
		ToolSearchHit hit;
		if (!query_tokens.is_empty()) {
			if (!scores.has(d)) {
				continue;
			}
			hit.score = scores[d];
			if (query.length() >= 3 && doc.name.to_lower().find(query) >= 0) {
				hit.score += 2.5;
				if (doc.name.to_lower() == query) {
					hit.score += 20.0;
				}
			}
			// A one-word family query ("engine", "audio") lists the whole family
			// first in registry order so paging never skips a family member.
			if (family_query && doc.family == query_tokens[0]) {
				hit.score += 1.0e6;
			}
			if (hit.score <= 0.0) {
				continue;
			}
		} else {
			hit.score = 0.0;
		}
		hit.name = doc.name;
		hit.summary = doc.summary;
		hit.capability = doc.capability;
		hit.params = doc.params;
		hit.order = doc.order;
		candidates.push_back(hit);
	}
	SortArray<ToolSearchHit, HitLess> sorter;
	sorter.sort(candidates.ptrw(), candidates.size());
	r_hits = candidates;
}

} // namespace agent
