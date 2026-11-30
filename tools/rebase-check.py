#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""回答一句话：我们的补丁还能不能干净地打到新上游上。

    python tools\\rebase-check.py                  # 浅克隆一份 upstream/master 再检查（默认）
    python tools\\rebase-check.py --ref origin/4.8  # 换个上游 ref
    python tools\\rebase-check.py --mode local      # 不联网，在已有检出上只读检查

为什么需要它
------------
文档里一直写着"我们只加模块、不改上游，所以能随时跟上游 rebase"。这句话在
**真的演练过一次之前不是结论，是愿望**。这个脚本把演练变成一条命令，输出三件事：

1. 上游那棵树里有没有 `modules/agenthost`（有 = 我们的模块名被占了，必须改名）
2. `engine/patches/*.patch` 每个能不能 `git apply --check` 通过
3. 干净 / 冲突在哪一行

它不改任何东西：克隆落在临时目录，检查用 `git apply --check`（只试不落）。

两种模式
--------
- `clone`（默认）：浅克隆一份上游到临时目录，在**干净树**上检查。这是唯一能证明
  "换一台只拿到上游源码的机器也能应用"的方式。
- `local`：在已有检出上只读检查，不联网。快，但结论只在"当前检出正好在那个 ref 上
  且工作树干净"时才可信，脚本会把这两个前提逐条打印出来。

