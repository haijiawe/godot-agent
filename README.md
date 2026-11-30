<!--
dir
purpose: 项目根：人和 agent 的入口（README / AGENTS / HANDOFF）与元配置
owner: root
layer: 0
depends: []
forbidden: []
-->
# GodotAgent

**Native agent runtime for Godot 4.8 — built into the editor, not beside it.**

GodotAgent embeds a C++ agent module directly into the Godot editor. It exposes a typed,
capability-gated tool surface for scenes, resources, scripts, editor UI and running games,
so an agent can inspect, modify, verify and iterate inside the engine instead of driving it
through an external automation layer.

[GitHub](https://github.com/haijiawe/godot-agent) · [Documentation](docs/INDEX.md) · [Architecture](docs/04-architecture.md) ·
[Tool surface](docs/06-tool-surface.md) · [Safety](docs/07-safety-undo.md) ·
[Performance](docs/08-performance.md)

> **Release status:** v1 is frozen at tag `v1-final`. The clean-sheet v2 native workbench
> is bootstrapped on branch `v2`; see [V2-HANDOFF.md](V2-HANDOFF.md).

---

## Overview

The repository keeps three concerns separate:

| Layer | Location | Responsibility | Change policy |
|---|---|---|---|
| Godot engine | `engine/godot/` | Upstream Godot 4.8 source, pinned to a commit | Read-only; changes only through `engine/patches/` |
| Engine module | `engine/modules/agenthost/` | C++ agent runtime, native editor dock, tool surface | Primary implementation |
| Control plane | `control-plane/` | Rust MCP server, multi-model orchestration, policy | Optional sidecar; replaceable without touching the engine |

This gives the project three properties:

- **Native execution.** The module is compiled into the editor, not loaded through
  GDExtension. Tool dispatch, scene access and undo integration have no cross-ABI marshalling.
- **Bounded change surface.** Upstream updates are a commit bump plus a small patch set,
  not a fork-wide rebase.
- **Controlled failure.** The Rust control plane can fail or be replaced without taking the
  editor down; the engine-side endpoint keeps working.

## What it can do

| Area | Capabilities |
|---|---|
| Scene | Query the tree, create/delete/reparent nodes, set properties, connect signals, groups, instantiate PackedScenes, save scenes |
| Resources | Inspect/load/create/save resources, read/write instance properties, import assets, materials |
| Scripts | Create and patch GDScript, parse/analyze/compile checks, run test scripts in-process |
| Editor UI | Read editor state, switch screens, run commands, select controls, camera and viewport control |
| Runtime | Start/stop games, inspect runtime state, inject input actions, control time, step frames |
| Safety | Capability tiers, read-only default, dry-run, confirmation gate, UndoRedo transactions |
| Agent loop | In-editor LLM panel, streaming tool calls, screenshot/vision loop, MCP access from external agents |

## Design principles

1. **Native first.** Hot paths are C++; GDScript is only used for user scripts.
2. **Read-only by default.** A tool must declare a capability; undeclared or unauthorized
   tools are invisible in a read-only session.
3. **Undo or explicit confirmation.** Scene/resource mutations go through `UndoRedo`.
   Operations that cannot be undone require confirmation and `dry_run`.
4. **One protocol, two entry points.** External clients use JSON-RPC over WebSocket;
   the in-editor panel uses the same tool registry without paying JSON serialization cost.
5. **Measured performance.** Latency, frame budget and memory are benchmarked against
   the budgets in [docs/08-performance.md](docs/08-performance.md).

## Quick start

### Requirements

- Windows 10/11 with Visual Studio Build Tools (MSVC)
- Python 3.11+ and SCons 4.4+
- A Godot 4.8 source checkout mounted at `engine/godot`
- Optional: Rust toolchain for `control-plane/`

### Build the editor

```powershell
# From the repository root. Apply engine patches once per build tree.
# Then build inside the Godot source checkout:
cd engine\godot
scons platform=windows target=editor accesskit=no d3d12=no -j6
```

`accesskit=no` and `d3d12=no` are required on the reference machine because those
dependencies are not installed. `-j6` is deliberate: higher parallelism can exhaust memory
and produce misleading `Error 1` output.

The output is:

```text
engine\godot\bin\godot.windows.editor.x86_64.exe
```

### Run the agent endpoint

```powershell
.\godot.windows.editor.x86_64.exe `
  --path <your-godot-project> `
  --agent-port 4141 `
  --agent-write
```

Permission tiers:

| Flag | Visible tools | Intended use |
|---|---|---|
| *(none)* | 33 | Read-only inspection |
| `--agent-write` | 96 | Normal editing with UndoRedo |
| `--agent-allow-danger` | 108 | Destructive/editor-control operations |
| `--agent-allow-all` | 110 | Tests and CI only |

Game-process profiles expose a smaller backend surface: 25 read-only tools and 49 write tools.

### Verify

```powershell
python tests\integration\run_engine.py `
  --exe <path-to-godot.windows.editor.x86_64.console.exe> `
  --tests all
```

The integration harness starts a real engine, performs a WebSocket handshake, exercises
the selected suites and cleans up the process tree.

## Tool surface

| Metric | Value |
|---|---|
| Specified tools | **114** |
| Parameters | **310** |
| Tier split | T1 44 / T2 57 / T3 13 |
| Editor visibility | read-only 33 / write 96 / danger 108 / full 110 |
| Game-process visibility | read-only 25 / write 49 |

Every specified tool is present in a real `tools.list` response for its permission tier.
The contract sources are [specs/tools/](specs/tools/) and
[docs/06-tool-surface.md](docs/06-tool-surface.md).

## Performance

Measured on the reference Windows machine, headless editor, no concurrent build:

| Metric | Result | Budget |
|---|---|---|
| End-to-end RTT p50 | 1.993 ms | ≤ 3 ms |
| End-to-end RTT p99 | 2.590 ms | ≤ 10 ms |
| Tool dispatch p50 | 31 µs | ≤ 50 µs |
| Tool dispatch p99 | 63 µs | ≤ 250 µs |
| Idle frame cost p50 / p95 / max | 1 / 3 / 55 µs | ≤ 20 / 50 / 100 µs |
| Undo→redo transaction | 6–8 ms | baseline |

The methodology and raw comparisons are in [docs/08-performance.md](docs/08-performance.md).
LLM latency dominates end-to-end time; the engine-side target is to keep tool execution and
editor frame cost predictable, not to claim absolute model latency.

## Repository layout

```text
engine/modules/agenthost/   C++ agent runtime and native editor dock
engine/patches/             Minimal upstream patches (each with rationale + ADR)
control-plane/              Rust MCP server and orchestration sidecar
specs/                      Protocol, capability, layout and tool contracts
tests/unit/                 Pure Python unit tests (no engine)
tests/integration/          Real-engine and fake-server integration suites
examples/                   Demo project, blind-test kit, plugin prototype
benchmarks/                 RTT, idle frame and undo-cycle benchmarks
tools/                      Generators, validators, packaging and self-dev gate
docs/                       Design, protocol, safety, performance and handoff docs
```

## Documentation

| If you want to… | Read |
|---|---|
| Understand the project and its boundaries | [docs/00-vision.md](docs/00-vision.md) |
| See the architecture and thread model | [docs/04-architecture.md](docs/04-architecture.md) |
| Inspect the wire protocol | [docs/05-protocol.md](docs/05-protocol.md) |
| Know what the agent can call | [docs/06-tool-surface.md](docs/06-tool-surface.md) |
| Understand capability and undo guarantees | [docs/07-safety-undo.md](docs/07-safety-undo.md) |
| Reproduce or challenge performance numbers | [docs/08-performance.md](docs/08-performance.md) |
| Build, test and package | [docs/09-build-and-verify.md](docs/09-build-and-verify.md) |
| Take over an existing session | [HANDOFF.md](HANDOFF.md) |
| Work on the agent itself | [AGENTS.md](AGENTS.md) |
| See the v2 plan and current handoff | [docs/22-greenfield-v2.md](docs/22-greenfield-v2.md), [V2-HANDOFF.md](V2-HANDOFF.md) |

## Project status

| Area | Status |
|---|---|
| Engine module | Built and exercised on a real Godot 4.8 editor |
| Tool surface | 114/114 specified tools implemented and visible in the matching tier |
| Real-engine suites | M1 331 / M3 143 / UI 122 / T3 138 / P1 96 / M4 79 / game 79 / runtime 64 / batch 81 / logs 39 / script 106 / P5 366 / lifecycle 20 / onboarding 18 — 0 failures |
| Rust control plane | `cargo test --workspace --offline`: 181 passed |
| Python unit tests | 23 passed |
| Self-development gate | `python tools/self-dev.py check`: 6/6 |
| Packaging | `tools/package.py --check`: 8/8 |

Four known WARNs are documented in [HANDOFF.md](HANDOFF.md): T3 viewport gizmo
preconditions, an empty error-log filter, a script timeout that is reported rather than
preempted, and headless screenshots without a real window. They are not counted as passes.

## For agents

The entry point for AI agents is [AGENTS.md](AGENTS.md). It contains the hard rules,
task-to-path mapping and exact build/test commands. The current session handoff is
[HANDOFF.md](HANDOFF.md). The v2 clean-sheet plan and its short handoff are
[docs/22-greenfield-v2.md](docs/22-greenfield-v2.md) and
[V2-HANDOFF.md](V2-HANDOFF.md).
