# src/pipeline/module_vpss —— 图像处理节点（`VpssNode`）

> 定位：流水线**中间**的可选节点，做格式转换 + 叠加（委托 `pre::ImagePreprocessor`）。
> 名字沿用 rk3588 的硬件单元（VPSS = 视频处理子系统），但实现是**软件**的
> （`common/preprocess`），不直接调 RGA。
> 预处理能力与坑见 [../../common/preprocess/README.md](../../common/preprocess/README.md)。

## 1. 构成

| 文件 | 行数 | 内容 |
| --- | --- | --- |
| `module_vpss.h` | 104 | `VpssNode` 声明 + 槽位/格式/对齐等运行期字段 + 三个"只告警一次"开关 |
| `module_vpss.cpp` | 431 | `set_data()` 解析、`open_preprocessor()`、`run()`、`get_src_frame()` / `ensure_dst_frame()` / `process_frame()` |

## 2. 数据流（与其他节点最大的区别）

```text
上游写好的 "nv12" 槽位（src_slot）
   │  本节点**不 new 块**、不额外申请块
   ▼
ensure_dst_frame(block, src)  →  每块一份输出帧，挂在 out_slot（默认 "vpss_out"）
   │                             首次遇到该块时按 src 尺寸 + dst_fmt 分配，之后复用
   ▼
pre_.process(src, dst)        →  转码 / 叠加
   ▼
push_input_pipe(block)        →  同一个块继续往下走
```

- 下游取法：`block->_memMeta->data<FrameBuffer *>("vpss_out")`；
  想直接喂现有 `PushNode`（它写死读 `"nv12"`），把 `out_slot` 配成 `"nv12"` 即可。
- **输出帧每块一份**：多块同时在飞时不会互相踩内存（`ensure_dst_frame` 的职责）。

## 3. 配置

```json
"vpss": {
  "enable": true,            // false = 纯透传（**默认**，接进链路不影响现有行为）
  "src_slot": "nv12",        // 上游源帧槽位
  "out_slot": "vpss_out",    // 输出帧槽位
  "dst_fmt": "yuv420p",      // nv12|yuv420p|yuv422|bgr888；空 = 不转码，只叠加
  "align": 16,               // 输出 stride 对齐
  "preprocess": { ... }      // 直接转交 pre::PreprocessConfig（字体/画框/文本）
}
```

`enable=false` 时是**纯透传**：不建输出帧、不做任何处理、零开销 —— 这是默认值，
所以"把 vpss 接进链路"本身不会改变现有行为。

## 4. 实现要点

1. **降级不拖死链路**：`open_preprocessor()` 失败（字体文件缺失、格式不支持等）只降级为透传
   并告警，**不影响上下游**。联调期最怕一个节点把整条链拖停。
2. **`need_process_` 短路**：既没配转码也没配叠加项时不做多余拷贝。
3. **告警只打一次**：`warned_no_src_` / `warned_no_dst_` / `warned_proc_fail_` 都是
   一帧一条日志就会把串口/日志打爆的典型场景。
4. **失败分支归还块**：`run()` 任何出口都 `m_queue.release(block)`。

## 5. 已知限制

1. 只做**软件**转换，没有走 RGA；1080p 全帧转码是 CPU 开销（要硬件加速请用 `module_osd` 的 RGA 路径）。
2. `dst_fmt` 的 7 个转换对里，`FrameConverter` 仍有未实现项（返回 `ERR_NOT_IMPL`），
   详见 `common/preprocess/README.md` §1；实测能跑的是 NV12 ↔ YUV420P 等已实现方向。
3. **不支持子码流**：一路输入只有一路输出，多分辨率需求要拆成两条链路（M2-3 待做）。
4. 一个实例只在一个线程里用（`pre::ImagePreprocessor` 非线程安全），多路要每个节点各一份。
