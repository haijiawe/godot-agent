#pragma once

#include "core/math/color.h"
#include "core/object/callable_mp.h"
#include "ui/shared/ui_names.h"
#include "core/templates/vector.h"
#include "scene/gui/control.h"

namespace agent {

using namespace ui_names;

// The dock's animated atmosphere is deliberately a separate Control: it owns
// no layout and never takes input. The dock inserts it into the content stack
// after the page box, while the history drawer and native popups are added
// later and therefore stay above it.
class AgentAtmosphere : public Control {
public:
	enum Mode {
		MODE_NONE = 0,
		MODE_STARRY = 1,
		MODE_OCEAN = 2,
		MODE_SAKURA = 3,
		MODE_ARCADE = 4,
		MODE_EMBER = 5,
		MODE_FROST = 6,
		MODE_KYOTO = 7,
	};

private:
	struct Star {
		Vector2 position;
		float phase = 0.0f;
		float speed = 1.0f;
		float radius = 1.0f;
		Color color;
	};
	struct Bubble {
		float x = 0.0f;
		float phase = 0.0f;
		float speed = 0.1f;
		float radius = 2.0f;
	};
	struct Petal {
		float x = 0.0f;
		float phase = 0.0f;
		float speed = 0.1f;
		float size = 4.0f;
	};

	int mode = MODE_NONE;
	float elapsed = 0.0f;
	Vector<Star> stars;
	Vector<Bubble> bubbles;
	Vector<Petal> petals;

	static float _hash01(int p_index, int p_salt) {
		return float(Math::fposmod(Math::sin(p_index * 12.9898f + p_salt * 78.233f) * 43758.5453f, 1.0f));
	}

	void _regenerate() {
		stars.clear();
		bubbles.clear();
		petals.clear();
		if (mode == MODE_STARRY) {
			const Color palette[4] = {
				Color(0.78f, 0.86f, 1.0f),
				Color(1.0f, 0.88f, 0.70f),
				Color(0.72f, 0.62f, 1.0f),
				Color(0.88f, 0.96f, 1.0f),
			};
			for (int i = 0; i < 48; i++) {
				Star star;
				star.position = Vector2(_hash01(i, 1), _hash01(i, 2));
				star.phase = _hash01(i, 3) * float(Math::TAU);
				star.speed = 0.45f + _hash01(i, 4) * 1.35f;
				star.radius = 0.5f + _hash01(i, 5) * 1.4f;
				star.color = palette[i % 4];
				stars.push_back(star);
			}
		} else if (mode == MODE_OCEAN) {
			for (int i = 0; i < 12; i++) {
				Bubble bubble;
				bubble.x = _hash01(i, 11);
				bubble.phase = _hash01(i, 12) * 1.3f;
				bubble.speed = 0.035f + _hash01(i, 13) * 0.085f;
				bubble.radius = 1.2f + _hash01(i, 14) * 3.4f;
				bubbles.push_back(bubble);
			}
		} else if (mode == MODE_SAKURA) {
			for (int i = 0; i < 18; i++) {
				Petal petal;
				petal.x = _hash01(i, 21);
				petal.phase = _hash01(i, 22) * 1.4f;
				petal.speed = 0.022f + _hash01(i, 23) * 0.055f;
				petal.size = 3.0f + _hash01(i, 24) * 5.0f;
				petals.push_back(petal);
			}
		} else if (mode == MODE_EMBER) {
			for (int i = 0; i < 22; i++) {
				Star spark;
				spark.position = Vector2(_hash01(i, 31), _hash01(i, 32));
				spark.phase = _hash01(i, 33) * 6.283f;
				spark.speed = 0.10f + _hash01(i, 34) * 0.16f;
				spark.radius = 0.8f + _hash01(i, 35) * 1.6f;
				spark.color = i % 3 == 0 ? Color(1.0f, 0.84f, 0.48f) : Color(1.0f, 0.52f, 0.20f);
				stars.push_back(spark);
			}
		} else if (mode == MODE_FROST) {
			for (int i = 0; i < 28; i++) {
				Star flake;
				flake.position = Vector2(_hash01(i, 41), _hash01(i, 42));
				flake.phase = _hash01(i, 43) * 6.283f;
				flake.speed = 0.035f + _hash01(i, 44) * 0.055f;
				flake.radius = 0.9f + _hash01(i, 45) * 1.7f;
				flake.color = Color(0.86f, 0.95f, 1.0f);
				stars.push_back(flake);
			}
		} else if (mode == MODE_KYOTO) {
			// Kyoto Ink is painted procedurally (static ripples + sun disc), so no
			// particles are needed.
		} else if (mode == MODE_ARCADE) {
			for (int i = 0; i < 18; i++) {
				Star star;
				star.position = Vector2(_hash01(i, 51), _hash01(i, 52) * 0.55f);
				star.phase = _hash01(i, 53) * 6.283f;
				star.speed = 0.30f + _hash01(i, 54) * 0.80f;
				star.radius = 0.5f + _hash01(i, 55) * 0.9f;
				star.color = i % 3 == 0 ? Color(0.73f, 0.60f, 0.97f) : Color(0.54f, 0.87f, 1.0f);
				stars.push_back(star);
			}
		}
		queue_redraw();
	}

