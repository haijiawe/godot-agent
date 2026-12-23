#!/usr/bin/env python3
"""Unit tests for the G103 judgment/audit sidecars."""

from __future__ import annotations

import json
import os
import shutil
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
# Evidence lives outside the repo after F4; keep repo fallback for old checkouts.
EVIDENCE_ROOT = Path(os.environ.get("AGENT_EVIDENCE_DIR", str(ROOT.parents[2] / "agent-evidence")))
if not (EVIDENCE_ROOT / "g103").exists() and (ROOT / "docs" / "evidence" / "g103").exists():
    EVIDENCE_ROOT = ROOT / "docs" / "evidence"
TOOLS = ROOT / "tools"
sys.path.insert(0, str(TOOLS))

# This file only exercises pure sidecar modules, so it needs no engine binary.
# The suite runner passes --exe to every probe that declares it; accept and drop
# it here so a single command line can drive the whole suite.
for index, argument in enumerate(list(sys.argv)):
    if argument == "--exe" and index + 1 < len(sys.argv):
        del sys.argv[index : index + 2]
        break
    if argument.startswith("--exe="):
        del sys.argv[index]
        break

import asset_audit  # noqa: E402
import godot_docs  # noqa: E402
import input_trace  # noqa: E402
import playtest  # noqa: E402
import project_graph  # noqa: E402
import qa_gate  # noqa: E402
import ui_audit  # noqa: E402
import visual_diff  # noqa: E402

NODE_XML = """<?xml version="1.0" encoding="UTF-8" ?>
<class name="Node" inherits="Object" api_type="core">
  <brief_description>Base class for scene objects.</brief_description>
  <description>Nodes form a tree. Add a child with add_child.</description>
  <methods>
    <method name="add_child">
      <return type="void" />
      <param index="0" name="node" type="Node" />
      <param index="1" name="force_readable_name" type="bool" default="false" />
      <description>Adds a child node.</description>
    </method>
  </methods>
  <members>
    <member name="name" type="String" default="&quot;&quot;" />
  </members>
  <signals>
    <signal name="ready"><description>Emitted when ready.</description></signal>
  </signals>
</class>
"""

RAY_XML = """<?xml version="1.0" encoding="UTF-8" ?>
<class name="PhysicsRayQueryParameters2D" inherits="RefCounted" api_type="core">
  <brief_description>Parameters for a 2D physics ray query.</brief_description>
  <description>Use intersect_ray with these parameters.</description>
  <methods>
    <method name="create">
      <return type="PhysicsRayQueryParameters2D" />
      <param index="0" name="from" type="Vector2" />
      <param index="1" name="to" type="Vector2" />
      <description>Creates query parameters.</description>
    </method>
  </methods>
</class>
"""


class DocsTests(unittest.TestCase):
    def test_build_query_search(self):
        temp = Path(tempfile.mkdtemp(prefix="g103-docs-"))
        try:
            (temp / "Node.xml").write_text(NODE_XML, encoding="utf-8")
            (temp / "PhysicsRayQueryParameters2D.xml").write_text(RAY_XML, encoding="utf-8")
            index = godot_docs.build_index(temp)
            self.assertEqual(index["count"], 2)
            node = godot_docs.class_view(index, "Node", members=True)
            self.assertEqual(node["inherits"], "Object")
            self.assertIn("add_child", [item["name"] for item in node["methods"]])
            method = godot_docs.method_view(index, "Node", "add_child")
            self.assertIn("force_readable_name", method["signature"])
            hits = godot_docs.search(index, "ray")
            self.assertTrue(any(hit.get("class") == "PhysicsRayQueryParameters2D" for hit in hits))
        finally:
            shutil.rmtree(temp, ignore_errors=True)


