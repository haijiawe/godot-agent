# 263 — C# 与 GDExtension 构建链

> 接 [262](262-engine-gap-closure.md) §8 的两个外部边界：C# 项目和 GDExtension 以前只能写进 `.agent/engine.json` 才能构建，`engine.build` 的允许列表里也没有 `dotnet`。
> 本轮把这两类项目做成 `engine.build` 的自动 pipeline，**不新增工具**，工具面仍 122。

## 1. 为什么不是新工具

构建入口已经存在：`engine.build` 负责起进程、写日志、查状态、取消。缺的是“怎么知道这个项目该跑什么命令”。

新工具会制造第二套 job 表和日志目录，也会让岗位授权再多一个重复入口。因此只扩 `engine.build`：

- `action=detect`：只读探测，不启动进程；
- `pipeline=dotnet`：自动 `dotnet build`；
- `pipeline=gdextension`：自动 `scons`；
- `action=config`：同时列出配置型 `build/test` 与自动型 `dotnet/gdextension`；
- `action=status`：自动 pipeline 额外回读产物文件。

## 2. 探测

```text
engine.build(action="detect")
```

从 `ProjectSettings` 的项目根开始，最多下钻 3 层，每类最多 16 个文件；跳过 `.godot`、`.git`、`bin`、`obj`、`build`、`node_modules`。

返回：

- `csharp[]`：`path`、`name`、`godot_sdk`（是否含 `Godot.NET.Sdk`）、`target_framework`；
- `gdextension[]`：`path`、`entry_symbol`、`libraries[]`、`build_dir`、`sconstruct`；
  - 每个 library 带 `key`、`path`、`absolute_path`、`exists`、`bytes`；
- `toolchains.dotnet` / `toolchains.scons`：`found`、`path`、`version`、`exit_code`；
- `profiles.dotnet` / `profiles.gdextension`：能否解析出命令、`cwd`、`command`、`config_path`。

`dotnet` 和 `scons` 从 `PATH` 按 `.exe`/无后缀的顺序找，不写死安装目录。

## 3. 两个自动 pipeline

### 3.1 dotnet

选择顺序：

1. 含 `Godot.NET.Sdk` 的 `.csproj`；
2. 否则第一个 `.csproj`。

命令：

```text
dotnet build <absolute.csproj> -c Debug --nologo
```

`cwd` 是项目根，`config_path="<auto:dotnet>"`，不读 `.agent/engine.json`。`dotnet build` 自己会做 restore；需要额外参数的场景仍可回退到配置型 `build`。

### 3.2 gdextension

选择第一个能找到 `SConstruct` 的 `.gdextension`；`SConstruct` 从 `.gdextension` 所在目录向上最多找 4 层。

命令：

```text
scons platform=windows target=editor -j6
```

`cwd` 是 `SConstruct` 所在目录，`config_path="<auto:gdextension>"`。

边界：这里固定的是 Windows editor 的常见参数；Linux/macOS、导出模板、`godot-cpp` 子模块初始化不在自动命令里，需要时用配置型 `build` 写完整命令。

## 4. 产物回读

`action=status` 对自动 pipeline 增加：

- `artifacts[]`：`path`、`exists`、`bytes`、`fresh`；
- `artifacts_ok`：至少一个产物在本次 job 启动前 2 秒之后被修改。

`fresh` 是必要的：项目里可能留着上一次构建的旧 DLL，只看 `exists` 会把失败构建误判成成功。

- dotnet：扫 `.csproj` 同目录下的 `bin/**/*.dll`，最多 32 个；
- gdextension：按 `.gdextension` 的 `[libraries]` 逐项检查。

## 5. 验收

| 测试 | 结果 | 说明 |
| --- | --- | --- |
| Windows editor 构建 | exit 0 | 增量构建，0 错误 |
| `tests/g266_build_chain.py` | **25 / 0** | 探测 csproj/.gdextension/SConstruct、dotnet/scons 工具链、dotnet dry-run、真实 `dotnet build` 退出 0 + 新 DLL、gdextension dry-run、config 列出自动 pipeline |
| `tests/g267_gdextension_build.py` | **11 / 0** | 真实 godot-cpp 4.8-rc2：`engine.build pipeline=gdextension` 编译出 `g267_probe.windows.editor.x86_64.dll`，重启编辑器后 `G267Probe` 已注册且继承 `RefCounted` |
| `tests/g76_tools.py` | **196 / 0** | 工具面未回归 |
| `tests/g64_fourteen_capabilities.py` | **53 / 0** | 能力位未回归 |
| `tests/g168_tool_gaps.py` | **63 / 0** | 岗位工具范围未回归 |
| `tools/check.py` | OK | 122 tools / 12 capabilities；23 岗位、122 可达、57 包；189 个 Python 文件语法 OK |

证据：

- [build.txt](evidence/g266/build.txt)
- [g266.txt](evidence/g266/g266.txt)
- [g267.txt](evidence/g267/g267.txt)
- [godot-cpp-build.txt](evidence/g267/godot-cpp-build.txt)
- [g76.txt](evidence/g266/g76.txt)
- [g64.txt](evidence/g266/g64.txt)
- [g168.txt](evidence/g266/g168.txt)
- [check.txt](evidence/g267/check.txt)

## 6. 边界与未做

- **真实 Godot C# 项目**：本机没有 `Godot.NET.Sdk` 的 NuGet 包，验收用的是普通 `Microsoft.NET.Sdk` classlib；pipeline 本身不关心 SDK 类型，真实 Godot C# 项目需要本机已有对应 NuGet/GodotSharp 包。
- **真实 GDExtension 编译**：已用 `D:\Dev\godot-cpp`（4.8-rc2，匹配当前引擎）做真实编译与加载验收；仓库不 vendoring `godot-cpp`，`tests/g267_gdextension_build.py` 通过 `--godot-cpp` 或 `GODOT_CPP_PATH` 指定检出，缺失时打印 SKIP。
- **`.sln`**：不解析解决方案，只选 `.csproj`；多项目解决方案需要配置型 `build` 指定启动项目。
- **dotnet test**：只做 build，不做 test；测试仍走 `test.run` 或配置型 pipeline。
- **MCP**：已补独立 stdio 侧车，见 [264](264-mcp-stdio-bridge.md)；仍不替换原生 C++ 进程内工具层。