	void _draw_vertical_gradient(const Color &p_top, const Color &p_bottom) {
		const Size2 s = get_size();
		if (s.x <= 0 || s.y <= 0) {
			return;
		}
		PackedVector2Array points;
		points.push_back(Vector2(0, 0));
		points.push_back(Vector2(s.x, 0));
		points.push_back(Vector2(s.x, s.y));
		points.push_back(Vector2(0, s.y));
		PackedColorArray colors;
		colors.push_back(p_top);
		colors.push_back(p_top);
		colors.push_back(p_bottom);
		colors.push_back(p_bottom);
		draw_polygon(points, colors);
	}

	void _draw_stars() {
		const Size2 s = get_size();
		if (s.x <= 0 || s.y <= 0) {
			return;
		}
		// A quiet wash and a handful of stars. The conversation stays the
		// brightest layer; the sky is a watermark, not a poster.
		_draw_vertical_gradient(Color(0.010f, 0.014f, 0.035f, 0.20f),
				Color(0.010f, 0.014f, 0.035f, 0.0f));

		const Vector2 constellation[4] = {
			Vector2(s.x * 0.12f, s.y * 0.10f),
			Vector2(s.x * 0.22f, s.y * 0.15f),
			Vector2(s.x * 0.18f, s.y * 0.26f),
			Vector2(s.x * 0.31f, s.y * 0.23f),
		};
		for (int i = 0; i < 3; i++) {
			draw_line(constellation[i], constellation[i + 1],
					Color(0.55f, 0.78f, 1.0f, 0.075f), 0.8f, true);
		}
		for (int i = 0; i < 4; i++) {
			draw_circle(constellation[i], i == 0 ? 1.8f : 1.2f,
					Color(0.78f, 0.90f, 1.0f, 0.42f));
		}

		for (int i = 0; i < stars.size(); i++) {
			const Star &star = stars[i];
			const float twinkle = 0.5f + 0.5f * float(Math::sin(elapsed * star.speed + star.phase));
			Color c = star.color;
			c.a = 0.05f + 0.20f * twinkle;
			draw_circle(star.position * s, star.radius * 0.85f, c);
		}
	}

