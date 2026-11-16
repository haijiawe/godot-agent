"""common.py — benchmarks/ 共用的杂活。

这里只放五件东西：找引擎、起引擎/收尸、连引擎、算分位数、写 JSON。
**刻意不放任何基准逻辑**：基准逻辑散在 bench_*.py 里，跑坏了容易定位。

两条纪律（本仓库目录规则 + docs/09）：
1. 这个目录在 `absolute_path_check_dirs` 里，所以**任何文件都不许出现绝对路径**。
   引擎在哪属于"机器的事实"，只从命令行参数或环境变量来（见 find_engine_exe）。
2. 引擎没起来时一律 exit 2 + 可读诊断，**不许抛栈**。
   栈是给写脚本的人看的，跑基准的人只想知道"我该先做什么"。
"""

from __future__ import annotations

import hashlib
import json
import math
import os
import platform
import shutil
import socket
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parent
WORK = HERE / ".work"          # 夹具与中间结果；用完 --clean 清掉
RESULT_DIR = WORK              # 默认把 bench_*.json 也放这里，不污染仓库根

#: 找不到引擎 / 端口连不上 时的退出码。与 docs/09 的 L1–L5 分级对齐：
#: 2 = "环境没准备好，不是代码错了"（tests/integration/run_engine.py 也用这个约定）。
EXIT_ENV = 2
#: 量到了但违反回归门槛。
EXIT_REGRESSION = 1


# ---------------------------------------------------------------------------
# 输出与退出
# ---------------------------------------------------------------------------


def die(lines, code=EXIT_ENV):
    """打印可读诊断后退出。lines 是字符串或字符串列表，不用带缩进。"""
    if isinstance(lines, str):
        lines = [lines]
    for ln in lines:
        print(ln, file=sys.stderr)
    raise SystemExit(code)


def banner(title):
    print(f"\n=== {title} ===")


# ---------------------------------------------------------------------------
# 找引擎
# ---------------------------------------------------------------------------


def find_engine_exe(explicit: str | None = None) -> str | None:
    """按优先级找引擎可执行文件；返回 None 表示没找到。

    顺序与 tests/integration/run_engine.py 保持一致（复用同一套事实，
    免得两个地方对"引擎在哪"给出不同答案）：--exe → GODOT_EXE →
    GODOT_CONSOLE_EXE → PATH 里的 godot / godot4。
    """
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


def require_engine_exe(explicit: str | None, why: str) -> str:
    exe = find_engine_exe(explicit)
    if exe:
        return exe
    die([
        f"找不到引擎可执行文件（{why} 需要它）。",
        "  传 --exe <路径>，或设置环境变量 GODOT_EXE / GODOT_CONSOLE_EXE。",
        r"  例：$env:GODOT_EXE = '<引擎目录>\bin\godot.windows.editor.x86_64.console.exe'",
        "  引擎必须先编译且包含 agenthost 模块（见 docs/09-build-and-verify.md）。",
        "  建议用 *.console.exe：它把日志打到标准输出，出问题能看见。",
    ])


def engine_version(exe: str, timeout_s: float = 20.0) -> str:
    """问引擎自己版本号。不启动服务器，只 `--version`，秒级返回。

    拿不到不算错（有些构建/平台不支持），返回 "unknown"。
    """
    try:
        out = subprocess.run(
            [exe, "--version"],
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            timeout=timeout_s,
            text=True,
            encoding="utf-8",
            errors="replace",
        )
        line = (out.stdout or "").strip().splitlines()
        return line[0].strip() if line else "unknown"
    except (OSError, subprocess.SubprocessError):
        return "unknown"


