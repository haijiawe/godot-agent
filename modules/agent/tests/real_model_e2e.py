#!/usr/bin/env python3
"""Real-model acceptance for the engine-internal LLM tool loop.

This is the opt-in companion to G5's deterministic mock. It copies a small
Godot project, starts the editor with the AgentHost plugin enabled, and lets a
real OpenAI-compatible model perform six tasks:

  1. read a file and report an exact value
  2. search for a unique needle
  3. query a PackedScene tree
  4. create a node, verify the live edited scene, then undo
  5. select a 3D Box and rotate it through the deterministic gizmo, then undo
  6. create two nodes with properties in one mutation, verify, then undo
  7. opt-in (--bigscene): replace the fixture with 400 N-prefixed siblings,
     Target_237 and a 12-level chain; the model must handle a large scene_query
     payload and report the exact child count
  8. opt-in (--headful --vision): screenshot the red Box and answer its color
     from the attached image, with images_sent checked by the probe
  9. opt-in (--headful --overlay): write one of two boxes, screenshot, and
     answer which side carries the automatically projected blue stage box
  10. opt-in (--team): at the team case only, the probe writes the
     godot-game-team policy and reloads it, then makes the parent call
     agent_team catalog/spawn and verifies a real designer child actually read
     project.godot and returned the exact project name; the seven base cases
     still run without a team policy
  11. opt-in (--generate): create and save a minimal 3D scene (Node3D + Box
     MeshInstance3D + Camera3D + DirectionalLight3D) and a minimal 2D scene
     (Node2D + ColorRect); each result is reloaded from disk with
     CACHE_MODE_IGNORE and inspected, and the review overlay is kept through
     llm_keep_writes before validation
  12. opt-in (--headful --game): write a small playable 2D collect game
     (main.tscn + main.gd) through one workspace.apply_patch, then launch the
     real game process with playtest.run and assert mini_collect produces
     coins=1, hud=Coins: 1 and coin_alive=false; the game exports
     MINI_READY and the probe captures the game viewport

The probe makes every decision through AgentHost/tool state, not the model's
self-report. The API key is passed to the editor through the child environment
only; it is never written to the repository, the command line, or the log.

Usage (PowerShell):
  $env:REAL_MODEL_API_KEY = "<api-key>"
  D:\\Dev\\Python315\\python.exe tests\\real_model_e2e.py `
    --endpoint http://127.0.0.1:3425/v1 `
    --model auto/deepseek-v4.1-flash `
    --bigscene --nodes 400

The endpoint may be either a base URL ending in /v1 or a full
/v1/chat/completions URL; it is normalized below.

The default executable is the direct headless editor, not the .console.exe
wrapper: the wrapper faithfully returns the child's exit code, and a host-side
`Stop-Process`/`Process.Kill()` terminates that child with -1. A unique
hard-linked executable name keeps ambient `Get-Process godot*` cleanup from
matching the test editor. For repeated runs use --runs N; --retry-killed N
retries only an external -1 kill, never a real FAIL.
"""