	void _draw_ocean() {
		const Size2 s = get_size();
		if (s.x <= 0 || s.y <= 0) {
			return;
		}
		// A dark-water wash, two surface lines and a few rising bubbles. The
		// old version read as an aquarium; this reads as a calm dock at depth.
		_draw_vertical_gradient(Color(0.010f, 0.045f, 0.055f, 0.18f),
				Color(0.010f, 0.045f, 0.055f, 0.0f));

		for (int band = 0; band < 2; band++) {
			PackedVector2Array wave;
			for (int i = 0; i <= 30; i++) {
				const float x = s.x * float(i) / 30.0f;
				const float y = s.y * (0.075f + band * 0.028f) +
						float(Math::sin(x * 0.025f + elapsed * (0.55f + band * 0.12f) + band * 1.6f)) *
								(1.8f + band * 1.0f);
				wave.push_back(Vector2(x, y));
			}
			draw_polyline(wave, Color(0.55f, 0.92f, 0.95f, 0.075f - band * 0.025f),
					band == 0 ? 1.2f : 0.8f, true);
		}

		for (int ribbon = 0; ribbon < 4; ribbon++) {
			PackedVector2Array line;
			for (int i = 0; i <= 28; i++) {
				const float x = s.x * float(i) / 28.0f;
				const float y = s.y * (0.16f + ribbon * 0.075f) +
						float(Math::sin(x * 0.020f + elapsed * (0.12f + ribbon * 0.02f) + ribbon * 2.1f)) *
								(5.0f + ribbon * 2.0f);
				line.push_back(Vector2(x, y));
			}
			draw_polyline(line, Color(0.42f, 0.88f, 0.92f, 0.022f), 3.0f, true);
		}

		for (int i = 0; i < bubbles.size(); i++) {
			const Bubble &bubble = bubbles[i];
			const float cycle = Math::fposmod(bubble.phase + elapsed * bubble.speed, 1.25f);
			const Vector2 p(s.x * (bubble.x + float(Math::sin(elapsed * 0.8f + bubble.phase * 6.0f)) * 0.014f),
					s.y * (1.08f - cycle));
			if (p.y < -8.0f || p.y > s.y + 8.0f) {
				continue;
			}
			draw_circle(p, bubble.radius * 0.8f, Color(0.55f, 0.94f, 1.0f, 0.055f));
			draw_arc(p, bubble.radius * 0.8f, 0, float(Math::TAU), 14,
					Color(0.78f, 1.0f, 1.0f, 0.14f), 0.8f, true);
		}
	}

	void _draw_sakura() {
		const Size2 s = get_size();
		if (s.x <= 0 || s.y <= 0) {
			return;
		}
		// One magenta wash, one hard panel edge and a few petals. The manga
		// language lives in the shape and accent, not in art under the text.
		_draw_vertical_gradient(Color(0.065f, 0.015f, 0.055f, 0.18f),
				Color(0.065f, 0.015f, 0.055f, 0.0f));

		PackedVector2Array panel;
		panel.push_back(Vector2(s.x * 0.68f, 0));
		panel.push_back(Vector2(s.x, 0));
		panel.push_back(Vector2(s.x, s.y * 0.28f));
		draw_colored_polygon(panel, Color(0.16f, 0.86f, 1.0f, 0.020f));

		const Vector2 slash_a(s.x * 0.55f, 0);
		const Vector2 slash_b(s.x, s.y * 0.34f);
		draw_line(slash_a, slash_b, Color(1.0f, 0.16f, 0.48f, 0.055f), 1.0f, true);
		draw_line(slash_a + Vector2(0, 3), slash_b + Vector2(0, 3),
				Color(0.14f, 0.86f, 1.0f, 0.035f), 1.0f, true);

		for (int gy = 0; gy < 7; gy++) {
			for (int gx = 0; gx < 8; gx++) {
				const float px = s.x * (0.03f + gx * 0.035f) +
						float(Math::sin(gy * 0.9f + elapsed * 0.15f)) * 1.0f;
				const float py = s.y * (0.80f + gy * 0.024f);
				draw_circle(Vector2(px, py), 0.7f, Color(1.0f, 0.30f, 0.66f, 0.022f));
			}
		}

		for (int i = 0; i < petals.size(); i++) {
			const Petal &petal = petals[i];
			const float cycle = Math::fposmod(petal.phase + elapsed * petal.speed, 1.25f);
			const Vector2 center(
					s.x * (petal.x + float(Math::sin(elapsed * 0.55f + petal.phase * 5.0f)) * 0.035f),
					s.y * (cycle - 0.12f));
			if (center.y < -20.0f || center.y > s.y + 20.0f) {
				continue;
			}
			const float angle = elapsed * 0.7f + petal.phase * 4.0f;
			const Vector2 dir(Math::cos(angle), Math::sin(angle));
			const Vector2 perp(-dir.y, dir.x);
			PackedVector2Array shape;
			shape.push_back(center + dir * petal.size * 0.7f);
			shape.push_back(center + perp * petal.size * 0.44f);
			shape.push_back(center - dir * petal.size * 0.55f);
			shape.push_back(center - perp * petal.size * 0.44f);
			Color c(1.0f, 0.44f, 0.68f, 0.16f + 0.10f * (0.5f + 0.5f * float(Math::sin(elapsed + i))));
			draw_colored_polygon(shape, c);
		}
	}

