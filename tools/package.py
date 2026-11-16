#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""把"能跑的 agent"打成一个可以直接拷走的目录。

    python tools\\package.py --check     # 只自检，不产出（只读）
    python tools\\package.py             # 产出 dist\\

为什么需要这个脚本
------------------
用上 agent 需要三件事同时成立：引擎源码在、我们的模块挂进了引擎（目录联接或
submodule）、那份二进制是带模块编出来的。任何一件不成立，症状都发生在很深的地方——
端口起不来、`tools.list` 是空的、`--agent-write` 认了但工具不出现。
这个脚本把这些失败提前到一条命令里，并且**每条失败都带下一步该敲什么**。

它同时是"发版检查表"的机器版本：`--check` 跑绿了，才谈得上打包。

不写盘符
--------
引擎源码位置按顺序找：`--engine` 参数 → 环境变量 `GODOT_SRC` → 仓库的兄弟目录
`../Godot` → 仓库内 `engine/godot`。二进制也可以由 `GODOT_EXE` / `GODOT_CONSOLE_EXE`
直接指定。换台机器只要摆对目录，脚本不用改。
"""

from __future__ import annotations

import argparse
import datetime as _dt
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

# ---------------------------------------------------------------------------
# 路径与常量
# ---------------------------------------------------------------------------

REPO = Path(__file__).resolve().parent.parent
MODULE_DIR = REPO / "engine" / "modules" / "agenthost"
CARGO_RELEASE = REPO / "control-plane" / "target" / "release"
LAYOUT_TOML = REPO / "specs" / "layout.toml"
PROTOCOL_TOML = REPO / "specs" / "protocol.toml"

DEFAULT_OUT = "dist"

# 控制面要打进去的两个可执行文件：文件名 -> cargo 包名（报错时要说清编哪个）
CARGO_BINS = [
    ("agenthost-mcp", "agenthost-mcp"),
    ("agentctl", "agenthost-agentctl"),
]

# 模块源码的扩展名：决定"二进制是否落后于源码"的判据
SOURCE_SUFFIXES = {".cpp", ".h", ".py", ".ps1"}

# 引擎版本解析（上游 version.py 是 `major = 4` 这种朴素赋值）
_VERSION_RE = r"^{key}\s*=\s*(.+?)\s*$"


def _reconfigure_streams() -> None:
    """Windows 控制台默认 GBK，打印 ✅/⚠️ 会 UnicodeEncodeError。

    自己把流切成 UTF-8，别要求调用方设 PYTHONIOENCODING。
    """
    for stream in (sys.stdout, sys.stderr):
        try:
            stream.reconfigure(encoding="utf-8")  # type: ignore[attr-defined]
        except (AttributeError, OSError):
            pass


def _is_windows() -> bool:
    return os.name == "nt"


def _bin_suffix() -> str:
    return ".exe" if _is_windows() else ""


def _rel(path: Path) -> str:
    """尽量给相对路径：日志里出现盘符的绝对路径没有可移植性。"""
    try:
        return str(path.resolve().relative_to(REPO))
    except (ValueError, OSError):
        return str(path)


def _fmt_time(ts: float) -> str:
    return _dt.datetime.fromtimestamp(ts).astimezone().strftime("%Y-%m-%d %H:%M:%S")


def _sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fh:
        for chunk in iter(lambda: fh.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def _human(size: int) -> str:
    if size < 1024:
        return f"{size} B"
    if size < 1024 * 1024:
        return f"{size / 1024:.1f} KB"
    return f"{size / (1024 * 1024):.1f} MB"


def _display_width(text: str) -> int:
    """表格对齐用：CJK 字符在终端占两列。"""
    width = 0
    for ch in text:
        width += 2 if _is_wide(ch) else 1
    return width


def _is_wide(ch: str) -> bool:
    code = ord(ch)
    return (
        0x1100 <= code <= 0x115F
        or 0x2E80 <= code <= 0xA4CF
        or 0xAC00 <= code <= 0xD7A3
        or 0xF900 <= code <= 0xFAFF
        or 0xFE30 <= code <= 0xFE6F
        or 0xFF00 <= code <= 0xFF60
        or 0xFFE0 <= code <= 0xFFE6
    )


def _pad(text: str, width: int) -> str:
    return text + " " * max(0, width - _display_width(text))


def _git(args: list[str], cwd: Path, timeout: int = 60) -> tuple[int, str, str]:
    """跑一条 git 只读命令。返回 (退出码, stdout, stderr)，不抛异常。"""
    try:
        proc = subprocess.run(
            ["git", *args],
            cwd=str(cwd),
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=timeout,
        )
        return proc.returncode, (proc.stdout or "").strip(), (proc.stderr or "").strip()
    except (OSError, subprocess.SubprocessError) as exc:  # git 不在 PATH、超时
        return 127, "", str(exc)


# ---------------------------------------------------------------------------
# 自检：三条链路 + 两条新鲜度
# ---------------------------------------------------------------------------


class Check:
    """一条自检结论。level ∈ ok / warn / error。"""

    def __init__(self, level: str, name: str, detail: str = "", hint: str = "") -> None:
        self.level = level
        self.name = name
        self.detail = detail
        self.hint = hint

    def as_dict(self) -> dict:
        return {"level": self.level, "name": self.name, "detail": self.detail, "hint": self.hint}


def _looks_like_engine(path: Path) -> bool:
    """一个目录像不像 Godot 源码检出：三个标志文件都在才算。"""
    try:
        return (
            path.is_dir()
            and (path / "SConstruct").is_file()
            and (path / "version.py").is_file()
            and (path / "modules").is_dir()
        )
    except OSError:
        return False


def find_engine(explicit: str | None) -> tuple[Path | None, str]:
    """按优先级找引擎源码检出。返回 (路径 或 None, 说明)。

    显式指定的路径（`--engine` / `GODOT_SRC`）**不参与"再试试别处"**：
    用户指了一个地方却悄悄用了另一个，比直接报错危险得多。
    """
    for label, raw in (("--engine 参数", explicit), ("环境变量 GODOT_SRC", os.environ.get("GODOT_SRC"))):
        if not raw:
            continue
        path = Path(raw)
        if _looks_like_engine(path):
            return path.resolve(), label
        return None, (
            f"{label} 指向的不是 Godot 源码：{raw}"
            "（要求同时存在 SConstruct、version.py、modules/ 三项）"
        )

    candidates: list[tuple[str, Path]] = [
        ("仓库的兄弟目录 ../Godot", REPO.parent / "Godot"),
        ("仓库内 engine/godot", REPO / "engine" / "godot"),
    ]
    tried = []
    for label, path in candidates:
        tried.append(f"{label}={path}")
        if _looks_like_engine(path):
            return path.resolve(), label
    return None, "；".join(tried)


def parse_engine_version(engine: Path) -> dict:
    """读上游 version.py。读不到就返回空字典，不猜。"""
    info: dict[str, object] = {}
    path = engine / "version.py"
    try:
        text = path.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return info
    for key in ("major", "minor", "patch"):
        m = re.search(_VERSION_RE.format(key=key), text, re.M)
        if m:
            try:
                info[key] = int(m.group(1))
            except ValueError:
                info[key] = m.group(1).strip('"')
    for key in ("status", "short_name"):
        m = re.search(_VERSION_RE.format(key=key), text, re.M)
        if m:
            info[key] = m.group(1).strip('"')
    return info


def engine_version_string(info: dict) -> str:
    """按上游自己的写法拼版本号：Godot 的版本串是 `4.8.beta`，不是 `4.8.0.beta`。"""
    if not info:
        return "未知"
    major = str(info.get("major", "?"))
    minor = str(info.get("minor", "?"))
    patch = info.get("patch", 0)
    version = f"{major}.{minor}"
    # patch 为 0 时上游不写出来（4.8 而不是 4.8.0）
    if str(patch) not in {"0", ""}:
        version += f".{patch}"
    status = str(info.get("status", "") or "")
    return f"{version}.{status}" if status and status != "stable" else version


def find_binaries(engine: Path) -> dict[str, Path | None]:
    """找编辑器二进制。显式环境变量优先，其次按上游产物名在 bin/ 下找。"""
    result: dict[str, Path | None] = {"main": None, "console": None}

    explicit = os.environ.get("GODOT_EXE")
    if explicit and Path(explicit).is_file():
        result["main"] = Path(explicit).resolve()
    explicit_console = os.environ.get("GODOT_CONSOLE_EXE")
    if explicit_console and Path(explicit_console).is_file():
        result["console"] = Path(explicit_console).resolve()

    bin_dir = engine / "bin"
    if result["main"] is None and bin_dir.is_dir():
        try:
            names = sorted(p.name for p in bin_dir.iterdir() if p.is_file())
        except OSError:
            names = []
        # 上游产物名形如 godot.windows.editor.x86_64.exe；排除 .console.exe
        #
        # 同一个 bin/ 里可能同时躺着 dev 构建（godot.windows.editor.dev.x86_64.exe）
        # 与正式构建。按字典序排的话 "dev." 一定排在 "x" 前面，于是打包会默默抓走
        # 那个带调试符号、跑得更慢、而且可能已经过期的 dev 产物——真机上表现为
        # "改完代码重新构建了，测的还是旧行为"。所以显式把非 dev 的排前面。
        found: list[str] = []
        for name in names:
            if not name.startswith("godot.") or ".editor." not in name:
                continue
            if name.endswith(".console.exe") or ".console." in name:
                continue
            if name.endswith(suffix_candidates()):
                found.append(name)
        if found:
            found.sort(key=lambda n: (".dev." in n, n))
            result["main"] = (bin_dir / found[0]).resolve()

    if result["console"] is None and bin_dir.is_dir():
        consoles = [
            p.name
            for p in bin_dir.iterdir()
            if p.is_file() and p.name.startswith("godot.") and ".editor." in p.name and ".console." in p.name
        ]
        if consoles:
            consoles.sort(key=lambda n: (".dev." in n, n))
            result["console"] = (bin_dir / consoles[0]).resolve()

    # 显式给的是主 exe 时，顺手推出同目录的 console 版
    if result["console"] is None and result["main"] is not None:
        guess = result["main"].with_name(result["main"].stem + ".console" + result["main"].suffix)
        if guess.is_file():
            result["console"] = guess
    return result


def suffix_candidates() -> tuple[str, ...]:
    """主 exe 的合法后缀：Windows 只认 .exe，其它平台允许无后缀。"""
    return (".exe", "") if _is_windows() else ("",)


def newest_source_mtime() -> tuple[float, str]:
    """模块源码里最新的 mtime 与对应的文件名。"""
    newest = 0.0
    newest_name = ""
    if not MODULE_DIR.is_dir():
        return newest, newest_name
    for root, dirnames, filenames in os.walk(MODULE_DIR):
        dirnames[:] = [d for d in dirnames if d not in {"__pycache__", ".git"}]
        for name in filenames:
            path = Path(root) / name
            if path.suffix.lower() not in SOURCE_SUFFIXES and name != "SCsub":
                continue
            try:
                mtime = path.stat().st_mtime
            except OSError:
                continue
            if mtime > newest:
                newest = mtime
                newest_name = _rel(path)
    return newest, newest_name


def collect_checks(engine: Path | None, out_dir: Path) -> list[Check]:
    checks: list[Check] = []

    if engine is None:
        checks.append(
            Check(
                "error",
                "引擎源码",
                "没找到 Godot 源码检出",
                "设环境变量 GODOT_SRC 指向源码目录，或把检出的兄弟目录命名为 Godot",
            )
        )
        return checks

    checks.append(Check("ok", "引擎源码", _rel(engine)))

    # --- 链路 1：模块是否挂进引擎 ---
    mount = engine / "modules" / "agenthost"
    if not MODULE_DIR.is_dir():
        checks.append(Check("error", "模块目录", "本仓库里没有 engine/modules/agenthost", "检出是否完整？"))
    elif not mount.exists():
        checks.append(
            Check(
                "error",
                "模块挂载",
                "引擎的 modules/agenthost 不存在",
                '建立目录联接：cmd /c mklink /J "<引擎源码>/modules/agenthost" "<本仓库>/engine/modules/agenthost"',
            )
        )
    else:
        try:
            same = os.path.samefile(mount, MODULE_DIR)
        except OSError:
            same = False
        if same:
            checks.append(Check("ok", "模块挂载", "目录联接指向本仓库"))
        else:
            checks.append(
                Check(
                    "warn",
                    "模块挂载",
                    "引擎里的 modules/agenthost 存在，但不是指向本仓库的联接（可能是复制或 submodule）",
                    "复制的模块不会跟随本仓库改动；确认是否故意",
                )
            )

    # --- 链路 2：scons 有没有发现这个模块 ---
    gen_header = engine / "modules" / "modules_enabled.gen.h"
    if not gen_header.is_file():
        checks.append(
            Check(
                "error",
                "模块被构建系统发现",
                "modules_enabled.gen.h 不存在（引擎还没构建过）",
                "先构建一次：在引擎源码目录跑 python -m SCons platform=windows target=editor accesskit=no d3d12=no -j14",
            )
        )
    else:
        try:
            text = gen_header.read_text(encoding="utf-8", errors="replace")
        except OSError:
            text = ""
        if "MODULE_AGENTHOST_ENABLED" in text:
            checks.append(Check("ok", "模块被构建系统发现", "modules_enabled.gen.h 里有 MODULE_AGENTHOST_ENABLED"))
        else:
            checks.append(
                Check(
                    "error",
                    "模块被构建系统发现",
                    "modules_enabled.gen.h 里没有 MODULE_AGENTHOST_ENABLED",
                    "多半是没接联接；接上后重跑一次 scons（它会重新生成这个头文件）",
                )
            )

    # --- 链路 3：二进制在不在、是不是带模块编的 ---
    bins = find_binaries(engine)
    main = bins["main"]
    console = bins["console"]
    if main is None:
        checks.append(
            Check(
                "error",
                "编辑器二进制",
                "引擎 bin/ 下没有编辑器可执行文件",
                "构建它；或用环境变量 GODOT_EXE 指向已有二进制",
            )
        )
    else:
        checks.append(Check("ok", "编辑器二进制", f"{_rel(main)}（{_human(main.stat().st_size)}，构建于 {_fmt_time(main.stat().st_mtime)}）"))
        if console is None:
            checks.append(
                Check(
                    "warn",
                    "控制台二进制",
                    "没有 .console 版（不影响运行，只影响在终端里看引擎日志）",
                    "Windows 上 scons 会一起产出；缺了说明这次构建不完整",
                )
            )
        else:
            checks.append(Check("ok", "控制台二进制", _rel(console)))

        # --- 新鲜度 1：二进制 vs 模块源码 ---
        newest, newest_name = newest_source_mtime()
        if newest and main.stat().st_mtime + 1.0 < newest:
            checks.append(
                Check(
                    "warn",
                    "二进制新鲜度",
                    f"二进制落后于源码：{newest_name} 改于 {_fmt_time(newest)}，二进制构建于 {_fmt_time(main.stat().st_mtime)}",
                    "重新构建，否则你测的是旧代码（这种坑最浪费时间）",
                )
            )
        else:
            checks.append(Check("ok", "二进制新鲜度", "二进制不早于模块源码"))

    # --- 控制面产物（打包要，但自检只警告）---
    missing_cargo = [name for name, _ in CARGO_BINS if not (CARGO_RELEASE / (name + _bin_suffix())).is_file()]
    if missing_cargo:
        checks.append(
            Check(
                "warn",
                "控制面产物",
                "缺 " + "、".join(missing_cargo) + "（cargo --release 没编过）",
                "在 control-plane 目录跑：cargo build --release --offline -p agenthost-mcp -p agenthost-agentctl",
            )
        )
    else:
        checks.append(Check("ok", "控制面产物", "、".join(name for name, _ in CARGO_BINS)))

    # --- 打包目录本身会不会污染校验器 ---
    checks.append(Check(*_out_dir_check(out_dir)))
    return checks


def _out_dir_check(out_dir: Path) -> tuple[str, str, str, str]:
    """dist/ 不进版本库，也不在目录规则里登记。

    check-layout.py 会把未登记的目录判成 error，所以要么打包后删掉，
    要么把 dist 加进 specs/layout.toml 的 skip_dirs（那是 specs 的权限）。
    这里只提醒，不替人做主。
    """
    name = out_dir.name
    ignored = False
    gitignore = REPO / ".gitignore"
    if gitignore.is_file():
        try:
            lines = [line.strip() for line in gitignore.read_text(encoding="utf-8", errors="replace").splitlines()]
        except OSError:
            lines = []
        ignored = any(line in {f"{name}/", name} for line in lines if line and not line.startswith("#"))

    skipped = False
    if LAYOUT_TOML.is_file():
        try:
            import tomllib

            data = tomllib.loads(LAYOUT_TOML.read_text(encoding="utf-8"))
            skipped = name in list(data.get("global", {}).get("skip_dirs", []))
        except (OSError, ValueError):
            skipped = False

    if not ignored and not skipped:
        return (
            "warn",
            "打包目录登记",
            f"{name}/ 既不在 .gitignore、也不在 specs/layout.toml 的 skip_dirs",
            "打包后删掉它，或者请有 specs 写权限的人把 dist 加进 skip_dirs / .gitignore（否则 check-layout.py 会报未登记目录）",
        )
    if not ignored:
        return ("warn", "打包目录登记", f"{name}/ 没进 .gitignore", "git status 会变脏")
    return ("ok", "打包目录登记", f"{name}/ 已被忽略")


def print_checks(checks: list[Check]) -> None:
    icons = {"ok": "✅", "warn": "⚠️ ", "error": "❌"}
    name_width = max((_display_width(c.name) for c in checks), default=0)
    print("自检结果")
    print("=" * 78)
    for check in checks:
        line = f"{icons[check.level]} {_pad(check.name, name_width)}  {check.detail}"
        print(line.rstrip())
        if check.hint:
            print(f"     ↳ {check.hint}")
    print("=" * 78)
    errors = sum(1 for c in checks if c.level == "error")
    warns = sum(1 for c in checks if c.level == "warn")
    verdict = "通过" if errors == 0 else f"未通过（{errors} 个 error）"
    if errors == 0 and warns:
        verdict += f"，但有 {warns} 个警告"
    print(f"结论：{verdict}")


# ---------------------------------------------------------------------------
# dist 里的两个说明文件
# ---------------------------------------------------------------------------


def dist_readme(engine_version: str, engine_commit: str) -> str:
    return f"""# GodotAgent 分发包