class PlaytestTests(unittest.TestCase):
    def test_metrics_and_compare(self):
        events = [
            {"t": 0.0, "type": "run_start", "difficulty": "NORMAL", "seed": 7},
            {"t": 1.0, "type": "wave_start", "wave": 1},
            {"t": 2.0, "type": "player_damage", "amount": 10},
            {"t": 3.0, "type": "enemy_killed", "ttk": 1.2},
            {"t": 4.0, "type": "pickup"},
            {"t": 5.0, "type": "wave_clear", "wave": 1},
            {"t": 6.0, "type": "run_end", "victory": True, "score": 100, "wave": 1},
        ]
        report = playtest.analyze_events(events, "normal")
        self.assertTrue(report["metrics"]["victory"])
        self.assertEqual(report["metrics"]["waves_cleared"], 1)
        self.assertEqual(report["metrics"]["damage_taken"], 10)
        self.assertEqual(report["metrics"]["kills"], 1)
        self.assertEqual(report["metrics"]["deaths"], 0)
        other = playtest.analyze_events(
            events[:-1] + [{"t": 6.0, "type": "run_end", "victory": False, "score": 50, "wave": 1}], "hard"
        )
        diff = playtest.compare_reports(report, other)
        self.assertIn("score", diff["deltas"])
        self.assertEqual(
            playtest.from_autoplay({"run_time": 60, "wave": 8, "victory": True})["metrics"]["waves_cleared"], 8
        )


class UiAuditTests(unittest.TestCase):
    def test_issues_and_overlay(self):
        controls = [
            {
                "path": "HUD/Score",
                "class": "Label",
                "text": "SCORE 100",
                "visible_in_tree": True,
                "rect": [4, 4, 40, 8],
                "font_size": 6,
            },
            {
                "path": "HUD/Title",
                "class": "Label",
                "text": "A very long title that cannot fit",
                "visible_in_tree": True,
                "rect": [600, 100, 80, 20],
                "font_size": 16,
            },
            {
                "path": "HUD/Off",
                "class": "Label",
                "text": "OFF",
                "visible_in_tree": True,
                "rect": [1270, 10, 40, 20],
                "font_size": 16,
            },
        ]
        report = ui_audit.audit(controls, (1280, 720), min_font=12, margin=8)
        kinds = {issue["kind"] for issue in report["issues"]}
        self.assertTrue({"tiny_font", "text_overflow", "offscreen", "margin"} <= kinds)
        temp = Path(tempfile.mkdtemp(prefix="g103-ui-"))
        try:
            source = temp / "shot.png"
            visual_diff.write_png(source, 64, 32, bytes([0, 0, 0, 255]) * (64 * 32))
            marked = temp / "marked.png"
            ui_audit.mark_image(source, report, marked)
            self.assertEqual(visual_diff.read_png(marked)[:2], (64, 32))
        finally:
            shutil.rmtree(temp, ignore_errors=True)

    def test_contrast_against_screenshot(self):
        temp = Path(tempfile.mkdtemp(prefix="g103-contrast-"))
        try:
            shot = temp / "shot.png"
            # 64x32 near-black canvas; white text has high contrast, dark gray
            # text on the same canvas is below the WCAG AA threshold.
            visual_diff.write_png(shot, 64, 32, bytes([8, 8, 8, 255]) * (64 * 32))
            image = visual_diff.read_png(shot)
            good = [
                {
                    "path": "HUD/Good",
                    "text": "HI",
                    "visible_in_tree": True,
                    "rect": [8, 8, 40, 10],
                    "font_size": 16,
                    "font_color": [1.0, 1.0, 1.0, 1.0],
                }
            ]
            bad = [
                {
                    "path": "HUD/Bad",
                    "text": "HI",
                    "visible_in_tree": True,
                    "rect": [8, 8, 40, 10],
                    "font_size": 16,
                    "font_color": [0.12, 0.12, 0.12, 1.0],
                }
            ]
            self.assertTrue(ui_audit.audit(good, (64, 32), image=image)["ok"])
            report = ui_audit.audit(bad, (64, 32), image=image)
            self.assertEqual(report["contrast_failures"], 1)
            self.assertTrue(any(issue["kind"] == "contrast" for issue in report["issues"]))
        finally:
            shutil.rmtree(temp, ignore_errors=True)