def recorded_engine_version(exe_hint: str | None = None) -> str:
    """写进 JSON 的引擎版本号。

    为什么不能各脚本自己去问：`bench_rtt.py` 连的是"已经在跑的那个引擎"，
    它可能不是 `--exe` 指的那个文件（比如 PID 复用、或者人手动起了另一个构建）。
    真正知道"这次跑的是哪个二进制"的只有 `run.py`，所以它通过环境变量把答案传下来。
    独立跑（不经过 run.py）时才退回去问 `--exe`。
    """
    env = os.environ.get("AGENTHOST_ENGINE_VERSION")
    if env and env.strip():
        return env.strip()
    if exe_hint:
        v = engine_version(exe_hint)
        if v != "unknown":
            return v
    return "unknown"


def engine_identity(exe: str | None) -> dict:
    """给引擎二进制留指纹：size / mtime / sha256 前 16 位。

    为什么必须有这个：A/B 的可信度首先取决于"两次测的是同一个二进制"。
    在有人同时编译的机器上，两轮之间 exe 被重写过，差异就会被算到被比较的
    那个开关头上——那是把构建流水线说成性能收益。

    sha256 前 16 位（64 bit）足够区分不同构建，又不至于让 JSON 里出现
    60 多字符的哈希；要完整哈希时按需自己算。
    """
    if not exe or not os.path.isfile(exe):
        return {"available": False}
    try:
        st = os.stat(exe)
        digest = hashlib.sha256()
        with open(exe, "rb") as f:
            for chunk in iter(lambda: f.read(1 << 20), b""):
                digest.update(chunk)
        return {
            "available": True,
            "name": os.path.basename(exe),
            "size": st.st_size,
            "mtime": time.strftime("%Y-%m-%dT%H:%M:%S", time.localtime(st.st_mtime)),
            "sha256_16": digest.hexdigest()[:16],
        }
    except OSError:
        return {"available": False}


# ---------------------------------------------------------------------------
# 连引擎
# ---------------------------------------------------------------------------


def _ws_client_module():
    """把 tests/integration 加进 sys.path 并返回 ws_client 模块。

    只 import 不改动：ws_client.py 是唯一真相，基准不许再写一份 WS 客户端
    （否则"测的"和"用的"不是同一个实现，数字就没意义了）。
    """
    integ = REPO / "tests" / "integration"
    if not (integ / "ws_client.py").is_file():
        die([
            f"缺少 WS 客户端：{integ / 'ws_client.py'}",
            "  benchmarks/ 复用 tests/integration/ws_client.py，不另写一份。",
        ])
    if str(integ) not in sys.path:
        sys.path.insert(0, str(integ))
    import ws_client  # noqa: PLC0415  (故意延迟导入)

    return ws_client


def connect(host: str, port: int, timeout_s: float = 10.0):
    """连上引擎并返回 (ws, rpc, ws_client 模块)。

    连不上就 exit 2。诊断按"从最可能到最不可能"排，和 run_engine.py 一致。
    """
    ws_client = _ws_client_module()

    banner(f"连接 {host}:{port}")
    ws = ws_client.WSClient(host=host, port=port, timeout=timeout_s)
    try:
        t0 = time.monotonic()
        ws.connect()
        handshake_ms = (time.monotonic() - t0) * 1000.0
    except (OSError, socket.timeout) as e:
        die([
            f"连不上 {host}:{port} —— {type(e).__name__}: {e}",
            "",
            "可能原因（按概率排序）：",
            "  1. 引擎没在跑。先起一个：见 docs/09-build-and-verify.md 的 L2。",
            "  2. 引擎在跑但没有监听这个端口（模块没编进二进制 → 没有 io/ 实现）。",
            "     检查引擎目录 modules_enabled.gen.h 里有没有 MODULE_AGENTHOST_ENABLED。",
            "  3. 端口不是 4141（改过 --agent-port？用 --port 指过来）。",
            "  4. 端口被别的进程占了。",
            "",
            "本脚本只测量，不负责起引擎（起引擎的收尸逻辑在 tests/integration/run_engine.py）。",
        ])
    print(f"  WS 握手 {handshake_ms:.1f} ms")

    rpc = ws_client.JsonRpcClient(ws, default_timeout_ms=30000)
    return ws, rpc, ws_client


