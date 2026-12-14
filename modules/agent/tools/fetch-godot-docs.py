#!/usr/bin/env python3
"""Download a curated slice of the official Godot documentation as Markdown.

Why a curated slice and not the whole manual: the manual is ~1.4 GB of HTML and
most of it describes engine APIs whose signatures `engine.classdb` can already
answer. What a model cannot get from the class reference is the prose - the
idioms, the "do this, not that", the reasons. So this pulls the tutorial and
best-practice pages that carry judgement, converts the article body to Markdown,
and leaves everything else behind.

Content is CC BY 3.0 (Godot Engine documentation), not MIT. ATTRIBUTION.md in the
skill directory carries the notice; do not ship these files without it.

Re-run after bumping DOC_VERSION or adding a page:

    python tools/fetch-godot-docs.py
"""

from __future__ import annotations

import html
import pathlib
import re
import sys
import time
import urllib.request
from html.parser import HTMLParser

ROOT = pathlib.Path(__file__).resolve().parent.parent
OUT_DIR = ROOT / "skills" / "godot-docs" / "reference"
BASE = "https://docs.godotengine.org/en/stable/"
DOC_VERSION = "4.4"
MAX_CHARS = 90000

PAGES: list[tuple[str, str]] = [
    ("gdscript-basics", "tutorials/scripting/gdscript/gdscript_basics.html"),
    ("gdscript-style-guide", "tutorials/scripting/gdscript/gdscript_styleguide.html"),
    ("signals", "getting_started/step_by_step/signals.html"),
    ("nodes-and-scenes", "tutorials/scripting/nodes_and_scene_instances.html"),
    ("scenes-versus-scripts", "tutorials/best_practices/scenes_versus_scripts.html"),
    ("resources", "tutorials/scripting/resources.html"),
    ("input-examples", "tutorials/inputs/input_examples.html"),
    ("physics-introduction", "tutorials/physics/physics_introduction.html"),
    ("character-body-2d", "tutorials/physics/using_character_body_2d.html"),
    ("animation-tree", "tutorials/animation/animation_tree.html"),
    ("ui-containers", "tutorials/ui/gui_containers.html"),
    ("size-and-anchors", "tutorials/ui/size_and_anchors.html"),
    ("multiple-resolutions", "tutorials/rendering/multiple_resolutions.html"),
    ("import-process", "tutorials/assets_pipeline/import_process.html"),
    ("saving-games", "tutorials/io/saving_games.html"),
    ("general-optimization", "tutorials/performance/general_optimization.html"),
    ("exporting-projects", "tutorials/export/exporting_projects.html"),
    ("using-tilesets", "tutorials/2d/using_tilesets.html"),
]

SKIP_TAGS = {"script", "style", "nav", "footer", "header", "form", "svg", "button"}
BLOCK_TAGS = {
    "p", "section", "li", "tr", "h1", "h2", "h3", "h4", "h5", "h6",
    "pre", "table", "ul", "ol", "blockquote", "dl", "dt", "dd",
}


