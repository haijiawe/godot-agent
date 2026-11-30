"""tests/unit/run.py — 不依赖 pytest 的单测入口。

为什么不用 pytest：仓库的硬约束是"纯标准库"（构建机可能上不了网）。
测试工具自己要先装三个包才能跑，就不会被跑。

用法：
    python tests/unit/run.py
    python tests/unit/run.py test_paths.py       # 只跑一个文件
"""

from __future__ import annotations

import importlib.util
import sys
import traceback
from pathlib import Path

HERE = Path(__file__).resolve().parent

try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    sys.stderr.reconfigure(encoding="utf-8", errors="replace")
except (AttributeError, OSError):
    pass


def _load(path: Path):
    spec = importlib.util.spec_from_file_location(path.stem, path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"无法加载 {path}")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def main(argv: list[str]) -> int:
    wanted = set(argv[1:])
    files = sorted(HERE.glob("test_*.py"))
    if wanted:
        files = [p for p in files if p.name in wanted]
    if not files:
        print("没有匹配到 test_*.py", file=sys.stderr)
        return 1

    passed = 0
    failed: list[tuple[str, str]] = []
    for path in files:
        try:
            mod = _load(path)
        except Exception:  # noqa: BLE001  —— 导入失败就是一条失败，不要中断整轮
            failed.append((path.name, "导入失败\n" + traceback.format_exc()))
            print(f"FAIL  {path.name}  (导入失败)")
            continue

        tests = [(n, getattr(mod, n)) for n in sorted(dir(mod))
                 if n.startswith("test_") and callable(getattr(mod, n))]
        if not tests:
            failed.append((path.name, "文件里没有 test_* 函数"))
            print(f"FAIL  {path.name}  (没有 test_* 函数)")
            continue

        for name, fn in tests:
            label = f"{path.name}::{name}"
            try:
                fn()
            except Exception:  # noqa: BLE001  —— 断言失败/异常都记一条
                failed.append((label, traceback.format_exc()))
                print(f"FAIL  {label}")
            else:
                passed += 1
                print(f"PASS  {label}")

    print(f"\n{passed} passed, {len(failed)} failed, {len(files)} files")
    if failed:
        print("\n--- 失败详情 ---")
        for label, detail in failed:
            print(f"\n[{label}]\n{detail.rstrip()}")
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
