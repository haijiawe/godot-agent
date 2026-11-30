"""run_engine.py — 起一个真引擎、等端口、跑 M1 测试、收尸。

这个脚本只做一件事，但要把这件事做干净：
**无论测试成功、失败、还是引擎一启动就崩，都不许留下孤儿进程。**

为什么孤儿进程这么要命（实测踩过）：
  1. `.console.exe` 只是个包装器，它**再派生** `godot.windows.editor.x86_64.exe`。
     只 kill 包装进程 PID，真正干活的那个会活下来继续占着 4141 端口。
     下一次测试就会连到**旧二进制**上，结论完全错（症状：
     `ERROR: agenthost: cannot listen on 127.0.0.1:4141 (error 22).`）。
  2. 同一批子进程还锁着 `bin\\*.exe`，下一次 scons 链接就 `拒绝访问`，
     而且 SCons 会把这个真因掩盖成 `AttributeError: 'list' object has no attribute 'path'`，
     查半天查不到点子上。

所以这里的 kill 不是 `terminate()` 而是 `taskkill /PID <pid> /T /F`（/T 杀整棵树），
kill 之后**轮询等到进程真的消失**（不是固定 sleep 自欺欺人），
再验证目标 exe 没有被谁以独占方式锁着。

用法：
    python run_engine.py --exe <引擎可执行文件> --port 4141
    python run_engine.py                       # exe 从环境变量 GODOT_EXE 取
    python run_engine.py --check-only          # 只做预检：清残留 + 端口 + 锁
    python run_engine.py --cleanup             # 只清残留进程，不跑测试

刻意不硬编码引擎路径：本仓库的目录规则禁止在 tests/ 下出现绝对路径
（挪一次目录就全废）。引擎在哪属于"机器的事实"，用参数或环境变量传。
"""

from __future__ import annotations

import argparse
import ctypes
import json
import os
import shutil
import socket
import subprocess
import shlex
import sys

# Windows 控制台默认代码页 936(GBK)，打印 ⊇ / «» / µ 这类字符会抛
# UnicodeEncodeError 并让脚本以 1 退出——看起来像"测试失败"，其实是编码问题。
# 强制把标准输出/错误切到 UTF-8：测试结果不该取决于控制台设置。
for _stream in (sys.stdout, sys.stderr):
    try:
        _stream.reconfigure(encoding="utf-8")
    except (AttributeError, OSError):
        pass

import tempfile
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
DEFAULT_PROJECT = HERE.parent / "fixtures"
TEST_M1 = HERE / "test_m1.py"
TEST_M3 = HERE / "test_m3.py"
TEST_UI = HERE / "test_ui.py"
TEST_T3 = HERE / "test_t3.py"
TEST_M4 = HERE / "test_m4.py"
TEST_GAME_MODE = HERE / "test_game_mode.py"
TEST_RUNTIME = HERE / "test_runtime.py"
TEST_BATCH = HERE / "test_batch.py"
TEST_LOGS = HERE / "test_logs.py"
TEST_SCRIPT = HERE / "test_script.py"
TEST_DANGER = HERE / "test_danger_tools.py"
TEST_P5 = HERE / "test_p5_domains.py"
TEST_LIFECYCLE = HERE / "test_lifecycle.py"
TEST_ONBOARDING = HERE / "test_onboarding.py"
RUNTIME_PROJECT = HERE.parent / "fixtures_runtime"
EXAMPLE_PROJECT = HERE.parent.parent / "examples" / "demo-project"