def hello(rpc, capabilities=None, protocol_version: int = 1) -> dict:
    """握手。失败就 exit 2 —— 没握手什么都测不了。"""
    params = {"protocol_version": protocol_version}
    if capabilities is not None:
        params["requested_capabilities"] = list(capabilities)
    try:
        info = rpc.call("agent.hello", params)
    except Exception as e:  # noqa: BLE001  这里必须兜住一切，不许把栈甩给用户
        die([
            f"agent.hello 失败：{type(e).__name__}: {e}",
            "  协议版本不匹配时服务端会主动断开（-32010 version_mismatch）。",
            "  specs/protocol.toml 里 version=1；改过协议就要同步这里的 protocol_version。",
        ])
    return info if isinstance(info, dict) else {}


# ---------------------------------------------------------------------------
# 起引擎 / 收尸
#
# 只有一份实现，run.py 与 bench_rtt.py（A/B 模式）都走这里。理由与 WS 客户端相同：
# 收尸逻辑踩过两次坑，两份实现迟早会分叉成一个对一个错。
#
# 收尸为什么必须 taskkill /T：`.console.exe` 只是个包装进程，它会派生出真正的
# `godot.windows.editor.x86_64.exe`。只杀包装进程 → 151MB 的幽灵进程占着端口和
# exe 文件 → 下次 scons 报"拒绝访问"（还会被 SCons 掩盖成 AttributeError）。
# 这套逻辑在 tests/integration/run_engine.py 里，直接 import 不重写。
# ---------------------------------------------------------------------------


def _run_engine_module():
    """把 tests/integration 加进 sys.path 并返回 run_engine 模块（延迟导入）。"""
    integ = REPO / "tests" / "integration"
    if not (integ / "run_engine.py").is_file():
        die([
            f"缺少引擎生命周期实现：{integ / 'run_engine.py'}",
            "  benchmarks/ 复用 tests/integration/run_engine.py 的预检与收尸，不另写一份。",
        ])
    if str(integ) not in sys.path:
        sys.path.insert(0, str(integ))
    import run_engine  # noqa: PLC0415  (故意延迟导入)

    return run_engine


def engine_argv(exe: str, project, scene=None, port: int = 4141,
                extra_args=(), write: bool = False, token: str = "dev") -> list[str]:
    """拼引擎命令行。

    两个容易踩的点，都在 tests/integration/run_engine.py 里实测确认过：
    1. 场景作为**位置参数**传。headless 编辑器自己不会打开场景，而
       `scene.tree.get` 省略 root 时取"当前编辑场景的根"；不传就拿到窗口根节点，
       夹具那棵树永远测不到（run_engine.py:564 的记录）。
    2. `--agent-write` 只影响工具的可见性（默认只读档），不影响端口。
    """
    argv = [exe, "--headless", "--editor", "--path", str(project)]
    if scene is not None:
        argv.append(str(scene))
    argv += ["--agent-port", str(port)]
    if token:
        argv += ["--agent-token", token]
    if write:
        argv.append("--agent-write")
    argv += [str(a) for a in (extra_args or ())]
    return argv


