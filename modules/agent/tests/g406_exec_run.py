#!/usr/bin/env python3
"""G406: `exec.run` runs real commands under the confined-process sandbox.

Every assertion comes from a real child process, not a stub:

  * a successful command returns its real stdout and the shell's own status;
  * stderr is captured separately from stdout;
  * a non-zero status is reported as `exit_code` with `ok=true` (the model needs
    the output, not a broken-tool error) and `exit /b` is seen through the
    wrapper script;
  * `cwd` is honored, and a cwd that leaves the project is refused before any
    process starts;
  * a long command is killed at `timeout_sec` and reported as `timed_out`;
  * output beyond 20k characters is truncated with a warning;
  * the tier gate holds: `exec.run` is a danger-tier capability, so a write-tier
    session neither lists nor executes it.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
TOKEN = "g406-exec-token"
PROJECT_NAME = "g406-exec"

PROJECT_GODOT = """config_version=5

[application]

config/name="g406-exec"
config/features=PackedStringArray("4.8")
"""


def _free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return int(sock.getsockname()[1])


def _connect(port: int, timeout: float = 60.0) -> socket.socket:
    deadline = time.time() + timeout
    last: Exception | None = None
    while time.time() < deadline:
        try:
            sock = socket.create_connection(("127.0.0.1", port), timeout=2.0)
            sock.settimeout(180.0)
            return sock
        except OSError as exc:  # noqa: PERF203
            last = exc
            time.sleep(0.25)
    raise RuntimeError(f"cannot connect to external bridge: {last}")


class Client:
    def __init__(self, sock: socket.socket) -> None:
        self.file = sock.makefile("rwb")
        self.next_id = 1

    def call(self, method: str, params: dict | None = None) -> dict:
        request: dict = {"jsonrpc": "2.0", "method": method, "id": self.next_id}
        self.next_id += 1
        if params is not None:
            request["params"] = params
        self.file.write((json.dumps(request, ensure_ascii=False) + "\n").encode("utf-8"))
        self.file.flush()
        line = self.file.readline()
        if not line:
            raise RuntimeError("bridge closed the connection")
        return json.loads(line.decode("utf-8"))


def _structured(reply: dict) -> dict:
    if "error" in reply:
        raise RuntimeError(f"bridge error: {reply['error']}")
    return reply.get("result", {}).get("structuredContent", {})


def _wait_listen(log_path: Path, proc: subprocess.Popen, timeout: float = 90.0) -> None:
    deadline = time.time() + timeout
    while time.time() < deadline:
        if proc.poll() is not None:
            raise RuntimeError(log_path.read_text(encoding="utf-8", errors="replace")[-4000:])
        if "AGENT_EXTERNAL_LISTENING" in log_path.read_text(encoding="utf-8", errors="replace"):
            return
        time.sleep(0.1)
    raise RuntimeError("external bridge did not start")


def _boot(
    exe: Path, project: Path, log_path: Path, extra: list[str], timeout: float
) -> tuple[subprocess.Popen, Client]:
    port = _free_port()
    log = log_path.open("w", encoding="utf-8")
    proc = subprocess.Popen(
        [
            str(exe),
            "--editor",
            "--headless",
            "--path",
            str(project),
            f"--agent-external-port={port}",
            f"--agent-external-token={TOKEN}",
            *extra,
        ],
        cwd=project,
        stdout=log,
        stderr=subprocess.STDOUT,
        text=True,
    )
    _wait_listen(log_path, proc, timeout)
    client = Client(_connect(port))
    client.call("initialize", {"protocolVersion": "2025-06-18", "token": TOKEN})
    return proc, client


def _stop(proc: subprocess.Popen, client: Client | None) -> None:
    if client is not None:
        try:
            client.file.close()
        except OSError:
            pass
    if proc.poll() is None:
        if os.name == "nt":
            subprocess.run(["taskkill", "/T", "/F", "/PID", str(proc.pid)], capture_output=True, text=True)
        else:
            proc.kill()
    try:
        proc.wait(timeout=15)
    except subprocess.TimeoutExpired:
        proc.kill()


def run(exe: Path, keep: bool, timeout: float) -> int:
    tmp = Path(tempfile.mkdtemp(prefix="g406-exec-"))
    project = tmp / "project"
    (project / "sub").mkdir(parents=True)
    (project / "project.godot").write_text(PROJECT_GODOT, encoding="utf-8")
    (project / "big.txt").write_text("".join(f"x{i:04d}\n" for i in range(4000)), encoding="utf-8")
    appdata = os.environ.get("APPDATA")
    user_dir = Path(appdata) / "Godot" / "app_userdata" / PROJECT_NAME if appdata else None
    if user_dir is not None:
        shutil.rmtree(user_dir, ignore_errors=True)

    checks: list[tuple[str, bool, str]] = []

    def check(name: str, condition: bool, detail: object = "") -> None:
        checks.append((name, bool(condition), str(detail)))

    log_path = tmp / "g406.log"
    proc, client = _boot(exe, project, log_path, ["--agent-full"], timeout)
    try:
        tools = client.call("tools/list", {}).get("result", {}).get("tools", [])
        entry = next((tool for tool in tools if str(tool.get("name", "")) == "exec.run"), None)
        check("exec.run registered", entry is not None, len(tools))
        # --agent-full auto-approves writes, so the confirmation gate is probed
        # against the danger tier below, where it still applies.

        def run_cmd(arguments: dict, wait_seconds: float = 60.0) -> dict:
            reply = _structured(
                client.call("tools/call", {"name": "exec.run", "arguments": arguments, "confirm": True})
            )
            deadline = time.time() + wait_seconds
            while reply.get("ok") and isinstance(reply.get("data"), dict) and reply["data"].get("status") == "running":
                job_id = str(reply["data"].get("job_id", ""))
                if not job_id or time.time() >= deadline:
                    break
                reply = _structured(
                    client.call("tools/call", {"name": "exec.run", "arguments": {"job_id": job_id}, "confirm": True})
                )
            return reply

        hello = run_cmd({"command": "echo hello-exec"})
        check("hello ok", hello.get("ok") is True, hello.get("message"))
        check(
            "hello stdout",
            "hello-exec" in str(hello.get("data", {}).get("stdout", "")),
            hello.get("data", {}).get("stdout"),
        )
        check("hello exit 0", hello.get("data", {}).get("exit_code") == 0, hello.get("data", {}).get("exit_code"))
        check(
            "runs in project root",
            Path(str(hello.get("data", {}).get("cwd", ""))) == project,
            hello.get("data", {}).get("cwd"),
        )
        check(
            "sandbox enforced",
            str(hello.get("data", {}).get("enforcement", "")) in ("partial", "full"),
            hello.get("data", {}).get("enforcement"),
        )

        split = run_cmd({"command": "echo out-line & echo err-line 1>&2"})
        check(
            "stdout captured",
            "out-line" in str(split.get("data", {}).get("stdout", "")),
            split.get("data", {}).get("stdout"),
        )
        check(
            "stderr captured",
            "err-line" in str(split.get("data", {}).get("stderr", "")),
            split.get("data", {}).get("stderr"),
        )
        check(
            "streams kept apart",
            "err-line" not in str(split.get("data", {}).get("stdout", "")),
            split.get("data", {}).get("stdout"),
        )

        failing = run_cmd({"command": "echo boom 1>&2 & exit /b 7"})
        check("non-zero still ok", failing.get("ok") is True, failing.get("message"))
        check("exit code 7", failing.get("data", {}).get("exit_code") == 7, failing.get("data", {}).get("exit_code"))
        check(
            "failing stderr kept",
            "boom" in str(failing.get("data", {}).get("stderr", "")),
            failing.get("data", {}).get("stderr"),
        )

        in_sub = run_cmd({"command": "cd", "cwd": "sub"})
        check(
            "cwd honored",
            Path(str(in_sub.get("data", {}).get("cwd", ""))) == project / "sub",
            in_sub.get("data", {}).get("cwd"),
        )

        escape = run_cmd({"command": "echo nope", "cwd": ".."})
        check(
            "cwd escape refused", escape.get("ok") is False and escape.get("code") == "exec_outside_workspace", escape
        )
        absolute = run_cmd({"command": "echo nope", "cwd": str(Path(os.environ.get("TEMP", "C:/")))})
        check(
            "absolute cwd refused",
            absolute.get("ok") is False and absolute.get("code") == "exec_outside_workspace",
            absolute,
        )
        missing = run_cmd({"command": "echo nope", "cwd": "no_such_dir"})
        check("missing cwd refused", missing.get("ok") is False and missing.get("code") == "exec_bad_cwd", missing)

        # The container has no network capability (ping fails with "Unable to
        # contact IP driver"), so the long command must sleep locally.
        slow = run_cmd({"command": "powershell -NoProfile -Command Start-Sleep -Seconds 8", "timeout_sec": 1})
        check("timeout code", slow.get("ok") is False and slow.get("code") == "timeout", slow)
        check("timeout flag", slow.get("data", {}).get("timed_out") is True, slow.get("data", {}).get("timed_out"))
        check(
            "timeout killed early",
            int(slow.get("data", {}).get("duration_ms", 999999)) < 6000,
            slow.get("data", {}).get("duration_ms"),
        )

        big = run_cmd({"command": "type big.txt"})
        big_stdout = str(big.get("data", {}).get("stdout", ""))
        check("big output capped", len(big_stdout) <= 20100, len(big_stdout))
        check("big output truncated flag", "[truncated]" in big_stdout, big_stdout[-40:])
        check(
            "big output warned", any("truncated" in str(item) for item in big.get("warnings", [])), big.get("warnings")
        )

        # Real-world use: the command can read the project and report a real value.
        # `dir` is unusable inside the container (AppContainer is denied drive-level
        # queries, so cmd's dir fails with "Access is denied"), hence the glob form.
        counts = run_cmd({"command": "for %f in (*.godot) do @echo %f"})
        check(
            "project visible to child",
            "project.godot" in str(counts.get("data", {}).get("stdout", "")),
            counts.get("data", {}).get("stdout"),
        )

        # A command longer than the inline wait returns status="running" with a
        # job_id instead of holding the main thread for its whole duration;
        # polling with the job_id collects the real output and exit code.
        t0 = time.time()
        # `timeout /t` is a cmd builtin-independent sleeper that works under
        # the restricted token; PowerShell's Start-Sleep fails there when its
        # startup cannot read the working directory.
        long_command = "timeout /t 4 /nobreak & echo long-done" if os.name == "nt" else "sleep 4; echo long-done"
        first_long = _structured(
            client.call(
                "tools/call",
                {
                    "name": "exec.run",
                    "arguments": {"command": long_command, "timeout_sec": 60},
                    "confirm": True,
                },
            )
        )
        first_ms = int((time.time() - t0) * 1000)
        first_data = first_long.get("data", {}) if isinstance(first_long.get("data"), dict) else {}
        check("long command returns quickly", first_ms < 3500, first_ms)
        check(
            "long command reports running",
            first_long.get("ok") is True and first_data.get("status") == "running",
            first_long,
        )
        job_id = str(first_data.get("job_id", ""))
        check("long command has job id", bool(job_id), first_long)
        done = first_long
        polls = 0
        deadline = time.time() + 30
        while str((done.get("data") or {}).get("status", "")) == "running" and time.time() < deadline:
            polls += 1
            done = _structured(
                client.call("tools/call", {"name": "exec.run", "arguments": {"job_id": job_id}, "confirm": True})
            )
        done_data = done.get("data", {}) if isinstance(done.get("data"), dict) else {}
        check("job poll completes", done.get("ok") is True and done_data.get("status") == "completed", done)
        check("job output collected", "long-done" in str(done_data.get("stdout", "")), done_data.get("stdout"))
        check("job exit code collected", done_data.get("exit_code") == 0, done_data.get("exit_code"))
        check("job polled at least once", polls >= 1, polls)
        unknown = _structured(
            client.call("tools/call", {"name": "exec.run", "arguments": {"job_id": "exec-0-0"}, "confirm": True})
        )
        check("unknown job refused", unknown.get("ok") is False and unknown.get("code") == "unknown_job", unknown)
        # A timed-out job polled to completion reports the timeout, not success.
        slow_job = _structured(
            client.call(
                "tools/call",
                {
                    "name": "exec.run",
                    "arguments": {
                        "command": "timeout /t 8 /nobreak" if os.name == "nt" else "sleep 8",
                        "timeout_sec": 1,
                    },
                    "confirm": True,
                },
            )
        )
        slow_job_id = (
            str((slow_job.get("data") or {}).get("job_id", "")) if isinstance(slow_job.get("data"), dict) else ""
        )
        while (
            slow_job_id
            and str((slow_job.get("data") or {}).get("status", "")) == "running"
            and time.time() < deadline + 30
        ):
            slow_job = _structured(
                client.call("tools/call", {"name": "exec.run", "arguments": {"job_id": slow_job_id}, "confirm": True})
            )
        check("timed-out job reported", slow_job.get("ok") is False and slow_job.get("code") == "timeout", slow_job)
    finally:
        _stop(proc, client)

    # Danger tier: the shell is visible, but must not run without confirmation.
    dn_dir = tmp / "danger-tier"
    dn_dir.mkdir(parents=True, exist_ok=True)
    (dn_dir / "project.godot").write_text(PROJECT_GODOT, encoding="utf-8")
    dn_log = tmp / "g406-danger.log"
    dn_proc, dn_client = _boot(exe, dn_dir, dn_log, ["--agent-allow-danger"], timeout)
    try:
        dn_tools = {
            str(tool.get("name", "")) for tool in dn_client.call("tools/list", {}).get("result", {}).get("tools", [])
        }
        check("danger tier exposes exec.run", "exec.run" in dn_tools, len(dn_tools))
        unconfirmed = _structured(
            dn_client.call("tools/call", {"name": "exec.run", "arguments": {"command": "echo nope"}})
        )
        check(
            "exec.run needs confirmation",
            unconfirmed.get("ok") is False and unconfirmed.get("code") == "confirmation_required",
            unconfirmed,
        )
        confirmed = _structured(
            dn_client.call(
                "tools/call", {"name": "exec.run", "arguments": {"command": "echo confirmed-run"}, "confirm": True}
            )
        )
        check(
            "confirmed call runs",
            confirmed.get("ok") is True and "confirmed-run" in str(confirmed.get("data", {}).get("stdout", "")),
            confirmed,
        )
    finally:
        _stop(dn_proc, dn_client)

    # Write tier: a shell must not be reachable, even with confirmation.
    wt_dir = tmp / "write-tier"
    wt_dir.mkdir(parents=True, exist_ok=True)
    (wt_dir / "project.godot").write_text(PROJECT_GODOT, encoding="utf-8")
    wt_log = tmp / "g406-write.log"
    wt_proc, wt_client = _boot(exe, wt_dir, wt_log, ["--agent-write"], timeout)
    try:
        wt_tools = {
            str(tool.get("name", "")) for tool in wt_client.call("tools/list", {}).get("result", {}).get("tools", [])
        }
        check("write tier hides exec.run", "exec.run" not in wt_tools, len(wt_tools))
        check("write tier keeps workspace.write", "workspace.write" in wt_tools, len(wt_tools))
        denied = _structured(
            wt_client.call("tools/call", {"name": "exec.run", "arguments": {"command": "echo nope"}, "confirm": True})
        )
        check("write tier call denied", denied.get("ok") is False and denied.get("code") == "not_visible", denied)
    finally:
        _stop(wt_proc, wt_client)

    failed = 0
    for name, ok, detail in checks:
        if ok:
            print("G406_PASS=", name)
        else:
            failed += 1
            print("G406_FAIL=", name, " ", str(detail)[:400])
    print(f"G406_TOTAL={len(checks)} G406_FAILED={failed}")
    print(f"G406_LOG={log_path}")
    if failed == 0 and not keep:
        shutil.rmtree(tmp, ignore_errors=True)
        if user_dir is not None:
            shutil.rmtree(user_dir, ignore_errors=True)
    return 1 if failed else 0


def main() -> int:
    if os.name != "nt":
        print("PROBE_SKIP=exec.run confined sandbox requires a platform sandbox backend (Windows AppContainer)")
        return 0
    parser = argparse.ArgumentParser(description="G406 exec.run probe")
    parser.add_argument("--exe", default=str(DEFAULT_EXE))
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=180.0)
    args = parser.parse_args()
    return run(Path(args.exe), args.keep, args.timeout)


if __name__ == "__main__":
    sys.exit(main())
