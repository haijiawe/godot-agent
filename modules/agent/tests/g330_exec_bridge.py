#!/usr/bin/env python3
"""G330 acceptance driver: a long exec.run must not make the bridge look dead.

exec.run runs the child on a worker thread and only holds the main thread for a
short inline wait (about 1.5 s). A command that is still running after that
comes back with status="running" and a job_id; the caller polls exec.run with
that job_id until it completes. While the main thread waits (inside either call)
the bridge keeps answering read-only probes, so a caller polling
`agent/ui_state` can always tell "editor is busy running my command" from
"editor crashed".

This driver proves it from the outside, with two independent connections to one
editor:

  A: tools/call exec.run <6 second command>, then polls with job_id until done
  B: agent/ui_state, repeated              -- must answer during every wait

Measured, not asserted from source: the polling A really waited out the command
(total >= 5 s) and every B request inside that window came back quickly.
"""

from __future__ import annotations

import argparse
import json
import shutil
import socket
import sys
import tempfile
import threading
import time
from pathlib import Path

TESTS = Path(__file__).resolve().parent
ROOT = TESTS.parent
sys.path.insert(0, str(ROOT / "benchmarks"))

from g11_v2 import V2Engine  # noqa: E402

FIXTURE = TESTS / "fixtures" / "g330-exec-bridge"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")

SLEEP_SEC = 6
PROBE_TIMEOUT_SEC = 3.0
MAX_LATENCY_MS = 1500
MIN_SAMPLES = 3
REQUESTS: list[tuple[str, float, str]] = []
LOCK = threading.Lock()


class Probe:
    """A second connection to the same bridge, timing one method."""

    def __init__(self, port: int, token: str) -> None:
        self.port = port
        self.token = token
        self.sock: socket.socket | None = None
        self.stream = None
        self.next_id = 1

    def __enter__(self) -> Probe:
        self.sock = socket.create_connection(("127.0.0.1", self.port), timeout=PROBE_TIMEOUT_SEC)
        self.sock.settimeout(PROBE_TIMEOUT_SEC)
        self.stream = self.sock.makefile("rwb")
        reply = self.call("initialize", {"token": self.token})
        if "error" in reply:
            raise RuntimeError(f"second connection initialize failed: {reply['error']}")
        return self

    def __exit__(self, exc_type, exc, tb) -> None:
        for closeable in (self.stream, self.sock):
            if closeable is not None:
                try:
                    closeable.close()
                except OSError:
                    pass
        self.stream = None
        self.sock = None

    def reconnect(self) -> None:
        """Start over after a timed-out sample.

        A reply that arrives after our 3 s deadline is still in the socket, so the
        next readline() would take it for the answer to the *next* request and the
        rest of the run would report nonsense (one slow sample once turned into 757
        "no answer" lines). Dropping the connection throws the stale reply away and
        every later sample measures a real round trip again.
        """
        self.__exit__(None, None, None)
        try:
            self.__enter__()
        except (OSError, RuntimeError) as exc:
            print(f"G330_RECONNECT_FAILED={type(exc).__name__}")

    def call(self, method: str, params: dict | None = None) -> dict:
        request = {"jsonrpc": "2.0", "id": self.next_id, "method": method}
        self.next_id += 1
        if params is not None:
            request["params"] = params
        self.stream.write((json.dumps(request, ensure_ascii=False) + "\n").encode("utf-8"))
        self.stream.flush()
        line = self.stream.readline()
        if not line:
            raise RuntimeError("probe connection closed by the bridge")
        return json.loads(line.decode("utf-8"))


def _sleep_command() -> str:
    # ping is not usable inside the sandbox token ("Unable to contact IP
    # driver"), and a busy-wait loop burns a core for its whole duration.
    # PowerShell's Start-Sleep aborts under the restricted token when its
    # startup cannot read the working directory, so use the cmd builtin.
    if sys.platform.startswith("win"):
        return f"timeout /t {SLEEP_SEC} /nobreak"
    return f"sleep {SLEEP_SEC}"


