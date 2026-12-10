#!/usr/bin/env python3
"""Generate every binary asset used by the G101 slice.

The game deliberately ships no third-party art or audio. Everything here is
built from primitives so a clean checkout can rebuild the same PNG/WAV inputs
with `python tools/generate_assets.py`. Fonts are OFL files downloaded by the
bootstrap script and committed next to their licenses.

No Pillow/numpy dependency: the PNG encoder and synth are standard library.
"""

from __future__ import annotations

import math
import random
import struct
import wave
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
ASSETS = ROOT / "assets"
RATE = 22050
TAU = math.pi * 2.0


# ---------------------------------------------------------------------------
# PNG canvas
# ---------------------------------------------------------------------------


class Canvas:
    def __init__(self, width: int, height: int) -> None:
        self.w = width
        self.h = height
        self.px = bytearray(width * height * 4)

    def blend(self, x: int, y: int, color: tuple[int, int, int, int]) -> None:
        if x < 0 or y < 0 or x >= self.w or y >= self.h:
            return
        a = color[3]
        if a <= 0:
            return
        i = (y * self.w + x) * 4
        if a >= 255:
            self.px[i : i + 4] = bytes(color)
            return
        inv = 255 - a
        self.px[i] = (color[0] * a + self.px[i] * inv) // 255
        self.px[i + 1] = (color[1] * a + self.px[i + 1] * inv) // 255
        self.px[i + 2] = (color[2] * a + self.px[i + 2] * inv) // 255
        self.px[i + 3] = min(255, a + self.px[i + 3] * inv // 255)

    def rect(self, x: int, y: int, w: int, h: int, color: tuple[int, int, int, int]) -> None:
        for yy in range(max(0, y), min(self.h, y + h)):
            for xx in range(max(0, x), min(self.w, x + w)):
                self.blend(xx, yy, color)

    def circle(self, cx: float, cy: float, r: float, color: tuple[int, int, int, int], soft: float = 1.0) -> None:
        if r <= 0:
            return
        x0 = max(0, int(cx - r - soft))
        x1 = min(self.w - 1, int(cx + r + soft) + 1)
        y0 = max(0, int(cy - r - soft))
        y1 = min(self.h - 1, int(cy + r + soft) + 1)
        for y in range(y0, y1 + 1):
            for x in range(x0, x1 + 1):
                d = math.hypot(x + 0.5 - cx, y + 0.5 - cy)
                if d <= r - soft * 0.5:
                    a = color[3]
                elif d < r + soft * 0.5:
                    a = int(color[3] * max(0.0, (r + soft * 0.5 - d) / soft))
                else:
                    continue
                self.blend(x, y, (color[0], color[1], color[2], a))

    def ring(self, cx: float, cy: float, r: float, thickness: float, color: tuple[int, int, int, int]) -> None:
        if r <= 0:
            return
        x0 = max(0, int(cx - r - thickness - 2))
        x1 = min(self.w - 1, int(cx + r + thickness + 2))
        y0 = max(0, int(cy - r - thickness - 2))
        y1 = min(self.h - 1, int(cy + r + thickness + 2))
        for y in range(y0, y1 + 1):
            for x in range(x0, x1 + 1):
                d = math.hypot(x + 0.5 - cx, y + 0.5 - cy)
                edge = abs(d - r)
                if edge <= thickness * 0.5:
                    self.blend(x, y, color)
                elif edge <= thickness * 0.5 + 1.0:
                    a = int(color[3] * (1.0 - (edge - thickness * 0.5)))
                    self.blend(x, y, (color[0], color[1], color[2], a))

    def line(self, x0: float, y0: float, x1: float, y1: float, width: float, color: tuple[int, int, int, int]) -> None:
        dx = x1 - x0
        dy = y1 - y0
        length_sq = dx * dx + dy * dy
        if length_sq <= 1e-6:
            self.circle(x0, y0, width * 0.5, color)
            return
        min_x = max(0, int(min(x0, x1) - width - 2))
        max_x = min(self.w - 1, int(max(x0, x1) + width + 2))
        min_y = max(0, int(min(y0, y1) - width - 2))
        max_y = min(self.h - 1, int(max(y0, y1) + width + 2))
        for y in range(min_y, max_y + 1):
            for x in range(min_x, max_x + 1):
                px = x + 0.5 - x0
                py = y + 0.5 - y0
                t = max(0.0, min(1.0, (px * dx + py * dy) / length_sq))
                d = math.hypot(px - dx * t, py - dy * t)
                half = width * 0.5
                if d <= max(0.0, half - 0.5):
                    self.blend(x, y, color)
                elif d < half + 0.5:
                    a = int(color[3] * (half + 0.5 - d))
                    self.blend(x, y, (color[0], color[1], color[2], a))

    def poly(self, points: list[tuple[float, float]], color: tuple[int, int, int, int]) -> None:
        if len(points) < 3:
            return
        xs = [p[0] for p in points]
        ys = [p[1] for p in points]
        x0 = max(0, int(min(xs) - 1))
        x1 = min(self.w - 1, int(max(xs) + 1))
        y0 = max(0, int(min(ys) - 1))
        y1 = min(self.h - 1, int(max(ys) + 1))
        for y in range(y0, y1 + 1):
            for x in range(x0, x1 + 1):
                if _inside(points, x + 0.5, y + 0.5):
                    self.blend(x, y, color)

    def downsample(self, factor: int) -> "Canvas":
        if factor <= 1:
            return self
        out = Canvas(self.w // factor, self.h // factor)
        for y in range(out.h):
            for x in range(out.w):
                r = g = b = a = 0
                for yy in range(factor):
                    base = ((y * factor + yy) * self.w + x * factor) * 4
                    for xx in range(factor):
                        i = base + xx * 4
                        r += self.px[i]
                        g += self.px[i + 1]
                        b += self.px[i + 2]
                        a += self.px[i + 3]
                n = factor * factor
                out.blend(x, y, (r // n, g // n, b // n, a // n))
        return out


def _inside(points: list[tuple[float, float]], x: float, y: float) -> bool:
    inside = False
    j = len(points) - 1
    for i in range(len(points)):
        xi, yi = points[i]
        xj, yj = points[j]
        if (yi > y) != (yj > y) and x < (xj - xi) * (y - yi) / ((yj - yi) or 1e-9) + xi:
            inside = not inside
        j = i
    return inside


def write_png(path: Path, canvas: Canvas) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    raw = bytearray()
    stride = canvas.w * 4
    for y in range(canvas.h):
        raw.append(0)
        raw.extend(canvas.px[y * stride : (y + 1) * stride])

    def chunk(tag: bytes, data: bytes) -> bytes:
        body = tag + data
        return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)

    header = struct.pack(">IIBBBBB", canvas.w, canvas.h, 8, 6, 0, 0, 0)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(bytes(raw), 9)) + chunk(b"IEND", b""))


# ---------------------------------------------------------------------------
# Sprites
# ---------------------------------------------------------------------------

SPRITE = 96
SS = 4


def _sprite_canvas() -> Canvas:
    return Canvas(SPRITE * SS, SPRITE * SS)


def _p(cx: float, cy: float) -> tuple[float, float]:
    return cx * SS, cy * SS


def _glow(c: Canvas, cx: float, cy: float, r: float, color: tuple[int, int, int, int]) -> None:
    for i in range(5):
        rr = r * (1.0 - i * 0.12)
        a = int(color[3] * (0.10 + i * 0.035))
        c.circle(cx * SS, cy * SS, rr * SS, (color[0], color[1], color[2], a), soft=3.0 * SS)


def _outline_poly(c: Canvas, points: list[tuple[float, float]], fill: tuple[int, int, int, int], outline: tuple[int, int, int, int]) -> None:
    big = [(x * SS, y * SS) for x, y in points]
    # Cheap outline: draw the same polygon expanded around its centroid.
    cx = sum(p[0] for p in big) / len(big)
    cy = sum(p[1] for p in big) / len(big)
    exp = []
    for x, y in big:
        dx, dy = x - cx, y - cy
        d = math.hypot(dx, dy) or 1.0
        exp.append((x + dx / d * 3.0 * SS, y + dy / d * 3.0 * SS))
    c.poly(exp, outline)
    c.poly(big, fill)


def make_player() -> Canvas:
    c = _sprite_canvas()
    cx, cy = SPRITE / 2, SPRITE / 2
    _glow(c, cx, cy, 31, (103, 232, 249, 255))
    c.circle(cx * SS, cy * SS, 31 * SS, (103, 232, 249, 28), soft=8 * SS)
    c.ring(cx * SS, cy * SS, 29 * SS, 2.0 * SS, (103, 232, 249, 120))
    pts = [(cx, cy - 31), (cx + 22, cy + 20), (cx, cy + 12), (cx - 22, cy + 20)]
    _outline_poly(c, pts, (103, 232, 249, 255), (8, 47, 73, 255))
    c.poly([(x * SS, y * SS) for x, y in ((cx, cy - 22), (cx + 10, cy + 8), (cx, cy + 2), (cx - 10, cy + 8))], (236, 254, 255, 235))
    c.circle(cx * SS, (cy + 4) * SS, 4.5 * SS, (8, 47, 73, 255))
    c.circle(cx * SS, (cy + 4) * SS, 2.0 * SS, (253, 230, 138, 255))
    # Engine fins.
    c.line((cx - 21) * SS, (cy + 17) * SS, (cx - 27) * SS, (cy + 29) * SS, 3.0 * SS, (103, 232, 249, 180))
    c.line((cx + 21) * SS, (cy + 17) * SS, (cx + 27) * SS, (cy + 29) * SS, 3.0 * SS, (103, 232, 249, 180))
    return c.downsample(SS)


def make_chaser() -> Canvas:
    c = _sprite_canvas()
    cx, cy = SPRITE / 2, SPRITE / 2
    _glow(c, cx, cy, 22, (251, 113, 133, 255))
    pts = [(cx, cy - 21), (cx + 21, cy), (cx, cy + 21), (cx - 21, cy)]
    _outline_poly(c, pts, (251, 113, 133, 255), (76, 5, 25, 255))
    c.poly([(x * SS, y * SS) for x, y in ((cx, cy - 13), (cx + 13, cy), (cx, cy + 13), (cx - 13, cy))], (255, 228, 230, 220))
    c.circle(cx * SS, cy * SS, 4.0 * SS, (76, 5, 25, 255))
    c.circle(cx * SS, cy * SS, 1.8 * SS, (255, 255, 255, 255))
    return c.downsample(SS)


def make_spitter() -> Canvas:
    c = _sprite_canvas()
    cx, cy = SPRITE / 2, SPRITE / 2
    _glow(c, cx, cy, 24, (192, 132, 252, 255))
    pts = [(cx, cy - 26), (cx + 24, cy + 18), (cx, cy + 10), (cx - 24, cy + 18)]
    _outline_poly(c, pts, (192, 132, 252, 255), (46, 16, 101, 255))
    c.circle(cx * SS, (cy - 2) * SS, 8.0 * SS, (250, 245, 255, 255))
    c.circle(cx * SS, (cy - 2) * SS, 4.0 * SS, (76, 29, 149, 255))
    c.circle((cx + 2) * SS, (cy - 3) * SS, 1.5 * SS, (255, 255, 255, 255))
    c.line((cx - 15) * SS, (cy + 13) * SS, (cx - 24) * SS, (cy + 26) * SS, 2.0 * SS, (192, 132, 252, 180))
    c.line((cx + 15) * SS, (cy + 13) * SS, (cx + 24) * SS, (cy + 26) * SS, 2.0 * SS, (192, 132, 252, 180))
    return c.downsample(SS)


def make_brute() -> Canvas:
    c = _sprite_canvas()
    cx, cy = SPRITE / 2, SPRITE / 2
    _glow(c, cx, cy, 30, (251, 146, 60, 255))
    pts = _ngon(cx, cy, 27, 6, -math.pi / 2)
    _outline_poly(c, pts, (251, 146, 60, 255), (67, 20, 7, 255))
    c.circle(cx * SS, cy * SS, 13 * SS, (67, 20, 7, 255))
    c.circle(cx * SS, cy * SS, 8 * SS, (253, 186, 116, 255))
    for angle in (0.0, TAU / 3.0, TAU * 2.0 / 3.0):
        x = cx + math.cos(angle) * 19
        y = cy + math.sin(angle) * 19
        c.circle(x * SS, y * SS, 3.0 * SS, (255, 237, 213, 220))
    return c.downsample(SS)


def make_warden(color: tuple[int, int, int] = (244, 63, 94)) -> Canvas:
    c = _sprite_canvas()
    cx, cy = SPRITE / 2, SPRITE / 2
    _glow(c, cx, cy, 36, (color[0], color[1], color[2], 255))
    pts = _ngon(cx, cy, 34, 8, -math.pi / 2)
    _outline_poly(c, pts, (color[0], color[1], color[2], 255), (76, 5, 25, 255))
    c.ring(cx * SS, cy * SS, 24 * SS, 3.0 * SS, (255, 228, 230, 220))
    c.circle(cx * SS, cy * SS, 15 * SS, (76, 5, 25, 255))
    c.circle(cx * SS, cy * SS, 9 * SS, (color[0], color[1], color[2], 255))
    c.circle(cx * SS, cy * SS, 4 * SS, (255, 255, 255, 255))
    for i in range(4):
        a = i * TAU / 4.0 + math.pi / 4.0
        c.line((cx + math.cos(a) * 26) * SS, (cy + math.sin(a) * 26) * SS,
               (cx + math.cos(a) * 38) * SS, (cy + math.sin(a) * 38) * SS, 2.5 * SS, (color[0], color[1], color[2], 180))
    return c.downsample(SS)


def make_sentinel() -> Canvas:
    c = _sprite_canvas()
    cx, cy = SPRITE / 2, SPRITE / 2
    _glow(c, cx, cy, 32, (250, 204, 21, 255))
    pts = _ngon(cx, cy, 29, 6, 0.0)
    _outline_poly(c, pts, (250, 204, 21, 255), (66, 32, 6, 255))
    c.ring(cx * SS, cy * SS, 20 * SS, 2.0 * SS, (254, 249, 195, 220))
    c.line((cx - 13) * SS, cy * SS, (cx + 13) * SS, cy * SS, 4.0 * SS, (66, 32, 6, 255))
    c.line(cx * SS, (cy - 13) * SS, cx * SS, (cy + 13) * SS, 4.0 * SS, (66, 32, 6, 255))
    c.circle(cx * SS, cy * SS, 5 * SS, (255, 255, 255, 255))
    return c.downsample(SS)


def _ngon(cx: float, cy: float, r: float, sides: int, rot: float) -> list[tuple[float, float]]:
    return [(cx + math.cos(rot + TAU * i / sides) * r, cy + math.sin(rot + TAU * i / sides) * r) for i in range(sides)]


def make_projectile(player: bool) -> Canvas:
    c = Canvas(32 * SS, 32 * SS)
    color = (253, 230, 138, 255) if player else (248, 113, 113, 255)
    dark = (66, 32, 6, 255) if player else (76, 5, 25, 255)
    _glow(c, 16, 16, 9, color)
    c.circle(16 * SS, 16 * SS, 7 * SS, color)
    c.circle(16 * SS, 16 * SS, 3.2 * SS, (255, 255, 255, 255))
    c.ring(16 * SS, 16 * SS, 10 * SS, 1.2 * SS, (*color[:3], 130))
    c.line(16 * SS, 16 * SS, (16 if player else 8) * SS, 16 * SS, 2.0 * SS, (*dark[:3], 180))
    return c.downsample(SS)


def make_pickup(kind: str) -> Canvas:
    c = Canvas(48 * SS, 48 * SS)
    color = (134, 239, 172, 255) if kind == "repair" else (253, 230, 138, 255)
    dark = (6, 78, 59, 255) if kind == "repair" else (66, 32, 6, 255)
    _glow(c, 24, 24, 18, color)
    c.circle(24 * SS, 24 * SS, 20 * SS, (*dark[:3], 235))
    c.ring(24 * SS, 24 * SS, 20 * SS, 1.5 * SS, (*color[:3], 220))
    if kind == "repair":
        c.rect(21 * SS, 12 * SS, 6 * SS, 24 * SS, color)
        c.rect(12 * SS, 21 * SS, 24 * SS, 6 * SS, color)
    else:
        pts = [(24, 9), (36, 24), (24, 39), (12, 24)]
        c.poly([(x * SS, y * SS) for x, y in pts], color)
        c.poly([(24 * SS, 15 * SS), (30 * SS, 24 * SS), (24 * SS, 33 * SS), (18 * SS, 24 * SS)], (255, 255, 255, 230))
    return c.downsample(SS)


# ---------------------------------------------------------------------------
# Backgrounds and UI
# ---------------------------------------------------------------------------


def make_arena_background() -> Canvas:
    c = Canvas(1280, 720)
    for y in range(720):
        t = y / 719.0
        r = int(4 + 4 * t)
        g = int(11 + 10 * t)
        b = int(22 + 16 * t)
        c.rect(0, y, 1280, 1, (r, g, b, 255))
    # Central glow behind the arena.
    for y in range(720):
        for x in range(1280):
            d = math.hypot((x - 640) / 640.0, (y - 360) / 360.0)
            if d < 1.0:
                a = int(26 * (1.0 - d) ** 2)
                c.blend(x, y, (30, 110, 140, a))
    # Fine grid and major grid.
    for x in range(0, 1281, 32):
        c.line(x, 0, x, 720, 1.0, (40, 90, 120, 34))
    for y in range(0, 721, 32):
        c.line(0, y, 1280, y, 1.0, (40, 90, 120, 34))
    for x in range(0, 1281, 128):
        c.line(x, 0, x, 720, 1.0, (67, 232, 249, 34))
    for y in range(0, 721, 128):
        c.line(0, y, 1280, y, 1.0, (67, 232, 249, 34))
    # Distant signal rings.
    for i in range(5):
        c.ring(640, 360, 150 + i * 90, 1.0, (103, 232, 249, 22))
    rng = random.Random(101)
    for _ in range(180):
        x = rng.randrange(0, 1280)
        y = rng.randrange(0, 720)
        a = rng.randrange(12, 60)
        c.circle(x, y, rng.choice((0.5, 1.0, 1.5)), (180, 230, 255, a), soft=1.0)
    # Arena border.
    c.rect(48, 48, 1184, 2, (67, 232, 249, 100))
    c.rect(48, 670, 1184, 2, (67, 232, 249, 100))
    c.rect(48, 48, 2, 624, (67, 232, 249, 100))
    c.rect(1230, 48, 2, 624, (67, 232, 249, 100))
    for x, y in ((48, 48), (1232, 48), (48, 672), (1232, 672)):
        c.circle(x, y, 4, (103, 232, 249, 230))
    # Vignette.
    for y in range(720):
        for x in range(1280):
            d = math.hypot((x - 640) / 720.0, (y - 360) / 420.0)
            if d > 0.55:
                a = int(min(150, (d - 0.55) * 260))
                c.blend(x, y, (0, 0, 0, a))
    return c


def make_title_background() -> Canvas:
    c = Canvas(1280, 720)
    for y in range(720):
        t = y / 719.0
        c.rect(0, y, 1280, 1, (int(3 + 7 * t), int(9 + 11 * t), int(20 + 20 * t), 255))
    # Large off-center signal rings and a horizon line.
    for i in range(12):
        c.ring(905, 330, 80 + i * 44, 1.0 + (i % 3) * 0.5, (67, 232, 249, 18 + (i % 4) * 8))
    c.circle(905, 330, 210, (20, 90, 120, 16), soft=30.0)
    for i in range(7):
        c.line(0, 470 + i * 3, 1280, 470 + i * 3, 1.0, (67, 232, 249, 10))
    # Waveform.
    points = []
    for i in range(0, 1281, 8):
        x = float(i)
        y = 540.0 + math.sin(i * 0.018) * 26.0 + math.sin(i * 0.071) * 8.0
        points.append((x, y))
    for i in range(len(points) - 1):
        c.line(points[i][0], points[i][1], points[i + 1][0], points[i + 1][1], 2.0, (103, 232, 249, 80))
    rng = random.Random(20261203)
    for _ in range(260):
        x = rng.randrange(0, 1280)
        y = rng.randrange(0, 720)
        c.circle(x, y, rng.choice((0.5, 1.0, 1.5, 2.0)), (170, 235, 255, rng.randrange(10, 55)))
    for x in range(0, 1280, 4):
        c.line(x, 0, x, 720, 1.0, (0, 0, 0, 18))
    for y in range(720):
        for x in range(1280):
            d = math.hypot((x - 640) / 720.0, (y - 360) / 430.0)
            if d > 0.5:
                c.blend(x, y, (0, 0, 0, int(min(170, (d - 0.5) * 280))))
    return c


def make_panel() -> Canvas:
    c = Canvas(128, 128)
    c.rect(0, 0, 128, 128, (5, 12, 22, 236))
    for y in range(128):
        c.rect(0, y, 128, 1, (8, 20, 34, 10))
    c.rect(0, 0, 128, 2, (67, 232, 249, 150))
    c.rect(0, 126, 128, 2, (28, 100, 125, 170))
    c.rect(0, 0, 2, 128, (67, 232, 249, 110))
    c.rect(126, 0, 2, 128, (67, 232, 249, 110))
    # Corner cuts.
    for i in range(14):
        c.rect(i, i, 1, 1, (0, 0, 0, 0))
        c.rect(127 - i, i, 1, 1, (0, 0, 0, 0))
        c.rect(i, 127 - i, 1, 1, (0, 0, 0, 0))
        c.rect(127 - i, 127 - i, 1, 1, (0, 0, 0, 0))
    for x, y in ((2, 2), (126, 2), (2, 126), (126, 126)):
        c.circle(x, y, 1.5, (103, 232, 249, 220))
    return c


def make_button(hover: bool = False, pressed: bool = False) -> Canvas:
    c = Canvas(128, 56)
    base = (18, 42, 58, 245) if not hover else (25, 67, 88, 250)
    if pressed:
        base = (12, 30, 44, 250)
    c.rect(0, 0, 128, 56, base)
    c.rect(0, 0, 128, 2, (103, 232, 249, 210 if hover else 150))
    c.rect(0, 54, 128, 2, (20, 80, 100, 180))
    c.rect(0, 0, 3, 56, (103, 232, 249, 230 if hover else 170))
    c.rect(3, 0, 1, 56, (255, 255, 255, 30))
    for x in range(0, 128, 8):
        c.line(x, 0, x - 8, 56, 1.0, (255, 255, 255, 6))
    return c


def make_bar(fill: bool, color: tuple[int, int, int] = (34, 211, 238)) -> Canvas:
    c = Canvas(64, 16)
    if fill:
        c.rect(0, 0, 64, 16, (color[0], color[1], color[2], 255))
        c.rect(0, 0, 64, 2, (255, 255, 255, 70))
        c.rect(0, 13, 64, 3, (0, 0, 0, 45))
    else:
        c.rect(0, 0, 64, 16, (3, 9, 17, 235))
        c.rect(0, 0, 64, 1, (80, 140, 170, 90))
        c.rect(0, 15, 64, 1, (80, 140, 170, 90))
    return c


# ---------------------------------------------------------------------------
# Audio
# ---------------------------------------------------------------------------


def write_wav(path: Path, samples: list[float], rate: int = RATE) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    peak = max(1e-6, max(abs(s) for s in samples))
    gain = min(1.0, 0.92 / peak)
    data = bytearray()
    for s in samples:
        v = int(max(-1.0, min(1.0, s * gain)) * 32767)
        data.extend(struct.pack("<h", v))
    with wave.open(str(path), "wb") as f:
        f.setnchannels(1)
        f.setsampwidth(2)
        f.setframerate(rate)
        f.writeframes(bytes(data))


def env(t: float, attack: float, decay: float, sustain: float, release: float, length: float) -> float:
    if t < 0 or t > length:
        return 0.0
    if t < attack:
        return t / max(1e-6, attack)
    if t < attack + decay:
        return 1.0 - (1.0 - sustain) * (t - attack) / max(1e-6, decay)
    if t < length - release:
        return sustain
    return max(0.0, sustain * (length - t) / max(1e-6, release))


def note(freq: float, t: float, kind: str = "sine") -> float:
    phase = TAU * freq * t
    if kind == "saw":
        return 2.0 * ((t * freq) % 1.0) - 1.0
    if kind == "square":
        return 1.0 if math.sin(phase) >= 0 else -1.0
    if kind == "tri":
        return 2.0 * abs(2.0 * ((t * freq) % 1.0) - 1.0) - 1.0
    return math.sin(phase)


def make_sfx() -> None:
    out = ASSETS / "audio" / "sfx"
    specs = {
        "shoot": (0.10, 980.0, 1840.0, "square", 18.0, 0.20),
        "hit": (0.14, 220.0, 70.0, "saw", 16.0, 0.24),
        "hurt": (0.28, 110.0, 48.0, "saw", 10.0, 0.30),
        "dash": (0.18, 240.0, 720.0, "noise", 8.0, 0.18),
        "pickup": (0.26, 660.0, 1320.0, "sine", 7.0, 0.22),
        "wave": (0.55, 196.0, 392.0, "tri", 4.0, 0.20),
        "ui": (0.06, 520.0, 520.0, "square", 22.0, 0.12),
        "boss_phase": (0.70, 64.0, 32.0, "saw", 4.0, 0.30),
        "victory": (1.10, 523.25, 1046.5, "sine", 2.4, 0.18),
        "defeat": (1.10, 220.0, 82.0, "tri", 2.0, 0.18),
    }
    for name, (length, f0, f1, kind, decay, vol) in specs.items():
        count = int(length * RATE)
        samples = []
        for i in range(count):
            t = i / RATE
            u = t / length
            freq = f0 * (f1 / f0) ** u
            if kind == "noise":
                rng = random.Random(i + 7)
                s = (rng.random() * 2.0 - 1.0) * 0.65 + math.sin(TAU * freq * t) * 0.35
            else:
                s = note(freq, t, kind)
                s += note(freq * 2.01, t, "sine") * 0.25
            e = math.exp(-t * decay) * (1.0 - u) ** 0.35
            samples.append(s * e * vol)
        write_wav(out / f"{name}.wav", samples)


def _chord(freqs: list[float], t: float) -> float:
    value = 0.0
    for i, f in enumerate(freqs):
        value += note(f, t + i * 0.004, "saw") * 0.10
        value += note(f * 2.0, t, "sine") * 0.035
    return value


def _music(title: str, bpm: float, bars: int, progression: list[list[float]], mood: str) -> list[float]:
    beat = 60.0 / bpm
    bar = beat * 4.0
    length = bars * bar
    count = int(length * RATE)
    samples = [0.0] * count
    rng = random.Random(101 + len(title))
    for i in range(count):
        t = i / RATE
        bar_i = int(t / bar) % len(progression)
        local = t % bar
        chord = progression[bar_i]
        e = env(local, 0.4 if mood == "title" else 0.05, 0.8, 0.65, 0.5, bar)
        value = _chord(chord, t) * e * (0.46 if mood == "title" else 0.34)
        # Bass pulse on each beat.
        for b in range(4):
            bt = local - b * beat
            if 0.0 <= bt < beat:
                be = env(bt, 0.008, 0.10, 0.55, 0.10, beat)
                value += note(chord[0] * 0.5, t, "square") * be * (0.16 if mood != "boss" else 0.24)
        if mood != "title":
            # Kick on 1/3, snare on 2/4.
            for b in range(4):
                bt = local - b * beat
                if 0.0 <= bt < 0.12:
                    be = math.exp(-bt * 36.0)
                    value += math.sin(TAU * (58.0 - bt * 120.0) * bt) * be * 0.28
                if b in (1, 3) and 0.0 <= bt < 0.10:
                    be = math.exp(-bt * 30.0)
                    value += (rng.random() * 2.0 - 1.0) * be * 0.12
                if 0.0 <= bt < 0.035:
                    be = math.exp(-bt * 80.0)
                    value += (rng.random() * 2.0 - 1.0) * be * 0.05
        # Arpeggio, 8th notes.
        step = int(local / (beat * 0.5))
        at = local - step * beat * 0.5
        if 0.0 <= at < beat * 0.5:
            ae = env(at, 0.005, 0.08, 0.18, 0.08, beat * 0.5)
            arp = chord[step % len(chord)] * (2.0 if step % 2 == 0 else 2.5)
            value += note(arp, t, "tri") * ae * (0.06 if mood != "boss" else 0.09)
        samples[i] = math.tanh(value * 1.4)
    # Loop-safe 20 ms fade at both ends.
    fade = int(0.02 * RATE)
    for i in range(fade):
        g = i / fade
        samples[i] *= g
        samples[-1 - i] *= g
    return samples


def make_music() -> None:
    out = ASSETS / "audio" / "music"
    dm = [146.83, 174.61, 220.0]
    bb = [116.54, 146.83, 174.61]
    f = [87.31, 110.0, 130.81]
    c = [130.81, 164.81, 196.0]
    am = [110.0, 130.81, 164.81]
    g = [98.0, 123.47, 146.83]
    csm = [138.59, 164.81, 207.65]
    a = [110.0, 138.59, 164.81]
    e = [82.41, 103.83, 123.47]
    b = [123.47, 155.56, 185.0]
    tracks = {
        "title": _music("title", 84.0, 14, [am, f, c, g], "title"),
        "combat": _music("combat", 124.0, 16, [dm, bb, f, c, dm, bb, g, a], "combat"),
        "boss": _music("boss", 148.0, 12, [csm, a, e, b, csm, a, e, b], "boss"),
    }
    for name, samples in tracks.items():
        write_wav(out / f"{name}.wav", samples)


# ---------------------------------------------------------------------------
# Entry
# ---------------------------------------------------------------------------


def main() -> None:
    sprites = ASSETS / "sprites"
    ui = ASSETS / "ui"
    bg = ASSETS / "backgrounds"
    write_png(sprites / "player.png", make_player())
    write_png(sprites / "enemy_chaser.png", make_chaser())
    write_png(sprites / "enemy_spitter.png", make_spitter())
    write_png(sprites / "enemy_brute.png", make_brute())
    write_png(sprites / "enemy_warden.png", make_warden())
    write_png(sprites / "enemy_sentinel.png", make_sentinel())
    write_png(sprites / "projectile_player.png", make_projectile(True))
    write_png(sprites / "projectile_enemy.png", make_projectile(False))
    write_png(sprites / "pickup_repair.png", make_pickup("repair"))
    write_png(sprites / "pickup_overdrive.png", make_pickup("overdrive"))
    write_png(bg / "arena.png", make_arena_background())
    write_png(bg / "title.png", make_title_background())
    write_png(ui / "panel.png", make_panel())
    write_png(ui / "button_normal.png", make_button())
    write_png(ui / "button_hover.png", make_button(hover=True))
    write_png(ui / "button_pressed.png", make_button(pressed=True))
    write_png(ui / "bar_bg.png", make_bar(False))
    write_png(ui / "bar_fill.png", make_bar(True))
    make_sfx()
    make_music()
    print("G101_ASSETS_OK")


if __name__ == "__main__":
    main()
