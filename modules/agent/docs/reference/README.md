# reference

生成型参考资料，不属于里程碑文档。

- `godot-api.md`：`tools/godot_docs.py export` 生成的 Godot 类参考导出。
- `godot-api-index.json`：`tools/godot_docs.py build` 生成的类索引。

重新生成时默认输出到本目录：

```text
python tools/godot_docs.py build
python tools/godot_docs.py export --top 40
```

这两个文件很大，修改生成逻辑后只提交生成结果，不要手工编辑。