	void _draw_arcade() {
		const Size2 s = get_size();
		if (s.x <= 0 || s.y <= 0) {
			return;
		}
		// Tokyo Night navy wash with a single quiet horizon line and a whisper of
		// perspective grid. The old striped sunset was a poster; the dock should
		// read as a calm tool with the accent living in selection and focus.
		_draw_vertical_gradient(Color(0.055f, 0.075f, 0.165f, 0.16f),
				Color(0.035f, 0.045f, 0.105f, 0.04f));
		const float horizon = s.y * 0.80f;
		draw_line(Vector2(0, horizon), Vector2(s.x, horizon),
				Color(0.48f, 0.64f, 0.97f, 0.10f), 1.0f, true);
		for (int i = 0; i <= 8; i++) {
			const float x = s.x * float(i) / 8.0f;
			draw_line(Vector2(s.x * 0.5f, horizon), Vector2(x, s.y),
					Color(0.48f, 0.64f, 0.97f, 0.035f), 0.8f, true);
		}
		for (int i = 0; i < 4; i++) {
			const float depth = Math::fposmod(float(i) / 4.0f + elapsed * 0.025f, 1.0f);
			const float y = horizon + (s.y - horizon) * depth;
			draw_line(Vector2(0, y), Vector2(s.x, y),
					Color(0.48f, 0.64f, 0.97f, 0.028f * (1.0f - depth)), 0.8f, true);
		}
		// A few slow pixel stars.
		for (int i = 0; i < stars.size(); i++) {
			const Star &star = stars[i];
			const float twinkle = 0.5f + 0.5f * float(Math::sin(elapsed * star.speed + star.phase));
			Color c = star.color;
			c.a = 0.04f + 0.12f * twinkle;
			draw_circle(star.position * s, star.radius * 0.7f, c);
		}
	}

	void _draw_ember() {
		const Size2 s = get_size();
		if (s.x <= 0 || s.y <= 0) {
			return;
		}
		_draw_vertical_gradient(Color(0.20f, 0.10f, 0.05f, 0.12f),
				Color(0.06f, 0.03f, 0.02f, 0.0f));
		for (int i = 0; i < 5; i++) {
			const float pulse = 0.5f + 0.5f * float(Math::sin(elapsed * 0.8f + i * 1.3f));
			draw_circle(Vector2(s.x * (0.12f + i * 0.19f), s.y * 0.92f),
					s.y * (0.16f + 0.05f * pulse), Color(1.0f, 0.40f, 0.12f, 0.035f + 0.02f * pulse));
		}
		for (int i = 0; i < stars.size(); i++) {
			const Star &spark = stars[i];
			const float cycle = Math::fposmod(spark.phase + elapsed * spark.speed, 1.0f);
			const Vector2 p(s.x * (spark.position.x + float(Math::sin(elapsed * 0.9f + spark.phase)) * 0.02f),
					s.y * (1.04f - cycle));
			const float fade = 1.0f - cycle;
			Color c = spark.color;
			c.a = 0.10f + 0.34f * fade;
			draw_circle(p, spark.radius * (0.6f + 0.4f * fade), c);
		}
	}

