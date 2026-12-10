#!/usr/bin/env python3
"""Readability-oriented UI audit for a dumped ``runtime.ui`` tree.

This is not an art critic. It catches the failures that make a HUD look like a
prototype: text below a readable size, text that cannot fit, controls off the
canvas, overlapping labels, missing safe margins and a HUD that occupies too
much of the play area.

Input is the JSON object returned by ``runtime.ui`` (``data.controls``) plus an
optional viewport size. A screenshot can be passed to draw issue rectangles.

Examples:
  python tools/ui_audit.py audit --ui ui.json --min-font 12 --out ui-audit.json
  python tools/ui_audit.py audit --ui ui.json --image shot.png --out-png marked.png
"""
from __future__ import annotations

import argparse
import json
import sys
import unicodedata
from pathlib import Path

SCHEMA = 1


def _load_ui(path: Path) -> tuple[list[dict], tuple[float, float]]:
    data = json.loads(path.read_text(encoding="utf-8"))
    if isinstance(data, dict) and "data" in data and isinstance(data["data"], dict):
        data = data["data"]
    if isinstance(data, dict):
        controls = data.get("controls", data.get("items", []))
        viewport = data.get("viewport", data.get("viewport_size", []))
        if not viewport:
            viewport = [data.get("viewport_width", 0), data.get("viewport_height", 0)]
    elif isinstance(data, list):
        controls, viewport = data, []
    else:
        raise ValueError("UI dump must be an object or an array")
    if not isinstance(controls, list):
        raise ValueError("controls must be an array")
    if isinstance(viewport, dict):
        viewport = [viewport.get("width", 0), viewport.get("height", 0)]
    vw = float(viewport[0]) if len(viewport) >= 2 else 0.0
    vh = float(viewport[1]) if len(viewport) >= 2 else 0.0
    if vw < 64 or vh < 64:
        # Headless Godot can report a 2x2 window while controls keep their
        # designed coordinates; fall back to the control bounds.
        vw = vh = 0.0
    return [control for control in controls if isinstance(control, dict)], (vw, vh)


def _rect(control: dict) -> tuple[float, float, float, float] | None:
    value = control.get("rect")
    if not isinstance(value, list) or len(value) < 4:
        return None
    try:
        x, y, w, h = (float(value[i]) for i in range(4))
    except (TypeError, ValueError):
        return None
    return x, y, w, h


def _visible(control: dict) -> bool:
    return bool(control.get("visible_in_tree", control.get("visible", True)))


def _text(control: dict) -> str:
    return str(control.get("text", ""))


def _font_size(control: dict) -> float | None:
    value = control.get("font_size")
    if value is None:
        return None
    try:
        return float(value)
    except (TypeError, ValueError):
        return None


def _color(value) -> tuple[float, float, float, float] | None:
    if not isinstance(value, list) or len(value) < 3:
        return None
    try:
        channels = [float(value[i]) for i in range(3)]
    except (TypeError, ValueError):
        return None
    alpha = float(value[3]) if len(value) >= 4 else 1.0
    if any(channel < 0.0 or channel > 1.0 for channel in channels):
        # runtime.ui emits normalized floats; tolerate 0..255 dumps too.
        if all(0.0 <= channel <= 255.0 for channel in channels):
            channels = [channel / 255.0 for channel in channels]
        else:
            return None
    return max(0.0, min(1.0, channels[0])), max(0.0, min(1.0, channels[1])), \
        max(0.0, min(1.0, channels[2])), max(0.0, min(1.0, alpha))


def _linear(channel: float) -> float:
    return channel / 12.92 if channel <= 0.04045 else ((channel + 0.055) / 1.055) ** 2.4


def _luminance(color: tuple[float, float, float, float]) -> float:
    return 0.2126 * _linear(color[0]) + 0.7152 * _linear(color[1]) + 0.0722 * _linear(color[2])


def contrast_ratio(foreground: tuple[float, float, float, float],
                   background: tuple[float, float, float, float]) -> float:
    """WCAG 2.x contrast ratio after alpha-compositing foreground over background."""
    alpha = foreground[3]
    blended = tuple(foreground[i] * alpha + background[i] * (1.0 - alpha) for i in range(3)) + (1.0,)
    first, second = _luminance(blended), _luminance(background)
    lighter, darker = max(first, second), min(first, second)
    return (lighter + 0.05) / (darker + 0.05)