def start_engine(exe: str, project, scene=None, port: int = 4141,
                 host: str = "127.0.0.1", extra_args=(), write: bool = False,
                 boot_timeout: float = 90.0) -> dict:
    """预检 + 起引擎 + 等端口。失败直接 exit（2 环境 / 3 预检 / 4 exe 被锁）。"""
    import tempfile

    re = _run_engine_module()
    project = Path(project)
    if not (project / "project.godot").is_file():
        die([f"夹具目录缺少 project.godot：{project}",
             "  先跑 gen_scene.py 生成夹具（或 run.py 会自动生成）。"])

    rc = re.preflight(project, exe, port)
    if rc != 0:
        raise SystemExit(rc)

    argv = engine_argv(exe, project, scene, port, extra_args=extra_args, write=write)
    banner("起引擎")
    print("  " + " ".join(f'"{c}"' if " " in c else c for c in argv))

    log_fd, log_name = tempfile.mkstemp(prefix="agenthost-bench-", suffix=".log")
    log_path = Path(log_name)
    log_file = os.fdopen(log_fd, "w+", encoding="utf-8", errors="replace")
    proc = subprocess.Popen(argv, stdout=log_file, stderr=subprocess.STDOUT,
                            cwd=str(project))

    t0 = time.monotonic()
    ready = re.wait_port(host, port, boot_timeout, proc)
    boot = time.monotonic() - t0
    state = {"proc": proc, "log_path": log_path, "log_file": log_file,
             "argv": argv, "boot_s": boot, "exe": exe, "project": project}

    if not ready:
        print(f"\n端口 {port} 在 {boot_timeout:.0f}s 内没就绪（已等 {boot:.1f}s）。")
        if proc.poll() is not None:
            print(f"  引擎已退出，退出码 {proc.returncode}。")
        print("\n可能原因：")
        print("  1. 模块没编进二进制（modules_enabled.gen.h 无 MODULE_AGENTHOST_ENABLED）")
        print("  2. --agent-port 参数没被实现（看日志里的 Unknown argument）")
        print("  3. 监听失败（看日志里的 cannot listen 行）")
        print("\n--- 引擎日志尾部 30 行 ---")
        print(re.tail(log_path, 30))
        try:
            stop_engine(state, port)
        finally:
            raise SystemExit(EXIT_ENV)

    print(f"  端口就绪，启动 {boot:.2f}s")
    return state


def stop_engine(state: dict, port: int = 4141) -> bool:
    """收尸。返回 True 表示干净（进程没了 / 端口归还 / exe 解锁）。"""
    re = _run_engine_module()
    if state.get("log_file") is not None:
        try:
            state["log_file"].flush()
        except (OSError, ValueError):
            pass
    clean = re.collect(state.get("project"), state.get("exe"), state.get("proc"), port)
    if state.get("log_file") is not None:
        try:
            state["log_file"].flush()
            state["log_file"].close()
        except (OSError, ValueError):
            pass
    return clean


def log_contains(path, needle: str) -> bool:
    """引擎日志里有没有出现过这个字符串。用来判断某个启动参数是否被引擎认出。"""
    try:
        text = Path(path).read_text(encoding="utf-8", errors="replace")
    except (OSError, TypeError):
        return False
    return needle in text


# ---------------------------------------------------------------------------
# 统计
# ---------------------------------------------------------------------------


def percentile(sorted_vals, p: float) -> float:
    """线性插值分位数。入参必须已排序。

    为什么不用 statistics.quantiles：它对小样本的插值方式与监控惯例不一致，
    而我们要和 p50/p99 这种"线上口径"对得上。样本 n=1 时直接返回它。
    """
    if not sorted_vals:
        return 0.0
    if len(sorted_vals) == 1:
        return float(sorted_vals[0])
    k = (len(sorted_vals) - 1) * (p / 100.0)
    lo = math.floor(k)
    hi = math.ceil(k)
    if lo == hi:
        return float(sorted_vals[int(k)])
    return float(sorted_vals[lo] + (sorted_vals[hi] - sorted_vals[lo]) * (k - lo))


def summarize(samples_us) -> dict:
    """把一组微秒样本压成一行统计。samples_us 只含**有效**样本。"""
    s = sorted(samples_us)
    if not s:
        return {"count": 0}
    return {
        "count": len(s),
        "min_us": round(s[0], 1),
        "p50_us": round(percentile(s, 50), 1),
        "p95_us": round(percentile(s, 95), 1),
        "p99_us": round(percentile(s, 99), 1),
        "max_us": round(s[-1], 1),
        "mean_us": round(sum(s) / len(s), 1),
    }


def ms(us: float) -> str:
    """微秒转人看的毫秒字符串。基准表里统一用 ms，因为预算表就是 ms。"""
    return f"{us / 1000.0:.3f}"


