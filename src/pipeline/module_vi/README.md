# src/pipeline/module_vi —— 采集源节点（`ViNode`）

> 定位：流水线的**源头**。从采集后端拿一帧 → 写进池块 → 推给下游。
> 它只管"取帧"，不编码、不缩放（缩放交给采集后端的 `set_output_size()`，编码交给 PushNode）。
> 采集后端抽象见 [../../platform/capture/README.md](../../platform/capture/README.md)。

## 1. 构成

| 文件 | 行数 | 内容 |
| --- | --- | --- |
| `module_vi.h` | 60 | `ViNode` 声明（线程 / 队列 / 配置 / 采集指针） |
| `module_vi.cpp` | ~300 | `ResolveSrc()`（源前缀 → 后端 + 参数）+ 生命周期 + `run()` 采集循环 |

## 2. 功能

1. **`set_data()`** 解析 `{"vi": {...}}`：
   - `width` / `height`：输出分辨率（必须是偶数，非法值回退 1920×1080 并打日志）；
   - `fps`：目标帧率（≤0 回退 30）；
   - `src`：采集源，由 `ResolveSrc()` 按前缀分派。
2. **`ResolveSrc()` 的前缀约定**（映射就在这里，别处没有）：

   | `src` 前缀 | 后端 | 备注 |
   | --- | --- | --- |
   | `dev:` | `V4l2Capture` | 转成 V4L2 契约 `设备:宽:高:格式:fps` 五段；**仅 rk3588 编译** |
   | `file:` / `rtsp://` / `udp://` / `http://` … | `FfmpegCapture` | 全平台 |
   | 无前缀 | `V4l2Capture`（历史行为） | 默认 `dev:/dev/video0` 语义 |

3. **`run()` 采集循环**：`m_queue.getBlock()`（OWNER 队列，块来自全局池）→
   `capture->read_frame()` 把画面写进块的 `"nv12"` 槽位 → `push_input_pipe(block)`；
   按 `out_fps_` 节流（`sleep` 到下一帧的时间点），避免上游以 60fps 猛灌 30fps 的下游。

## 3. 实现要点

1. **必须先 `set_data()` 再 `start()`**：`start()` 里才按 `src` 建采集对象并 `open()`；
   配置没进来就启动等于用硬编码默认值跑（`/dev/video0:640:480:NV12:30`）。
2. **`read_frame()` 失败的分支也要归还块**：失败常见于"配置 fps 高于采集端能力"或流结束，
   此时块必须 `release()` 回池，否则池很快被吃空（历史 P0-3）。
3. **输出尺寸与采集尺寸解耦**：`set_output_size(out_width_, out_height_)` 交给后端做缩放，
   `ViNode` 自己不做像素运算。
4. **`vi.src` 缺省不写**时保持 `dev:` 行为 —— 这样 v0 的 `push.json`（合成的 `vi` 段没有 `src`）
   跑起来与改造前完全一致。

## 4. 配置示例

```json
{ "type": "vi", "name": "vi",
  "src": "dev:/dev/video0",     // 或 "file:/data/test1.mp4" / "rtsp://192.168.1.10/live"
  "width": 1280, "height": 720, "fps": 25 }
```

> `src` 后缀参数（V4L2 的格式/fps）由 `ResolveSrc()` 补齐，配置里不用写全五段。

## 5. 已知限制

1. 只有一路输出：**没有子码流**（第二路小分辨率要等 M2-3，需要 ViNode + VpssNode 配合）。
2. 采集端与配置帧率不一致时**不做丢帧/补帧**，只按 `fps` 节流循环 —— 上游更快就是白等。
3. `set_capture_callback` 在本节点用不到（走同步 `read_frame()` 拉模式）。
4. V4L2 后端只在 `TARGET_PLATFORM=rk3588` 时编进来；x86 上写 `dev:` 会拿到空指针。