class AssetAuditTests(unittest.TestCase):
    def test_assets(self):
        temp = Path(tempfile.mkdtemp(prefix="g103-assets-"))
        try:
            (temp / "assets").mkdir()
            (temp / "assets" / "icon.png").write_bytes(b"\x89PNG\r\n\x1a\nfake")
            (temp / ".agent").mkdir()
            (temp / ".agent" / "assets.toml").write_text(
                '[sprites.icon]\npath = "assets/icon.png"\nsource = "generated"\n',
                encoding="utf-8",
            )
            (temp / "main.tscn").write_text(
                '[ext_resource type="Texture2D" path="res://assets/icon.png" id="1"]\n',
                encoding="utf-8",
            )
            report = asset_audit.audit(temp)
            self.assertTrue(report["ok"])
            self.assertEqual(report["actual_assets"], 1)
            (temp / "assets" / "icon.png").unlink()
            report = asset_audit.audit(temp)
            self.assertFalse(report["ok"])
            self.assertTrue(any(item["kind"] == "asset_missing" for item in report["errors"]))
        finally:
            shutil.rmtree(temp, ignore_errors=True)

    def test_license_file_is_not_unreferenced(self):
        temp = Path(tempfile.mkdtemp(prefix="g103-license-"))
        try:
            fonts = temp / "assets" / "fonts"
            fonts.mkdir(parents=True)
            (fonts / "Orbitron.ttf").write_bytes(b"fake-font")
            (fonts / "OFL.txt").write_text("SIL Open Font License", encoding="utf-8")
            (temp / ".agent").mkdir()
            (temp / ".agent" / "assets.toml").write_text(
                "[fonts.orbitron]\n"
                'path = "assets/fonts/Orbitron.ttf"\n'
                'source = "google-fonts/ofl"\n'
                'license = "assets/fonts/OFL.txt"\n\n'
                "[fonts.orbitron_license]\n"
                'path = "assets/fonts/OFL.txt"\n'
                'source = "google-fonts/ofl"\n',
                encoding="utf-8",
            )
            (temp / "main.tscn").write_text(
                '[ext_resource type="FontFile" path="res://assets/fonts/Orbitron.ttf" id="1"]\n',
                encoding="utf-8",
            )
            report = asset_audit.audit(temp, strict=True)
            self.assertTrue(report["ok"], report)
            self.assertEqual(report["warnings"], [])
            self.assertEqual(report["actual_assets"], 2)
        finally:
            shutil.rmtree(temp, ignore_errors=True)


class ProjectGraphTests(unittest.TestCase):
    def test_graph_and_missing(self):
        temp = Path(tempfile.mkdtemp(prefix="g103-graph-"))
        try:
            (temp / "scenes").mkdir()
            (temp / "main.tscn").write_text(
                '[ext_resource type="PackedScene" path="res://scenes/level.tscn" id="1"]\n'
                '[node name="Main" type="Node"]\n',
                encoding="utf-8",
            )
            (temp / "scenes" / "level.tscn").write_text(
                '[node name="Level" type="Node2D"]\n',
                encoding="utf-8",
            )
            graph = project_graph.scan_project(temp)
            self.assertTrue(graph["ok"])
            self.assertTrue(any(edge["to"] == "scenes/level.tscn" for edge in graph["edges"]))
            (temp / "scenes" / "level.tscn").unlink()
            graph = project_graph.scan_project(temp)
            self.assertFalse(graph["ok"])
            self.assertTrue(graph["missing"])
        finally:
            shutil.rmtree(temp, ignore_errors=True)


class QaGateTests(unittest.TestCase):
    def test_new_check_types(self):
        temp = Path(tempfile.mkdtemp(prefix="g103-gate-"))
        try:
            events = temp / "events.json"
            events.write_text(
                json.dumps({
                    "events": [
                        {"t": 0.0, "type": "run_start"},
                        {"t": 1.0, "type": "enemy_killed"},
                        {"t": 2.0, "type": "run_end", "victory": True},
                    ]
                }),
                encoding="utf-8",
            )
            ui_dump = temp / "ui.json"
            ui_dump.write_text(
                json.dumps({
                    "viewport": [1280, 720],
                    "controls": [
                        {
                            "path": "HUD/Score",
                            "class": "Label",
                            "text": "SCORE 100",
                            "visible_in_tree": True,
                            "rect": [24, 24, 180, 32],
                            "font_size": 16,
                        }
                    ],
                }),
                encoding="utf-8",
            )
            config = temp / "qa.json"
            config.write_text(
                json.dumps({
                    "checks": [
                        {
                            "name": "assets",
                            "type": "asset_audit",
                            "root": str(ROOT / "tests" / "fixtures" / "g101-project"),
                        },
                        {
                            "name": "graph",
                            "type": "project_graph",
                            "root": str(ROOT / "tests" / "fixtures" / "g101-project"),
                        },
                        {"name": "hud", "type": "ui_audit", "ui": str(ui_dump), "min_font": 10},
                        {
                            "name": "play",
                            "type": "telemetry",
                            "events": str(events),
                            "metrics": {"victory": {"equals": True}, "kills": {"min": 1}},
                        },
                    ]
                }),
                encoding="utf-8",
            )
            report = qa_gate.run_gate(config, str(temp / "out"))
            self.assertTrue(report["ok"])
            self.assertEqual(
                [item["type"] for item in report["checks"]], ["asset_audit", "project_graph", "ui_audit", "telemetry"]
            )
        finally:
            shutil.rmtree(temp, ignore_errors=True)


