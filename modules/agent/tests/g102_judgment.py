#!/usr/bin/env python3
"""G102 acceptance: the five agent-judgment primitives.

Runs without an engine.  The C++ side is the `.agent/` memory injection in
AgentHost; this test covers the file contract and the four sidecars that turn
judgment into repeatable evidence.
"""

from __future__ import annotations

import json
import subprocess
import sys
import tempfile
import textwrap
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TOOLS = ROOT / "tools"
sys.path.insert(0, str(TOOLS))

import agent_memory  # noqa: E402
import gameplay_graph  # noqa: E402
import qa_gate  # noqa: E402
import sim_sweep  # noqa: E402
import visual_diff  # noqa: E402


class MemoryTest(unittest.TestCase):
    def test_read_check_and_context(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            agent = root / ".agent"
            agent.mkdir()
            (agent / "design.md").write_text("# Design\nKeep the dash single.\n", encoding="utf-8")
            (agent / "style.md").write_text("# Style\nNo rainbow gradients.\n", encoding="utf-8")
            (agent / "assets.toml").write_text('[player]\npath = "player.png"\n', encoding="utf-8")
            (agent / "decisions.log").write_text("2026-12-03 lock scope\n", encoding="utf-8")
            data = agent_memory.read_memory(root)
            self.assertTrue(data["available"])
            self.assertEqual(data["files"]["assets"]["chars"], 29)
            checked = agent_memory.check_memory(root)
            self.assertTrue(checked["ok"], checked)
            text = agent_memory.compile_context(root)
            self.assertIn("Keep the dash single", text)
            self.assertIn("No rainbow gradients", text)

    def test_invalid_toml_is_reported(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            agent = root / ".agent"
            agent.mkdir()
            (agent / "design.md").write_text("x", encoding="utf-8")
            (agent / "assets.toml").write_text("not = [valid", encoding="utf-8")
            checked = agent_memory.check_memory(root)
            self.assertFalse(checked["ok"])
            self.assertIn("assets.toml", checked["errors"][0])


class VisualTest(unittest.TestCase):
    def _png(self, path: Path, pixels: bytes) -> None:
        visual_diff.write_png(path, 2, 2, pixels)

    def test_identical_and_changed(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            base = root / "base.png"
            same = root / "same.png"
            changed = root / "changed.png"
            self._png(base, bytes([0, 0, 0, 255] * 4))
            self._png(same, bytes([0, 0, 0, 255] * 4))
            self._png(changed, bytes([255, 0, 0, 255] + [0, 0, 0, 255] * 3))
            a = visual_diff.compare_files(base, same)
            self.assertTrue(a["identical"])
            self.assertEqual(a["changed_ratio"], 0.0)
            b = visual_diff.compare_files(base, changed)
            self.assertFalse(b["identical"])
            self.assertEqual(b["changed_pixels"], 1)
            self.assertAlmostEqual(b["changed_ratio"], 0.25)
            out = root / "diff.png"
            visual_diff.compare_files(base, changed, out=out)
            self.assertTrue(out.is_file())
            self.assertGreater(out.stat().st_size, 0)

    def test_dimension_mismatch(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            a = root / "a.png"
            b = root / "b.png"
            visual_diff.write_png(a, 2, 2, bytes([0, 0, 0, 255] * 4))
            visual_diff.write_png(b, 1, 1, bytes([0, 0, 0, 255]))
            with self.assertRaises(visual_diff.PngError):
                visual_diff.compare_files(a, b)


class SimTest(unittest.TestCase):
    def test_seed_sweep_aggregates(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            script = root / "fake_sim.py"
            script.write_text(
                textwrap.dedent(
                    """
                    import json, pathlib, sys
                    seed = int(sys.argv[1])
                    pathlib.Path(sys.argv[2]).write_text(json.dumps({
                        "run_time": 10 + seed,
                        "hp": 100 - seed,
                        "victory": seed % 2 == 0,
                    }), encoding="utf-8")
                    print(json.dumps({"seed": seed}))
                    """
                ),
                encoding="utf-8",
            )
            config = {
                "seeds": [1, 2, 3],
                "cmd": [sys.executable, str(script), "{seed}", "result-{seed}.json"],
                "result": "result-{seed}.json",
                "metrics": ["run_time", "hp", "victory"],
                "out": "reports/sim",
            }
            config_path = root / "sim.json"
            config_path.write_text(json.dumps(config), encoding="utf-8")
            summary = sim_sweep.run_config(config_path)
            self.assertEqual(summary["ok"], 3)
            self.assertEqual(summary["failed"], 0)
            self.assertEqual(summary["metrics"]["run_time"]["min"], 11)
            self.assertEqual(summary["metrics"]["run_time"]["max"], 13)
            self.assertEqual(summary["metrics"]["run_time"]["mean"], 12)
            self.assertTrue((root / "reports" / "sim" / "summary.csv").is_file())

    def test_parameter_grid(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            script = root / "fake_grid.py"
            script.write_text(
                textwrap.dedent(
                    """
                    import json, pathlib, sys
                    tune = int(sys.argv[1])
                    pathlib.Path(sys.argv[2]).write_text(json.dumps({
                        "ttk": 100 - tune,
                        "dps": tune * 2,
                    }), encoding="utf-8")
                    """
                ),
                encoding="utf-8",
            )
            config = {
                "grid": [
                    {"id": "low", "params": {"tune": 10}},
                    {"id": "high", "params": {"tune": 20}},
                ],
                "cmd": [sys.executable, str(script), "{tune}", "grid-{tune}.json"],
                "result": "grid-{tune}.json",
                "metrics": ["ttk", "dps"],
                "out": "reports/grid",
            }
            config_path = root / "grid.json"
            config_path.write_text(json.dumps(config), encoding="utf-8")
            summary = sim_sweep.run_config(config_path)
            self.assertEqual(summary["ok"], 2)
            self.assertEqual(summary["metrics"]["ttk"]["min"], 80)
            self.assertEqual(summary["metrics"]["dps"]["max"], 40)


class GraphTest(unittest.TestCase):
    def test_valid_and_invalid(self):
        good = {
            "schema": 1,
            "entry": "start",
            "nodes": [
                {"id": "start", "type": "quest", "title": "Start", "next": ["fight"]},
                {"id": "fight", "type": "encounter", "title": "Fight", "next": ["end"]},
                {"id": "end", "type": "checkpoint", "title": "End", "next": []},
            ],
        }
        result = gameplay_graph.validate_graph(good)
        self.assertTrue(result["ok"], result)
        self.assertEqual(result["stats"]["nodes"], 3)
        self.assertEqual(result["stats"]["edges"], 2)
        self.assertEqual(result["stats"]["max_depth"], 2)
        self.assertIn("start --> fight", gameplay_graph.to_mermaid(good))
        bad = {
            "schema": 1,
            "entry": "start",
            "nodes": [{"id": "start", "type": "quest", "next": ["missing"]}],
        }
        result = gameplay_graph.validate_graph(bad)
        self.assertFalse(result["ok"])
        self.assertTrue(any("missing" in item for item in result["errors"]))

    def test_cycle_is_warning(self):
        graph = {
            "schema": 1,
            "entry": "a",
            "nodes": [
                {"id": "a", "type": "state", "next": ["b"]},
                {"id": "b", "type": "state", "next": ["a", "end"]},
                {"id": "end", "type": "checkpoint", "next": []},
            ],
        }
        result = gameplay_graph.validate_graph(graph)
        self.assertTrue(result["ok"], result)
        self.assertTrue(any("cycle" in item for item in result["warnings"]))


class QaGateTest(unittest.TestCase):
    def test_gate_runs_all_check_types(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            ok_script = root / "ok.py"
            ok_script.write_text("print('GATE_PASS')\n", encoding="utf-8")
            png = root / "a.png"
            visual_diff.write_png(png, 2, 2, bytes([10, 20, 30, 255] * 4))
            perf = root / "perf.json"
            perf.write_text(json.dumps({"p95_ms": 12.5, "frames": 600}), encoding="utf-8")
            config = {
                "name": "unit",
                "checks": [
                    {"name": "cmd", "cmd": [sys.executable, str(ok_script)], "stdout_contains": "GATE_PASS"},
                    {"name": "visual", "type": "visual_diff", "baseline": str(png), "candidate": str(png), "max_changed_ratio": 0},
                    {"name": "perf", "type": "json_threshold", "file": str(perf), "path": "p95_ms", "max": 24},
                    {"name": "keys", "type": "json_keys", "file": str(perf), "required": ["p95_ms", "frames"]},
                ],
                "out": "out",
            }
            config_path = root / "qa.json"
            config_path.write_text(json.dumps(config), encoding="utf-8")
            report = qa_gate.run_gate(config_path)
            self.assertTrue(report["ok"], report)
            self.assertEqual(len(report["checks"]), 4)
            self.assertTrue((root / "out" / "qa-gate.json").is_file())

    def test_failing_command_is_reported(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            bad = root / "bad.py"
            bad.write_text("import sys; sys.exit(3)\n", encoding="utf-8")
            config = {"checks": [{"name": "bad", "cmd": [sys.executable, str(bad)]}], "out": "out"}
            config_path = root / "qa.json"
            config_path.write_text(json.dumps(config), encoding="utf-8")
            report = qa_gate.run_gate(config_path)
            self.assertFalse(report["ok"])
            self.assertEqual(report["failed"], ["bad"])


def main() -> int:
    suite = unittest.defaultTestLoader.loadTestsFromModule(sys.modules[__name__])
    result = unittest.TextTestRunner(verbosity=2).run(suite)
    count = suite.countTestCases()
    print(f"G102_PASS={count - len(result.failures) - len(result.errors)}/{count}")
    return 0 if result.wasSuccessful() else 1


if __name__ == "__main__":
    raise SystemExit(main())
