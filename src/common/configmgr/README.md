# src/common/configmgr —— 配置模型与加载器（`common_api`）

> 职责：`config/node.json`（v1）→ 解析 → 校验 → 展开引用 → 合并 `global` 默认值 → 产出一份
> **不可变快照**，供 `PipelineBuilder` / `main` 读取。
> **不做**：造节点、连线、分配内存（那些在 `pipeline_api`）；**不做**跨节点拓扑校验（R1–R5 在 builder）。
> 字段语义真源 = `node_config.h`；校验行为见 `scripts/tests/run_t2_node_config.sh`（53 项断言）。

## 1. 构成

| 文件 | 行数量级 | 内容 |
| --- | --- | --- |
| `node_config.h` | 86 | **纯数据模型**：`ImgSpec` / `NodeDesc` / `PipelineDesc` / `MediaDesc` / `LogDesc` / `PoolDesc` / `GlobalDesc`。无解析、无校验、无 json 依赖 |
| `node_config_manager.h` | 81 | `NodeConfigManager` 单例接口（`load` / `load_with_fallback` / `global()` / `pipelines()` / `find()` / `last_error()` / `source_path()` / `is_v0()`） |
| `node_config_manager.cpp` | 1050 | 全部实现：文档判定（v1 / v0）、逐字段解析与校验、默认值合并、快照发布 |

**`Snapshot` 定义在 `.cpp` 里**（`struct NodeConfigManager::Snapshot`）——目的是不让 `nlohmann::json`
出现在公开头文件中，任何 include `node_config_manager.h` 的编译单元都不需要拖 25k 行的 `json.hpp`。

## 2. 实现要点

1. **发布 / 读取分离**：内部 `std::mutex mtx_` + `std::shared_ptr<const Snapshot> snap_`。
   `load*()` 是写路径（只在启动阶段调一次）；`global()` / `pipelines()` 是读路径，返回快照内的
   容器引用，**调用方在快照被下一次 load 覆盖前都可以安全持有**。当前没有热重载，所以引用生命周期
   就是整个进程。
2. **失败即拒绝整份配置**：任一字段不合法 → 整体失败，`last_error()` 给**带字段路径**的原因，
   例如 `pipelines[1].nodes[2].type: 缺失或为空`。不做"跳过坏字段继续跑"——半份配置比不启动更难查。
3. **两代 schema 共存**：
   - v1 = `node.json`，多链路 + `global`；
   - v0 = `push.json`，单链路，由适配器**合成**一条 `PipelineDesc`，行为与拆分进程前的
     `main_node.cpp` 完全一致；
   - `load_with_fallback()`：先试 v1 候选路径，都没有再退 v0；`is_v0()` 告诉调用方走的是哪条。
     显式传 `explicit_path` 时只用该路径，**不回退**（避免"传错路径还悄悄跑起来"）。
4. **节点配置的转发方式**：每个节点把属于自己的那一段重新包成 `{"<type>": {...}}` 的字符串
   存在 `NodeDesc::config_json` 里，`NodeDesc::path` 存 `pipelines[0].nodes[2]` 供报错定位。
   这样 builder 只管"把字符串喂给 `set_data()`"，节点自己解析自己的段。

## 3. 配置长什么样

最小可用形态（完整示例见 `config/node.json`）：

```json
{
  "version": 1,
  "global": {
    "pool":  { "blocks": 50, "queue_depth": 20,
               "images": [ { "name": "nv12", "width": 1920, "height": 1080, "fmt": "nv12" } ] },
    "media": { "rtsp": { "port": 8550, "app": "live" } }
  },
  "pipelines": [
    { "name": "ch0", "channel": 0, "enable": true,
      "nodes": [ { "type": "vi", "src": "dev:/dev/video0" },
                 { "type": "push", "codec": "h265" },
                 { "type": "print" } ] }
  ]
}
```

## 4. 边界（别在这里做）

- **拓扑合法性**：`vi` 是否在首位、`print` 是否在末位、节点数是否 ≥2 → `PipelineBuilder::check_order()`。
- **节点 type 是否存在** → `NodeFactory::create()`（未知 type 返回 `nullptr`）。
- **热更**：本类是"启动时读一次"。运行期改参数走各节点自己的 `hot_apply_patch()`
  （`media_command_bridge` 按 `media.json` 的 `node` 分流到 `OsdNode` / `VpssNode` / `RecordNode`），
  **不经过** `NodeConfigManager`。

## 5. 已知限制

1. 没有文件监视 / 自动重载：改 `node.json` 必须重启进程。
2. `global.pool.quota_per_channel` 解析了但**未生效**（T10a 才接线）。
3. 错误信息是"第一个错误"，不是全部错误的汇总列表。