def run(exe: Path, keep: bool, timeout: float) -> None:
    tmp = Path(tempfile.mkdtemp(prefix="g330-exec-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid", "*.import"))
    engine = V2Engine(exe=exe, project=project, token="g330", timeout=90.0)
    try:
        with engine:
            command = _sleep_command()
            exec_reply: dict = {}
            started = 0.0

            # The second connection must be authorized before the editor goes
            # busy: `initialize` is a normal request and is only answered by a
            # frame, which is exactly what the command under test takes away.
            with Probe(engine.port, engine.token) as probe:

                def _execute() -> None:
                    try:
                        exec_reply.update(
                            engine.call(
                                "tools/call",
                                {
                                    "name": "exec.run",
                                    # The first spawn of an editor can take ~10 s on a
                                    # loaded machine (AppContainer SID + directory ACL
                                    # grant), so the deadline must not sit right above
                                    # the 6 s command or a slow spawn itself looks like
                                    # the failure under test. The client's own 90 s
                                    # socket timeout is what catches a tool that
                                    # ignores its deadline.
                                    "arguments": {"command": command, "timeout_sec": 60},
                                    "dry_run": False,
                                    "confirm": True,
                                },
                            )
                        )
                        last = exec_reply.get("result", {}).get("structuredContent", {})
                        polls = 0
                        while polls < 60 and isinstance(last, dict) and last.get("ok"):
                            data = last.get("data", {})
                            if not isinstance(data, dict) or data.get("status") != "running":
                                break
                            job_id = str(data.get("job_id", ""))
                            if not job_id:
                                break
                            polls += 1
                            reply = engine.call(
                                "tools/call",
                                {
                                    "name": "exec.run",
                                    "arguments": {"job_id": job_id},
                                    "dry_run": False,
                                    "confirm": True,
                                },
                            )
                            last = reply.get("result", {}).get("structuredContent", {})
                        exec_reply["polls"] = polls
                        exec_reply["last"] = last
                    except Exception as exc:  # noqa: BLE001 - reported through REQUESTS
                        exec_reply["_error"] = str(exc)

                worker = threading.Thread(target=_execute, daemon=True)
                started = time.monotonic()
                worker.start()
                time.sleep(0.15)  # let the tool actually enter its wait loop

                while worker.is_alive():
                    sent = time.monotonic()
                    try:
                        reply = probe.call("agent/ui_state")
                        code = "error" if "error" in reply else "ok"
                    except (TimeoutError, OSError) as exc:
                        code = f"timeout:{type(exc).__name__}"
                        reply = {}
                    elapsed_ms = (time.monotonic() - sent) * 1000.0
                    with LOCK:
                        REQUESTS.append((code, elapsed_ms, "" if code == "ok" else str(reply)[:120]))
                    if code.startswith("timeout"):
                        # Anything still in flight would be read as the answer to
                        # the next request, so drop the connection first.
                        probe.reconnect()
                    time.sleep(0.15)

                worker.join(timeout=60)
            blocked_ms = (time.monotonic() - started) * 1000.0

        result = exec_reply.get("result", {}) if isinstance(exec_reply, dict) else {}
        first_payload = result.get("structuredContent", {}) if isinstance(result, dict) else {}
        payload = (
            exec_reply.get("last", first_payload)
            if isinstance(exec_reply.get("last", first_payload), dict)
            else first_payload
        )
        with LOCK:
            samples = list(REQUESTS)
        oks = [item for item in samples if item[0] == "ok"]
        slow = [item for item in samples if item[1] > MAX_LATENCY_MS]
        failures = [item for item in samples if item[0] != "ok"]
        max_latency = max((item[1] for item in oks), default=0.0)
        first_data = first_payload.get("data", {}) if isinstance(first_payload, dict) else {}
        last_data = payload.get("data", {}) if isinstance(payload, dict) else {}

        print(f"G330_EXEC_OK={bool(payload.get('ok'))}")
        print(f"G330_EXEC_MS={blocked_ms:.0f}")
        print(f"G330_EXEC_ERROR={exec_reply.get('_error', '')}")
        print(f"G330_FIRST_STATUS={first_data.get('status', '') if isinstance(first_data, dict) else ''}")
        print(f"G330_POLLS={exec_reply.get('polls', 0)}")
        print(f"G330_FINAL_STATUS={last_data.get('status', '') if isinstance(last_data, dict) else ''}")
        print(f"G330_SAMPLES={len(samples)}")
        print(f"G330_OK_SAMPLES={len(oks)}")
        print(f"G330_MAX_LATENCY_MS={max_latency:.0f}")
        print(f"G330_SLOW_SAMPLES={len(slow)}")
        print(f"G330_FAILED_SAMPLES={len(failures)}")

        problems: list[str] = []
        if not first_payload.get("ok"):
            problems.append(f"exec.run did not start: {json.dumps(first_payload, ensure_ascii=False)[:300]}")
        if not payload.get("ok") or (isinstance(last_data, dict) and last_data.get("exit_code") != 0):
            problems.append(f"exec.run did not finish cleanly: {json.dumps(payload, ensure_ascii=False)[:300]}")
        if isinstance(last_data, dict) and last_data.get("status") != "completed":
            problems.append(f"exec.run final status was {last_data.get('status')!r}, expected 'completed'")
        if blocked_ms < 5000:
            problems.append(f"exec.run finished in {blocked_ms:.0f}ms; the {SLEEP_SEC} s command was not waited out")
        if len(oks) < MIN_SAMPLES:
            problems.append(f"only {len(oks)} state samples answered while exec.run was running")
        if failures:
            problems.append(f"{len(failures)} state samples got no answer: {failures[:3]}")
        if slow:
            problems.append(
                f"{len(slow)} state samples took longer than {MAX_LATENCY_MS}ms: "
                f"{[(round(item[1])) for item in slow][:5]}"
            )
        if problems:
            raise RuntimeError("; ".join(problems))
        print("G330_RESULT=PASS")
        print(f"G330_LOG={engine.log_path}")
        if keep:
            print(f"G330_PROJECT={project}")
    except Exception:
        print(f"G330_TMP={tmp}")
        print(f"G330_LOG={engine.log_path}")
        raise
    finally:
        if engine.proc is not None:
            engine.proc = None
        if not keep:
            shutil.rmtree(tmp, ignore_errors=True)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=180.0)
    args = parser.parse_args()
    run(args.exe, args.keep, args.timeout)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
