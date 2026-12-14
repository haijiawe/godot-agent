#include "localization/localization_tools.h"

#include "agent_host.h"
#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/resource_loader.h"
#include "core/io/resource_saver.h"
#include "core/string/translation.h"
#include "core/string/translation_server.h"
#include "core/templates/hash_set.h"
#include "core/templates/vector.h"

namespace agent {

namespace {

constexpr int LOCALE_MAX_OPERATIONS = 256;
constexpr int LOCALE_MAX_MESSAGES = 512;
const char *TRANSLATIONS_SETTING = "internationalization/locale/translations";

ToolResult locale_failure(const String &p_code, const String &p_message, const Dictionary &p_data = Dictionary()) {
	return ToolResult::failure(p_code, p_message, p_data);
}

PackedStringArray translation_paths() {
	const Variant value = ProjectSettings::get_singleton()->get_setting(TRANSLATIONS_SETTING);
	if (value.get_type() == Variant::PACKED_STRING_ARRAY) {
		return value;
	}
	if (value.get_type() == Variant::ARRAY) {
		PackedStringArray paths;
		const Array array = value;
		for (int i = 0; i < array.size(); i++) {
			paths.push_back(String(array[i]));
		}
		return paths;
	}
	return PackedStringArray();
}

void save_translation_paths(const PackedStringArray &p_paths) {
	ProjectSettings::get_singleton()->set_setting(TRANSLATIONS_SETTING, p_paths);
	ProjectSettings::get_singleton()->save();
}

bool load_translation(const String &p_path, Ref<Translation> &r_translation, ToolResult &r_failure) {
	const String path = p_path.strip_edges();
	if (path.is_empty()) {
		r_failure = locale_failure("invalid_params", "translation path is required");
		return false;
	}
	r_translation = ResourceLoader::load(path, "Translation");
	if (r_translation.is_null()) {
		Dictionary data;
		data["path"] = path;
		r_failure = locale_failure("not_found", "translation resource was not found", data);
		return false;
	}
	return true;
}

Dictionary translation_summary(const Ref<Translation> &p_translation, const String &p_path) {
	Dictionary item;
	item["path"] = p_path;
	item["locale"] = p_translation->get_locale();
	item["message_count"] = p_translation->get_message_count();
	return item;
}

// G414: `localization.mutate` can write messages but nothing could find the
// strings the project actually asks to be translated, so a missing entry was
// invisible until a player saw the raw key.
struct SourceString {
	String text;
	String file;
	int line = 0;
};

void collect_source_files(const String &p_dir, Vector<String> &r_out, int p_limit) {
	if (int(r_out.size()) >= p_limit) {
		return;
	}
	Ref<DirAccess> dir = DirAccess::open(p_dir);
	if (dir.is_null()) {
		return;
	}
	dir->list_dir_begin();
	String entry = dir->get_next();
	while (!entry.is_empty() && int(r_out.size()) < p_limit) {
		if (entry.begins_with(".")) {
			entry = dir->get_next();
			continue;
		}
		const String full = p_dir.path_join(entry);
		if (dir->current_is_dir()) {
			collect_source_files(full, r_out, p_limit);
		} else {
			const String extension = entry.get_extension().to_lower();
			if (extension == "gd" || extension == "tscn") {
				r_out.push_back(full);
			}
		}
		entry = dir->get_next();
	}
	dir->list_dir_end();
}

String literal_after(const String &p_line, int p_from) {
	const int quote = p_line.find("\"", p_from);
	if (quote < 0) {
		return String();
	}
	const int close = p_line.find("\"", quote + 1);
	if (close < 0) {
		return String();
	}
	return p_line.substr(quote + 1, close - quote - 1);
}

void scan_translatable(const String &p_path, const String &p_text, Vector<SourceString> &r_out) {
	const PackedStringArray lines = p_text.split("\n");
	// Ordered longest-first so `tr_n(` is matched as a plural call instead of
	// being read as `tr(` followed by junk.
	const char *needles[] = { "tr_n(", "atr_n(", "tr(", "atr(", nullptr };
	for (int i = 0; i < lines.size(); i++) {
		const String &line = lines[i];
		if (line.strip_edges().begins_with("#")) {
			continue;
		}
		for (int n = 0; needles[n] != nullptr; n++) {
			const String needle = String::utf8(needles[n]);
			const bool plural = needle.contains("_n(");
			int from = 0;
			while (r_out.size() < 4000) {
				const int at = line.find(needle, from);
				if (at < 0) {
					break;
				}
				from = at + needle.length();
				if (at > 0) {
					const char32_t before = line[at - 1];
					if ((before >= 'a' && before <= 'z') || (before >= 'A' && before <= 'Z') || before == '_') {
						continue;
					}
				}
				const int cursor = at + needle.length();
				const String literal = literal_after(line, cursor);
				if (literal.is_empty()) {
					continue;
				}
				SourceString item;
				item.text = literal;
				item.file = p_path;
				item.line = i + 1;
				r_out.push_back(item);
				if (!plural) {
					continue;
				}
				const int comma = line.find(",", cursor);
				if (comma < 0) {
					continue;
				}
				const String second = literal_after(line, comma);
				if (!second.is_empty() && second != literal) {
					SourceString extra;
					extra.text = second;
					extra.file = p_path;
					extra.line = i + 1;
					r_out.push_back(extra);
				}
			}
		}
	}
}

} // namespace

ToolResult tool_localization_query(ToolContext &p_ctx) {
	TranslationServer *server = TranslationServer::get_singleton();
	const String action = String(p_ctx.args.get("action", "summary")).strip_edges().to_lower();
	const PackedStringArray paths = translation_paths();
	if (action == "extract") {
		const bool include_addons = p_ctx.args.has("include_addons") && bool(p_ctx.args["include_addons"]);
		Vector<String> files;
		collect_source_files("res://", files, 2000);
		Vector<SourceString> strings;
		int files_scanned = 0;
		for (int i = 0; i < files.size(); i++) {
			if (!include_addons && files[i].begins_with("res://addons/")) {
				continue;
			}
			Ref<FileAccess> file = FileAccess::open(files[i], FileAccess::READ);
			if (file.is_null()) {
				continue;
			}
			files_scanned++;
			scan_translatable(files[i], file->get_as_utf8_string(), strings);
		}
		HashSet<String> known;
		int resources = 0;
		for (int i = 0; i < paths.size(); i++) {
			const Ref<Translation> translation = ResourceLoader::load(paths[i], "Translation");
			if (translation.is_null()) {
				continue;
			}
			resources++;
			List<StringName> messages;
			translation->get_message_list(&messages);
			for (const StringName &message : messages) {
				known.insert(String(message));
			}
		}
		Array missing;
		HashSet<String> seen_missing;
		HashSet<String> used;
		for (int i = 0; i < strings.size(); i++) {
			used.insert(strings[i].text);
			if (known.has(strings[i].text) || seen_missing.has(strings[i].text) || missing.size() >= 200) {
				continue;
			}
			seen_missing.insert(strings[i].text);
			Dictionary item;
			item["text"] = strings[i].text;
			item["file"] = strings[i].file;
			item["line"] = strings[i].line;
			missing.push_back(item);
		}
		Array unused;
		for (const String &message : known) {
			if (!used.has(message) && unused.size() < 200) {
				unused.push_back(message);
			}
		}
		Dictionary data;
		data["action"] = "extract";
		data["source_strings"] = strings.size();
		data["unique_strings"] = used.size();
		data["known_messages"] = known.size();
		data["translation_resources"] = resources;
		data["missing"] = missing;
		data["missing_count"] = missing.size();
		data["unused"] = unused;
		data["unused_count"] = unused.size();
		data["files_scanned"] = files_scanned;
		if (paths.is_empty()) {
			data["hint"] = "No translation resources are registered, so every string counts as missing: add one with localization.mutate translation.add first.";
		}
		return ToolResult::success(data);
	}
	Dictionary data;
	data["locale"] = server != nullptr ? server->get_locale() : String();
	Array locales;
	if (server != nullptr) {
		const PackedStringArray loaded = server->get_loaded_locales();
		for (int i = 0; i < loaded.size(); i++) {
			locales.push_back(loaded[i]);
		}
	}
	data["loaded_locales"] = locales;
	Array translations;
	for (int i = 0; i < paths.size(); i++) {
		const String path = paths[i];
		Ref<Translation> translation = ResourceLoader::load(path, "Translation");
		if (translation.is_null()) {
			Dictionary item;
			item["path"] = path;
			item["missing"] = true;
			translations.push_back(item);
			continue;
		}
		Dictionary item = translation_summary(translation, path);
		if (p_ctx.args.has("include_messages") && bool(p_ctx.args["include_messages"])) {
			List<StringName> messages;
			translation->get_message_list(&messages);
			Array keys;
			for (const StringName &message : messages) {
				if (keys.size() >= LOCALE_MAX_MESSAGES) {
					break;
				}
				keys.push_back(String(message));
			}
			item["messages"] = keys;
		}
		translations.push_back(item);
	}
	data["translations"] = translations;
	data["translation_count"] = translations.size();
	return ToolResult::success(data);
}

ToolResult tool_localization_mutate(ToolContext &p_ctx) {
	if (!p_ctx.args.has("operations") || p_ctx.args["operations"].get_type() != Variant::ARRAY) {
		return locale_failure("invalid_params", "operations must be an array");
	}
	const Array operations = p_ctx.args["operations"];
	if (operations.size() > LOCALE_MAX_OPERATIONS) {
		return locale_failure("too_large", "too many operations");
	}
	TranslationServer *server = TranslationServer::get_singleton();
	if (server == nullptr) {
		return locale_failure("precondition_failed", "translation server is not available");
	}
	Array preview;
	PackedStringArray paths = translation_paths();
	for (int i = 0; i < operations.size(); i++) {
		if (operations[i].get_type() != Variant::DICTIONARY) {
			return locale_failure("invalid_params", "operation must be a dictionary");
		}
		const Dictionary operation = operations[i];
		const String kind = String(operation.get("kind", "")).strip_edges();
		Dictionary item;
		item["kind"] = kind;
		if (kind == "locale.set") {
			const String locale = String(operation.get("locale", "")).strip_edges();
			if (locale.is_empty()) {
				return locale_failure("invalid_params", "locale.set needs locale");
			}
			item["locale"] = locale;
			if (!p_ctx.dry_run) {
				server->set_locale(locale);
			}
			preview.push_back(item);
			continue;
		}
		if (kind == "translation.add") {
			const String path = String(operation.get("path", "")).strip_edges();
			if (path.is_empty()) {
				return locale_failure("invalid_params", "translation.add needs path");
			}
			Ref<Translation> translation = ResourceLoader::load(path, "Translation");
			if (translation.is_null()) {
				const String locale = String(operation.get("locale", "en")).strip_edges();
				translation.instantiate();
				translation->set_locale(locale);
				if (!p_ctx.dry_run) {
					const Error saved = ResourceSaver::save(translation, path);
					if (saved != OK) {
						Dictionary data;
						data["path"] = path;
						data["error"] = int(saved);
						return locale_failure("write_failed", "translation could not be saved", data);
					}
				}
			}
			item["path"] = path;
			item["locale"] = translation->get_locale();
			if (!p_ctx.dry_run) {
				server->add_translation(translation);
				if (!paths.has(path)) {
					paths.push_back(path);
					save_translation_paths(paths);
				}
			}
			preview.push_back(item);
			continue;
		}
		if (kind == "translation.remove") {
			const String path = String(operation.get("path", "")).strip_edges();
			Ref<Translation> translation = ResourceLoader::load(path, "Translation");
			if (translation.is_null()) {
				Dictionary data;
				data["path"] = path;
				return locale_failure("not_found", "translation resource was not found", data);
			}
			item["path"] = path;
			if (!p_ctx.dry_run) {
				server->remove_translation(translation);
				PackedStringArray next;
				for (int j = 0; j < paths.size(); j++) {
					if (paths[j] != path) {
						next.push_back(paths[j]);
					}
				}
				paths = next;
				save_translation_paths(paths);
			}
			preview.push_back(item);
			continue;
		}
		if (kind == "message.set" || kind == "message.remove") {
			const String path = String(operation.get("path", "")).strip_edges();
			Ref<Translation> translation;
			ToolResult failure;
			if (!load_translation(path, translation, failure)) {
				return failure;
			}
			const String key = String(operation.get("key", "")).strip_edges();
			if (key.is_empty()) {
				return locale_failure("invalid_params", "message operation needs key");
			}
			const String context = String(operation.get("context", ""));
			item["path"] = path;
			item["key"] = key;
			item["context"] = context;
			Ref<Translation> working = translation;
			if (p_ctx.dry_run) {
				working = translation->duplicate(true);
			}
			if (kind == "message.remove") {
				working->erase_message(key, context);
			} else {
				const String value = String(operation.get("value", ""));
				working->add_message(key, value, context);
				item["value"] = value;
			}
			if (!p_ctx.dry_run) {
				const Error saved = ResourceSaver::save(translation, path);
				if (saved != OK) {
					Dictionary data;
					data["path"] = path;
					data["error"] = int(saved);
					return locale_failure("write_failed", "translation could not be saved", data);
				}
			}
			preview.push_back(item);
			continue;
		}
		return locale_failure("invalid_params", "unsupported localization operation");
	}
	Dictionary data;
	data["changes"] = preview;
	data["count"] = preview.size();
	if (p_ctx.dry_run) {
		data["dry_run"] = true;
	}
	data["undo_recorded"] = false;
	return ToolResult::success(data);
}

} // namespace agent