	void _draw_frost() {
		const Size2 s = get_size();
		if (s.x <= 0 || s.y <= 0) {
			return;
		}
		_draw_vertical_gradient(Color(0.06f, 0.13f, 0.20f, 0.11f),
				Color(0.02f, 0.05f, 0.10f, 0.0f));
		const Vector2 crystal(s.x * 0.82f, s.y * 0.20f);
		for (int i = 0; i < 6; i++) {
			const float a = float(i) * Math::PI / 3.0f + 0.25f;
			const Vector2 d(Math::cos(a), Math::sin(a));
			draw_line(crystal, crystal + d * s.y * 0.18f, Color(0.72f, 0.93f, 1.0f, 0.055f), 1.0f, true);
			draw_line(crystal + d * s.y * 0.09f, crystal + d * s.y * 0.12f + Vector2(-d.y, d.x) * s.y * 0.03f,
					Color(0.80f, 0.72f, 1.0f, 0.045f), 0.8f, true);
			draw_line(crystal + d * s.y * 0.09f, crystal + d * s.y * 0.12f - Vector2(-d.y, d.x) * s.y * 0.03f,
					Color(0.80f, 0.72f, 1.0f, 0.045f), 0.8f, true);
		}
		for (int ribbon = 0; ribbon < 2; ribbon++) {
			PackedVector2Array line;
			for (int i = 0; i <= 26; i++) {
				const float x = s.x * float(i) / 26.0f;
				const float y = s.y * (0.16f + ribbon * 0.10f) +
						float(Math::sin(x * 0.022f + elapsed * (0.18f + ribbon * 0.05f) + ribbon * 2.0f)) * (5.0f + ribbon * 2.5f);
				line.push_back(Vector2(x, y));
			}
			draw_polyline(line, Color(0.34f, 0.92f, 0.84f, 0.045f - ribbon * 0.018f), 2.0f, true);
		}
		for (int i = 0; i < stars.size(); i++) {
			const Star &flake = stars[i];
			const float cycle = Math::fposmod(flake.phase + elapsed * flake.speed, 1.0f);
			const Vector2 p(s.x * (flake.position.x + float(Math::sin(elapsed * 0.5f + flake.phase)) * 0.02f),
					s.y * cycle);
			Color c = flake.color;
			c.a = 0.04f + 0.14f * (0.5f + 0.5f * float(Math::sin(elapsed * 1.1f + flake.phase)));
			draw_circle(p, flake.radius, c);
		}
	}

	void _draw_kyoto() {
		const Size2 s = get_size();
		if (s.x <= 0 || s.y <= 0) {
			return;
		}
		// Sumi ink wash: deep gradient, one muted warm sun and slow concentric
		// rake lines in the lower-right corner. Kept at watermark strength so the
		// conversation stays the brightest layer.
		_draw_vertical_gradient(Color(0.09f, 0.09f, 0.14f, 0.18f),
				Color(0.045f, 0.05f, 0.075f, 0.03f));
		const Vector2 sun(s.x * 0.84f, s.y * 0.22f);
		draw_circle(sun, s.y * 0.17f, Color(0.90f, 0.76f, 0.52f, 0.020f));
		draw_circle(sun, s.y * 0.075f, Color(0.90f, 0.76f, 0.52f, 0.085f));
		const Vector2 center(s.x * 0.80f, s.y * 0.80f);
		for (int i = 0; i < 6; i++) {
			const float phase = Math::fposmod(elapsed * 0.04f + i / 6.0f, 1.0f);
			const float r = (0.10f + phase * 0.80f) * s.y * 0.90f;
			draw_arc(center, r, float(Math::PI) * 0.94f, float(Math::PI) * 1.84f,
					40, Color(0.90f, 0.76f, 0.52f, 0.055f * (1.0f - phase)), 1.0f, true);
		}
	}

	void _draw_atmosphere() {
		switch (mode) {
			case MODE_STARRY:
				_draw_stars();
				break;
			case MODE_OCEAN:
				_draw_ocean();
				break;
			case MODE_SAKURA:
				_draw_sakura();
				break;
			case MODE_ARCADE:
				_draw_arcade();
				break;
			case MODE_EMBER:
				_draw_ember();
				break;
			case MODE_FROST:
				_draw_frost();
				break;
			case MODE_KYOTO:
				_draw_kyoto();
				break;
			default:
				break;
		}
	}

protected:
	void _notification(int p_what) {
		if (p_what == NOTIFICATION_PROCESS && mode != MODE_NONE && is_visible_in_tree()) {
			elapsed += float(get_process_delta_time());
			queue_redraw();
		}
	}

public:
	AgentAtmosphere() {
		set_name(kAgentAtmosphere);
		set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		set_clip_contents(true);
		set_process(true);
		set_visible(false);
		connect("draw", callable_mp(this, &AgentAtmosphere::_draw_atmosphere));
	}

	void set_mode(int p_mode) {
		mode = CLAMP(p_mode, int(MODE_NONE), int(MODE_KYOTO));
		elapsed = 0.0f;
		_regenerate();
		set_visible(mode != MODE_NONE);
		queue_redraw();
	}
};

} // namespace agent