def _suites(choice: str):
    """把 --tests 的选择翻译成 [(名字, 脚本路径)] 的串行列表。

    刻意**串行**：这些测试都会在同一台引擎上建/删节点、改界面状态，
    并行跑会互相看见对方留下的状态，断言就不可信了。
    """
    table = {"m1": [("m1", TEST_M1)],
             "m3": [("m3", TEST_M3)],
             "ui": [("ui", TEST_UI)],
             "t3": [("t3", TEST_T3)],
             "m4": [("m4", TEST_M4)],
             # game 是**唯一**不带 --editor 的一套：它要证明模块在真游戏
             # 进程里能干净活着。2026-11-18 那次 0xC0000005 崩溃就是因为它
             # 从没被任何测试跑过（run_engine.py 早年只造了编辑器那条命令）。
             "game": [("game", TEST_GAME_MODE)],
             # runtime 也是游戏进程，但要多一个条件：它的控制/注入工具要危险
             # 能力位（engine.control / input），所以引擎必须带 --agent-allow-danger；
             # 项目也不是 fixtures 而是 fixtures_runtime（一个真在跑、会响应输入的游戏）。
             "runtime": [("runtime", TEST_RUNTIME)],
             # batch 验 tools.batch：原子批量与撤销回滚。它要写工具 +
             # 撤销栈（scene.node.create 是 undo=true），所以走编辑器模式。
             "batch": [("batch", TEST_BATCH)],
             # logs 只读：读 user://logs/ 下的引擎日志尾部，编辑器模式即可。
             "logs": [("logs", TEST_LOGS)],
             # script 要 engine.script（危险档才允许执行代码），引擎必须带
             # --agent-allow-danger；它自己还会另起一台引擎验失败路径。
             "script": [("script", TEST_SCRIPT)],
             # p1 验 P1 补齐的危险/反射工具。engine.classdb.call / set 只在 full
             # 档可见，所以这一套用 --agent-allow-all 启动；不带 --editor 的启动
             # 档差异由 test_game_mode 单独覆盖。
             "p1": [("p1", TEST_DANGER)],
             # p5 验 P5 的四个域（animation/tilemap/audio/material）。它要写档
             # （scene.write / resource.write 与撤销栈），并且打开 p5.tscn 而不是
             # main.tscn；工具本身不需要危险档。
             "p5": [("p5", TEST_P5)],
             # lifecycle 验 run.scene 真起停 + engine.quit 真退出码。run.scene 与
             # quit 都是 T3，引擎必须带 --agent-allow-danger；Q 段自己另起一台
             # 一次性引擎，所以它必须单独跑、不能混进 all（会退出当前引擎）。
             "lifecycle": [("lifecycle", TEST_LIFECYCLE)],
             # onboarding 按 examples/demo-project/README 的三条新手任务跑一遍；
             # 它是给人复现上手流程的，不属于任何里程碑套件，也不进 all。
             "onboarding": [("onboarding", TEST_ONBOARDING)],
             # all 刻意不含 t3：t3 要求引擎带 --agent-allow-danger 启动，
             # 和 m1/m3/ui 的启动档不同，混在一起要么白跑一遍引擎、
             # 要么让 all 悄悄多拿一组危险能力位（那会掩盖降档失效的回归）。
             # m4 **必须排最后**：它的最后一组会用 editor/file_quit 把引擎真的退掉
             # （engine.shutting_down 只在那条路径上发）。放在前面会让后面的套件
             # 连不上引擎，表现成"回归全红"。
             "all": [("m1", TEST_M1), ("m3", TEST_M3), ("ui", TEST_UI), ("m4", TEST_M4)]}
    return table[choice]

EXE_NAME_CONSOLE = "godot.windows.editor.x86_64.console.exe"
EXE_NAME_MAIN = "godot.windows.editor.x86_64.exe"

IS_WINDOWS = os.name == "nt"

# taskkill：等整棵树消失的最长时间。给够时间是因为进程可能正卡在磁盘 IO 上。
KILL_TIMEOUT_S = 30.0


# ---------------------------------------------------------------------------
# 引擎可执行文件查找（顺序写死，别乱调：显式参数最可信，PATH 最不可信）
# ---------------------------------------------------------------------------


def find_exe(explicit: str | None) -> str | None:
    """按优先级找引擎可执行文件。返回 None 表示没找到。"""
    candidates = [
        explicit,
        os.environ.get("GODOT_EXE"),
        os.environ.get("GODOT_CONSOLE_EXE"),
        shutil.which("godot"),
        shutil.which("godot4"),
    ]
    for c in candidates:
        if c and Path(c).is_file():
            return str(Path(c).resolve())
    return None


# ---------------------------------------------------------------------------
# 进程 / 端口 / 文件锁的机器事实（只用标准库 + Windows 自带命令）
# ---------------------------------------------------------------------------


def _ps(script: str) -> str:
    """跑一段 PowerShell 并拿回文本。UTF-8 进出，避免中文被码页搞成乱码。"""
    if not IS_WINDOWS:
        return ""
    full = "[Console]::OutputEncoding=[System.Text.Encoding]::UTF8\n" + script
    try:
        done = subprocess.run(
            ["powershell", "-NoProfile", "-NonInteractive", "-Command", full],
            capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=60,
        )
        return done.stdout or ""
    except (OSError, subprocess.SubprocessError):
        return ""