这份目录是**开箱即用**的：一个带 agent 模块的 Godot 编辑器 + 两个控制面可执行文件。
不需要 scons，不需要目录联接，不需要仓库。

- 引擎：Godot {engine_version}（custom_build，{engine_commit}）
- 协议版本：1
- 默认端口：**4141**
- 默认权限：**只读**

## 里面有啥

| 文件 | 是什么 |
|---|---|
| `godot.windows.editor.x86_64.exe` | 带 agent 模块的编辑器（正常启动，就是普通 Godot） |
| `godot.windows.editor.x86_64.console.exe` | 同一个编辑器，但带控制台窗口，能看见引擎日志（**调 agent 时用这个**） |
| `agentctl.exe` | 命令行客户端：hello / list / call / stats / batch / repl |
| `agenthost-mcp.exe` | MCP 服务端（stdio），给支持 MCP 的客户端用 |
| `VERSION.txt` | 版本、构建时间、二进制指纹 |
| `MANIFEST.json` | 每个文件的大小与 sha256（校验用） |

## 一、启动 agent

```powershell
# 1) 先起引擎，把 agent 端口打开（--headless 只是不弹窗口，也能去掉）
.\\godot.windows.editor.x86_64.console.exe --headless --editor --path <你的工程目录> --agent-port 4141

# 2) 另开一个终端，问一声
.\\agentctl.exe hello
.\\agentctl.exe list
.\\agentctl.exe call scene.tree.get --args '{{"depth": 2}}'
```

