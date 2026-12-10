#!/usr/bin/env python3
"""Audit the agent module's editor-UI translation coverage.

The engine's editor language pack is ``editor/translations/editor/zh_Hans.po``.
Editor UI strings use English msgids wrapped in ``TTR("...")``; this tool
reports how many static ``TTR`` msgids are present in the PO and how many
Chinese ``String::utf8`` literals remain to migrate. TTR msgids must be ASCII:
the narrow literal is decoded as Latin-1, so a non-ASCII msgid can never match
the UTF-8 PO entry at runtime.

Usage:
  python tools/i18n_audit.py --report
  python tools/i18n_audit.py --check
  python tools/i18n_audit.py --report --json out.json
"""

from __future__ import annotations

import argparse
import ast
import json
import re
import sys
from collections import Counter
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]  # modules/agent
ENGINE_ROOT = ROOT.parents[1]
PO = ENGINE_ROOT / "editor" / "translations" / "editor" / "zh_Hans.po"
CJK = re.compile(r"[\u4e00-\u9fff]")
STRING_UTF8 = re.compile(r'String::utf8\("((?:[^"\\]|\\.)*)"\)')
TTR_STATIC = re.compile(r'\bTTR\("((?:[^"\\]|\\.)*)"\)')
TTR_ANY = re.compile(r"\bTTR\(")


def _decode(value: str) -> str:
    try:
        return ast.literal_eval(f'"{value}"')
    except (SyntaxError, ValueError):
        return value


def _po_msgids() -> set[str]:
    if not PO.is_file():
        raise SystemExit(f"missing PO: {PO}")
    ids: set[str] = set()
    for line in PO.read_text(encoding="utf-8").splitlines():
        if line.startswith('msgid "'):
            ids.add(_decode(line[7:-1]))
    return ids


def _po_translations() -> dict[str, list[str]]:
    """Map each msgid to every msgstr that follows it.

    A minimal PO reader: enough for the editor catalog, including multi-line
    msgid/msgstr. Duplicate msgids are kept as separate values so an empty
    earlier entry cannot hide a translated later one.
    """
    if not PO.is_file():
        raise SystemExit(f"missing PO: {PO}")
    result: dict[str, list[str]] = {}
    msgid = ""
    msgstr = ""
    field = ""
    for line in PO.read_text(encoding="utf-8").splitlines() + [""]:
        if line.startswith('msgid "'):
            msgid = _decode(line[7:-1])
            msgstr = ""
            field = "id"
        elif line.startswith('msgstr "'):
            msgstr = _decode(line[8:-1])
            field = "str"
        elif line.startswith('"') and field == "id":
            msgid += _decode(line[1:-1])
        elif line.startswith('"') and field == "str":
            msgstr += _decode(line[1:-1])
        elif not line.strip() and field:
            result.setdefault(msgid, []).append(msgstr)
            msgid = ""
            msgstr = ""
            field = ""
    return result