def _norm(path: str) -> str:
    return str(path).replace("/", "\\").rstrip("\\").lower()


def list_processes() -> list[dict]:
    """列出所有进程（pid/name/cmdline）。拿不到 cmdline 就用空串，不影响按名过滤。"""
    raw = _ps(
        "Get-CimInstance Win32_Process | "
        "Select-Object ProcessId,Name,CommandLine | ConvertTo-Json -Compress"
    ).strip()
    if raw:
        try:
            data = json.loads(raw)
        except json.JSONDecodeError:
            data = []
        if isinstance(data, dict):
            data = [data]
        out = []
        for item in data if isinstance(data, list) else []:
            if not isinstance(item, dict):
                continue
            try:
                pid = int(item.get("ProcessId"))
            except (TypeError, ValueError):
                continue
            out.append({
                "pid": pid,
                "name": item.get("Name") or "",
                "cmdline": item.get("CommandLine") or "",
            })
        return out

    # 兜底：tasklist 没有命令行，只能按镜像名
    out = []
    try:
        done = subprocess.run(["tasklist", "/FO", "CSV", "/NH"],
                              capture_output=True, text=True, encoding="utf-8",
                              errors="replace", timeout=60)
    except (OSError, subprocess.SubprocessError):
        return out
    for line in (done.stdout or "").splitlines():
        parts = [p.strip('"') for p in line.split('","')]
        if len(parts) >= 2:
            try:
                out.append({"pid": int(parts[1]), "name": parts[0].strip('"'), "cmdline": ""})
            except ValueError:
                continue
    return out


def _is_godot_name(name: str) -> bool:
    low = (name or "").lower()
    return low.startswith("godot") and low.endswith(".exe")


def find_residual_godot(project: Path, exe: str | None) -> list[dict]:
    """找"属于本次测试"的残留 godot 进程。

    判据（任一命中）：命令行里出现本测试项目目录；命令行里出现目标 exe 路径。
    只按名字杀会把别人正在跑的编辑器一起干掉，所以必须带命令行证据。
    """
    proj = _norm(str(project))
    exe_path = _norm(exe) if exe else ""
    found = []
    for proc in list_processes():
        if not _is_godot_name(proc["name"]):
            continue
        cmd = _norm(proc["cmdline"])
        if not cmd:
            # 拿不到命令行时只能按镜像名保守判断：名字里带 godot 的都算潜在残留
            found.append(proc)
            continue
        if proj in cmd or (exe_path and exe_path in cmd):
            found.append(proc)
    return found


def pid_alive(pid: int, expect_name: str | None = None) -> bool:
    """PID 是否还活着（目标进程本身，不是"这个号码又被别人用了"）。

    PID 会被复用：刚 kill 掉的 30036 可能在几毫秒后被一个新进程拿走。
    所以能拿到进程名时要一起比（expect_name）——名字对不上就说明**我们的目标已经死了**，
    只是号码被别人借走了，不能算"还活着"（否则收尸会白等一轮超时）。

    ctypes 的 restype/argtypes 必须显式设置：句柄在 64 位下是宽指针，
    不设 restype 会被截成 32 位，GetExitCodeProcess 拿到一个坏句柄后静默返回 False。
    """
    if pid <= 0:
        return False
    if not IS_WINDOWS:
        try:
            os.kill(pid, 0)
            return True
        except OSError:
            return False

    k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    k32.OpenProcess.restype = ctypes.c_void_p
    k32.OpenProcess.argtypes = (ctypes.c_uint32, ctypes.c_int, ctypes.c_uint32)
    k32.GetExitCodeProcess.argtypes = (ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint32))
    k32.GetExitCodeProcess.restype = ctypes.c_int
    k32.CloseHandle.argtypes = (ctypes.c_void_p,)
    k32.CloseHandle.restype = ctypes.c_int
    k32.QueryFullProcessImageNameW.argtypes = (
        ctypes.c_void_p, ctypes.c_uint32, ctypes.c_wchar_p, ctypes.POINTER(ctypes.c_uint32))
    k32.QueryFullProcessImageNameW.restype = ctypes.c_int

    PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
    handle = k32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, 0, pid)
    if not handle:
        return False
    try:
        code = ctypes.c_uint32()
        if not k32.GetExitCodeProcess(handle, ctypes.byref(code)):
            return False
        if code.value != 259:  # STILL_ACTIVE
            return False
        if expect_name:
            buf = ctypes.create_unicode_buffer(1024)
            size = ctypes.c_uint32(1024)
            if k32.QueryFullProcessImageNameW(handle, 0, buf, ctypes.byref(size)):
                got = os.path.basename(buf.value or "").lower()
                if got and got != expect_name.lower():
                    return False  # PID 被复用：我们的目标已经死了
        return True
    finally:
        k32.CloseHandle(handle)


