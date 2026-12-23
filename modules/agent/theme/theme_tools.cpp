/**************************************************************************/
/*  theme_tools.cpp                                                       */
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

#include "theme/theme_tools.h"

#include "agent_host.h"

#include "core/io/resource_loader.h"
#include "core/io/resource_saver.h"
#include "scene/resources/font.h"
#include "scene/resources/style_box.h"
#include "scene/resources/style_box_flat.h"
#include "scene/resources/theme.h"

namespace agent {

namespace {

constexpr int THEME_MAX_OPERATIONS = 256;

ToolResult theme_failure(const String &p_code, const String &p_message, const Dictionary &p_data = Dictionary()) {
	return ToolResult::failure(p_code, p_message, p_data);
}

ToolResult theme_path(ToolContext &p_ctx, const Dictionary &p_args, String &r_path, String &r_absolute) {
	const String path = String(p_args.get("path", "")).strip_edges();
	if (path.is_empty()) {
		return theme_failure("invalid_params", "path is required");
	}
	const PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(path);
	if (!resolved.ok) {
		Dictionary data;
		data["path"] = path;
		data["reason"] = resolved.error_code;
		return theme_failure(resolved.error_code, resolved.error_message, data);
	}
	r_path = resolved.logical;
	r_absolute = resolved.absolute;
	return ToolResult::success(Dictionary());
}

String color_text(const Color &p_color) {
	return p_color.to_html(true);
}

Dictionary theme_values(Theme *p_theme, const String &p_type, bool p_include_values, bool p_include_defaults) {
	Dictionary out;
	Array colors;
	List<StringName> list;
	p_theme->get_color_list(p_type, &list);
	for (const StringName &name : list) {
		Dictionary item;
		item["name"] = String(name);
		if (p_include_values) {
			item["value"] = color_text(p_theme->get_color(name, p_type));
		}
		colors.push_back(item);
	}
	out["colors"] = colors;
	Array constants;
	list.clear();
	p_theme->get_constant_list(p_type, &list);
	for (const StringName &name : list) {
		Dictionary item;
		item["name"] = String(name);
		if (p_include_values) {
			item["value"] = p_theme->get_constant(name, p_type);
		}
		constants.push_back(item);
	}
	out["constants"] = constants;
	Array font_sizes;
	list.clear();
	p_theme->get_font_size_list(p_type, &list);
	for (const StringName &name : list) {
		Dictionary item;
		item["name"] = String(name);
		if (p_include_values) {
			item["value"] = p_theme->get_font_size(name, p_type);
		}
		font_sizes.push_back(item);
	}
	out["font_sizes"] = font_sizes;
	Array fonts;
	list.clear();
	p_theme->get_font_list(p_type, &list);
	for (const StringName &name : list) {
		Dictionary item;
		item["name"] = String(name);
		if (p_include_values) {
			Ref<Font> font = p_theme->get_font(name, p_type);
			item["resource"] = font.is_valid() ? font->get_path() : String();
		}
		fonts.push_back(item);
	}
	out["fonts"] = fonts;
	Array styleboxes;
	list.clear();
	p_theme->get_stylebox_list(p_type, &list);
	for (const StringName &name : list) {
		Dictionary item;
		item["name"] = String(name);
		if (p_include_values) {
			Ref<StyleBox> style = p_theme->get_stylebox(name, p_type);
			item["resource"] = style.is_valid() ? style->get_path() : String();
			item["class"] = style.is_valid() ? style->get_class() : String();
		}
		styleboxes.push_back(item);
	}
	out["styleboxes"] = styleboxes;
	if (p_include_defaults) {
		Array icons;
		list.clear();
		p_theme->get_icon_list(p_type, &list);
		for (const StringName &name : list) {
			icons.push_back(String(name));
		}
		out["icons"] = icons;
		Array sounds;
		list.clear();
		p_theme->get_sound_list(p_type, &list);
		for (const StringName &name : list) {
			sounds.push_back(String(name));
		}
		out["sounds"] = sounds;
	}
	return out;
}

bool set_stylebox_from_value(Theme *p_theme, const String &p_type, const String &p_name, const Variant &p_value,
		ToolResult &r_failure) {
	Ref<StyleBox> style;
	if (p_value.get_type() == Variant::STRING) {
		const String path = p_value;
		if (!path.is_empty()) {
			style = ResourceLoader::load(path, "StyleBox");
			if (style.is_null()) {
				Dictionary data;
				data["path"] = path;
				r_failure = theme_failure("not_found", "stylebox resource was not found", data);
				return false;
			}
		}
	} else if (p_value.get_type() == Variant::DICTIONARY) {
		Ref<StyleBoxFlat> flat;
		flat.instantiate();
		const Dictionary properties = p_value;
		const Array keys = properties.keys();
		for (int i = 0; i < keys.size(); i++) {
			const String key = keys[i];
			if (key == "bg_color") {
				flat->set_bg_color(Color::from_string(properties[key], Color()));
			} else if (key == "border_color") {
				flat->set_border_color(Color::from_string(properties[key], Color()));
			} else if (key == "border_width_left") {
				flat->set_border_width(SIDE_LEFT, int(properties[key]));
			} else if (key == "border_width_top") {
				flat->set_border_width(SIDE_TOP, int(properties[key]));
			} else if (key == "border_width_right") {
				flat->set_border_width(SIDE_RIGHT, int(properties[key]));
			} else if (key == "border_width_bottom") {
				flat->set_border_width(SIDE_BOTTOM, int(properties[key]));
			} else if (key == "corner_radius_top_left") {
				flat->set_corner_radius(CORNER_TOP_LEFT, int(properties[key]));
			} else if (key == "corner_radius_top_right") {
				flat->set_corner_radius(CORNER_TOP_RIGHT, int(properties[key]));
			} else if (key == "corner_radius_bottom_left") {
				flat->set_corner_radius(CORNER_BOTTOM_LEFT, int(properties[key]));
			} else if (key == "corner_radius_bottom_right") {
				flat->set_corner_radius(CORNER_BOTTOM_RIGHT, int(properties[key]));
			} else if (key == "content_margin_left") {
				flat->set_content_margin(SIDE_LEFT, float(properties[key]));
			} else if (key == "content_margin_top") {
				flat->set_content_margin(SIDE_TOP, float(properties[key]));
			} else if (key == "content_margin_right") {
				flat->set_content_margin(SIDE_RIGHT, float(properties[key]));
			} else if (key == "content_margin_bottom") {
				flat->set_content_margin(SIDE_BOTTOM, float(properties[key]));
			} else {
				Dictionary data;
				data["property"] = key;
				r_failure = theme_failure("invalid_params", "unsupported stylebox property", data);
				return false;
			}
		}
		style = flat;
	} else if (p_value.get_type() == Variant::NIL) {
		style = Ref<StyleBox>();
	} else {
		r_failure = theme_failure("invalid_params", "stylebox value must be a path, dictionary or null");
		return false;
	}
	p_theme->set_stylebox(p_name, p_type, style);
	return true;
}

bool apply_theme_operation(Theme *p_theme, const Dictionary &p_operation, ToolResult &r_failure) {
	const String kind = String(p_operation.get("kind", "")).strip_edges();
	const String type = String(p_operation.get("type", "")).strip_edges();
	const String name = String(p_operation.get("name", "")).strip_edges();
	if (kind.is_empty() || type.is_empty()) {
		r_failure = theme_failure("invalid_params", "operation needs kind and type");
		return false;
	}
	if (kind == "color.set") {
		if (name.is_empty() || !p_operation.has("value")) {
			r_failure = theme_failure("invalid_params", "color.set needs name and value");
			return false;
		}
		const Variant raw_color = p_operation["value"];
		if (raw_color.get_type() != Variant::STRING) {
			r_failure = theme_failure("invalid_params", "color.set value must be a color string");
			return false;
		}
		const Color color = Color::from_string(String(raw_color).strip_edges(), Color(-1, -1, -1, -1));
		if (color.r < 0.0f) {
			r_failure = theme_failure("invalid_params", "color.set value is not a Godot color string");
			return false;
		}
		p_theme->set_color(name, type, color);
		return true;
	}
	if (kind == "constant.set") {
		if (name.is_empty() || !p_operation.has("value")) {
			r_failure = theme_failure("invalid_params", "constant.set needs name and value");
			return false;
		}
		p_theme->set_constant(name, type, int(p_operation["value"]));
		return true;
	}
	if (kind == "font_size.set") {
		if (name.is_empty() || !p_operation.has("value")) {
			r_failure = theme_failure("invalid_params", "font_size.set needs name and value");
			return false;
		}
		p_theme->set_font_size(name, type, int(p_operation["value"]));
		return true;
	}
	if (kind == "font.set") {
		if (name.is_empty()) {
			r_failure = theme_failure("invalid_params", "font.set needs name");
			return false;
		}
		Ref<Font> font;
		if (p_operation.has("value") && p_operation["value"].get_type() == Variant::STRING) {
			const String path = p_operation["value"];
			if (!path.is_empty()) {
				font = ResourceLoader::load(path, "Font");
				if (font.is_null()) {
					Dictionary data;
					data["path"] = path;
					r_failure = theme_failure("not_found", "font resource was not found", data);
					return false;
				}
			}
		}
		p_theme->set_font(name, type, font);
		return true;
	}
	if (kind == "stylebox.set") {
		if (name.is_empty()) {
			r_failure = theme_failure("invalid_params", "stylebox.set needs name");
			return false;
		}
		return set_stylebox_from_value(p_theme, type, name, p_operation.get("value", Variant()), r_failure);
	}
	if (kind == "item.remove") {
		const String item_kind = String(p_operation.get("item_kind", ""));
		if (name.is_empty() || item_kind.is_empty()) {
			r_failure = theme_failure("invalid_params", "item.remove needs name and item_kind");
			return false;
		}
		if (item_kind == "color") {
			p_theme->clear_color(name, type);
		} else if (item_kind == "constant") {
			p_theme->clear_constant(name, type);
		} else if (item_kind == "font") {
			p_theme->clear_font(name, type);
		} else if (item_kind == "font_size") {
			p_theme->clear_font_size(name, type);
		} else if (item_kind == "stylebox") {
			p_theme->clear_stylebox(name, type);
		} else {
			r_failure = theme_failure("invalid_params", "unsupported item_kind");
			return false;
		}
		return true;
	}
	r_failure = theme_failure("invalid_params", "unsupported theme operation kind");
	return false;
}

} // namespace

ToolResult tool_theme_query(ToolContext &p_ctx) {
	String path;
	String absolute;
	ToolResult path_result = theme_path(p_ctx, p_ctx.args, path, absolute);
	if (!path_result.ok) {
		return path_result;
	}
	Ref<Theme> theme = ResourceLoader::load(path, "Theme");
	if (theme.is_null()) {
		Dictionary data;
		data["path"] = path;
		return theme_failure("not_found", "theme resource was not found", data);
	}
	const bool include_values = p_ctx.args.has("include_values") ? bool(p_ctx.args["include_values"]) : true;
	const bool include_defaults = p_ctx.args.has("include_defaults") ? bool(p_ctx.args["include_defaults"]) : true;
	Array types;
	List<StringName> type_list;
	theme->get_type_list(&type_list);
	Dictionary type_values;
	for (const StringName &type : type_list) {
		types.push_back(String(type));
		type_values[String(type)] = theme_values(theme.ptr(), type, include_values, include_defaults);
	}
	Dictionary data;
	data["path"] = path;
	data["types"] = types;
	data["type_count"] = types.size();
	data["values"] = type_values;
	return ToolResult::success(data);
}

ToolResult tool_theme_mutate(ToolContext &p_ctx) {
	String path;
	String absolute;
	ToolResult path_result = theme_path(p_ctx, p_ctx.args, path, absolute);
	if (!path_result.ok) {
		return path_result;
	}
	if (!p_ctx.args.has("operations") || p_ctx.args["operations"].get_type() != Variant::ARRAY) {
		return theme_failure("invalid_params", "operations must be an array");
	}
	const Array operations = p_ctx.args["operations"];
	if (operations.size() > THEME_MAX_OPERATIONS) {
		return theme_failure("too_large", "too many operations");
	}
	for (int i = 0; i < operations.size(); i++) {
		if (operations[i].get_type() != Variant::DICTIONARY) {
			return theme_failure("invalid_params", "operation must be a dictionary");
		}
	}
	Ref<Theme> theme = ResourceLoader::load(path, "Theme");
	const bool create = p_ctx.args.has("create") ? bool(p_ctx.args["create"]) : false;
	if (theme.is_null() && !create) {
		Dictionary data;
		data["path"] = path;
		return theme_failure("not_found", "theme resource was not found", data);
	}
	if (theme.is_null()) {
		theme.instantiate();
	}
	Ref<Theme> working = theme;
	if (p_ctx.dry_run) {
		working = theme->duplicate(true);
	}
	ToolResult failure;
	for (int i = 0; i < operations.size(); i++) {
		if (!apply_theme_operation(working.ptr(), operations[i], failure)) {
			return failure;
		}
	}
	if (p_ctx.dry_run) {
		Dictionary data;
		data["path"] = path;
		data["operations"] = operations.size();
		data["dry_run"] = true;
		data["undo_recorded"] = false;
		return ToolResult::success(data);
	}
	const bool save = p_ctx.args.has("save") ? bool(p_ctx.args["save"]) : true;
	Error saved = OK;
	if (save) {
		saved = ResourceSaver::save(theme, path);
		if (saved != OK) {
			Dictionary data;
			data["path"] = path;
			data["error"] = int(saved);
			return theme_failure("write_failed", "theme could not be saved", data);
		}
	}
	Dictionary data;
	data["path"] = path;
	data["operations"] = operations.size();
	data["saved"] = save ? saved == OK : false;
	data["undo_recorded"] = false;
	return ToolResult::success(data);
}

} // namespace agent