`hello` 会打印这次会话真正拿到的能力位、可见工具数、协议版本。
**看到 `tool_count` 为 0 就是出问题了**，别继续。

## 二、只读和可写

默认是**只读**：能看场景树、读属性、读类信息，不能改任何东西。

要改就得在**启动引擎时**加 `--agent-write`：

```powershell
.\\godot.windows.editor.x86_64.console.exe --headless --editor --path <你的工程目录> --agent-port 4141 --agent-write
```

这不是权限装饰，是两个不同的启动档：

| 启动档 | 能看见的工具 | 典型用途 |
|---|---|---|
| 默认（只读） | 读场景/资源/引擎信息、截图、读界面状态 | 让 agent 先看懂工程 |
| `--agent-write` | 上面全部 + 建/删/改节点、连信号、打开场景、撤销 | 让 agent 真正动手 |

写模式的每个改动都进编辑器自己的撤销栈（动作名带 `[agent] ` 前缀），
所以用户可以按 Ctrl+Z 撤掉 agent 做的事；`agentctl call editor.undo --args '{{"agent_only": true}}'` 也只会撤 agent 的。

## 三、接 MCP 客户端

```json
{{
  "mcpServers": {{
    "godot": {{
      "command": "<这个目录>\\\\agenthost-mcp.exe",
      "args": ["--addr", "127.0.0.1:4141", "--log", "error"]
    }}
  }}
}}
```