def taskkill_tree(pid: int) -> tuple[bool, str]:
    """taskkill /PID <pid> /T /F：/T 是关键，它杀整棵进程树。"""
    if not IS_WINDOWS:
        return False, "非 Windows：不支持 taskkill"
    try:
        done = subprocess.run(["taskkill", "/PID", str(pid), "/T", "/F"],
                              capture_output=True, text=True, encoding="utf-8",
                              errors="replace", timeout=60)
    except (OSError, subprocess.SubprocessError) as e:
        return False, f"{type(e).__name__}: {e}"
    msg = ((done.stdout or "") + (done.stderr or "")).strip()
    return done.returncode == 0, msg


def kill_until_gone(pids, project: Path, exe: str | None,
                    timeout_s: float = KILL_TIMEOUT_S) -> tuple[bool, list[str]]:
    """kill 整棵树，然后**轮询到进程真的消失**。不固定 sleep——固定 sleep 只是在赌。"""
    names: dict[int, str] = {}
    for proc in list_processes():
        try:
            names[int(proc["pid"])] = (proc.get("name") or "").lower()
        except (TypeError, ValueError):
            continue

    notes: list[str] = []
    targets = sorted({int(p) for p in pids if p})
    for pid in targets:
        ok, msg = taskkill_tree(pid)
        first = msg.splitlines()[0] if msg else ""
        notes.append(f"taskkill /PID {pid} /T /F → {'成功' if ok else '失败'}"
                     + (f"（{first}）" if first else ""))

    deadline = time.monotonic() + timeout_s
    waited = 0.0
    while True:
        # 带上进程名一起比：PID 被复用不算"还活着"（详见 pid_alive 的说明）
        alive = [p for p in targets if pid_alive(p, names.get(p))]
        residual = find_residual_godot(project, exe)
        if not alive and not residual:
            notes.append(f"轮询确认：目标 PID 与残留 godot 进程均已消失（等待 {waited:.2f}s）")
            return True, notes
        if time.monotonic() >= deadline:
            detail = [f"PID {p} 仍存活" for p in alive]
            detail += [f"残留 {r['name']}(PID {r['pid']})" for r in residual]
            notes.append(f"轮询 {waited:.2f}s 后仍未清理干净：" + "；".join(detail))
            return False, notes
        time.sleep(0.15)
        waited += 0.15


def port_listening(port: int, host: str = "127.0.0.1") -> bool:
    """端口上是否有人在 listen。能 connect 上就说明有。"""
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s.settimeout(0.5)
    try:
        s.connect((host, port))
        return True
    except OSError:
        return False
    finally:
        s.close()


def port_owner_pids(port: int) -> list[int]:
    """谁占着这个端口：netstat -ano 里 LISTENING 行的 PID。"""
    if not IS_WINDOWS:
        return []
    try:
        done = subprocess.run(["netstat", "-ano", "-p", "tcp"],
                              capture_output=True, text=True, encoding="utf-8",
                              errors="replace", timeout=60)
    except (OSError, subprocess.SubprocessError):
        return []
    owners = []
    for line in (done.stdout or "").splitlines():
        parts = line.split()
        if len(parts) < 5 or "LISTEN" not in parts[3].upper():
            continue
        local = parts[1]
        if not local.endswith(f":{port}"):
            continue
        try:
            owners.append(int(parts[4]))
        except ValueError:
            continue
    return sorted(set(owners))


def describe_pids(pids: list[int]) -> str:
    """PID → 进程名/命令行，报错时让人一眼看出是谁占着。"""
    table = {p["pid"]: p for p in list_processes()}
    chunks = []
    for pid in pids:
        info = table.get(pid)
        if info:
            cmd = (info["cmdline"] or "").strip()
            chunks.append(f"PID {pid} {info['name']}"
                          + (f"：{cmd[:200]}" if cmd else ""))
        else:
            chunks.append(f"PID {pid}（进程名未取到）")
    return "\n    ".join(chunks)


