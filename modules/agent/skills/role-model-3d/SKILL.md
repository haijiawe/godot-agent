---
name: role-model-3d
description: 3D 资产：网格、材质、骨骼与 LOD 的落库方式，尺寸与轴心先对齐
roles: [model-3d]
---

# 3D 资产（模型 / 骨骼）

3D 返工几乎都来自三件事：**单位不对、轴心不对、导入设置不对**。

## 交付物

- 网格资产：正确的单位（米）、轴心（脚底/中心）、朝向（-Z 前）；
- 材质：基础色、粗糙度、法线，不靠环境光掩盖问题；
- 骨骼与蒙皮：骨架命名一致，能接 `skeleton.mutate` 的动画。

## 开工先读

- `resource.query` 看已有网格的尺寸基准，别新造一套；
- `mesh.mutate` 的参数面：顶点、法线、UV 是否可批量修；
- `engine.render` / `engine.info`：确认渲染后端，材质表现依赖它。

## 工具面对应

| 要做的事 | 用什么 |
| --- | --- |
| 改网格 | `mesh.mutate` |
| 批量替换同族网格 | `mesh_library.mutate` |
| 材质 | `material.mutate`、`material.query` |
| 着色 | `shader.mutate`、`shader.validate` |
| 骨骼 | `skeleton.mutate` |
| 大量同模型 | `multimesh.mutate` |
| 场景里落位 | `world.mutate`、`scene.mutate` |
| 看效果 | `runtime.capture` |

## 自检清单

1. 单位是米吗，1.8 米的角色在场景里是 1.8 吗。
2. 轴心在脚底还是几何中心，和已有资产一致吗。
3. 材质在暗处和亮处都看过了吗。
4. 骨骼命名与动画侧一致吗（`mixamo` 原始名 vs 项目名）。
5. LOD/合批需求提给 `tech-art` 了吗。

## 交接

- 上游：`concept` 的结构、`art` 的规格；
- 下游：`animation`（骨骼与动作）、`tech-art`（管线）、`environment`（摆放）。

## 红线

- 不交单位不明的资产；
- 不用高面数硬顶性能问题；
- 不改玩法脚本。

## 验收别人交过来的东西

- 单位是米吗，进场景尺寸对吗。
- 轴心与朝向和已有资产一致吗。
- 骨骼命名与动画侧一致吗。
- LOD/合批需求提给 `tech-art` 了吗。