MCP 的 `tools/list` 来自引擎的 `tools.list`，`tools/call` 直接转发成引擎的 `tools.call`。

**注意工具名是下划线，不是点号**：MCP 的工具名只允许 `[A-Za-z0-9_-]`，所以
`scene.tree.get` 在 MCP 侧叫 `scene_tree_get`（只替换点号，别的不动）。
拿点号名字去调会回一条明确的错，并提示正确的名字：

```json
{{"error": {{"code": -32602, "message": "未知工具：scene.tree.get",
           "data": {{"hint": "MCP 工具名用下划线而不是点号：也许你想用 scene_tree_get；也可调 tools/list 看全部可用工具"}}}}}}
```

默认只申请 6 个只读能力位（`scene.read,resource.read,fs.read,render.read,script.read,engine.read`），
所以 `tools/list` 通常只有 11 个工具。要让 agent 动手，给 `agenthost-mcp.exe` 加
`--capabilities` 把写能力位带上，同时引擎要用 `--agent-write` 启动——两边都要，
少一边都是工具看不见。

## 四、出问题先看这三条

1. **端口没起来**：多半是上一个引擎进程还活着占着 4141。`Get-Process | ? ProcessName -like '*godot*'` 看看，然后 `taskkill /PID <pid> /T /F`（`/T` 不能省，console 版会派生子进程）。
2. **连上了但工具很少**：看 `hello` 里的 `capabilities`。只读档只给 7 个只读能力位，写工具本来就不该出现。
3. **握手超时**：确认客户端发给引擎的是 `agent.hello`，且 `protocol_version` 是 `"1"`（字符串，不是数字）。