class ArticleExtractor(HTMLParser):
    """Collects text from Sphinx's `<div itemprop="articleBody">` block."""

    def __init__(self) -> None:
        super().__init__(convert_charrefs=True)
        self.in_body = False
        self.body_depth = 0
        self.done = False
        self.skip = 0
        self.chunks: list[str] = []
        self.in_pre = False
        self.list_depth = 0

    def handle_starttag(self, tag: str, attrs: list[tuple[str, str | None]]) -> None:
        if self.done:
            return
        if not self.in_body:
            if tag == "div" and any(key == "itemprop" and value == "articleBody" for key, value in attrs):
                self.in_body = True
                self.body_depth = 1
            return
        if tag == "div":
            self.body_depth += 1
            return
        if tag in SKIP_TAGS:
            self.skip += 1
            return
        if self.skip:
            return
        if tag == "pre":
            self.in_pre = True
            self.chunks.append("\n```\n")
            return
        if re.fullmatch(r"h[1-6]", tag):
            self.chunks.append("\n\n" + "#" * int(tag[1]) + " ")
            return
        if tag == "li":
            self.chunks.append("\n" + "  " * self.list_depth + "- ")
            return
        if tag in {"ul", "ol"}:
            self.list_depth += 1
            return
        if tag == "code" and not self.in_pre:
            self.chunks.append("`")
            return
        if tag in BLOCK_TAGS:
            self.chunks.append("\n\n" if tag not in {"li", "tr"} else "\n")

    def handle_endtag(self, tag: str) -> None:
        if self.done or not self.in_body:
            return
        if tag == "div":
            self.body_depth -= 1
            if self.body_depth <= 0:
                self.done = True
                self.in_body = False
            return
        if tag in SKIP_TAGS:
            self.skip = max(0, self.skip - 1)
            return
        if self.skip:
            return
        if tag == "pre":
            self.in_pre = False
            self.chunks.append("\n```\n")
            return
        if tag == "code" and not self.in_pre:
            self.chunks.append("`")
            return
        if re.fullmatch(r"h[1-6]", tag):
            self.chunks.append("\n")
            return
        if tag in {"ul", "ol"}:
            self.list_depth = max(0, self.list_depth - 1)
            return
        if tag in BLOCK_TAGS:
            self.chunks.append("\n")

    def handle_data(self, data: str) -> None:
        if self.done or not self.in_body or self.skip:
            return
        if self.in_pre:
            self.chunks.append(data)
            return
        text = re.sub(r"\s+", " ", data)
        # Sphinx renders the heading permalink as an icon-font glyph in the
        # private-use area; it is navigation, not prose.
        text = re.sub(r"[\ue000-\uf8ff]", "", text)
        if not text.strip():
            return
        # Sphinx renders heading permalinks as a pilcrow; that is navigation.
        if text.strip() in {"¶", "#"}:
            return
        self.chunks.append(text)


def _clean(text: str) -> str:
    text = html.unescape(text)
    text = re.sub(r"[\ue000-\uf8ff]", "", text)
    text = re.sub(r"[ \t]+\n", "\n", text)
    text = re.sub(r"\n{3,}", "\n\n", text)
    return text.strip() + "\n"


def fetch(path: str) -> tuple[str, bool]:
    url = BASE + path
    raw = ""
    # docs.godotengine.org drops a connection now and then; two retries turn a
    # flaky run into a deterministic artifact instead of a half-written pack.
    for attempt in range(3):
        try:
            request = urllib.request.Request(url, headers={"User-Agent": "godot-agent-docs/1.0"})
            with urllib.request.urlopen(request, timeout=60) as response:
                raw = response.read().decode("utf-8", errors="replace")
            break
        except Exception:  # noqa: BLE001 - retried below
            if attempt == 2:
                raise
            time.sleep(2.0 * (attempt + 1))
    parser = ArticleExtractor()
    parser.feed(raw)
    body = _clean("".join(parser.chunks))
    if len(body) < 2000:
        raise RuntimeError(f"{path}: extracted only {len(body)} chars; the page layout changed")
    header = (
        f"<!-- Godot Engine documentation ({DOC_VERSION}), CC BY 3.0. Source: {url} -->\n"
        "<!-- Converted by tools/fetch-godot-docs.py; do not edit by hand. -->\n\n"
    )
    text = header + body
    truncated = False
    if len(text) > MAX_CHARS:
        text = text[:MAX_CHARS] + "\n\n<!-- truncated: this page is longer than the cap -->\n"
        truncated = True
    return text, truncated


def main() -> int:
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    failures = 0
    total = 0
    for name, path in PAGES:
        try:
            text, truncated = fetch(path)
        except Exception as exc:  # noqa: BLE001 - report and continue
            print(f"FAIL {name}: {exc}", file=sys.stderr)
            failures += 1
            continue
        (OUT_DIR / f"{name}.md").write_text(text, encoding="utf-8", newline="\n")
        total += len(text)
        flag = " (truncated)" if truncated else ""
        print(f"ok   {name:<24} {len(text):>7} chars{flag}")
    print(f"total {total} chars in {len(PAGES) - failures} files, {failures} failures")
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())