# --- 文件锁：独占打开一次，能打开 = 没人锁 ---------------------------------


def file_locked(path: Path) -> tuple[bool, str]:
    """用 CreateFileW 以 **共享模式 0** 打开文件。

    共享模式 0 的意思是"我要独占，别人读写都不许"，反过来说：
    只要这行成功，就证明**当前没有任何进程持有该文件**。
    失败且 GetLastError()==32(ERROR_SHARING_VIOLATION) 才是"被锁"，
    其他错误（文件不存在/无权限）不算锁，要单独说出来。
    """
    if not path.is_file():
        return False, "文件不存在（不算被锁）"
    if not IS_WINDOWS:
        return False, "非 Windows：跳过锁检查"
    GENERIC_READ = 0x80000000
    GENERIC_WRITE = 0x40000000
    OPEN_EXISTING = 3
    INVALID_HANDLE = ctypes.c_void_p(-1).value
    kernel32 = ctypes.windll.kernel32
    kernel32.CreateFileW.restype = ctypes.c_void_p
    handle = kernel32.CreateFileW(
        ctypes.c_wchar_p(str(path)),
        GENERIC_READ | GENERIC_WRITE,
        0,  # dwShareMode = 0：独占
        None,
        OPEN_EXISTING,
        0,
        None,
    )
    if handle == INVALID_HANDLE or handle is None:
        err = kernel32.GetLastError()
        if err in (32, 33):  # ERROR_SHARING_VIOLATION / ERROR_LOCK_VIOLATION
            return True, f"被占用（Win32 错误 {err}）"
        return False, f"打不开但不是被锁（Win32 错误 {err}）"
    kernel32.CloseHandle(ctypes.c_void_p(handle))
    return False, "可独占打开（未被任何进程锁定）"


def self_check_lock_detector(exe: Path) -> bool:
    """先证"锁检测器本身不是摆设"：我自己锁住它，检测器必须报"被锁"。

    一条永远返回"没锁"的检测器看起来永远是绿的，那它毫无价值。
    """
    if not IS_WINDOWS or not exe.is_file():
        return True
    GENERIC_READ = 0x80000000
    kernel32 = ctypes.windll.kernel32
    kernel32.CreateFileW.restype = ctypes.c_void_p
    handle = kernel32.CreateFileW(ctypes.c_wchar_p(str(exe)), GENERIC_READ,
                                 0, None, 3, 0, None)
    if handle == ctypes.c_void_p(-1).value or handle is None:
        print("  [WARN] 锁检测器自检跳过：无法先占住 exe（可能已被锁，见下面的主检查）")
        return True
    try:
        locked, detail = file_locked(exe)
        if locked:
            print("  锁检测器自检：我自己占住 exe 时 → 检测器正确报告『被占用』")
            return True
        print(f"  [FAIL] 锁检测器自检失败：我占着 exe，检测器却说 {detail}")
        return False
    finally:
        kernel32.CloseHandle(ctypes.c_void_p(handle))


# ---------------------------------------------------------------------------
# 预检：清残留 → 端口空闲 → 目标 exe 没被锁
# ---------------------------------------------------------------------------


def preflight(project: Path, exe: str | None, port: int) -> int:
    print("=== 预检 ===")

    residual = find_residual_godot(project, exe)
    if residual:
        print(f"  发现 {len(residual)} 个残留 godot 进程（上一次没收干净），先清掉：")
        for proc in residual:
            print(f"    PID {proc['pid']} {proc['name']}：{(proc['cmdline'] or '')[:160]}")
        ok, notes = kill_until_gone([r["pid"] for r in residual], project, exe)
        for note in notes:
            print(f"    {note}")
        if not ok:
            print("  [FAIL] 残留进程清不掉，拒绝继续（否则测试会连到旧二进制，结论不可信）")
            return 3
    else:
        print("  无残留 godot 进程")

    if port_listening(port):
        owners = port_owner_pids(port)
        print(f"  [FAIL] 端口 {port} 已被占用，拒绝继续（不盲等超时）。")
        if owners:
            print(f"    占用者：\n    {describe_pids(owners)}")
            print(f"    处理：taskkill /PID {' /PID '.join(str(p) for p in owners)} /T /F")
        else:
            print("    占用者 PID 未取到（试 netstat -ano | findstr :%d 手动确认）" % port)
        return 3
    print(f"  端口 {port} 空闲")

    if exe and Path(exe).is_file() and IS_WINDOWS:
        target = Path(exe).resolve()
        # 锁更可能出现在 child exe 上（.console.exe 只是个 300KB 的包装器），
        # 两个都查，哪个锁住都说明有残留进程没杀干净。
        siblings = [target]
        main_exe = target.with_name(EXE_NAME_MAIN)
        if main_exe.is_file() and main_exe != target:
            siblings.append(main_exe)
        if not self_check_lock_detector(target):
            return 4
        locked_any = False
        for path in siblings:
            locked, detail = file_locked(path)
            print(f"  锁检查 {path.name}：{detail}")
            if locked:
                locked_any = True
        if locked_any:
            print("  [FAIL] 目标 exe 被某个进程锁着 → 下次 scons 链接会『拒绝访问』，"
                  "而且 SCons 会把它掩盖成 AttributeError。先杀干净再跑。")
            return 4
    return 0