def _scan() -> tuple[
    Counter[str],
    Counter[str],
    list[tuple[str, int, str]],
    list[tuple[str, int, str]],
    list[tuple[str, int, str]],
]:
    zh_by_file: Counter[str] = Counter()
    ttr_by_file: Counter[str] = Counter()
    missing: list[tuple[str, int, str]] = []
    non_ascii: list[tuple[str, int, str]] = []
    untranslated: list[tuple[str, int, str]] = []
    po_ids = _po_msgids()
    po_translations = _po_translations()
    for path in sorted(ROOT.rglob("*")):
        if path.suffix not in {".cpp", ".h"} or not path.is_file():
            continue
        rel = path.relative_to(ROOT).as_posix()
        text = path.read_text(encoding="utf-8", errors="replace")
        for match in STRING_UTF8.finditer(text):
            if CJK.search(match.group(1)):
                zh_by_file[rel] += 1
        for match in TTR_STATIC.finditer(text):
            ttr_by_file[rel] += 1
            msgid = _decode(match.group(1))
            line = text[: match.start()].count("\n") + 1
            if msgid not in po_ids:
                missing.append((rel, line, msgid))
            if any(ord(ch) > 127 for ch in msgid):
                # TTR takes a String built from the narrow literal, which is
                # decoded as Latin-1. Non-ASCII source characters therefore
                # never match the UTF-8 PO msgid at runtime.
                non_ascii.append((rel, line, msgid))
            if msgid in po_translations and not any(
                value.strip() for value in po_translations[msgid]
            ):
                untranslated.append((rel, line, msgid))
    return zh_by_file, ttr_by_file, missing, non_ascii, untranslated


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--report", action="store_true", help="print coverage and top files")
    parser.add_argument("--check", action="store_true", help="fail when a static TTR msgid is missing from PO")
    parser.add_argument("--json", type=Path, help="write the audit as JSON")
    args = parser.parse_args()

    zh_by_file, ttr_by_file, missing, non_ascii, untranslated = _scan()
    zh_total = sum(zh_by_file.values())
    ttr_total = sum(ttr_by_file.values())
    coverage = 100.0 * ttr_total / (ttr_total + zh_total) if (ttr_total + zh_total) else 100.0

    if args.report or not args.check:
        print(f"module: {ROOT}")
        print(f"po: {PO}")
        print(f"TTR static: {ttr_total}")
        print(f"Chinese String::utf8: {zh_total}")
        print(f"coverage: {coverage:.1f}% (TTR / (TTR + Chinese literals))")
        print("top Chinese literal files:")
        for name, count in zh_by_file.most_common(12):
            print(f"  {count:5d}  {name}")

    if missing:
        print(f"missing PO msgids: {len(missing)}")
        for rel, line, msgid in missing[:20]:
            print(f"  {rel}:{line}: {msgid}")
        if len(missing) > 20:
            print(f"  ... and {len(missing) - 20} more")

    if non_ascii:
        print(f"non-ASCII TTR msgids: {len(non_ascii)}")
        for rel, line, msgid in non_ascii[:20]:
            print(f"  {rel}:{line}: {msgid!r}")
        if len(non_ascii) > 20:
            print(f"  ... and {len(non_ascii) - 20} more")

    if untranslated:
        print(f"empty PO msgstr: {len(untranslated)}")
        for rel, line, msgid in untranslated[:20]:
            print(f"  {rel}:{line}: {msgid}")
        if len(untranslated) > 20:
            print(f"  ... and {len(untranslated) - 20} more")

    if args.json:
        args.json.parent.mkdir(parents=True, exist_ok=True)
        args.json.write_text(
            json.dumps(
                {
                    "module": str(ROOT),
                    "po": str(PO),
                    "ttr_static": ttr_total,
                    "chinese_literals": zh_total,
                    "coverage_percent": round(coverage, 2),
                    "chinese_by_file": dict(zh_by_file.most_common()),
                    "ttr_by_file": dict(ttr_by_file.most_common()),
                    "missing_po": [
                        {"file": rel, "line": line, "msgid": msgid} for rel, line, msgid in missing
                    ],
                    "non_ascii_ttr": [
                        {"file": rel, "line": line, "msgid": msgid} for rel, line, msgid in non_ascii
                    ],
                    "empty_msgstr": [
                        {"file": rel, "line": line, "msgid": msgid} for rel, line, msgid in untranslated
                    ],
                },
                indent=2,
                ensure_ascii=False,
            )
            + "\n",
            encoding="utf-8",
        )

    if args.check:
        ok = not missing and not non_ascii and not untranslated
        print(
            f"I18N_CHECK={'PASS' if ok else 'FAIL'} "
            f"(missing={len(missing)}, non_ascii={len(non_ascii)}, empty={len(untranslated)})"
        )
        return 0 if ok else 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
