/**************************************************************************/
/*  editor_atmosphere.h                                                   */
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

#pragma once

#include "scene/gui/control.h"

class ColorRect;
class ShaderMaterial;
class Theme;

// A full-window ambient layer for the editor. It is intentionally independent
// from the editor Theme resource: a Theme can recolor surfaces, but it cannot
// animate a backdrop behind every dock.
class EditorAtmosphere : public Control {
public:
	struct Palette {
		Color top;
		Color bottom;
		Color glow;
		Color accent;
		Color surface;
		Color surface_alt;
		Color border;
		// Secondary accent used by worlds that pair two hues (neon cyan/magenta,
		// ice blue/violet, ...). Kept separate from `glow` so backdrops and UI can
		// pick which of the two carries the emphasis.
		Color accent2;
	};

	// Complete editor look for the curated themes: beyond the ambient backdrop,
	// these drive the generated editor base colour, contrast and syntax palette
	// so the script editor, inspector and agent dock all belong to one system.
	struct EditorSpec {
		Color base_color;
		float contrast = 0.10f;
		Color editor_bg;
		Color text;
		Color text_muted;
		Color keyword;
		Color control_flow;
		Color string;
		Color number;
		Color function;
		Color type;
		Color comment;
		Color symbol;
	};

private:
	ColorRect *backdrop = nullptr;
	Ref<ShaderMaterial> material;
	String style_id = "graphite";
	float last_aspect = 0.0f;

	void _update_aspect();

public:
	EditorAtmosphere();

	void set_style(const String &p_style);
	String get_style() const { return style_id; }

	// Shared palette authority for the editor theme post-process and the Agent
	// dock, so every surface in the window agrees on its tint.
	static String normalize_style(const String &p_style);
	static String current_style();
	static String display_name(const String &p_style);
	static Palette get_palette(const String &p_style);
	// Full editor/syntax specification for curated themes. `base_color.a == 0`
	// means the legacy atmosphere that only tints the backdrop.
	static EditorSpec get_editor_spec(const String &p_style);
	static bool has_editor_spec(const String &p_style);
	// Shared shape language per world: square manga paper, smooth ice, sharp
	// neon, forged metal. Both the editor chrome and the Agent dock read it so a
	// theme reads as one material rather than a recolour.
	static int corner_radius(const String &p_style);
	// Shader branch index for a style; usable by preview widgets that reuse the
	// same backdrop vocabulary.
	static int shader_mode(const String &p_style);
	static void apply_to_theme(const Ref<Theme> &p_theme, const String &p_style);
};
