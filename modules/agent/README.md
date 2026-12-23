# Godot Agent v2

Godot 编辑器内的原生 Agent 工作台：C++ 引擎模块（原生 UI、工具执行、场景/资源、LLM 本地循环、外部桥）+ Python 工程工具（生成器、检查、探针、打包）。目标是一条可验证的开发闭环：

```text
理解项目 -> 计划 -> 改代码 -> 诊断 -> 运行 -> 看日志/截图 -> 修复
```

## 入口

| 想了解 | 看这里 |
|---|---|
| 全部文档地图（按区块编号索引） | [docs/INDEX.md](docs/INDEX.md) |
| 接手须知、当前状态与已知红项 | [HANDOFF.md](HANDOFF.md) |
| 目录事实（自动生成，禁止手改） | [docs/FACTS.md](docs/FACTS.md) |
| 工具契约源 | [specs/README.md](specs/README.md) |
| 岗位技能与内置手册 | [skills/](skills/) 、[playbooks/](playbooks/) |

## 常用命令（在 `modules/agent` 下执行）

```powershell
python tools/check.py                     # 无引擎门禁：布局/契约/事实/技能/语法/外部协议
python tools/check.py --check-docs        # 文档门禁：编号命名 + INDEX 引用
python tools/gen-tool-specs.py            # 工具契约变动后重新生成 FACTS.md 等
python tests/run_all.py --filter "g5_llm|g7_external" -j 3   # 真机探针（需先 build）
```

## 约定

- 许可：本模块按 **MIT** 发布，见 [LICENSE.txt](LICENSE.txt)；Godot 引擎本体按仓库根目录 `LICENSE.txt` 的 MIT 条款。
- `docs/evidence/` 是历代探针的原始日志（约 89 MB），已按 F4 外置到仓库外 `D:\godot-master\agent-evidence\`（可用环境变量 `AGENT_EVIDENCE_DIR` 覆盖）；仓库内只保留 `docs/` 文档与 `docs/reference/`，新证据放外部归档或 Release 附件，不再提交进 git。g101_autoplay / g168_chat_context / g171_provider_settings / g173_chat_model_picker 的默认输出目录同样跟随 `AGENT_EVIDENCE_DIR`（未设置时指向该归档目录），运行探针不会再在仓库里重建 `docs/evidence/`。
- `TTR` 文案走引擎翻译表；模块不需要也不维护独立的 `.po` 目录，双语提示词由 `core/agent_prompt` 提供。