class FakeRpc:
    def __init__(self):
        self.calls = []
        self.values = {
            "runtime.command": {"ok": True, "data": {"phase": "playing", "score": 3}},
            "runtime.input": {"ok": True, "data": {"pressed": True}},
            "runtime.step": {"ok": True, "data": {"target_frame": 2}},
        }

    def call(self, method, params=None):
        self.calls.append((method, params or {}))
        return self.values.get(method, {"ok": True, "data": {}})


class TraceTests(unittest.TestCase):
    def test_os_input_translation_and_summary(self):
        self.assertEqual(input_trace.godot_key_name(0x57), "W")
        self.assertEqual(input_trace.godot_key_name(0x31), "1")
        self.assertEqual(input_trace.godot_key_name(0x87), "F24")
        self.assertEqual(input_trace.godot_key_name(0x20), "Space")
        self.assertEqual(input_trace.godot_key_name(0x00), "")
        events = [
            {"t": 1.0, "type": "key_down", "key": "W", "vk": 0x57, "injected": False},
            {"t": 1.15, "type": "key_up", "key": "W", "vk": 0x57, "injected": False},
            {"t": 2.0, "type": "key_down", "key": "F24", "vk": 0x87, "injected": True},
            {"t": 2.05, "type": "key_down", "key": "D", "vk": 0x44, "injected": False},
            {"t": 2.1, "type": "mouse_move", "x": 100, "y": 200, "injected": False},
        ]
        summary = input_trace.summarize_os_events(events)
        self.assertEqual(summary["count"], 5)
        self.assertEqual(summary["types"]["key_down"], 3)
        self.assertEqual(summary["keys"]["W"], 2)
        self.assertEqual(summary["injected_events"], 1)
        self.assertEqual(summary["hold_count"], 1)
        self.assertGreaterEqual(summary["hold_mean_ms"], 149.0)
        self.assertEqual(summary["unreleased_keys"], ["D", "F24"])

    def test_trace_execution_and_compare(self):
        trace = {
            "schema": 1,
            "name": "unit",
            "steps": [
                {"op": "call", "method": "runtime.ready", "params": {}},
                {"op": "input", "params": {"action": "right", "pressed": True}},
                {"op": "step", "frames": 2},
                {
                    "op": "assert",
                    "method": "runtime.command",
                    "params": {"command": "state"},
                    "path": "data.score",
                    "min": 1,
                },
            ],
        }
        clock = [0.0]

        def tick(seconds):
            clock[0] += seconds

        report = input_trace.execute_trace(trace, FakeRpc(), sleep=tick, time_fn=lambda: clock[0])
        self.assertTrue(report["ok"])
        self.assertEqual(report["completed"], 4)
        diff = input_trace.compare_runs(report, json.loads(json.dumps(report)))
        self.assertTrue(diff["ok"])
        recorder = input_trace.Recorder("127.0.0.1", 1, "127.0.0.1", 2, Path("unused"))
        recorder._record_line(b'{"method":"runtime.input","params":{"action":"right"}}')
        recorder._record_line(b'{"method":"runtime.capture","params":{"save_to":"user://a.png"}}')
        self.assertEqual([step["op"] for step in recorder.steps], ["input", "capture"])


if __name__ == "__main__":
    unittest.main(verbosity=2)
