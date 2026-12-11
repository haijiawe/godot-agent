#!/usr/bin/env python3
"""Minimal Agent plugin: reads --request JSON, writes --response JSON."""

import argparse
import json
from pathlib import Path


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--request", required=True)
    parser.add_argument("--response", required=True)
    args = parser.parse_args()

    request = json.loads(Path(args.request).read_text(encoding="utf-8"))
    arguments = request.get("arguments", {})
    text = str(arguments.get("text", ""))

    response = {
        "ok": True,
        "data": {
            "echo": text,
            "plugin": request.get("plugin", ""),
            "tool": request.get("tool", ""),
        },
    }
    Path(args.response).write_text(json.dumps(response), encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