# ---------------------------------------------------------------------------
# 起引擎 / 等端口 / 收尸
# ---------------------------------------------------------------------------


def wait_port(host: str, port: int, timeout_s: float,
              proc: subprocess.Popen | None) -> bool:
    """轮询 TCP 能否连上。引擎中途退出就立刻返回 False，不等满超时。"""
    deadline = time.monotonic() + timeout_s
    while time.monotonic() < deadline:
        if proc is not None and proc.poll() is not None:
            return False
        s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        s.settimeout(0.5)
        try:
            s.connect((host, port))
            return True
        except OSError:
            time.sleep(0.25)
        finally:
            s.close()
    return False


def tail(path: Path, n: int = 40) -> str:
    try:
        lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
    except OSError:
        return "（没有日志）"
    return "\n".join(lines[-n:])


def collect(project: Path, exe: str | None, proc: subprocess.Popen | None,
            port: int) -> bool:
    """收尸：kill 整棵树 → 轮询确认消失 → 端口归还 → exe 解锁。三步都要有输出。"""
    print("\n=== 收尸 ===")
    pids = []
    if proc is not None and proc.poll() is None:
        pids.append(proc.pid)
    pids += [r["pid"] for r in find_residual_godot(project, exe)]

    ok, notes = kill_until_gone(pids, project, exe)
    for note in notes:
        print(f"  {note}")
    if proc is not None:
        try:
            proc.wait(timeout=KILL_TIMEOUT_S)
        except subprocess.TimeoutExpired:
            pass

    if port_listening(port):
        owners = port_owner_pids(port)
        print(f"  [FAIL] 端口 {port} 仍被占用：" + (", ".join(map(str, owners)) or "PID 未知"))
        ok = False
    else:
        print(f"  端口 {port} 已归还")

    if exe and Path(exe).is_file() and IS_WINDOWS:
        for path in {Path(exe).resolve(), Path(exe).resolve().with_name(EXE_NAME_MAIN)}:
            if not path.is_file():
                continue
            locked, detail = file_locked(path)
            print(f"  收尸后锁检查 {path.name}：{detail}")
            if locked:
                ok = False
    return ok