# ---------------------------------------------------------------------------
# 机器与版本事实
# ---------------------------------------------------------------------------


def machine_info() -> dict:
    """记录"这些数字在什么机器上取得的"。

    docs/08 的反模式第 2、3 条说明：不写机器和构建参数的基准数字是不可比的。
    这里能自动取的自动取，取不到的一律写 unknown，**不猜**。
    """
    return {
        "host": platform.node(),
        "os": f"{platform.system()} {platform.release()}",
        "os_version": platform.version(),
        "arch": platform.machine(),
        "cpu": platform.processor() or "unknown",
        "cpu_count": os.cpu_count(),
        "python": platform.python_version(),
    }


def build_params() -> str:
    """构建参数。引擎不会告诉我们它当时怎么编的，所以只能由人声明。

    用环境变量 AGENTHOST_BUILD 传，例如：
        $env:AGENTHOST_BUILD = "target=editor dev_build=yes lto=none -j14"
    不传就写 unknown —— 写 unknown 比写一个猜的字串诚实。
    """
    return os.environ.get("AGENTHOST_BUILD") or "unknown"


def git_commit(root: Path | None = None) -> str:
    """仓库 HEAD。不是 git 仓库就如实说，不编一个假 hash。"""
    root = root or REPO
    try:
        out = subprocess.run(
            ["git", "-C", str(root), "rev-parse", "HEAD"],
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            timeout=10,
            text=True,
        )
        sha = (out.stdout or "").strip()
        if out.returncode == 0 and sha:
            dirty = subprocess.run(
                ["git", "-C", str(root), "status", "--porcelain"],
                stdout=subprocess.PIPE,
                stderr=subprocess.DEVNULL,
                timeout=10,
                text=True,
            )
            suffix = "-dirty" if (dirty.stdout or "").strip() else ""
            return sha + suffix
    except (OSError, subprocess.SubprocessError):
        pass
    return "unknown (not a git repo)"


def now_iso() -> str:
    return time.strftime("%Y-%m-%dT%H:%M:%S%z")


def rel_to_root(path) -> str:
    """转成相对仓库根的路径，用于写进 JSON。

    为什么必须这样做：`benchmarks/` 在 layout.toml 的 absolute_path_check_dirs 里，
    提交进版本库的 JSON 一旦写成带盘符的完整路径，就成了"挪目录就全废"的数据，
    而且在别人的机器上完全没法复现。相对路径让这些记录可移植。
    """
    p = Path(path)
    try:
        return p.resolve().relative_to(REPO.resolve()).as_posix()
    except (ValueError, OSError):
        return p.name


# ---------------------------------------------------------------------------
# JSON 落盘
# ---------------------------------------------------------------------------


def write_json(path: Path, obj) -> Path:
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(
        json.dumps(obj, ensure_ascii=False, indent=2, sort_keys=False) + "\n",
        encoding="utf-8",
    )
    return path


def read_json(path: Path):
    p = Path(path)
    if not p.is_file():
        die([f"找不到 {p}", "  先跑对应的 bench_*.py 生成它，或用 --compare 指向已有基线。"])
    return json.loads(p.read_text(encoding="utf-8"))


# ---------------------------------------------------------------------------
# 统一异常兜底
# ---------------------------------------------------------------------------


def run(main_fn) -> int:
    """包一层：把意外异常变成一行可读诊断 + exit 2，而不是 40 行栈。

    --debug 时故意不兜，让人看见栈（写脚本的人需要）。
    """
    debug = "--debug" in sys.argv
    try:
        return int(main_fn())
    except SystemExit:
        raise
    except KeyboardInterrupt:
        print("\n中断。", file=sys.stderr)
        return 130
    except Exception as e:  # noqa: BLE001
        if debug:
            raise
        print(f"\n[benchmarks] 未预期的错误：{type(e).__name__}: {e}", file=sys.stderr)
        print("  加 --debug 可看完整栈。", file=sys.stderr)
        return EXIT_ENV