def _median_color(samples: list[tuple[int, int, int]]) -> tuple[float, float, float, float] | None:
    if not samples:
        return None
    channels = []
    for index in range(3):
        values = sorted(sample[index] for sample in samples)
        channels.append(values[len(values) // 2] / 255.0)
    return channels[0], channels[1], channels[2], 1.0


def _image_rect(rect: tuple[float, float, float, float], viewport: tuple[float, float],
                image_size: tuple[int, int]) -> tuple[int, int, int, int] | None:
    if viewport[0] <= 0 or viewport[1] <= 0:
        return None
    sx = image_size[0] / viewport[0]
    sy = image_size[1] / viewport[1]
    x0 = max(0, int(round(rect[0] * sx)))
    y0 = max(0, int(round(rect[1] * sy)))
    x1 = min(image_size[0], int(round((rect[0] + rect[2]) * sx)))
    y1 = min(image_size[1], int(round((rect[1] + rect[3]) * sy)))
    if x1 <= x0 or y1 <= y0:
        return None
    return x0, y0, x1, y1


def _sample_background(image: tuple[int, int, bytes], rect: tuple[float, float, float, float],
                       viewport: tuple[float, float], ring: int = 3) -> tuple[float, float, float, float] | None:
    """Median color of a thin ring around the text ink, not the glyphs themselves."""
    width, height, pixels = image
    mapped = _image_rect(rect, viewport, (width, height))
    if mapped is None:
        return None
    x0, y0, x1, y1 = mapped
    samples: list[tuple[int, int, int]] = []
    for yy in range(max(0, y0 - ring), min(height, y1 + ring)):
        for xx in range(max(0, x0 - ring), min(width, x1 + ring)):
            if x0 <= xx < x1 and y0 <= yy < y1:
                continue
            offset = (yy * width + xx) * 4
            if pixels[offset + 3] < 16:
                continue
            samples.append((pixels[offset], pixels[offset + 1], pixels[offset + 2]))
    if not samples:
        # A control that reaches the screen edge still has interior background;
        # sample a sparse grid inside the control as a fallback.
        for yy in range(y0, y1, max(1, (y1 - y0) // 8)):
            for xx in range(x0, x1, max(1, (x1 - x0) // 8)):
                offset = (yy * width + xx) * 4
                if pixels[offset + 3] >= 16:
                    samples.append((pixels[offset], pixels[offset + 1], pixels[offset + 2]))
    return _median_color(samples)


def _overlap(a: tuple[float, float, float, float], b: tuple[float, float, float, float]) -> float:
    ax, ay, aw, ah = a
    bx, by, bw, bh = b
    x0, y0 = max(ax, bx), max(ay, by)
    x1, y1 = min(ax + aw, bx + bw), min(ay + ah, by + bh)
    return max(0.0, x1 - x0) * max(0.0, y1 - y0)


def _contains(a: tuple[float, float, float, float], b: tuple[float, float, float, float]) -> bool:
    ax, ay, aw, ah = a
    bx, by, bw, bh = b
    return ax <= bx and ay <= by and ax + aw >= bx + bw and ay + ah >= by + bh


def _text_width(text: str, font_size: float | None) -> float:
    if font_size is None or not text:
        return 0.0
    width = 0.0
    for char in text:
        if char == "\n":
            continue
        width += font_size * (1.0 if unicodedata.east_asian_width(char) in {"W", "F"} else 0.55)
    return width


def _ink_rect(control: dict, rect: tuple[float, float, float, float]) -> tuple[float, float, float, float]:
    """Approximate the visible text box instead of a stretched Label container."""
    x, y, w, h = rect
    text = _text(control)
    if not text:
        return rect
    size = _font_size(control) or 16.0
    need = min(w, _text_width(text.split("\n")[0], size))
    ink_h = min(h, size * 1.35)
    if need <= 0:
        return x, y, w, ink_h
    # A full-width Label is usually a centered VBox child; center the ink so a
    # title does not look like it touches the screen edge.
    ix = x + max(0.0, (w - need) / 2.0) if w > need * 1.4 else x
    return ix, y, need, ink_h


def _union_area(rects: list[tuple[float, float, float, float]]) -> float:
    """Exact union of axis-aligned rectangles; HUD counts are small."""
    if not rects:
        return 0.0
    xs = sorted({value for rect in rects for value in (rect[0], rect[0] + rect[2])})
    area = 0.0
    for left, right in zip(xs, xs[1:]):
        if right <= left:
            continue
        spans = []
        for x, y, w, h in rects:
            if x < right and x + w > left:
                spans.append((y, y + h))
        if not spans:
            continue
        spans.sort()
        covered = 0.0
        start, end = spans[0]
        for lo, hi in spans[1:]:
            if lo > end:
                covered += end - start
                start, end = lo, hi
            else:
                end = max(end, hi)
        covered += end - start
        area += covered * (right - left)
    return area


def audit(controls: list[dict], viewport: tuple[float, float] = (0.0, 0.0),
          min_font: float = 12.0, margin: float = 8.0,
          max_hud_ratio: float = 0.30, overlap_ratio: float = 0.30,
          ignore_contained: bool = True, image: tuple[int, int, bytes] | None = None,
          min_contrast: float = 4.5, large_min_contrast: float = 3.0) -> dict:
    visible = []
    for control in controls:
        if not _visible(control):
            continue
        rect = _rect(control)
        if rect is None:
            continue
        visible.append((control, rect))
    if viewport[0] <= 0 or viewport[1] <= 0:
        vw = max((rect[0] + rect[2] for _, rect in visible), default=0.0)
        vh = max((rect[1] + rect[3] for _, rect in visible), default=0.0)
        viewport = (vw, vh)
    vw, vh = viewport
    issues = []
    text_rects = []
    contrast_checked = 0
    contrast_failures = 0

    for control, (x, y, w, h) in visible:
        path = str(control.get("path", control.get("name", "?")))
        text = _text(control)
        if w <= 0 or h <= 0:
            issues.append({"kind": "zero_size", "path": path, "rect": [x, y, w, h]})
            continue
        if x < -0.5 or y < -0.5 or x + w > vw + 0.5 or y + h > vh + 0.5:
            issues.append({"kind": "offscreen", "path": path, "rect": [x, y, w, h],
                           "viewport": [vw, vh]})
        if text:
            ink = _ink_rect(control, (x, y, w, h))
            text_rects.append(ink)
            if w < vw * 0.60 and (ink[0] < margin or ink[1] < margin or
                                  ink[0] + ink[2] > vw - margin or ink[1] + ink[3] > vh - margin):
                issues.append({"kind": "margin", "path": path, "rect": [x, y, w, h]})
            size = _font_size(control)
            if size is not None and size < min_font:
                issues.append({"kind": "tiny_font", "path": path, "font_size": size,
                               "min_font": min_font})
            need = _text_width(text.split("\n")[0] if "\n" in text else text, size)
            if size is not None and need > w * 1.05:
                issues.append({"kind": "text_overflow", "path": path, "text": text[:80],
                               "need_px": round(need, 1), "rect_width": round(w, 1)})
            foreground = _color(control.get("font_color"))
            if image is not None and foreground is not None:
                background = _sample_background(image, ink, (vw, vh))
                if background is not None:
                    contrast_checked += 1
                    required = large_min_contrast if size is not None and size >= 24.0 else min_contrast
                    ratio = contrast_ratio(foreground, background)
                    if ratio + 0.01 < required:
                        contrast_failures += 1
                        issues.append({
                            "kind": "contrast",
                            "path": path,
                            "ratio": round(ratio, 2),
                            "required": required,
                            "font_size": size,
                            "foreground": [round(value, 3) for value in foreground],
                            "background": [round(value, 3) for value in background],
                            "rect": [round(value, 1) for value in ink],
                        })

    text_entries = [(control, _ink_rect(control, rect)) for control, rect in visible if _text(control)]
    for i, (control_a, rect_a) in enumerate(text_entries):
        for control_b, rect_b in text_entries[i + 1:]:
            if ignore_contained and (_contains(rect_a, rect_b) or _contains(rect_b, rect_a)):
                continue
            area = _overlap(rect_a, rect_b)
            if area <= 0:
                continue
            smaller = min(rect_a[2] * rect_a[3], rect_b[2] * rect_b[3])
            if smaller > 0 and area / smaller >= overlap_ratio:
                issues.append({
                    "kind": "overlap",
                    "a": str(control_a.get("path", control_a.get("name", "?"))),
                    "b": str(control_b.get("path", control_b.get("name", "?"))),
                    "ratio": round(area / smaller, 3),
                })

    union = _union_area(text_rects)
    hud_ratio = union / (vw * vh) if vw > 0 and vh > 0 else 0.0
    if hud_ratio > max_hud_ratio:
        issues.append({"kind": "hud_coverage", "ratio": round(hud_ratio, 3),
                       "max": max_hud_ratio})

    return {
        "schema": SCHEMA,
        "viewport": [vw, vh],
        "controls": len(controls),
        "visible_controls": len(visible),
        "text_controls": len(text_rects),
        "contrast_checked": contrast_checked,
        "contrast_failures": contrast_failures,
        "hud_ratio": round(hud_ratio, 4),
        "issues": issues,
        "ok": not issues,
    }


def mark_image(source: Path, report: dict, out: Path) -> None:
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    from visual_diff import read_png, write_png

    width, height, rgba = read_png(source)
    pixels = bytearray(rgba)
    for issue in report.get("issues", []):
        rect = issue.get("rect")
        if not isinstance(rect, list) or len(rect) < 4:
            continue
        x, y, w, h = (int(round(float(value))) for value in rect[:4])
        x0, y0 = max(0, x), max(0, y)
        x1, y1 = min(width, x + w), min(height, y + h)
        for yy in range(y0, y1):
            for xx in range(x0, x1):
                if xx in (x0, x1 - 1) or yy in (y0, y1 - 1):
                    offset = (yy * width + xx) * 4
                    pixels[offset:offset + 4] = b"\xff\x20\x20\xff"
    out.parent.mkdir(parents=True, exist_ok=True)
    write_png(out, width, height, bytes(pixels))


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="runtime.ui readability audit")
    sub = parser.add_subparsers(dest="command", required=True)
    cmd = sub.add_parser("audit")
    cmd.add_argument("--ui", type=Path, required=True)
    cmd.add_argument("--min-font", type=float, default=12.0)
    cmd.add_argument("--margin", type=float, default=8.0)
    cmd.add_argument("--max-hud-ratio", type=float, default=0.30)
    cmd.add_argument("--overlap-ratio", type=float, default=0.30)
    cmd.add_argument("--allow-contained", action="store_true")
    cmd.add_argument("--image", type=Path)
    cmd.add_argument("--out-png", type=Path)
    cmd.add_argument("--min-contrast", type=float, default=4.5)
    cmd.add_argument("--large-min-contrast", type=float, default=3.0)
    cmd.add_argument("--out", type=Path)
    cmd.add_argument("--strict", action="store_true")
    args = parser.parse_args(argv)
    try:
        controls, viewport = _load_ui(args.ui)
        image = None
        if args.image:
            sys.path.insert(0, str(Path(__file__).resolve().parent))
            from visual_diff import read_png
            image = read_png(args.image)
        report = audit(controls, viewport, args.min_font, args.margin,
                       args.max_hud_ratio, args.overlap_ratio, not args.allow_contained,
                       image=image, min_contrast=args.min_contrast,
                       large_min_contrast=args.large_min_contrast)
        if args.image:
            report["image_size"] = [image[0], image[1]] if image is not None else []
        text = json.dumps(report, ensure_ascii=False, indent=2)
        if args.out:
            args.out.parent.mkdir(parents=True, exist_ok=True)
            args.out.write_text(text + "\n", encoding="utf-8")
        if args.image:
            mark_image(args.image, report, args.out_png or args.image.with_name(args.image.stem + "-audit.png"))
        print(text)
        return 1 if args.strict and report["issues"] else 0
    except (OSError, ValueError, KeyError, json.JSONDecodeError) as exc:
        print(f"ui audit: FAIL: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