完整协议见仓库的 `docs/05-protocol.md`，工具清单见 `docs/06-tool-surface.md`。
"""


def version_txt(
    engine_version: str,
    engine_commit: str,
    our_describe: str,
    built_at: str,
    main_sha: str,
    protocol_version: str,
    packaged_at: str,
) -> str:
    return f"""GodotAgent 分发包
=================

引擎版本          Godot {engine_version}
引擎提交          {engine_commit}
我们的提交        {our_describe}
二进制构建时间    {built_at}
二进制 sha256     {main_sha}（前 16 位：{main_sha[:16]}）
协议版本          {protocol_version}
打包时间          {packaged_at}

每一项怎么来的
--------------
引擎版本/提交     上游 version.py + 引擎检出里的 git HEAD
我们的提交        本仓库 git describe --always --dirty（带 -dirty 说明打包时工作树不干净）
二进制构建时间    可执行文件的 mtime，不是"现在"
二进制 sha256     对 godot.windows.editor.x86_64.exe 整体算的；前 16 位够人核对
协议版本          specs/protocol.toml 的 version

核对方法
--------
    Get-FileHash .\\godot.windows.editor.x86_64.exe -Algorithm SHA256
与上面的完整 sha256 比对。MANIFEST.json 里有目录内每个文件的哈希。
"""


# ---------------------------------------------------------------------------
# 动作一：--check
# ---------------------------------------------------------------------------


def _engine_missing_message(note: str) -> str:
    """把 find_engine 的说明变成一句人话。

    两种失败要分开说：用户明确指了个目录却不对（他的问题，要改路径），
    还是按惯例找遍了也没找到（环境没准备好，要告诉他可以怎么指）。
    """
    if note.startswith(("--engine 参数", "环境变量 GODOT_SRC")):
        return "引擎源码目录不对：" + note
    return "找不到 Godot 源码检出。试过：" + note


def cmd_check(args: argparse.Namespace) -> int:
    engine, note = find_engine(args.engine)
    if engine is None:
        print(_engine_missing_message(note))
        print("  可以用 --engine 指定，或修正 GODOT_SRC。")
        return 2
    checks = collect_checks(engine, resolve_out(args.out))
    print_checks(checks)
    errors = sum(1 for c in checks if c.level == "error")
    if errors:
        return 1
    if args.strict and any(c.level == "warn" for c in checks):
        return 1
    return 0


# ---------------------------------------------------------------------------
# 动作二：打包
# ---------------------------------------------------------------------------


def resolve_out(raw: str) -> Path:
    path = Path(raw)
    return path if path.is_absolute() else (REPO / path)


def _prepare_out(out_dir: Path, force: bool) -> tuple[bool, str]:
    """准备产出目录。已经是我们打出来的包就清空，别人的目录不碰。"""
    if out_dir.exists():
        if not out_dir.is_dir():
            return False, f"{out_dir} 存在但不是目录"
        entries = list(out_dir.iterdir())
        if entries:
            ours = (out_dir / "MANIFEST.json").is_file()
            if not ours and not force:
                return False, f"{out_dir} 非空且看起来不是打包产物（没有 MANIFEST.json）；确认要覆盖就加 --force"
            for entry in entries:
                if entry.is_dir() and not entry.is_symlink():
                    shutil.rmtree(entry)
                else:
                    entry.unlink()
    out_dir.mkdir(parents=True, exist_ok=True)
    return True, ""


def _guard_out_dir(out_dir: Path, engine: Path) -> str:
    """拒绝把产出目录放进源码树/构建目录：那是往别人的地里扔垃圾。"""
    try:
        resolved = out_dir.resolve()
    except OSError:
        return ""
    forbidden_roots = [
        (engine, "引擎源码目录"),
        (REPO / "control-plane" / "target", "cargo 构建目录"),
        (REPO / "engine" / "modules", "模块源码目录"),
    ]
    for root, label in forbidden_roots:
        try:
            root_resolved = root.resolve()
        except OSError:
            continue
        if resolved == root_resolved or root_resolved in resolved.parents:
            return f"产出目录不能放在{label}里：{_rel(out_dir)}"
    return ""


def cmd_package(args: argparse.Namespace) -> int:
    engine, note = find_engine(args.engine)
    if engine is None:
        print(_engine_missing_message(note))
        print("  可以用 --engine 指定，或修正 GODOT_SRC。")
        return 2

    out_dir = resolve_out(args.out)
    guard = _guard_out_dir(out_dir, engine)
    if guard:
        print(guard)
        return 2

    checks = collect_checks(engine, out_dir)
    print_checks(checks)
    errors = [c for c in checks if c.level == "error"]
    if errors:
        print("\n自检没通过，不打包。先按上面的提示修。")
        return 1

    bins = find_binaries(engine)
    main = bins["main"]
    console = bins["console"]
    assert main is not None  # 自检已确认

    cargo_paths: list[tuple[str, Path]] = []
    missing: list[str] = []
    for name, _pkg in CARGO_BINS:
        path = CARGO_RELEASE / (name + _bin_suffix())
        if path.is_file():
            cargo_paths.append((name, path))
        else:
            missing.append(name)
    if missing and not args.allow_missing_cargo:
        print(f"\n控制面产物缺 {len(missing)} 个：{'、'.join(missing)}")
        print("先编它们（离线可编，crate 零第三方依赖）：")
        print("  cd control-plane")
        print("  cargo build --release --offline -p agenthost-mcp -p agenthost-agentctl")
        print("确实要先打不含控制面的包，加 --allow-missing-cargo。")
        return 1

    ok, why = _prepare_out(out_dir, args.force)
    if not ok:
        print(why)
        return 2

    copied: list[Path] = []
    shutil.copy2(main, out_dir / main.name)
    copied.append(out_dir / main.name)
    if console is not None:
        shutil.copy2(console, out_dir / console.name)
        copied.append(out_dir / console.name)
    for _name, path in cargo_paths:
        shutil.copy2(path, out_dir / path.name)
        copied.append(out_dir / path.name)

    # --- 版本信息 ---
    engine_info = parse_engine_version(engine)
    engine_version = engine_version_string(engine_info)
    rc, engine_commit, _ = _git(["rev-parse", "--short", "HEAD"], engine)
    engine_commit = engine_commit if rc == 0 and engine_commit else "未知"
    rc, our_describe, _ = _git(["describe", "--tags", "--always", "--dirty"], REPO)
    our_describe = our_describe if rc == 0 and our_describe else "未知"
    protocol_version = read_protocol_version()
    main_sha = _sha256(out_dir / main.name)
    built_at = _fmt_time(main.stat().st_mtime)
    packaged_at = _fmt_time(_dt.datetime.now().timestamp())

    readme_path = out_dir / "README.md"
    readme_path.write_text(dist_readme(engine_version, engine_commit), encoding="utf-8", newline="\n")
    copied.append(readme_path)

    version_path = out_dir / "VERSION.txt"
    version_path.write_text(
        version_txt(engine_version, engine_commit, our_describe, built_at, main_sha, protocol_version, packaged_at),
        encoding="utf-8",
        newline="\n",
    )
    copied.append(version_path)

    # --- 清单（不含 MANIFEST.json 自己：它无法包含自己的哈希）---
    entries = []
    for path in sorted(copied, key=lambda p: p.name):
        st = path.stat()
        entries.append({"path": path.name, "size": st.st_size, "sha256": _sha256(path)})
    manifest = {
        "generated_at": packaged_at,
        "engine": {
            "version": engine_version,
            "commit": engine_commit,
            "main_executable": main.name,
            "main_sha256": main_sha,
            "built_at": built_at,
        },
        "repo_describe": our_describe,
        "protocol_version": protocol_version,
        "files": entries,
        "note": "MANIFEST.json 自己的哈希不在列表里（自指无解）；核对它就用 git 或者跟发布方要 sha256。",
    }
    manifest_path = out_dir / "MANIFEST.json"
    manifest_path.write_text(
        json.dumps(manifest, ensure_ascii=False, indent=2, sort_keys=False) + "\n",
        encoding="utf-8",
        newline="\n",
    )

    # --- 安全底线：产物里不许有密钥 / 不该进的东西 ---
    problems = audit_dist(out_dir)
    if problems:
        print("\n产物自检失败：")
        for problem in problems:
            print(f"  ❌ {problem}")
        print("已产出的文件留着方便排查；修好后重跑。")
        return 1

    # --- 报告 ---
    print("\n打包完成")
    print("=" * 78)
    total = 0
    width = max(_display_width(p.name) for p in out_dir.iterdir())
    for path in sorted(out_dir.iterdir(), key=lambda p: p.name):
        size = path.stat().st_size
        total += size
        print(f"  {_pad(path.name, width)}  {_human(size):>10}")
    print("-" * 78)
    print(f"  {_pad('合计', width)}  {_human(total):>10}   →  {_rel(out_dir)}")
    print("=" * 78)
    print("\n下一步：")
    print(f"  1) 把 {_rel(out_dir)} 整个拷到目标机器（不需要仓库、不需要 scons）")
    print(f"  2) 起引擎：{main.name} --headless --editor --path <工程目录> --agent-port 4141")
    print("  3) 另开终端：agentctl.exe hello   （看到 tool_count > 0 才算通）")
    print("\n注意：dist 是构建产物，不进版本库。")
    return 0


def read_protocol_version() -> str:
    if not PROTOCOL_TOML.is_file():
        return "未知"
    try:
        import tomllib

        data = tomllib.loads(PROTOCOL_TOML.read_text(encoding="utf-8"))
        return str(data.get("version", "未知"))
    except (OSError, ValueError):
        return "未知"


_SECRET_RE = re.compile(r"(sk-[A-Za-z0-9]{20,}|ghp_[A-Za-z0-9]{20,}|AKIA[0-9A-Z]{16})")
_FORBIDDEN_PARTS = {"target", "node_modules", "__pycache__", ".work", "obj"}


def audit_dist(out_dir: Path) -> list[str]:
    """产物里不许有密钥、不许混进构建目录里的东西。"""
    problems: list[str] = []
    for path in out_dir.rglob("*"):
        if path.is_dir():
            if path.name in _FORBIDDEN_PARTS:
                problems.append(f"不该出现的目录：{path.name}/")
            continue
        if any(part in _FORBIDDEN_PARTS for part in path.parts):
            problems.append(f"不该出现的位置：{_rel(path)}")
            continue
        if path.suffix.lower() in {".exe", ".lib", ".exp", ".pdb", ".dll", ".so", ".dylib"}:
            continue  # 二进制不扫文本
        try:
            text = path.read_text(encoding="utf-8", errors="replace")
        except OSError as exc:
            problems.append(f"读不了 {path.name}：{exc}")
            continue
        match = _SECRET_RE.search(text)
        if match:
            problems.append(f"{path.name} 里疑似有密钥（{match.group(0)[:6]}…）")
    return problems


# ---------------------------------------------------------------------------
# 入口
# ---------------------------------------------------------------------------


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="package.py",
        description="把带 agent 模块的编辑器 + 控制面打成可直接拷走的分发包。",
        epilog="不带参数就是打包；先跑 --check 看看这台机器具备不具备打包条件。",
    )
    parser.add_argument("--check", action="store_true", help="只自检，不产出（只读）")
    parser.add_argument("--engine", default=None, help="引擎源码目录（默认按 GODOT_SRC / ../Godot / engine/godot 找）")
    parser.add_argument("--out", default=DEFAULT_OUT, help=f"产出目录（默认 {DEFAULT_OUT}/，相对仓库根）")
    parser.add_argument("--force", action="store_true", help="产出目录非空且不是我们的包时也覆盖")
    parser.add_argument("--strict", action="store_true", help="配合 --check：警告也算失败")
    parser.add_argument(
        "--allow-missing-cargo",
        action="store_true",
        help="缺 control-plane 产物也打包（只打编辑器）",
    )
    return parser


def main(argv: list[str] | None = None) -> int:
    _reconfigure_streams()
    parser = build_parser()
    args = parser.parse_args(argv)
    if args.check:
        return cmd_check(args)
    return cmd_package(args)


if __name__ == "__main__":
    raise SystemExit(main())