代理
----
克隆要出网。脚本按 `--proxy` → 环境变量 `GIT_PROXY` → 引擎检出里已配的
`http.proxy` 的顺序取值，取到就以 `git -c http.proxy=...` 传给这次克隆，
**不写进任何配置文件**。
"""

from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
PATCH_DIR = REPO / "engine" / "patches"
DEFAULT_WORKDIR = Path(tempfile.gettempdir()) / "agenthost-rebase-check"


def _reconfigure_streams() -> None:
    for stream in (sys.stdout, sys.stderr):
        try:
            stream.reconfigure(encoding="utf-8")  # type: ignore[attr-defined]
        except (AttributeError, OSError):
            pass


def _disp_width(text: str) -> int:
    width = 0
    for ch in text:
        code = ord(ch)
        wide = (
            0x1100 <= code <= 0x115F
            or 0x2E80 <= code <= 0xA4CF
            or 0xAC00 <= code <= 0xD7A3
            or 0xF900 <= code <= 0xFAFF
            or 0xFE30 <= code <= 0xFE6F
            or 0xFF00 <= code <= 0xFF60
            or 0xFFE0 <= code <= 0xFFE6
        )
        width += 2 if wide else 1
    return width


def _pad(text: str, width: int) -> str:
    return text + " " * max(0, width - _disp_width(text))


def _git(args: list[str], cwd: Path | None, timeout: int = 120) -> tuple[int, str, str]:
    """跑一条 git 命令，不抛异常，返回 (退出码, stdout, stderr)。"""
    try:
        proc = subprocess.run(
            ["git", *args],
            cwd=str(cwd) if cwd else None,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=timeout,
        )
        return proc.returncode, (proc.stdout or "").strip(), (proc.stderr or "").strip()
    except subprocess.TimeoutExpired:
        return 124, "", f"git 超时（{timeout}s）：{' '.join(args)}"
    except (OSError, subprocess.SubprocessError) as exc:
        return 127, "", str(exc)


# ---------------------------------------------------------------------------
# 找到引擎源码与远端
# ---------------------------------------------------------------------------


def _looks_like_engine(path: Path) -> bool:
    """像不像 Godot 源码检出：SConstruct + version.py 都在才算。"""
    try:
        return path.is_dir() and (path / "SConstruct").is_file() and (path / "version.py").is_file()
    except OSError:
        return False


def find_engine(explicit: str | None) -> tuple[Path | None, str]:
    """按优先级找引擎源码检出。

    显式指定的地方（`--engine` / `GODOT_SRC`）**不参与"再试试别处"**：
    用户指了个目录却悄悄用了另一个，演练结论就会指向错的仓库，
    而且是在"全部通过"的假象下指向错的仓库。
    """
    for label, raw in (("--engine 参数", explicit), ("环境变量 GODOT_SRC", os.environ.get("GODOT_SRC"))):
        if not raw:
            continue
        path = Path(raw)
        if _looks_like_engine(path):
            return path.resolve(), label
        return None, f"{label} 指向的不是 Godot 源码：{raw}（要求同时存在 SConstruct 与 version.py）"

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


def remote_url(engine: Path) -> str | None:
    rc, out, _ = _git(["remote", "get-url", "origin"], engine)
    return out if rc == 0 and out else None


def resolve_proxy(args: argparse.Namespace, engine: Path) -> str | None:
    if args.proxy:
        return args.proxy
    env = os.environ.get("GIT_PROXY")
    if env:
        return env
    rc, out, _ = _git(["config", "--get", "http.proxy"], engine)
    if rc == 0 and out:
        return out
    return None


def derive_branch(ref: str) -> str | None:
    """把 'origin/master' 变成 'master'；分不清就返回 None（交给按 sha 取）。"""
    if re.fullmatch(r"[0-9a-fA-F]{7,40}", ref):
        return None
    if ref.startswith("origin/"):
        return ref[len("origin/") :]
    if ref.startswith("refs/heads/"):
        return ref[len("refs/heads/") :]
    if "/" in ref or ref in {"HEAD", "@"}:
        return None
    return ref


# ---------------------------------------------------------------------------
# 准备检查用的树
# ---------------------------------------------------------------------------


def _rmtree_force(path: Path) -> bool:
    """删一棵树，连只读文件一起删。

    git 克隆出来的 `objects/pack/*` 是只读的，Windows 上 `shutil.rmtree` 会
    直接失败——这是"临时目录删不掉"最常见的原因，不是"文件被占用"。
    返回是否真的删掉了。
    """
    import stat as _stat

    def _clear_and_retry(func, target, _exc):  # py<3.12 的 onerror 签名
        try:
            os.chmod(target, _stat.S_IWRITE)
            func(target)
        except OSError:
            pass

    try:
        if sys.version_info >= (3, 12):
            shutil.rmtree(path, onexc=_clear_and_retry)
        else:
            shutil.rmtree(path, onerror=_clear_and_retry)
    except OSError:
        pass
    return not path.exists()


def clone_upstream(
    engine: Path, ref: str, url: str, work: Path, proxy: str | None, timeout: int
) -> tuple[bool, str]:
    """浅克隆上游到 work。返回 (成功?, 说明)。"""
    if work.exists():
        if not _rmtree_force(work):
            return False, f"临时目录已存在且删不掉：{work}（换个位置：--work-dir …）"

    branch = derive_branch(ref)
    cmd = ["git"]
    if proxy:
        cmd += ["-c", f"http.proxy={proxy}", "-c", f"https.proxy={proxy}"]
    cmd += ["clone", "--depth", "1", "--quiet"]
    if branch:
        cmd += ["--branch", branch]
    cmd += [url, str(work)]
    rc, out, err = _git(cmd[1:], None, timeout)

    if rc == 0:
        return True, f"已克隆 {ref}（分支 {branch or '默认分支'}）"

    # 分支取不到（传的是 sha / tag / 别的远端 ref）时，退回"克隆默认分支 + 按 sha 取"
    cmd = ["git"]
    if proxy:
        cmd += ["-c", f"http.proxy={proxy}", "-c", f"https.proxy={proxy}"]
    cmd += ["clone", "--depth", "1", "--quiet", url, str(work)]
    rc2, _out2, err2 = _git(cmd[1:], None, timeout)
    if rc2 != 0:
        return False, f"克隆失败：{err or err2 or out}"

    if branch is None and re.fullmatch(r"[0-9a-fA-F]{7,40}", ref):
        rc3, _o3, err3 = _git(["fetch", "--depth", "1", "origin", ref], work, timeout)
        if rc3 != 0:
            return False, f"克隆成功但取不到 {ref}：{err3}"
        rc4, _o4, err4 = _git(["checkout", "--quiet", "--detach", "FETCH_HEAD"], work, timeout)
        if rc4 != 0:
            return False, f"取到 {ref} 但检出失败：{err4}"
    return True, "已克隆（默认分支）"


def local_tree_state(engine: Path, ref: str) -> tuple[bool, dict]:
    """local 模式的前提自检：ref 能解析、工作树干净、模块没被占。"""
    info: dict = {"ref": ref}
    rc, sha, err = _git(["rev-parse", "--verify", f"{ref}^{{commit}}"], engine)
    if rc != 0:
        info["error"] = f"本地解析不到 {ref}（{err or '没有这个 ref'}）；先 fetch，或者用默认的 clone 模式"
        return False, info
    info["sha"] = sha

    rc, head, _ = _git(["rev-parse", "HEAD"], engine)
    info["head"] = head
    info["at_ref"] = bool(head) and head == sha

    rc, status, _ = _git(["status", "--porcelain"], engine)
    info["dirty"] = bool(status)
    info["dirty_files"] = status.splitlines()[:5]
    return True, info


# ---------------------------------------------------------------------------
# 三项检查
# ---------------------------------------------------------------------------


def check_module_collision(tree: Path, sha: str, filesystem_fallback: bool) -> tuple[bool, str]:
    """上游树里有没有 modules/agenthost —— 有就说明模块名被占了。

    判断以**提交树**为准（`cat-file`）：local 模式下工作树里那个
    `modules/agenthost` 正是我们自己的联接，按文件系统判断会得到假冲突。
    文件系统兜底只在 clone 模式下用（那时工作树就是干净上游）。
    """
    rc, out, _ = _git(["cat-file", "-e", f"{sha}:modules/agenthost"], tree)
    if rc == 0:
        return False, "上游提交树里有 modules/agenthost（我们的模块名被占；必须改名或换挂载点）"
    if filesystem_fallback:
        path = tree / "modules" / "agenthost"
        if path.exists():
            return False, "上游工作树里有 modules/agenthost"
    return True, "上游没有 modules/agenthost（模块名可用）"


def check_patch(tree: Path, patch: Path, sha: str) -> dict:
    """在 tree 上试应用一个补丁。只试不落。"""
    result: dict = {"patch": patch.name, "ok": False, "files": [], "detail": ""}

    rc, numstat, err = _git(["apply", "--numstat", str(patch)], tree)
    if rc == 0 and numstat:
        for line in numstat.splitlines():
            parts = line.split("\t")
            if len(parts) == 3:
                result["files"].append(f"{parts[2]} (+{parts[0]}/-{parts[1]})")
    else:
        result["detail"] = f"补丁本身读不了：{err or numstat}"
        return result

    # 用 --check：只验证上下文能否匹配，不改工作树
    rc, out, err = _git(["apply", "--check", "--verbose", str(patch)], tree)
    if rc == 0:
        result["ok"] = True
        result["detail"] = "干净应用"
        return result

    message = err or out
    lines = [ln for ln in message.splitlines() if ln.strip()][:6]
    result["detail"] = " | ".join(lines) if lines else f"exit {rc}"
    return result


def count_our_module_entries() -> int:
    root = REPO / "engine" / "modules" / "agenthost"
    if not root.is_dir():
        return 0
    return len([p for p in root.iterdir() if not p.name.startswith(".")])


# ---------------------------------------------------------------------------
# 主流程
# ---------------------------------------------------------------------------


def run(args: argparse.Namespace) -> int:
    engine, note = find_engine(args.engine)
    if engine is None:
        if note.startswith(("--engine 参数", "环境变量 GODOT_SRC")):
            print("引擎源码目录不对：" + note)
        else:
            print("找不到 Godot 源码检出。试过：" + note)
        print("  （rebase-check 需要一份 git 检出才能知道上游 URL 与当前 HEAD）")
        return 2

    patches = sorted(PATCH_DIR.glob("*.patch")) if PATCH_DIR.is_dir() else []
    print("rebase 演练")
    print("=" * 82)
    print(f"引擎检出      {engine}")
    print(f"补丁数量      {len(patches)}（{', '.join(p.name for p in patches) if patches else '无'}）")
    print(f"本模块条目数  {count_our_module_entries()}（engine/modules/agenthost 顶层）")

    url = args.url or remote_url(engine)
    if not url:
        print("引擎检出里没有 origin 远端，也没给 --url；无法克隆上游。")
        return 2
    print(f"上游远端      {url}")

    mode = args.mode
    if mode == "auto":
        mode = "clone"
        print("模式          auto → clone")

    tree: Path
    sha = ""
    info: dict = {}

    if mode == "local":
        ok, info = local_tree_state(engine, args.ref)
        if not ok:
            print(f"local 模式不可用：{info.get('error')}")
            return 2
        sha = info["sha"]
        tree = engine
        print(f"模式          local（不联网，在已有检出上只读检查）")
        print(f"ref→提交      {args.ref} → {sha[:12]}")
        print("  说明        工作树里的 modules/agenthost 是我们自己的联接，模块名冲突按提交树判断")
        if not info["at_ref"]:
            print(f"  ⚠️ 检出 HEAD 是 {str(info['head'])[:12]}，不是这个 ref；结论只对当前 HEAD 成立")
        if info["dirty"]:
            print(f"  ⚠️ 工作树不干净（{len(info['dirty_files'])} 个文件，例：{', '.join(info['dirty_files'][:3])}）")
            print("     有未提交改动时 apply --check 的结论不可信")
    else:
        proxy = resolve_proxy(args, engine)
        print(f"代理          {proxy or '（未配置，直连）'}")
        work = Path(args.work_dir) if args.work_dir else DEFAULT_WORKDIR
        tree = work
        print(f"克隆到        {work}")
        print("正在克隆（浅克隆，首次大约半分钟）…")
        ok, detail = clone_upstream(engine, args.ref, url, work, proxy, args.timeout)
        print("  克隆结果    " + detail)
        if not ok:
            if detail.startswith("临时目录"):
                print("\n这是本机临时目录的问题，不是网络。删掉那个目录或换 --work-dir 再跑。")
            else:
                print("\n克隆失败。可能是网络/代理没通。可以先用 local 模式在已有检出上检查：")
                print("  python tools\\rebase-check.py --mode local --ref <本地分支>")
            return 2
        rc, sha, _ = _git(["rev-parse", "HEAD"], work)
        if rc != 0:
            print("克隆出来的目录不是 git 仓库？")
            return 2
        print(f"ref→提交      {args.ref} → {sha[:12]}")

        rc, our_head, _ = _git(["rev-parse", "HEAD"], engine)
        if rc == 0 and our_head:
            same = "相同" if our_head == sha else "不同"
            print(f"与我们的检出  {same}（我们 {our_head[:12]}）")

    print("-" * 82)

    failures = 0
    results: list[dict] = []

    # --- 检查 1：模块名冲突 ---
    collision_ok, collision_detail = check_module_collision(tree, sha, filesystem_fallback=(mode != "local"))
    mark = "✅" if collision_ok else "❌"
    print(f"{mark} 模块名冲突   {collision_detail}")
    if not collision_ok:
        failures += 1

    # --- 检查 2：逐个补丁 ---
    for patch in patches:
        item = check_patch(tree, patch, sha)
        results.append(item)
        if item["ok"]:
            print(f"✅ {item['patch']}   干净应用")
        else:
            failures += 1
            print(f"❌ {item['patch']}   冲突")
            print(f"     原因：{item['detail']}")
        for touched in item["files"]:
            print(f"     触及 {touched}")

    print("-" * 82)
    if failures == 0:
        print("结论：可以干净地 rebase 到上游。")
        print("      上游没有 modules/agenthost，补丁全部匹配。")
    else:
        print(f"结论：{failures} 项冲突。")
        print("      先看上游为什么动了那片代码，再决定是重做补丁还是改用模块实现：")
        print("        git -C <克隆目录> apply -3 <补丁>   # 3-way，冲突处留标记")
        print("      补丁的上下文漂移属于常态；漂移本身不是问题，不知道它漂了才是。")

    if args.json:
        payload = {
            "engine": str(engine),
            "url": url,
            "ref": args.ref,
            "commit": sha,
            "mode": mode,
            "module_collision": not collision_ok,
            "patches": results,
            "failures": failures,
        }
        print(json.dumps(payload, ensure_ascii=False, indent=2))

    # --- 收尾：临时克隆默认删掉，别占磁盘 ---
    if mode != "local" and not args.keep:
        removed = _rmtree_force(tree)
        if removed:
            print(f"\n已删除临时克隆 {tree}")
        else:
            print(f"\n临时克隆留在 {tree}（删不掉）")
            print("  排查完手动删掉它；想主动保留就用 --keep")
    elif mode != "local":
        print(f"\n临时克隆保留在 {tree}")

    return 0 if failures == 0 else 1


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="rebase-check.py",
        description="演练 rebase：浅克隆上游，验证模块名不冲突、engine/patches/*.patch 都能干净应用。",
        epilog="默认 clone 模式会联网（约半分钟）；离线时用 --mode local。",
    )
    parser.add_argument("--engine", default=None, help="引擎源码目录（默认按 GODOT_SRC / ../Godot / engine/godot 找）")
    parser.add_argument("--ref", default="origin/master", help="要演练的上游 ref（默认 origin/master）")
    parser.add_argument("--url", default=None, help="上游仓库 URL（默认取引擎检出的 origin）")
    parser.add_argument("--mode", choices=["clone", "local", "auto"], default="clone", help="clone=浅克隆上游检查（默认）；local=在已有检出上只读检查")
    parser.add_argument("--work-dir", default=None, help="克隆落在哪（默认系统临时目录）")
    parser.add_argument("--keep", action="store_true", help="保留临时克隆（排查用）")
    parser.add_argument("--proxy", default=None, help="本次克隆用的 HTTP 代理（默认读 GIT_PROXY 或引擎检出的 http.proxy）")
    parser.add_argument("--timeout", type=int, default=600, help="单条 git 命令超时秒数（默认 600）")
    parser.add_argument("--json", action="store_true", help="末尾额外输出机器可读结果")
    return parser


def main(argv: list[str] | None = None) -> int:
    _reconfigure_streams()
    args = build_parser().parse_args(argv)
    return run(args)


if __name__ == "__main__":
    raise SystemExit(main())