from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
import tempfile
import time
import uuid
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "real-model-project"
DEFAULT_EXE = Path(os.environ.get("AGENT_TEST_EXE", r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.exe"))


def _is_killed_exit(code: int) -> bool:
    """True for the two Windows spellings of a process killed with -1."""
    return code in (-1, 0xFFFFFFFF)


def _normalize_endpoint(value: str) -> str:
    endpoint = value.strip().rstrip("/")
    if endpoint.endswith("/chat/completions"):
        return endpoint
    if endpoint.endswith("/v1"):
        return endpoint + "/chat/completions"
    return endpoint + "/v1/chat/completions"


def write_big_scene(path: Path, n_nodes: int) -> None:
    """Write the real-model fixture with a wide scene and a deep chain.

    The 400 N-prefixed siblings make scene_query return a large payload; the
    12-level Deep chain is deeper than scene.query's depth limit of 8. This is
    deliberately generated rather than built through 400 tool calls so the test
    stresses context/traversal, not write throughput.
    """
    lines = [
        '[gd_scene load_steps=3 format=3]',
        '',
        '[sub_resource type="StandardMaterial3D" id="RedMaterial"]',
        'albedo_color = Color(1, 0, 0, 1)',
        '',
        '[sub_resource type="BoxMesh" id="BoxMesh_1"]',
        '',
        '[node name="Main" type="Node3D"]',
        '',
        '[node name="Box" type="MeshInstance3D" parent="."]',
        'mesh = SubResource("BoxMesh_1")',
        'material_override = SubResource("RedMaterial")',
        '',
        '[node name="Big" type="Node3D" parent="."]',
        '',
    ]
    for i in range(n_nodes):
        lines.append('[node name="N%03d" type="Node3D" parent="Big"]' % i)
        lines.append('')
    lines.append('[node name="Target_237" type="Node3D" parent="Big"]')
    lines.append('')
    lines.append('[node name="Deep" type="Node3D" parent="."]')
    lines.append('')
    parent_path = "Deep"
    for level in range(1, 13):
        name = "Level%02d" % level
        lines.append('[node name="%s" type="Node3D" parent="%s"]' % (name, parent_path))
        lines.append('')
        parent_path = "%s/%s" % (parent_path, name)
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def _kill_tree(proc: subprocess.Popen[str]) -> None:
    if proc.poll() is not None:
        return
    # The .console.exe wrapper starts the real .exe as a child; /T is required
    # or the editor can keep the project directory and port locked.
    subprocess.run(
        ["taskkill", "/PID", str(proc.pid), "/T", "/F"],
        capture_output=True,
        text=True,
        check=False,
    )


def _isolate_exe(exe: Path) -> tuple[Path, Path | None]:
    """Give a direct editor a unique name that ambient Godot cleanup won't match.

    Windows process names come from the image path used at CreateProcess time,
    so a hard link is enough and costs no disk copy. Console wrappers are left
    alone: the wrapper derives its child path from its own name.
    """
    if sys.platform != "win32" or "console" in exe.name.lower():
        return exe, None
    if exe.name.startswith("real_model_editor_"):
        return exe, None
    alias = exe.with_name(f"real_model_editor_{os.getpid()}_{uuid.uuid4().hex[:8]}.exe")
    try:
        os.link(exe, alias)
    except OSError as exc:
        print(f"REAL_WARN=could not isolate {exe.name}: {exc}", file=sys.stderr)
        return exe, None
    return alias, alias


def _remove_alias(alias: Path) -> None:
    """Remove the hard link after the editor image is fully released."""
    for _ in range(20):
        try:
            alias.unlink()
            return
        except FileNotFoundError:
            return
        except OSError:
            time.sleep(0.05)


def _run_editor(
    exe: Path, project: Path, env: dict[str, str], headful: bool, timeout: float, verbose: bool
) -> tuple[int, str]:
    cmd = [str(exe), "--editor", "--path", str(project), "--agent-write"]
    if env.get("REAL_MODEL_GAME") == "1":
        # playtest.run is T3 (runtime.control); the game probe needs the
        # dangerous tier to observe the running game, while the model itself is
        # still limited by the task prompt to workspace.apply_patch.
        cmd.append("--agent-allow-danger")
    if not headful:
        cmd.insert(2, "--headless")
    if verbose:
        cmd.insert(1, "--verbose")
    proc = subprocess.Popen(
        cmd,
        cwd=project,
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        encoding="utf-8",
        errors="replace",
    )
    try:
        output = proc.communicate(timeout=timeout)[0]
    except subprocess.TimeoutExpired:
        _kill_tree(proc)
        output = proc.communicate()[0]
        raise RuntimeError(f"editor timed out after {timeout:.0f}s\n{output[-8000:]}") from None
    finally:
        # poll() is set after a normal communicate(), so this is a no-op then;
        # it still cleans up if communicate() raises for another reason.
        _kill_tree(proc)
    return proc.returncode or 0, output


def _run_once(
    args: argparse.Namespace, endpoint: str, env: dict[str, str], index: int, total: int
) -> int:
    temp_root = Path(tempfile.mkdtemp(prefix="real-model-e2e-"))
    project = temp_root / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid"))
    if args.bigscene:
        write_big_scene(project / "main_scene.tscn", args.nodes)
    log_path = temp_root / "real-model.log"
    print(f"REAL_RUN={index}/{total}", flush=True)
    try:
        code, output = _run_editor(args.exe, project, env, args.headful, args.timeout, args.verbose)
        log_path.write_text(output, encoding="utf-8")
        print(f"REAL_LOG={log_path}")
        for line in output.splitlines():
            if line.startswith(("REAL_CASE=", "REAL_CHECK=", "REAL_FAILURES=", "REAL_RESULT=")):
                print(line)
        if _is_killed_exit(code):
            print(
                f"REAL_RESULT=FAIL exit={code} killed=1 "
                "(external Stop-Process/.NET Process.Kill; see docs/227)",
                file=sys.stderr,
            )
            print(output[-8000:], file=sys.stderr)
            return -1
        if code != 0:
            print(f"REAL_RESULT=FAIL exit={code}", file=sys.stderr)
            print(output[-8000:], file=sys.stderr)
            return 1
        if "REAL_RESULT=PASS" not in output or "REAL_FAILURES=0" not in output:
            print("REAL_RESULT=FAIL missing PASS marker", file=sys.stderr)
            print(output[-8000:], file=sys.stderr)
            return 1
        print("REAL_RESULT=PASS")
        return 0
    except Exception as exc:  # noqa: BLE001 - the driver must print a concise failure
        print(f"REAL_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    finally:
        if args.keep:
            print(f"REAL_PROJECT={project}")
        else:
            shutil.rmtree(temp_root, ignore_errors=True)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument(
        "--no-isolate-exe",
        action="store_true",
        help="run the editor under its original name instead of a unique hard link",
    )
    parser.add_argument(
        "--endpoint",
        default=os.environ.get("REAL_MODEL_ENDPOINT", "http://127.0.0.1:3425/v1"),
        help="base URL or full /v1/chat/completions URL",
    )
    parser.add_argument(
        "--key",
        default=os.environ.get("REAL_MODEL_API_KEY") or os.environ.get("OPENAI_API_KEY", ""),
        help="API key; defaults to REAL_MODEL_API_KEY or OPENAI_API_KEY",
    )
    parser.add_argument(
        "--model",
        default=os.environ.get("REAL_MODEL_NAME", "auto/deepseek-v4.1-flash"),
        help="OpenAI model id",
    )
    parser.add_argument("--headful", action="store_true", help="run a real editor window instead of --headless")
    parser.add_argument(
        "--bigscene",
        action="store_true",
        help="replace main_scene.tscn with a wide 400-node scene and run the big-scene case",
    )
    parser.add_argument("--nodes", type=int, default=400, help="N-prefixed siblings in --bigscene mode")
    parser.add_argument(
        "--vision",
        action="store_true",
        help="add the screenshot/vision task; requires --headful because headless has no render output",
    )
    parser.add_argument(
        "--overlay",
        action="store_true",
        help="add the real-model blue stage overlay task; requires --headful",
    )
    parser.add_argument(
        "--team",
        action="store_true",
        help="add the real-model parent/child team dispatch task; requires the godot-game-team policy fixture",
    )
    parser.add_argument(
        "--generate",
        action="store_true",
        help="add the minimal 3D and 2D scene generation tasks; validates saved PackedScenes",
    )
    parser.add_argument(
        "--game",
        action="store_true",
        help="add the real-model playable 2D collect game; headful only, validates with playtest.run",
    )
    parser.add_argument("--timeout", type=float, default=600.0, help="whole-editor timeout in seconds")
    parser.add_argument("--keep", action="store_true", help="keep the temp project and log after the run")
    parser.add_argument("--verbose", action="store_true", help="pass --verbose to the editor for shutdown diagnosis")
    parser.add_argument("--trace", action="store_true", help="print REAL_WAIT heartbeats from the probe")
    parser.add_argument("--diag", action="store_true", help="write probe_diag_<pid>.log under user://")
    parser.add_argument("--runs", type=int, default=1, help="repeat the whole suite N times")
    parser.add_argument(
        "--retry-killed",
        type=int,
        default=1,
        help="retry a run killed with exit -1/0xFFFFFFFF by an external Stop-Process/.NET kill",
    )
    args = parser.parse_args()

    if args.runs < 1:
        print("REAL_ERROR=--runs must be >= 1", file=sys.stderr)
        return 2
    if args.nodes < 1:
        print("REAL_ERROR=--nodes must be >= 1", file=sys.stderr)
        return 2
    if args.retry_killed < 0:
        print("REAL_ERROR=--retry-killed must be >= 0", file=sys.stderr)
        return 2
    if not args.exe.exists():
        print(f"REAL_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    if not FIXTURE.is_dir():
        print(f"REAL_ERROR=missing fixture {FIXTURE}", file=sys.stderr)
        return 2
    if not args.key:
        # No key is a missing credential, not a broken build: skip so the sweep
        # stays honest instead of reporting a red nobody can act on.
        print("PROBE_SKIP=missing API key; pass --key or set REAL_MODEL_API_KEY")
        return 0
    if args.vision and not args.headful:
        print("REAL_ERROR=--vision requires --headful (headless has no render output)", file=sys.stderr)
        return 2
    if args.overlay and not args.headful:
        print("REAL_ERROR=--overlay requires --headful (headless has no render output)", file=sys.stderr)
        return 2
    if args.game and not args.headful:
        print("REAL_ERROR=--game requires --headful (playtest captures a real viewport)", file=sys.stderr)
        return 2

    endpoint = _normalize_endpoint(args.endpoint)
    env = os.environ.copy()
    env["REAL_MODEL_ENDPOINT"] = endpoint
    env["REAL_MODEL_API_KEY"] = args.key
    env["REAL_MODEL_NAME"] = args.model
    if args.vision:
        env["REAL_MODEL_VISION"] = "1"
    if args.overlay:
        env["REAL_MODEL_OVERLAY"] = "1"
    if args.team:
        env["REAL_MODEL_TEAM"] = "1"
    if args.generate:
        env["REAL_MODEL_GENERATE"] = "1"
    if args.game:
        env["REAL_MODEL_GAME"] = "1"
    if args.bigscene:
        env["REAL_MODEL_BIGSCENE"] = "1"
        env["REAL_MODEL_BIG_NODES"] = str(args.nodes)
    if args.trace:
        env["REAL_MODEL_TRACE"] = "1"
    if args.diag:
        env["REAL_MODEL_DIAG"] = "1"

    link_to_clean: Path | None = None
    if not args.no_isolate_exe:
        args.exe, link_to_clean = _isolate_exe(args.exe)

    failures = 0
    try:
        for run_index in range(1, args.runs + 1):
            attempt = 0
            while True:
                attempt += 1
                code = _run_once(args, endpoint, env, run_index, args.runs)
                if code == 0:
                    break
                # Only an external -1 kill is retried here. A real FAIL/PASS-marker
                # failure is deterministic and must stay red.
                if attempt <= args.retry_killed and _is_killed_exit(code):
                    print(f"REAL_RETRY run={run_index} attempt={attempt} reason=killed", file=sys.stderr)
                    continue
                failures += 1
                break
    finally:
        if link_to_clean is not None:
            _remove_alias(link_to_clean)

    if failures:
        print(f"REAL_RUNS={args.runs} FAILED={failures}", file=sys.stderr)
        return 1
    print(f"REAL_RUNS={args.runs} PASSED={args.runs}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