def main() -> int:
    p = argparse.ArgumentParser(description="起真引擎并跑 M1 端到端测试")
    p.add_argument("--exe", help=f"引擎可执行文件（建议用 {EXE_NAME_CONSOLE}，它会把日志打到标准输出）")
    p.add_argument("--project", default=str(DEFAULT_PROJECT), help="测试用 Godot 项目目录")
    p.add_argument("--scene", help="要打开的场景（默认 <project>/main.tscn）")
    p.add_argument("--host", default="127.0.0.1")
    p.add_argument("--port", type=int, default=4141)
    p.add_argument("--boot-timeout", type=float, default=60.0, help="等端口就绪的最长秒数")
    p.add_argument("--no-agent-args", action="store_true",
                   help="不传 --agent-port/--agent-token（模块未实现 CLI 参数时用）")
    p.add_argument("--check-only", action="store_true", help="只做预检，不起引擎")
    p.add_argument("--cleanup", action="store_true", help="只清残留进程，不起引擎")
    p.add_argument("--keep-log", action="store_true", help="保留引擎完整日志文件")
    p.add_argument("--agent-write", action="store_true",
                   help="给引擎加 --agent-write（授予 scene.write 等写能力位，M3/UI 测试必需）")
    p.add_argument("--agent-danger", action="store_true",
                   help="给引擎加 --agent-allow-danger（授予 editor.ui.input/editor.ui.dialog "
                        "等危险能力位；T3 测试需要，选 --tests t3 时会自动打开）")
    p.add_argument("--engine-args", default="",
                   help="追加给引擎的原始参数（空格分隔），例：--engine-args \"--agent-io-thread\"")
    p.add_argument("--tests", default="m1",
                   choices=("m1", "m3", "ui", "t3", "m4", "game", "runtime", "batch", "logs", "script", "p1", "p5", "lifecycle", "onboarding", "all"),
                   help="跑哪套契约测试：m1（只读）/ m3（写+撤销）/ "
                        "ui（editor_ui 界面，需 --agent-write）/ t3（危险工具族，需 "
                        "--agent-allow-danger）/ m4（事件流）/ game（游戏模式，不带 --editor）"
                        "/ batch（tools.batch 原子批量与撤销回滚）/ logs（日志尾部读取）"
                        "/ script（引擎内跑 GDScript 测试脚本，需危险档）"
                        "/ p1（P1 危险/反射工具族，full 档启动）"
                        "/ p5（P5 域宽度：animation/tilemap/audio/material，自动打开 p5.tscn）"
                        "/ lifecycle（run.scene 真起停 + engine.quit 真退出码，需危险档）"
                        "/ onboarding（按 examples/demo-project/README 跑三条新手任务）"
                        "/ all（m1+m3+ui+m4，"
                        "不含 t3 与 game：两者启动档不同；m4 排最后因为它会退出引擎）")
    args = p.parse_args()

    exe = find_exe(args.exe)
    if not exe:
        print("找不到引擎可执行文件。", file=sys.stderr)
        print("  传 --exe <路径>，或设置环境变量 GODOT_EXE。", file=sys.stderr)
        print(r"  例：$env:GODOT_EXE = '<引擎目录>\bin\godot.windows.editor.x86_64.console.exe'",
              file=sys.stderr)
        print("  引擎需要先编译并包含 agenthost 模块（见 docs/09-build-and-verify.md）。",
              file=sys.stderr)
        return 2

    project = Path(args.project).resolve()
    if args.tests == "runtime" and str(Path(args.project).resolve()) == str(DEFAULT_PROJECT.resolve()):
        # runtime 套件要一个"自己在跑、会响应输入"的项目；默认换成专用夹具，
        # 显式 --project 仍然优先（便于拿别的项目做手工验证）。
        project = RUNTIME_PROJECT.resolve()
    if args.tests == "onboarding" and str(Path(args.project).resolve()) == str(DEFAULT_PROJECT.resolve()):
        # onboarding 验的是 README 里那个示例，不是测试夹具。
        project = EXAMPLE_PROJECT.resolve()
    if not (project / "project.godot").is_file():
        print(f"项目目录里没有 project.godot：{project}", file=sys.stderr)
        return 2

    if args.cleanup:
        residual = find_residual_godot(project, exe)
        if not residual:
            print("无残留 godot 进程。")
            return 0
        ok, notes = kill_until_gone([r["pid"] for r in residual], project, exe)
        for note in notes:
            print(note)
        return 0 if ok else 3

    rc = preflight(project, exe, args.port)
    if rc != 0:
        return rc
    if args.check_only:
        print("\n预检通过（--check-only：不起引擎）")
        return 0

    # game 与 runtime 都不带 --editor：它们要证明模块在真游戏进程里能干活。
    game_mode = args.tests in ("game", "runtime")

    # 位置参数必须是场景：编辑器只在拿到 scene 位置参数时才 open_scene，
    # 否则 scene.tree.get 的 root 会退回窗口根节点，拿不到 fixtures 里那棵树。
    #
    # 游戏模式**不传**位置参数：那里跑的永远是项目自己的主场景（project.godot
    # 的 run/main_scene），传一个额外路径只是把它再打开一遍，没有意义。
    scene = Path(args.scene).resolve() if args.scene else (
        project / ("p5.tscn" if args.tests == "p5" else "main.tscn"))
    if not game_mode and not scene.is_file():
        print(f"找不到要打开的场景：{scene}", file=sys.stderr)
        return 2

    cmd = [exe, "--headless"]
    if not game_mode:
        # 这一行就是"游戏模式从没被测过"的根源：早年只有编辑器这一条命令，
        # 于是模块在真游戏进程里必崩（0xC0000005）都没人发现。
        cmd += ["--editor", "--path", str(project), str(scene)]
    else:
        cmd += ["--path", str(project)]
    if not args.no_agent_args:
        cmd += ["--agent-port", str(args.port), "--agent-token", "dev"]
    if args.agent_write or game_mode or args.tests in ("batch", "m4", "p5", "onboarding"):
        # 写能力位靠这个开关授予；只读档下写工具在 tools.list 里根本不出现，
        # 所以 M3 的 A 组（写档可见性）在没这个开关时会整体红——那不是实现错。
        # game 套件要验确认门与 fs.write，自动补上。
        cmd.append("--agent-write")
    if args.agent_danger or args.tests in ("t3", "runtime", "script", "lifecycle"):
        # 危险能力位只能靠启动参数放开；选 t3 时自动补上，否则那 5 个工具在
        # tools.list 里根本不出现，A 组会整体红——那是缺参数，不是实现错。
        # 这个开关隐含写入档（22 个能力位），不必再加 --agent-write。
        cmd.append("--agent-allow-danger")
    if args.tests == "p1":
        # 反射 call/set 只在通配档可见；p1 要验它们。
        cmd.append("--agent-allow-all")


    # 追加参数放在最后：万一和内置参数冲突，会以「后出现的为准」，
    # 也便于用 --engine-args 覆盖默认值做 A/B。
    if args.engine_args.strip():
        cmd += shlex.split(args.engine_args)
    print("\n=== 起引擎 ===")
    print("  " + " ".join(f'"{c}"' if " " in c else c for c in cmd))

    log_fd, log_name = tempfile.mkstemp(prefix="agenthost-engine-", suffix=".log")
    log_path = Path(log_name)
    log_file = os.fdopen(log_fd, "w+", encoding="utf-8", errors="replace")

    proc: subprocess.Popen | None = None
    test_rc = 1
    clean = False
    try:
        proc = subprocess.Popen(cmd, stdout=log_file, stderr=subprocess.STDOUT,
                                cwd=str(project))

        t0 = time.monotonic()
        ready = wait_port(args.host, args.port, args.boot_timeout, proc)
        elapsed = time.monotonic() - t0

        if not ready:
            print(f"\n端口 {args.port} 在 {args.boot_timeout:.0f}s 内没有就绪（已等 {elapsed:.1f}s）。")
            if proc.poll() is not None:
                print(f"  引擎进程已退出，退出码 {proc.returncode}。")
            print("\n可能原因（按概率排序）：")
            print("  1. 端口被占用（预检应已拦下，若并发有人抢则重跑）；")
            print("  2. 模块还没编进二进制（modules_enabled.gen.h 里没有 MODULE_AGENTHOST_ENABLED）；")
            print("  3. --agent-port/--agent-token 参数不存在，引擎报 Unknown argument 后退出；")
            print("  4. 引擎侧监听实现有 bug（看下面日志尾部的 `cannot listen` 行）。")
            print("\n先跑 python test_m1.py --self-test 确认客户端侧没问题。")
            return 1

        print(f"  端口就绪，用时 {elapsed:.2f}s\n")

        test_rc = 0
        # 事件类套件要知道"引擎二进制在哪"才能自己另起一台一次性引擎去测
        # engine.shutting_down（那条事件只在引擎自己正常退出时发，taskkill
        # 走不到析构）。用环境变量传，免得给每个 test_*.py 都加一个 --exe 参数。
        os.environ["DSH_ENGINE_EXE"] = str(Path(exe).resolve())
        for suite, script in _suites(args.tests):
            print(f"=== 跑 {suite.upper()} 测试 ===")
            rc = subprocess.call([sys.executable, str(script),
                                  "--host", args.host, "--port", str(args.port)])
            print(f"\n=== {suite.upper()} 退出码 {rc} ===")
            if rc != 0:
                test_rc = rc
    finally:
        log_file.flush()
        clean = collect(project, exe, proc, args.port)
        log_file.flush()

        if test_rc != 0:
            print("\n--- 引擎日志尾部 40 行 ---")
            print(tail(log_path, 40))
            print("--- 日志结束 ---")

        if args.keep_log:
            print(f"\n完整日志：{log_path}")
            log_file.close()
        else:
            log_file.close()
            try:
                log_path.unlink()
            except OSError:
                pass

    if not clean:
        print("\n[FAIL] 收尸没干净——下一次跑测试会连到旧二进制 / scons 会链接失败。")
        return 5
    return test_rc


if __name__ == "__main__":
    sys.exit(main())