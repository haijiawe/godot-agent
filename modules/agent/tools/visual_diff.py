#!/usr/bin/env python3
"""Pixel-level screenshot comparison without Pillow or OpenCV.

Decodes 8-bit PNG (gray, gray+alpha, RGB, RGBA, palette), compares two images,
and writes a red-overlay diff PNG.  This is the visual baseline primitive used
by `tools/qa_gate.py` and by a human/agent doing an art-direction pass.

Usage:
  python tools/visual_diff.py --baseline a.png --candidate b.png
  python tools/visual_diff.py --baseline a.png --candidate b.png \
      --out diff.png --threshold 8 --max-changed-ratio 0.01
"""

from __future__ import annotations

import argparse
import json
import struct
import sys
import zlib
from pathlib import Path

PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"


class PngError(ValueError):
    pass


def _paeth(a: int, b: int, c: int) -> int:
    p = a + b - c
    pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    if pb <= pc:
        return b
    return c


def _unfilter(raw: bytes, width: int, height: int, channels: int) -> bytes:
    stride = width * channels
    expected = height * (stride + 1)
    if len(raw) < expected:
        raise PngError(f"short IDAT stream: {len(raw)} < {expected}")
    out = bytearray(height * stride)
    prev = bytearray(stride)
    pos = 0
    bpp = channels
    for y in range(height):
        kind = raw[pos]
        pos += 1
        row = bytearray(raw[pos : pos + stride])
        pos += stride
        if kind == 0:
            pass
        elif kind == 1:
            for i in range(bpp, stride):
                row[i] = (row[i] + row[i - bpp]) & 0xFF
        elif kind == 2:
            for i in range(stride):
                row[i] = (row[i] + prev[i]) & 0xFF
        elif kind == 3:
            for i in range(stride):
                left = row[i - bpp] if i >= bpp else 0
                row[i] = (row[i] + ((left + prev[i]) >> 1)) & 0xFF
        elif kind == 4:
            for i in range(stride):
                left = row[i - bpp] if i >= bpp else 0
                up_left = prev[i - bpp] if i >= bpp else 0
                row[i] = (row[i] + _paeth(left, prev[i], up_left)) & 0xFF
        else:
            raise PngError(f"unsupported PNG filter {kind} on row {y}")
        out[y * stride : (y + 1) * stride] = row
        prev = row
    return bytes(out)


def read_png(path: Path | str) -> tuple[int, int, bytes]:
    """Return (width, height, RGBA8 bytes)."""
    data = Path(path).read_bytes()
    if not data.startswith(PNG_SIGNATURE):
        raise PngError("not a PNG file")
    pos = len(PNG_SIGNATURE)
    width = height = 0
    bit_depth = color_type = interlace = 0
    idat = bytearray()
    palette: list[tuple[int, int, int]] = []
    trns = b""
    while pos + 12 <= len(data):
        length = struct.unpack(">I", data[pos : pos + 4])[0]
        kind = data[pos + 4 : pos + 8]
        payload = data[pos + 8 : pos + 8 + length]
        pos += 12 + length
        if kind == b"IHDR":
            width, height, bit_depth, color_type, _comp, _filt, interlace = struct.unpack(
                ">IIBBBBB", payload
            )
        elif kind == b"PLTE":
            palette = [
                (payload[i], payload[i + 1], payload[i + 2])
                for i in range(0, len(payload) - 2, 3)
            ]
        elif kind == b"tRNS":
            trns = payload
        elif kind == b"IDAT":
            idat.extend(payload)
        elif kind == b"IEND":
            break
    if width <= 0 or height <= 0:
        raise PngError("missing IHDR")
    if bit_depth != 8:
        raise PngError(f"only 8-bit PNG is supported, got {bit_depth}")
    if interlace != 0:
        raise PngError("interlaced PNG is not supported")
    channels = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}.get(color_type)
    if channels is None:
        raise PngError(f"unsupported PNG color type {color_type}")
    raw = zlib.decompress(bytes(idat))
    pixels = _unfilter(raw, width, height, channels)
    rgba = bytearray(width * height * 4)
    if color_type == 6:
        rgba[:] = pixels
    elif color_type == 2:
        for i in range(width * height):
            rgba[i * 4 : i * 4 + 3] = pixels[i * 3 : i * 3 + 3]
            rgba[i * 4 + 3] = 255
    elif color_type == 0:
        for i, value in enumerate(pixels):
            rgba[i * 4 : i * 4 + 4] = bytes((value, value, value, 255))
    elif color_type == 4:
        for i in range(width * height):
            value = pixels[i * 2]
            rgba[i * 4 : i * 4 + 4] = bytes((value, value, value, pixels[i * 2 + 1]))
    elif color_type == 3:
        if not palette:
            raise PngError("palette PNG has no PLTE chunk")
        for i, index in enumerate(pixels):
            r, g, b = palette[index] if index < len(palette) else (0, 0, 0)
            a = trns[index] if index < len(trns) else 255
            rgba[i * 4 : i * 4 + 4] = bytes((r, g, b, a))
    return width, height, bytes(rgba)


def _chunk(kind: bytes, payload: bytes) -> bytes:
    return (
        struct.pack(">I", len(payload))
        + kind
        + payload
        + struct.pack(">I", zlib.crc32(kind + payload) & 0xFFFFFFFF)
    )


