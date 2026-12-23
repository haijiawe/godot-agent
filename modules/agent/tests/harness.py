#!/usr/bin/env python3
"""Shared acceptance-test plumbing.

Every G-series probe repeats the same four things: copy a fixture into a
throw-away project, start the editor with a private user-data directory, capture
the editor log, and assert on ``Gxxx_PASS=`` markers. This module keeps those
pieces in one place so new probes do not grow another private copy of the
launch/cleanup code.

The harness deliberately does not hide the editor command line. Callers still
pass probe-specific arguments, and the returned ``EditorRun`` exposes the log
and return code for a useful failure message.
"""

from __future__ import annotations

import os
import re
import shutil
import subprocess
import tempfile
import time
from collections.abc import Iterable, Mapping, Sequence
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_EXE = Path(
    os.environ.get("AGENT_TEST_EXE", r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
)
DEFAULT_TIMEOUT = 180.0


class HarnessError(RuntimeError):
    """A probe failed in a way that should be shown to the test runner."""


class EditorTimeout(HarnessError):
    """The editor did not exit before the probe deadline."""

    def __init__(self, timeout: float, output: str) -> None:
        super().__init__(f"editor timed out after {timeout:.0f}s\n{_tail(output)}")
        self.timeout = timeout
        self.output = output


@dataclass(frozen=True)
class EditorRun:
    """Result of one editor launch."""

    command: tuple[str, ...]
    returncode: int
    output: str
    log_path: Path
    duration: float

    def require_success(self) -> None:
        if self.returncode != 0:
            raise HarnessError(f"editor exited {self.returncode}\n{_tail(self.output)}")


def _tail(text: str, limit: int = 20000) -> str:
    return text[-limit:] if len(text) > limit else text


def user_dir(name: str) -> Path:
    """Godot's per-editor user-data directory on this machine."""
    if os.name == "nt":
        appdata = os.environ.get("APPDATA")
        if appdata:
            return Path(appdata) / "Godot" / "app_userdata" / name
        return Path.home() / "AppData" / "Roaming" / "Godot" / "app_userdata" / name
    xdg = os.environ.get("XDG_DATA_HOME")
    if xdg:
        return Path(xdg) / "godot" / "app_userdata" / name
    return Path.home() / ".local" / "share" / "godot" / "app_userdata" / name


class ProjectSandbox:
    """A copied fixture plus its private user-data directory.

    Use as a context manager. Unless ``keep`` is true, both the temporary
    project and the user-data directory are removed on exit, including after an
    exception. The editor process is always owned by the caller so the harness
    never has to kill unrelated Godot instances.
    """

    def __init__(
        self,
        fixture: Path,
        *,
        prefix: str,
        user_dir_name: str | None = None,
        keep: bool = False,
        log_name: str = "probe.log",
    ) -> None:
        self.fixture = Path(fixture)
        self.prefix = prefix
        self.user_dir_name = user_dir_name
        self.keep = keep
        self.log_name = log_name
        self.tmp: Path | None = None
        self.project: Path | None = None
        self.log_path: Path | None = None
        self.user_dir: Path | None = None

    def __enter__(self) -> ProjectSandbox:
        self.tmp = Path(tempfile.mkdtemp(prefix=self.prefix))
        self.project = self.tmp / "project"
        shutil.copytree(
            self.fixture,
            self.project,
            ignore=shutil.ignore_patterns(".godot", "*.uid", "*.import"),
        )
        self.log_path = self.project / self.log_name
        if self.user_dir_name:
            self.user_dir = user_dir(self.user_dir_name)
            shutil.rmtree(self.user_dir, ignore_errors=True)
        return self

    def __exit__(self, exc_type, exc, tb) -> None:
        if self.keep:
            return
        if self.user_dir is not None:
            shutil.rmtree(self.user_dir, ignore_errors=True)
        if self.tmp is not None:
            shutil.rmtree(self.tmp, ignore_errors=True)

    def describe(self) -> str:
        lines = []
        if self.project is not None:
            lines.append(f"project={self.project}")
        if self.user_dir is not None:
            lines.append(f"user_dir={self.user_dir}")
        return "\n".join(lines)


def _kill_owned_process(process: subprocess.Popen[str]) -> None:
    """Kill only the editor process tree started by this harness."""
    if process.poll() is not None:
        return
    if os.name == "nt":
        subprocess.run(
            ["taskkill", "/T", "/F", "/PID", str(process.pid)],
            capture_output=True,
            text=True,
        )
    else:
        process.kill()
    try:
        process.wait(timeout=10)
    except subprocess.TimeoutExpired:
        process.kill()


def kill_process_tree(process: subprocess.Popen) -> None:
    """Terminate a probe-owned child process without assuming Windows taskkill."""
    if process.poll() is not None:
        return
    if os.name == "nt":
        subprocess.run(
            ["taskkill", "/T", "/F", "/PID", str(process.pid)],
            capture_output=True,
            text=True,
        )
    else:
        process.kill()
    try:
        process.wait(timeout=10)
    except subprocess.TimeoutExpired:
        process.kill()


def run_editor(
    exe: Path,
    project: Path,
    *,
    extra_args: Sequence[str] = (),
    timeout: float = DEFAULT_TIMEOUT,
    log_path: Path | None = None,
    env: Mapping[str, str] | None = None,
) -> EditorRun:
    """Launch the editor on ``project`` and return its captured output."""
    project = Path(project)
    log_path = Path(log_path) if log_path is not None else project / "probe.log"
    log_path.parent.mkdir(parents=True, exist_ok=True)
    command = (str(exe), "--editor", "--path", str(project), *extra_args)
    child_env = dict(os.environ)
    if env:
        child_env.update(env)
    started = time.monotonic()

    with log_path.open("w", encoding="utf-8", errors="replace") as log_file:
        process = subprocess.Popen(
            command,
            cwd=project,
            stdout=log_file,
            stderr=subprocess.STDOUT,
            text=True,
            env=child_env,
        )
        try:
            returncode = process.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            _kill_owned_process(process)
            output = log_path.read_text(encoding="utf-8", errors="replace")
            raise EditorTimeout(timeout, output) from None

    output = log_path.read_text(encoding="utf-8", errors="replace")
    return EditorRun(
        command=tuple(command),
        returncode=returncode,
        output=output,
        log_path=log_path,
        duration=time.monotonic() - started,
    )


_MARKER_RE = re.compile(r"^(?P<prefix>[A-Za-z0-9]+)_(?P<kind>PASS|FAIL)=(?P<name>\S+)")


def parse_markers(output: str, prefix: str) -> tuple[dict[str, bool], list[str]]:
    """Return ``{check_name: passed}`` and the failing check names."""
    markers: dict[str, bool] = {}
    for line in output.splitlines():
        match = _MARKER_RE.match(line.strip())
        if not match or match.group("prefix") != prefix:
            continue
        markers[match.group("name")] = match.group("kind") == "PASS"
    failures = [name for name, passed in markers.items() if not passed]
    return markers, failures


def require_markers(output: str, prefix: str, required: Iterable[str]) -> dict[str, bool]:
    """Assert that every required marker is present and passed."""
    markers, failures = parse_markers(output, prefix)
    missing = [name for name in required if name not in markers]
    if missing:
        raise HarnessError(f"missing {prefix}_PASS entries: {missing}\n{_tail(output)}")
    if failures:
        raise HarnessError(f"failed {prefix} checks: {failures}\n{_tail(output)}")
    return markers


def copy_evidence(log_path: Path, evidence_dir: Path | None, name: str) -> None:
    if evidence_dir is None:
        return
    evidence_dir.mkdir(parents=True, exist_ok=True)
    shutil.copy2(log_path, evidence_dir / name)


def live_endpoint_problem(settings_path: Path | None = None) -> str:
    """Why a headful dock probe cannot get a model reply here, or "" when it can.

    The g316–g328 chat probes drive the real dock and expect a real answer to come
    back. They do not host a model of their own, so they silently time out when the
    editor settings point at a port nothing listens on (which is what happens once
    a mock from an earlier probe exits). Saying so with PROBE_SKIP beats a timeout:
    a skipped probe proves nothing and the runner lists it apart from a pass.
    """
    import socket

    path = settings_path or (Path(os.environ.get("APPDATA", "")) / "Godot" / "editor_settings-4.8.tres")
    if not path.exists():
        return (
            "this appdata carries no editor settings, so the dock has no model to talk to; "
            "these headful chat probes need the user's configured endpoint (docs/324)"
        )
    text = path.read_text(encoding="utf-8", errors="replace")
    match = re.search(r'agenthost/llm/endpoint\s*=\s*"([^"]+)"', text)
    if not match:
        return "editor settings carry no agenthost/llm/endpoint"
    endpoint = match.group(1)
    host_match = re.match(r"http://([^:/]+):(\d+)/", endpoint)
    if not host_match:
        return f"agenthost/llm/endpoint is not http: {endpoint}"
    host, port = host_match.group(1), int(host_match.group(2))
    try:
        with socket.create_connection((host, port), timeout=2.0):
            return ""
    except OSError:
        return f"nothing listens on {host}:{port} (agenthost/llm/endpoint)"
