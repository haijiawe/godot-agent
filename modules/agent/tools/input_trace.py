#!/usr/bin/env python3
"""Record, replay and compare a game's bridge-level input trace.

Godot's runtime endpoint is newline-delimited JSON. This tool has two modes:

``record`` starts a small TCP proxy. Point an agent/editor at the proxy port;
every runtime call is forwarded to the real game and the input/step/capture
calls are written to a trace. This records exactly what the bridge received,
not OS-level raw key events (the engine does not expose those to a remote
client), but it is enough to reproduce an automated playtest.

``run`` / ``replay`` executes a trace against a running game and records the
response digest of every step. ``compare`` checks two run reports so a fixed
trace can become a regression gate.

Examples:
  python tools/input_trace.py record --target-port 4141 --listen-port 4142 --trace trace.json
  python tools/input_trace.py run --trace trace.json --port 4141 --token g101-token --out run.json
  python tools/input_trace.py replay --trace trace.json --expect run.json --port 4141 --token g101-token
  python tools/input_trace.py compare --a run-a.json --b run-b.json
"""
from __future__ import annotations

import argparse
import ctypes
import ctypes.wintypes as wintypes
import hashlib
import json
import os
import socket
import subprocess
import sys
import threading
import time
from pathlib import Path

SCHEMA = 1
TRACE_METHODS = {
    "runtime.ready", "runtime.state",
    "runtime.input", "runtime.step", "runtime.wait", "runtime.capture",
    "runtime.ui", "runtime.pick", "runtime.command", "runtime.time",
    "runtime.scene", "runtime.object", "runtime.profile", "runtime.audio",
    "runtime.animation", "runtime.multiplayer", "runtime.xr",
}
TRACE_OPS = {"call", "input", "step", "wait", "sleep", "capture", "assert"}

# Windows virtual-key -> Godot keycode name. Letters, digits and F-keys are
# generated in godot_key_name(); this table covers the non-obvious names.
VK_NAMES = {
    0x08: "Backspace", 0x09: "Tab", 0x0D: "Enter", 0x1B: "Escape",
    0x10: "Shift", 0x11: "Ctrl", 0x12: "Alt",
    0x14: "CapsLock", 0x90: "NumLock", 0x91: "ScrollLock",
    0x20: "Space", 0x21: "PageUp", 0x22: "PageDown", 0x23: "End", 0x24: "Home",
    0x25: "Left", 0x26: "Up", 0x27: "Right", 0x28: "Down",
    0x2D: "Insert", 0x2E: "Delete",
    0x5B: "Meta", 0x5C: "Meta", 0x5D: "Menu",
    0xA0: "Shift", 0xA1: "Shift", 0xA2: "Ctrl", 0xA3: "Ctrl",
    0xA4: "Alt", 0xA5: "Alt",
    0xBA: "Semicolon", 0xBB: "Equal", 0xBC: "Comma", 0xBD: "Minus",
    0xBE: "Period", 0xBF: "Slash", 0xC0: "QuoteLeft",
    0xDB: "BracketLeft", 0xDC: "BackSlash", 0xDD: "BracketRight", 0xDE: "Apostrophe",
}


def godot_key_name(vk: int) -> str:
    """Translate a Windows VK code to the name accepted by runtime.input."""
    if 0x41 <= vk <= 0x5A:
        return chr(vk)
    if 0x30 <= vk <= 0x39:
        return chr(vk)
    if 0x60 <= vk <= 0x69:
        return f"Kp {vk - 0x60}"
    if 0x70 <= vk <= 0x87:
        return f"F{vk - 0x6F}"
    return VK_NAMES.get(vk, "")