def write_png(path: Path | str, width: int, height: int, rgba: bytes) -> None:
    stride = width * 4
    raw = bytearray()
    for y in range(height):
        raw.append(0)
        raw.extend(rgba[y * stride : (y + 1) * stride])
    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    data = (
        PNG_SIGNATURE
        + _chunk(b"IHDR", ihdr)
        + _chunk(b"IDAT", zlib.compress(bytes(raw), 6))
        + _chunk(b"IEND", b"")
    )
    Path(path).write_bytes(data)


def diff_pixels(
    baseline: tuple[int, int, bytes],
    candidate: tuple[int, int, bytes],
    threshold: int = 8,
) -> dict:
    bw, bh, bp = baseline
    cw, ch, cp = candidate
    if (bw, bh) != (cw, ch):
        raise PngError(f"size mismatch: baseline {bw}x{bh}, candidate {cw}x{ch}")
    total = bw * bh
    changed = 0
    total_delta = 0
    max_delta = 0
    min_x, min_y, max_x, max_y = bw, bh, -1, -1
    for i in range(total):
        o = i * 4
        dr = abs(bp[o] - cp[o])
        dg = abs(bp[o + 1] - cp[o + 1])
        db = abs(bp[o + 2] - cp[o + 2])
        da = abs(bp[o + 3] - cp[o + 3])
        delta = max(dr, dg, db, da)
        total_delta += delta
        if delta > max_delta:
            max_delta = delta
        if delta > threshold:
            changed += 1
            x, y = i % bw, i // bw
            if x < min_x:
                min_x = x
            if x > max_x:
                max_x = x
            if y < min_y:
                min_y = y
            if y > max_y:
                max_y = y
    bbox = None if changed == 0 else {"x": min_x, "y": min_y, "w": max_x - min_x + 1, "h": max_y - min_y + 1}
    return {
        "width": bw,
        "height": bh,
        "pixels": total,
        "threshold": threshold,
        "changed_pixels": changed,
        "changed_ratio": changed / total if total else 0.0,
        "mean_max_channel_delta": total_delta / total if total else 0.0,
        "max_channel_delta": max_delta,
        "identical": changed == 0,
        "bbox": bbox,
    }


def save_diff(path: Path | str, baseline: tuple[int, int, bytes], candidate: tuple[int, int, bytes], threshold: int = 8) -> None:
    width, height, bp = baseline
    _cw, _ch, cp = candidate
    out = bytearray(width * height * 4)
    for i in range(width * height):
        o = i * 4
        delta = max(
            abs(bp[o] - cp[o]),
            abs(bp[o + 1] - cp[o + 1]),
            abs(bp[o + 2] - cp[o + 2]),
            abs(bp[o + 3] - cp[o + 3]),
        )
        if delta > threshold:
            out[o : o + 4] = bytes((255, 32, 32, 255))
        else:
            out[o : o + 4] = bytes(
                (
                    (bp[o] + bp[o + 1] + bp[o + 2]) // 9,
                    (cp[o] + cp[o + 1] + cp[o + 2]) // 9,
                    (bp[o] + cp[o + 2]) // 9,
                    255,
                )
            )
    write_png(path, width, height, bytes(out))


def compare_files(
    baseline: Path | str,
    candidate: Path | str,
    threshold: int = 8,
    out: Path | str | None = None,
) -> dict:
    base = read_png(baseline)
    cand = read_png(candidate)
    result = diff_pixels(base, cand, threshold)
    result["baseline"] = str(baseline)
    result["candidate"] = str(candidate)
    if out:
        save_diff(out, base, cand, threshold)
        result["diff_image"] = str(out)
    return result


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--baseline", required=True)
    parser.add_argument("--candidate", required=True)
    parser.add_argument("--out", default="")
    parser.add_argument("--threshold", type=int, default=8, help="per-channel delta 0..255")
    parser.add_argument(
        "--max-changed-ratio",
        type=float,
        default=None,
        help="fail when changed pixels exceed this fraction (0..1)",
    )
    parser.add_argument("--json", action="store_true")
    args = parser.parse_args(argv)
    try:
        result = compare_files(
            args.baseline,
            args.candidate,
            max(0, min(255, args.threshold)),
            args.out or None,
        )
    except (OSError, PngError, zlib.error) as exc:
        print(f"visual_diff: {exc}", file=sys.stderr)
        return 2
    if args.json:
        print(json.dumps(result, ensure_ascii=False, indent=2))
    else:
        print(
            f"{result['width']}x{result['height']}  changed={result['changed_pixels']} "
            f"({result['changed_ratio']:.4%})  mean_delta={result['mean_max_channel_delta']:.2f}  "
            f"max_delta={result['max_channel_delta']}"
        )
        if result["bbox"]:
            b = result["bbox"]
            print(f"bbox={b['x']},{b['y']} {b['w']}x{b['h']}")
        if result.get("diff_image"):
            print(f"diff={result['diff_image']}")
    if args.max_changed_ratio is not None and result["changed_ratio"] > args.max_changed_ratio:
        print(
            f"visual_diff: changed ratio {result['changed_ratio']:.4%} exceeds "
            f"{args.max_changed_ratio:.4%}",
            file=sys.stderr,
        )
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
