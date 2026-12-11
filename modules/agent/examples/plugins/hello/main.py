#!/usr/bin/env python3
"""Copy this folder to .agent/plugins/hello/ to try the plugin surface."""

import argparse
import json
from pathlib import Path


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--request", required=True)
    parser.add_argument("--response", required=True)
    args = parser.parse_args()

    request = json.loads(Path(args.request).read_text(encoding="utf-8"))
    text = str(request.get("arguments", {}).get("text", ""))
    Path(args.response).write_text(
        json.dumps({"ok": True, "data": {"echo": text, "tool": request.get("tool", "")}}),
        encoding="utf-8",
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