class WindowsInputRecorder:
    """Low-level Windows keyboard/mouse hook.

    This is deliberately a sidecar, not an engine feature: it records what the
    human actually typed while the game window was foreground. It never injects
    input. The callback filters by window title so a teammate's browser or IDE
    keystrokes do not pollute a playtest trace.
    """

    WH_KEYBOARD_LL = 13
    WH_MOUSE_LL = 14
    WM_KEYDOWN = 0x0100
    WM_KEYUP = 0x0101
    WM_SYSKEYDOWN = 0x0104
    WM_SYSKEYUP = 0x0105
    WM_MOUSEMOVE = 0x0200
    WM_LBUTTONDOWN = 0x0201
    WM_LBUTTONUP = 0x0202
    WM_RBUTTONDOWN = 0x0204
    WM_RBUTTONUP = 0x0205
    WM_MBUTTONDOWN = 0x0207
    WM_MBUTTONUP = 0x0208
    WM_MOUSEWHEEL = 0x020A
    WM_QUIT = 0x0012
    LLKHF_INJECTED = 0x10

    def __init__(self, window_title: str = "", max_events: int = 200000) -> None:
        if os.name != "nt":
            raise OSError("OS-level input recording is only available on Windows")
        self.window_title = (window_title or "").strip().casefold()
        self.max_events = max(1, int(max_events))
        self.events: list[dict] = []
        self.dropped = 0
        self.started_at = 0.0
        self.thread_id = 0
        self._ready = threading.Event()
        self._stopped = threading.Event()
        self._lock = threading.Lock()
        self._error: Exception | None = None
        self._thread: threading.Thread | None = None
        self._kb_hook = None
        self._mouse_hook = None

        self.user32 = ctypes.WinDLL("user32", use_last_error=True)
        self.kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
        self._hook_proc_type = ctypes.WINFUNCTYPE(
            ctypes.c_ssize_t, ctypes.c_int, wintypes.WPARAM, wintypes.LPARAM)

        class KBDLLHOOKSTRUCT(ctypes.Structure):
            _fields_ = [
                ("vkCode", wintypes.DWORD),
                ("scanCode", wintypes.DWORD),
                ("flags", wintypes.DWORD),
                ("time", wintypes.DWORD),
                ("dwExtraInfo", ctypes.c_void_p),
            ]

        class MSLLHOOKSTRUCT(ctypes.Structure):
            _fields_ = [
                ("pt", wintypes.POINT),
                ("mouseData", wintypes.DWORD),
                ("flags", wintypes.DWORD),
                ("time", wintypes.DWORD),
                ("dwExtraInfo", ctypes.c_void_p),
            ]

        self._kbd_struct = KBDLLHOOKSTRUCT
        self._mouse_struct = MSLLHOOKSTRUCT
        self._kb_proc = self._hook_proc_type(self._on_keyboard)
        self._mouse_proc = self._hook_proc_type(self._on_mouse)

        self.user32.SetWindowsHookExW.argtypes = [
            ctypes.c_int, self._hook_proc_type, wintypes.HINSTANCE, wintypes.DWORD]
        self.user32.SetWindowsHookExW.restype = ctypes.c_void_p
        self.user32.CallNextHookEx.argtypes = [
            ctypes.c_void_p, ctypes.c_int, wintypes.WPARAM, wintypes.LPARAM]
        self.user32.CallNextHookEx.restype = ctypes.c_ssize_t
        self.user32.UnhookWindowsHookEx.argtypes = [ctypes.c_void_p]
        self.user32.UnhookWindowsHookEx.restype = wintypes.BOOL
        self.user32.GetForegroundWindow.restype = wintypes.HWND
        self.user32.GetWindowTextLengthW.argtypes = [wintypes.HWND]
        self.user32.GetWindowTextLengthW.restype = ctypes.c_int
        self.user32.GetWindowTextW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
        self.user32.GetWindowTextW.restype = ctypes.c_int
        self.user32.GetMessageW.argtypes = [
            ctypes.POINTER(wintypes.MSG), wintypes.HWND, wintypes.UINT, wintypes.UINT]
        self.user32.GetMessageW.restype = wintypes.BOOL
        self.user32.TranslateMessage.argtypes = [ctypes.POINTER(wintypes.MSG)]
        self.user32.DispatchMessageW.argtypes = [ctypes.POINTER(wintypes.MSG)]
        self.user32.PostThreadMessageW.argtypes = [
            wintypes.DWORD, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
        self.user32.PostThreadMessageW.restype = wintypes.BOOL
        self.kernel32.GetModuleHandleW.argtypes = [wintypes.LPCWSTR]
        self.kernel32.GetModuleHandleW.restype = wintypes.HMODULE
        self.kernel32.GetCurrentThreadId.restype = wintypes.DWORD

    def _foreground_title(self) -> str:
        hwnd = self.user32.GetForegroundWindow()
        if not hwnd:
            return ""
        length = self.user32.GetWindowTextLengthW(hwnd)
        if length <= 0:
            return ""
        buffer = ctypes.create_unicode_buffer(length + 1)
        self.user32.GetWindowTextW(hwnd, buffer, length + 1)
        return buffer.value

    def _window_matches(self) -> bool:
        return not self.window_title or self.window_title in self._foreground_title().casefold()

    def _append(self, event: dict) -> None:
        if not self._window_matches():
            return
        with self._lock:
            if len(self.events) >= self.max_events:
                self.dropped += 1
                return
            event["t"] = round(time.perf_counter() - self.started_at, 4)
            if self.window_title:
                event["window"] = self._foreground_title()[:120]
            self.events.append(event)

    def _on_keyboard(self, n_code, w_param, l_param):
        if n_code == 0:
            data = ctypes.cast(l_param, ctypes.POINTER(self._kbd_struct)).contents
            if w_param in (self.WM_KEYDOWN, self.WM_SYSKEYDOWN, self.WM_KEYUP, self.WM_SYSKEYUP):
                vk = int(data.vkCode)
                self._append({
                    "type": "key_down" if w_param in (self.WM_KEYDOWN, self.WM_SYSKEYDOWN) else "key_up",
                    "key": godot_key_name(vk),
                    "vk": vk,
                    "scan": int(data.scanCode),
                    "flags": int(data.flags),
                    "injected": bool(data.flags & self.LLKHF_INJECTED),
                })
        return self.user32.CallNextHookEx(None, n_code, w_param, l_param)

    def _on_mouse(self, n_code, w_param, l_param):
        if n_code == 0:
            data = ctypes.cast(l_param, ctypes.POINTER(self._mouse_struct)).contents
            x, y = int(data.pt.x), int(data.pt.y)
            if w_param == self.WM_MOUSEMOVE:
                self._append({"type": "mouse_move", "x": x, "y": y, "flags": int(data.flags)})
            elif w_param in (self.WM_LBUTTONDOWN, self.WM_LBUTTONUP,
                             self.WM_RBUTTONDOWN, self.WM_RBUTTONUP,
                             self.WM_MBUTTONDOWN, self.WM_MBUTTONUP):
                button = "left" if w_param in (self.WM_LBUTTONDOWN, self.WM_LBUTTONUP) else \
                    "right" if w_param in (self.WM_RBUTTONDOWN, self.WM_RBUTTONUP) else "middle"
                self._append({
                    "type": "mouse_button",
                    "button": button,
                    "pressed": w_param in (self.WM_LBUTTONDOWN, self.WM_RBUTTONDOWN, self.WM_MBUTTONDOWN),
                    "x": x, "y": y, "flags": int(data.flags),
                })
            elif w_param == self.WM_MOUSEWHEEL:
                delta = ctypes.c_short((int(data.mouseData) >> 16) & 0xFFFF).value
                self._append({"type": "mouse_wheel", "delta": int(delta), "x": x, "y": y})
        return self.user32.CallNextHookEx(None, n_code, w_param, l_param)

    def _run(self) -> None:
        try:
            self.thread_id = int(self.kernel32.GetCurrentThreadId())
            module = self.kernel32.GetModuleHandleW(None)
            self._kb_hook = self.user32.SetWindowsHookExW(
                self.WH_KEYBOARD_LL, self._kb_proc, module, 0)
            self._mouse_hook = self.user32.SetWindowsHookExW(
                self.WH_MOUSE_LL, self._mouse_proc, module, 0)
            if not self._kb_hook:
                raise ctypes.WinError(ctypes.get_last_error())
            if not self._mouse_hook:
                raise ctypes.WinError(ctypes.get_last_error())
            self.started_at = time.perf_counter()
            self._ready.set()
            message = wintypes.MSG()
            while self.user32.GetMessageW(ctypes.byref(message), None, 0, 0) > 0:
                self.user32.TranslateMessage(ctypes.byref(message))
                self.user32.DispatchMessageW(ctypes.byref(message))
        except Exception as exc:  # noqa: BLE001 - surfaced through start()
            self._error = exc
            self._ready.set()
        finally:
            for hook in (self._kb_hook, self._mouse_hook):
                if hook:
                    self.user32.UnhookWindowsHookEx(hook)
            self._kb_hook = self._mouse_hook = None
            self._stopped.set()

    def start(self, timeout: float = 2.0) -> None:
        self._thread = threading.Thread(target=self._run, name="os-input-hook", daemon=True)
        self._thread.start()
        if not self._ready.wait(timeout):
            raise OSError("timed out installing the Windows input hook")
        if self._error is not None:
            raise OSError(f"cannot install the Windows input hook: {self._error}")

    def stop(self) -> None:
        if self.thread_id:
            self.user32.PostThreadMessageW(self.thread_id, self.WM_QUIT, 0, 0)
        if self._thread is not None:
            self._thread.join(timeout=2.0)

    def report(self) -> dict:
        with self._lock:
            events = list(self.events)
        summary = summarize_os_events(events)
        summary["backend"] = "windows-low-level-hook"
        summary["window_title_filter"] = self.window_title
        summary["dropped"] = self.dropped
        return summary


def summarize_os_events(events: list[dict]) -> dict:
    """Summarize a human-input capture; this is evidence, not a replay trace."""
    events = [event for event in events if isinstance(event, dict)]
    counts: dict[str, int] = {}
    keys: dict[str, int] = {}
    down: dict[str, float] = {}
    holds: list[float] = []
    injected = 0
    for event in events:
        kind = str(event.get("type", ""))
        counts[kind] = counts.get(kind, 0) + 1
        if event.get("injected"):
            injected += 1
        if kind in {"key_down", "key_up"}:
            key = str(event.get("key", ""))
            if key:
                keys[key] = keys.get(key, 0) + 1
            if kind == "key_down" and key:
                down[key] = float(event.get("t", 0.0))
            elif kind == "key_up" and key in down:
                holds.append(max(0.0, float(event.get("t", 0.0)) - down.pop(key)))
    times = [float(event.get("t", 0.0)) for event in events]
    return {
        "schema": SCHEMA,
        "count": len(events),
        "duration_s": round(max(times) - min(times), 3) if times else 0.0,
        "types": counts,
        "keys": dict(sorted(keys.items(), key=lambda item: (-item[1], item[0]))),
        "injected_events": injected,
        "hold_count": len(holds),
        "hold_mean_ms": round(sum(holds) / len(holds) * 1000.0, 1) if holds else 0.0,
        "hold_max_ms": round(max(holds) * 1000.0, 1) if holds else 0.0,
        "unreleased_keys": sorted(down),
    }



class TraceError(RuntimeError):
    pass


def _canonical(value) -> str:
    return json.dumps(value, ensure_ascii=False, sort_keys=True, separators=(",", ":"))


def digest(value) -> str:
    return hashlib.sha1(_canonical(value).encode("utf-8")).hexdigest()[:16]


def _path_get(data, dotted: str):
    current = data
    for part in dotted.split("."):
        if not part:
            continue
        if isinstance(current, dict):
            if part not in current:
                return None
            current = current[part]
        elif isinstance(current, list) and part.isdigit():
            index = int(part)
            if index >= len(current):
                return None
            current = current[index]
        else:
            return None
    return current


def _compare(expected, actual) -> bool:
    if isinstance(expected, dict) and isinstance(actual, dict):
        return all(key in actual and _compare(value, actual[key]) for key, value in expected.items())
    if isinstance(expected, list) and isinstance(actual, list):
        return len(expected) == len(actual) and all(_compare(a, b) for a, b in zip(expected, actual))
    return expected == actual


def load_trace(path: Path) -> dict:
    data = json.loads(path.read_text(encoding="utf-8"))
    if data.get("schema") != SCHEMA:
        raise TraceError(f"unsupported trace schema: {data.get('schema')}")
    steps = data.get("steps")
    if not isinstance(steps, list) or not steps:
        raise TraceError("trace needs a non-empty steps array")
    for index, step in enumerate(steps):
        if not isinstance(step, dict):
            raise TraceError(f"step {index} is not an object")
        op = step.get("op")
        if op not in TRACE_OPS:
            raise TraceError(f"step {index} has unknown op {op!r}")
        if op == "call" and not isinstance(step.get("method"), str):
            raise TraceError(f"step {index} call needs method")
        if op == "wait" and not isinstance(step.get("method"), str):
            raise TraceError(f"step {index} wait needs method")
        if op == "assert" and not isinstance(step.get("method"), str):
            raise TraceError(f"step {index} assert needs method")
        if op == "input" and not isinstance(step.get("params"), dict):
            raise TraceError(f"step {index} input needs params")
        if op == "step":
            frames = step.get("frames", 1)
            if not isinstance(frames, int) or frames < 1 or frames > 600:
                raise TraceError(f"step {index} frames must be 1..600")
    return data


class RpcClient:
    def __init__(self, host: str, port: int, token: str = "", timeout: float = 10.0) -> None:
        self.sock = socket.create_connection((host, port), timeout=timeout)
        self.sock.settimeout(timeout)
        self.token = token
        self.buffer = b""

    def call(self, method: str, params: dict | None = None) -> dict:
        request = {"token": self.token, "method": method, "params": params or {}}
        self.sock.sendall((json.dumps(request, ensure_ascii=False) + "\n").encode("utf-8"))
        while b"\n" not in self.buffer:
            chunk = self.sock.recv(65536)
            if not chunk:
                raise TraceError(f"connection closed while waiting for {method}")
            self.buffer += chunk
        line, self.buffer = self.buffer.split(b"\n", 1)
        return json.loads(line.decode("utf-8"))

    def close(self) -> None:
        try:
            self.sock.close()
        except OSError:
            pass


def _method_for(step: dict) -> tuple[str, dict]:
    op = step["op"]
    if op == "input":
        return "runtime.input", step.get("params", {})
    if op == "step":
        return "runtime.step", {"frames": step.get("frames", 1)}
    if op == "capture":
        return "runtime.capture", step.get("params", {})
    if op in {"call", "wait", "assert"}:
        return step["method"], step.get("params", {})
    raise TraceError(f"{op} is not a bridge call")


def execute_trace(trace: dict, client, sleep=time.sleep, time_fn=time.monotonic) -> dict:
    steps = trace["steps"]
    results = []
    for index, step in enumerate(steps):
        op = step["op"]
        started = time_fn()
        record = {"index": index, "op": op}
        try:
            if op == "sleep":
                milliseconds = float(step.get("ms", 0.0))
                sleep(max(0.0, milliseconds / 1000.0))
                record.update({"ok": True, "ms": round(milliseconds, 3)})
            elif op == "wait":
                record.update(_wait_step(step, client, sleep, time_fn))
            elif op == "assert":
                reply = client.call(step["method"], step.get("params", {}))
                actual = _path_get(reply, step.get("path", ""))
                record["actual"] = actual
                if "equals" in step and not _compare(step["equals"], actual):
                    raise TraceError(f"assert {step.get('path')} != {step['equals']}")
                if "min" in step and (not isinstance(actual, (int, float)) or actual < step["min"]):
                    raise TraceError(f"assert {step.get('path')} < {step['min']}")
                if "max" in step and (not isinstance(actual, (int, float)) or actual > step["max"]):
                    raise TraceError(f"assert {step.get('path')} > {step['max']}")
                record.update({"ok": bool(reply.get("ok", True)), "data_digest": digest(reply)})
            else:
                method, params = _method_for(step)
                reply = client.call(method, params)
                record["method"] = method
                record["ok"] = bool(reply.get("ok", True))
                record["data_digest"] = digest(reply.get("data", reply))
                if not record["ok"]:
                    record["error"] = reply.get("error", reply.get("code", ""))
        except (OSError, TraceError, ValueError, json.JSONDecodeError) as exc:
            record.update({"ok": False, "error": str(exc)})
        record["elapsed_ms"] = round((time_fn() - started) * 1000.0, 3)
        results.append(record)
        if not record.get("ok", False):
            break
    return {
        "schema": SCHEMA,
        "name": trace.get("name", "trace"),
        "trace": trace.get("name", ""),
        "steps": results,
        "ok": all(item.get("ok", False) for item in results) and len(results) == len(steps),
        "completed": len(results),
        "total": len(steps),
    }


def _wait_step(step: dict, client, sleep, time_fn) -> dict:
    timeout = float(step.get("timeout_ms", 5000)) / 1000.0
    interval = max(0.001, float(step.get("interval_ms", 50)) / 1000.0)
    deadline = time_fn() + timeout
    last = None
    while time_fn() <= deadline:
        reply = client.call(step["method"], step.get("params", {}))
        last = reply
        actual = _path_get(reply, step.get("path", ""))
        if "equals" in step and _compare(step["equals"], actual):
            return {"ok": True, "actual": actual, "data_digest": digest(reply)}
        if "min" in step and isinstance(actual, (int, float)) and actual >= step["min"]:
            return {"ok": True, "actual": actual, "data_digest": digest(reply)}
        sleep(interval)
    return {"ok": False, "error": f"wait timed out after {timeout:.3f}s", "actual": None if last is None else _path_get(last, step.get("path", ""))}


def compare_runs(a: dict, b: dict, compare_digests: bool = False) -> dict:
    """Compare two runs.

    Assertions are the regression contract. Call/input/step responses often
    contain frame- or time-dependent state, so response digests are compared
    only when explicitly requested.
    """
    diffs = []
    sa, sb = a.get("steps", []), b.get("steps", [])
    for index in range(max(len(sa), len(sb))):
        left = sa[index] if index < len(sa) else {}
        right = sb[index] if index < len(sb) else {}
        if left.get("op") != right.get("op") or not left.get("ok") or not right.get("ok"):
            if left.get("op") != right.get("op") or left.get("ok") != right.get("ok"):
                diffs.append({"index": index, "a": left, "b": right, "reason": "status/op"})
            continue
        if left.get("op") == "assert" and left.get("actual") != right.get("actual"):
            diffs.append({"index": index, "a": left.get("actual"), "b": right.get("actual"), "reason": "assert"})
        elif compare_digests and left.get("op") in {"call", "input", "step", "capture"}:
            if left.get("data_digest") != right.get("data_digest"):
                diffs.append({"index": index, "a": left.get("data_digest"), "b": right.get("data_digest"),
                              "reason": "digest"})
    return {"schema": SCHEMA, "ok": not diffs and a.get("ok") == b.get("ok"), "diffs": diffs,
            "a": a.get("name"), "b": b.get("name")}


class Recorder:
    """Single-client TCP proxy that records bridge calls as trace steps."""

    def __init__(self, listen_host: str, listen_port: int, target_host: str, target_port: int,
                 trace_path: Path, seconds: float = 0.0, os_input: bool = False,
                 window_title: str = "", max_os_events: int = 200000) -> None:
        self.listen = (listen_host, listen_port)
        self.target = (target_host, target_port)
        self.trace_path = trace_path
        self.seconds = seconds
        self.steps: list[dict] = []
        self.name = "recorded"
        self.os_input = os_input
        self.window_title = window_title
        self.max_os_events = max_os_events
        self.os_recorder: WindowsInputRecorder | None = None
        self._stop = threading.Event()

    def _record_line(self, line: bytes) -> None:
        try:
            request = json.loads(line.decode("utf-8"))
        except (UnicodeDecodeError, json.JSONDecodeError):
            return
        method = request.get("method")
        if method not in TRACE_METHODS:
            return
        params = request.get("params", {})
        if method == "runtime.input":
            self.steps.append({"op": "input", "params": params})
        elif method == "runtime.step":
            self.steps.append({"op": "step", "frames": int(params.get("frames", 1))})
        elif method == "runtime.capture":
            self.steps.append({"op": "capture", "params": params})
        else:
            self.steps.append({"op": "call", "method": method, "params": params})

    def run(self) -> int:
        if self.os_input:
            try:
                self.os_recorder = WindowsInputRecorder(
                    window_title=self.window_title, max_events=self.max_os_events)
                self.os_recorder.start()
                print(f"input trace: OS hook active (window filter: "
                      f"{self.window_title or 'all foreground windows'})", file=sys.stderr)
            except OSError as exc:
                print(f"input trace: OS hook FAIL: {exc}", file=sys.stderr)
                return 2
        server = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        server.bind(self.listen)
        server.listen(1)
        server.settimeout(1.0)
        print(f"input trace: recording on {self.listen[0]}:{self.listen[1]} -> "
              f"{self.target[0]}:{self.target[1]}", file=sys.stderr)
        deadline = time.monotonic() + self.seconds if self.seconds > 0 else None
        client = None
        upstream = None
        try:
            while not self._stop.is_set():
                if deadline is not None and time.monotonic() >= deadline:
                    break
                try:
                    client, _ = server.accept()
                    break
                except socket.timeout:
                    continue
            if client is None:
                print("input trace: no client connected", file=sys.stderr)
                return 1
            upstream = socket.create_connection(self.target, timeout=10.0)
            client.settimeout(1.0)
            upstream.settimeout(1.0)
            threads = [
                threading.Thread(target=self._forward, args=(client, upstream, True), daemon=True),
                threading.Thread(target=self._forward, args=(upstream, client, False), daemon=True),
            ]
            for thread in threads:
                thread.start()
            while any(thread.is_alive() for thread in threads):
                if deadline is not None and time.monotonic() >= deadline:
                    break
                time.sleep(0.1)
        finally:
            if self.os_recorder is not None:
                self.os_recorder.stop()
            for sock in (client, upstream):
                if sock is not None:
                    try:
                        sock.close()
                    except OSError:
                        pass
            server.close()
        self.trace_path.parent.mkdir(parents=True, exist_ok=True)
        trace = {"schema": SCHEMA, "name": self.name, "steps": self.steps}
        if self.os_recorder is not None:
            trace["os_events"] = self.os_recorder.events
            trace["os_input"] = self.os_recorder.report()
        self.trace_path.write_text(json.dumps(trace, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        print(f"input trace: recorded {len(self.steps)} bridge steps -> {self.trace_path}")
        if self.os_recorder is not None:
            print(f"input trace: recorded {len(self.os_recorder.events)} OS events "
                  f"({self.os_recorder.dropped} dropped)")
        return 0

    def _forward(self, source: socket.socket, target: socket.socket, record: bool = False) -> None:
        buffer = b""
        try:
            while not self._stop.is_set():
                try:
                    chunk = source.recv(65536)
                except socket.timeout:
                    continue
                except OSError:
                    break
                if not chunk:
                    break
                try:
                    target.sendall(chunk)
                except OSError:
                    break
                buffer += chunk
                while b"\n" in buffer:
                    line, buffer = buffer.split(b"\n", 1)
                    # Only client -> game lines are requests; game replies carry no method.
                    if record and b'"method"' in line:
                        self._record_line(line + b"\n")
        finally:
            # One direction closing means the session is over; stop the peer
            # thread too so `record` exits without waiting for --seconds.
            self._stop.set()
            try:
                target.shutdown(socket.SHUT_WR)
            except OSError:
                pass


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="bridge-level input trace recorder/replayer")
    sub = parser.add_subparsers(dest="command", required=True)

    record = sub.add_parser("record")
    record.add_argument("--listen-host", default="127.0.0.1")
    record.add_argument("--listen-port", type=int, required=True)
    record.add_argument("--target-host", default="127.0.0.1")
    record.add_argument("--target-port", type=int, required=True)
    record.add_argument("--trace", type=Path, default=Path("input-trace.json"))
    record.add_argument("--seconds", type=float, default=0.0)
    record.add_argument("--os-input", action="store_true",
                        help="also capture real Windows keyboard/mouse events with a low-level hook")
    record.add_argument("--window-title", default="",
                        help="only keep OS events while the foreground window title contains this text")
    record.add_argument("--max-os-events", type=int, default=200000)

    os_report = sub.add_parser("os-report")
    os_report.add_argument("--trace", type=Path, required=True)
    os_report.add_argument("--out", type=Path)

    os_record = sub.add_parser("os-record")
    os_record.add_argument("--trace", type=Path, default=Path("os-input.json"))
    os_record.add_argument("--seconds", type=float, default=600.0)
    os_record.add_argument("--window-title", default="",
                           help="only keep OS events while the foreground window title contains this text")
    os_record.add_argument("--max-os-events", type=int, default=200000)
    os_record.add_argument("--launch", type=Path,
                           help="optional game exe to launch; recording stops when it exits "
                                "or --seconds elapses")

    run = sub.add_parser("run")
    run.add_argument("--trace", type=Path, required=True)
    run.add_argument("--host", default="127.0.0.1")
    run.add_argument("--port", type=int, required=True)
    run.add_argument("--token", default="")
    run.add_argument("--out", type=Path)

    replay = sub.add_parser("replay")
    replay.add_argument("--trace", type=Path, required=True)
    replay.add_argument("--expect", type=Path, required=True)
    replay.add_argument("--host", default="127.0.0.1")
    replay.add_argument("--port", type=int, required=True)
    replay.add_argument("--token", default="")
    replay.add_argument("--out", type=Path)

    compare = sub.add_parser("compare")
    compare.add_argument("--a", type=Path, required=True)
    compare.add_argument("--b", type=Path, required=True)
    compare.add_argument("--digests", action="store_true",
                         help="also compare response digests (strict; frame-dependent fields will drift)")

    args = parser.parse_args(argv)
    try:
        if args.command == "record":
            return Recorder(args.listen_host, args.listen_port, args.target_host,
                            args.target_port, args.trace, args.seconds,
                            os_input=args.os_input, window_title=args.window_title,
                            max_os_events=args.max_os_events).run()
        if args.command == "os-record":
            recorder = WindowsInputRecorder(window_title=args.window_title,
                                            max_events=args.max_os_events)
            recorder.start()
            print(f"input trace: OS hook active for {args.seconds:g}s "
                  f"(window filter: {args.window_title or 'all foreground windows'})",
                  file=sys.stderr)
            proc: subprocess.Popen | None = None
            launch_meta: dict = {}
            if args.launch is not None:
                exe = args.launch.resolve()
                if not exe.is_file():
                    raise OSError(f"launch exe not found: {exe}")
                proc = subprocess.Popen([str(exe)], cwd=exe.parent)
                launch_meta = {"exe": str(exe), "pid": proc.pid}
                print(f"input trace: launched {exe} pid={proc.pid}", file=sys.stderr)
            try:
                deadline = time.monotonic() + max(0.1, args.seconds)
                while time.monotonic() < deadline:
                    if proc is not None and proc.poll() is not None:
                        break
                    time.sleep(0.2)
            except KeyboardInterrupt:
                pass
            finally:
                recorder.stop()
                if proc is not None and proc.poll() is None:
                    proc.terminate()
                    try:
                        proc.wait(timeout=10)
                    except subprocess.TimeoutExpired:
                        proc.kill()
            if proc is not None:
                launch_meta["exit_code"] = proc.poll()
            payload = {
                "schema": SCHEMA,
                "name": "os-human-session",
                "os_events": recorder.events,
                "os_input": recorder.report(),
                "launch": launch_meta,
            }
            args.trace.parent.mkdir(parents=True, exist_ok=True)
            args.trace.write_text(json.dumps(payload, ensure_ascii=False, indent=2) + "\n",
                                  encoding="utf-8")
            print(json.dumps(recorder.report(), ensure_ascii=False, indent=2))
            print(f"input trace: wrote {len(recorder.events)} OS events -> {args.trace}")
            return 0 if recorder.events else 1
            data = json.loads(args.trace.read_text(encoding="utf-8"))
            report = data.get("os_input") if isinstance(data.get("os_input"), dict) else {}
            if not report:
                report = summarize_os_events(data.get("os_events", []))
            text = json.dumps(report, ensure_ascii=False, indent=2)
            if args.out:
                args.out.parent.mkdir(parents=True, exist_ok=True)
                args.out.write_text(text + "\n", encoding="utf-8")
            print(text)
            return 0 if int(report.get("count", 0)) > 0 else 1
        if args.command == "compare":
            report = compare_runs(json.loads(args.a.read_text(encoding="utf-8")),
                                  json.loads(args.b.read_text(encoding="utf-8")),
                                  compare_digests=bool(args.digests))
            print(json.dumps(report, ensure_ascii=False, indent=2))
            return 0 if report["ok"] else 1
        trace = load_trace(args.trace)
        client = RpcClient(args.host, args.port, args.token)
        try:
            report = execute_trace(trace, client)
        finally:
            client.close()
        text = json.dumps(report, ensure_ascii=False, indent=2)
        if args.out:
            args.out.parent.mkdir(parents=True, exist_ok=True)
            args.out.write_text(text + "\n", encoding="utf-8")
        print(text)
        if args.command == "replay":
            expected = json.loads(args.expect.read_text(encoding="utf-8"))
            diff = compare_runs(expected, report)
            print(json.dumps(diff, ensure_ascii=False, indent=2))
            return 0 if diff["ok"] else 1
        return 0 if report["ok"] else 1
    except (OSError, TraceError, ValueError, KeyError, json.JSONDecodeError) as exc:
        print(f"input trace: FAIL: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
