# G182 本机文件拖入 Agent

## 背景

G181 收口时还留着一个明确缺口：在 Windows 资源管理器里把桌面文件拖到 Godot 编辑器，`EditorNode::_dropped_files()` 只会把文件复制进 FileSystem 当前目录并触发扫描，Agent 输入框收不到。用户要的是“把本机做好的文件、参数数据直接拖给 Agent 看”，不是先在项目里复制一份。

这一轮把 OS 文件投放接到 AgentDock，并暂存到 Agent 可读的 `user://agent/drops/`。

## 实现

### 核心投放路由

`EditorDock` 增加两个虚方法：

```cpp
virtual bool can_accept_os_files(const Vector<String> &p_files) { return false; }
virtual void accept_os_files(const Vector<String> &p_files) {}
```

`EditorDockManager` 暴露只读的 `get_docks()`。`EditorNode::_dropped_files()` 在复制到 FileSystem 之前先按鼠标位置找 dock：

- 只检查可见 dock；
- 鼠标不在 dock 的 `get_global_rect()` 内就跳过；
- `can_accept_os_files()` 返回 true 时，交给该 dock 并直接返回，不再复制、不再扫描。

因此：

- 拖到 FileSystem：行为不变，仍然复制并导入。
- 拖到 Agent：只进 Agent 输入框，不往工程里写文件。

### AgentDock 暂存

Agent 的 `PathSandbox` 只允许 `res://` 和 `user://agent/`，绝对路径会被 `path_denied` 拒绝。所以 `AgentDock::accept_os_files()` 先把文件复制到：

```text
user://agent/drops/<文件名>
```

重名时自动加 `-2`、`-3`。目录用 `DirAccess::copy_dir()` 递归复制。随后生成 payload：

```json
{
  "type": "os_files",
  "os_files": ["user://agent/drops/参数.json"],
  "os_originals": ["C:/Users/.../参数.json"]
}
```

输入框填入：

```text
（拖入数据：本机文件 user://agent/drops/参数.json（来自 C:/Users/.../参数.json））
```

这样 Agent 后续可以用 `fs.read` 读 `user://agent/drops/...`，不需要放开绝对路径权限。

## 验证

构建：

```powershell
cd D:\godot-master\godot-master
uvx --from scons --with zstandard scons platform=windows target=editor accesskit=no d3d12=no module_agenthost_enabled=no module_agent_enabled=yes -j6
```

结果：构建通过，增量 31.5 秒。

G179 新增 3 项：

| 检查 | 结果 |
| --- | --- |
| `os_file_drop_text` | 输入框包含 `本机文件`、`user://agent/drops/g179-os-drop.txt` 和原路径 |
| `os_file_staged` | `user://agent/drops/g179-os-drop.txt` 真实存在 |
| `os_file_not_copied` | 项目根目录没有出现同名文件 |

带 3 张截图时 `G179_CHECKS=34`，`G179_FAILURES=0`，`G179_RESULT=PASS`。

核心矩阵（G182 证据目录）：

```text
MATRIX_SUMMARY passed=5 failed=0 wall=35.6s sum=57.6s jobs=2
```

`G166`、`G168`、`G171`、`G173`、`G179` 全部通过；`tools/check.py` 为 123 tools / 12 capabilities / 169 Python 文件，`checks: OK`。

## 证据

- `docs/evidence/g182/os-file-drop.png`：拖入后输入框显示 `user://agent/drops/g179-os-drop.txt` 和原路径。
- `docs/evidence/g182/artifact-drop-overlay.png`：编辑器内部拖拽投放层。
- `docs/evidence/g182/artifact-drop-filled.png`：内部拖拽填入后的输入框。
- `docs/evidence/g182/artifact-drop.log`：34 项验收日志。
- `docs/evidence/g182/matrix/report.json`：5 个核心 case 的耗时与结果。

## 边界

- 自动验收用 `Window.files_dropped` 信号模拟系统投放，走的是 Windows shell 进编辑器的同一条信号路径；没有用资源管理器做真实鼠标拖拽的自动化，因为那需要窗口坐标和 Explorer 图标定位，稳定性不够。
- 目录会递归复制到 `user://agent/drops/`，大目录没有大小上限；当前限制是“最多 12 个条目进入上下文”，不是复制上限。
- 暂存文件不会自动删除；它们位于 `user://agent/drops/`，不在工程里，也不会被 Git 跟踪。
- 图片/场景等资源只是原样暂存，不会自动导入为 `res://` 资源；Agent 能读文本或按二进制读取，但要在项目里使用仍需走资源导入。
- 仍然不自动发送；拖入只填输入框，用户补充要求后按回车。
