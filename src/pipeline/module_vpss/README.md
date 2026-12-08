# src/pipeline/module_vpss —— 图像处理节点（`VpssNode`）

> 定位：流水线**中间**的可选节点，做**电子变倍**（RGA `blit`）+ 格式转换 / 叠加（委托
> `pre::ImagePreprocessor`）。名字沿用 rk3588 的硬件单元（VPSS = 视频处理子系统）：
> 本机 RK3588 **没有独立 VPSS 硬件块**，相机 ISP 之后就是 VDPU/RGA 的封装，
> 所以这里的"变倍"直接用 RGA3 的 `blit()` 实现（2026-12-08）。
> 预处理能力与坑见 [../../common/preprocess/README.md](../../common/preprocess/README.md)；
> 硬件 2D 抽象见 [../../platform/rga/README.md](../../platform/rga/README.md)。

## 1. 构成

| 文件 | 行数 | 内容 |
| --- | --- | --- |
| `module_vpss.h` | 203 | `VpssNode` 声明 + 槽位/格式/对齐/变倍参数 + 输出帧环 + 热更"期望值"（`hot_set_zoom` / `hot_apply_patch`）+ 五个"只告警一次"开关 |
| `module_vpss.cpp` | 946 | `set_data()` 解析、`open_zoom()` / `open_preprocessor()` / `reconcile_zoom()`、`run()`、`get_src_frame()` / `next_out_frame()` / `release_out_frames()` / `ZoomRoi()` / `process_frame()` |

## 2. 数据流（与其他节点最大的区别）

```text
上游写好的 "nv12" 槽位（src_slot）
   │  本节点**不 new 块**、不额外申请块
   ▼
next_out_frame(block, src)  →  从**节点自持的 12 帧环**里取一帧（首次按 src 尺寸分配）
   │                          并以 FrameRef（借用视图）挂到块的 out_slot（默认 "vpss_out"）
   ▼
process_frame(src, dst)     →  一条 RGA blit：src 的 ROI → dst 整幅（裁 + 放大 + 色转）
   ▼
push_input_pipe(block)      →  同一个块继续往下走
```

- 下游取法：`block->_memMeta->frame("vpss_out")`（**不要**用 `data<FrameBuffer*>()`，
  借用视图会走"类型不符"分支、每帧刷一行 stderr；`MemMeta::frame()` 两种挂法都认）。
- `PushNode` 侧：`push.src_slot` 配成 `"vpss_out"` 才编码变倍后的画面；默认 `"nv12"`
  仍是全幅（老配置零变化）。配错时 push 会回退 `nv12` 并告警一次，不会黑屏。

### 2.1 输出帧为什么是"节点自持的环"而不是"每块一份"

| 方案 | 正确性 | 内存 |
| --- | --- | --- |
| 每块一份（2026-11 起的老实现） | 最稳：多块同时在飞也不会互踩 | **池 64 块 × 2.97 MiB ≈ 190 MiB 常驻**（`MemMeta` 的槽位随块存活，`FreeMem()` 才还） |
| 节点自持 12 帧环（2026-12-08 起） | 环深 ≥ 单链路在飞帧数即可（实测在飞 3~5 帧，默认 12 有 2 倍余量） | **12 × 2.97 ≈ 35 MiB**，且只在本节点真处理时才分配 |
| 单帧共享（1 帧环） | ❌ 下一帧会覆盖还没被下游取走的数据 | 2.97 MiB |

- 环深由 `out_frames` 配（2~32，默认 12）。压到溢出时的表现是"下游偶尔看到一帧更新的
  画面"，**不是崩溃**；要更保险就调大（内存线性增长）。
- ★ 注意 RSS 上看不出这块内存：MPP DRM 缓冲是 `mmap` + DMA，CPU 从不落笔，
  页不会被算进 `VmRSS`（实测开/关变倍都一样 ≈43 MB）。
- 槽位是**所有权**（`MemMeta::clear()` 会 `delete` 槽位里的对象），所以节点自持的帧
  只能以 `FrameRef`（借用视图，`slot_free<FrameRef*>` 只删包装体）挂进槽位，
  否则退出时 `clear()` 与 `release_out_frames()` 会**双重 delete**。


## 3. 配置

```json
"vpss": {
  "enable": true,            // false = 纯透传（**默认**，接进链路不影响现有行为）
  "src_slot": "nv12",        // 上游源帧槽位
  "out_slot": "vpss_out",    // 输出帧槽位（push.src_slot 要指过来）
  "dst_fmt": "",             // nv12|yuv420p|yuv422|bgr888；空 = 不转码
  "align": 16,               // 输出 stride 对齐
  "zoom": {                  // ★ 电子变倍（2026-12-08）
    "ratio": 2.0,            //   1.0~7.0；1.0 = 关闭。8× 实测被 RGA 驱动拒单
    "cx": 0.5,               //   取景中心（归一化 0~1，0.5 = 正中）
    "cy": 0.5
  },
  "out_frames": 12,          // 输出帧环深度（2~32）
  "preprocess": { ... }      // 直接转交 pre::PreprocessConfig（字体/画框/文本）
}
```

`enable=false` 时是**纯透传**：不建输出帧、不做任何处理、零开销 —— 这是默认值，
所以"把 vpss 接进链路"本身不会改变现有行为。

### 3.1 开电子变倍三步

1. 本段 `enable=true` + `zoom.ratio` 设 1.0~7.0（>4 会告警画质，见下）；
2. `push.src_slot` 改成 `"vpss_out"`（否则推流仍编码全幅 `nv12`）；
3. 其它一律不动：**输出尺寸恒等于源尺寸**（1920×1080 进去、1920×1080 出来），
   `push` / `record` / `osd` 的宽高配置一行都不用改。

### 3.2 倍率上限为什么是 7×

RGA 探针实测（真实 MPP DRM dma-buf，N=20）：

| 倍率 | ROI | 耗时 avg/min | 备注 |
| --- | --- | --- | --- |
| 1.0× | 1920×1080 | 1.21 / 1.10 ms | 像素 0/4 失配（纯搬移） |
| 2.0× | 960×540 | **1.69 / 1.64 ms** | 推荐档 |
| 4.0× | 480×270 | 1.72 / 1.68 ms | 画质建议上限 |
| 7.0× | 274×154 | 1.74 / 1.70 ms | 实测可用极限 |
| 8.0× | 240×134 | **`IM_STATUS_FAILED`** | 驱动拒单（不是参数错） |

结论：**缩放本身几乎免费**（same-size blit 1.24 ms vs 2× 1.69 ms，差 0.45 ms），
成本主要是往 1080p 目标写满一遍。所以"变倍"不是性能问题，是**画质**问题：
>4× 只告警不拒绝（1080p 下 ROI 已不足 480×270，动态场景只是把插值噪点放大）。

## 4. 实现要点

1. **变倍不需要新原语**：`plat::RgaInterface::blit(src, srect, dst, drect)` 在
   `srect.w/h ≠ drect.w/h` 时就是缩放，一条 improcess 同时完成 裁 + 放 + 色转，
   CPU 完全不碰像素。接口的"只有两个原语"纪律（`rga_interface.h`）因此没破。
2. **ROI 三条硬约束封在 `ZoomRoi()`**（纯函数，可单测）：x/y/w/h 全偶数（4:2:0）、
   矩形落在帧内、至少 2×2。`Precheck` 会挡越界/奇数，挡了就是整帧 `IM_STATUS_FAILED`。
3. **`need_process_` 必须算上变倍**（`open_preprocessor()` 里），且 `run()` 的透传判据
   是 `(!pre_opened_ && !zoom_enabled_)` —— 只看 `pre_opened_` 会把"只配了变倍"
   全判成透传（预处理门面本来就不开），表现为"日志说变倍已就绪、画面没变"。
4. **降级不拖死链路**：RGA 后端不可用（非 rk3588 / `BUILD_RGA=OFF`）→ `open_zoom()`
   把 `zoom_enabled_` 拉回 false 并告警一次，节点退回原有行为；单帧 `blit` 失败 →
   丢该帧 + 告警一次（不把坏数据推给编码器，花屏比丢帧更难查）。
5. **告警只打一次**：`warned_no_src_` / `warned_no_dst_` / `warned_proc_fail_` /
   `warned_zoom_rga_fail_` / `warned_overlay_fail_` 都是一帧一条就会打爆串口的场景。
6. **失败分支归还块**：`run()` 任何出口都 `m_queue.release(block)`。

## 5. 运行期热更（通信指令 `zoom.ratio`，2026-12-09）

总线命令 `zoom.ratio`（`0x0120`，int 100…700 = 1.00×…7.00×）落到本节点的
`hot_apply_patch({"zoom":{"ratio":2.5}})` ≡ `hot_set_zoom(2.5, cx, cy)`，**不重建节点、
不改分辨率**（输出仍是整幅），所以 push / record / osd 的配置一行都不用动。

**为什么 hot_* 只写"期望值"**：

```
hot 线程（媒体主循环）          run 线程（流水线）
  hot_set_zoom()                  for (;;) {
    ├ 校验（范围 / enable / 后端）   if (zoom_pending_.exchange(false))
    ├ zoom_want_* = 新值（带锁）          reconcile_zoom();   ← 能力位只在这里改
    └ zoom_pending_ = true            block = getBlock(100); … }
```

`zoom_enabled_` / `need_process_` / `rga_` 是 **run 线程判分支用的能力位**：跨线程改它们
会出现"hot 线程刚置 need_process_=true，run 线程正读到旧的 zoom_enabled_"这种半状态，
表现是"偶尔一帧不变倍"，最难查。所以：

- `hot_*`：校验 + 写期望值 + 置 pending，**不碰**任何能力位；
- `reconcile_zoom()`（只在 run 线程）：ratio>1 且没开 → `open_zoom()` 建 RGA；
  ratio≤1 → 关变倍；然后 `recompute_need_process()` 重算（这个表达式只此一份）。

**诚实拒单**（三条，回执里是节点原话）：

| 情形 | 返回 | err 指向 |
| --- | --- | --- |
| `vpss.enable=false`（配置纯透传） | false | 先把 `config/node.json` 的 `vpss.enable` 设成 true（不支持运行期改） |
| ratio ∉ [1.0, 7.0] | false | 8× 会被 RGA 驱动拒单 |
| RGA 后端已确认不可用（`hot_zoom_backend()=="unavailable"`） | false | 详见日志的"电子变倍不可用"一行 |

**ratio 回到 1.0 的行为（2026-12-09 修过，别再当 bug 报）**：节点切回**透传**，但
`out_slot` 仍然**每帧**挂着本帧 —— 内容 = 源帧本身，以 `FrameRef` 借用方式挂
（零拷贝、零额外内存）。所以 `push.src_slot="vpss_out"` 的链路**一行都不用改**：
倍率降到 1.00× 就是"全幅实时画面"，升上去又变倍。只想转码/叠加、不放大，配 `dst_fmt`。

> **发布纪律（BUG_CASES §2.58 / B58）**：`VpssNode` 一旦开始发布 `out_slot`，就必须**每帧**
> 都挂（处理过挂输出帧环里的帧，没处理挂源帧本身）。**"这帧不挂"不等于"下游取不到"**：
> 槽位挂在池化块上，`MemBlock::reset()` 不回收槽位，下游取到的会是**这块上一轮挂的旧帧**
> ——画面卡在最后一帧，而下游一行告警都不打（它确实取到了帧）。
> 实现位置：`run()` 透传分支的 `mount_src_as_output(block)`，T15 §4d/4e 有源码守卫。

**命令不落盘**：重启后回到 `config/node.json` 的 `vpss.zoom.ratio`（要持久化得改
`NodeConfigManager` 那条路，属另一个任务）。

## 6. 已知限制

1. **`dst_fmt` 的 CPU 转码仍是占位**：`FrameConverter` 未实现项返回 `ERR_NOT_IMPL`
   （`common/preprocess/README.md` §1）。变倍路径不受影响（走 RGA，不走 `pre_`）；
   非变倍路径保持原占位语义（直接放过）。配了叠加项时变倍后调 `pre_.overlay_only()`，
   失败只告警、**不丢帧**（变倍结果本身有效）。
2. **变倍输出恒定 NV12**：RGA3 在本板不能写 YUV420P 目标（三平面只能跑 RGA2E core4，
   dma-buf 映射失败，见 `rga_interface.h` 枚举注释），编码/录制/OSD 也都按 NV12 走。
3. **不支持子码流**：一路输入只有一路输出，多分辨率需求要拆成两条链路（M2-3 待做）。
4. 一个实例只在一个线程里用（`pre::ImagePreprocessor` 非线程安全），多路要每个节点各一份。
5. `ZoomRoi()` 有单测（T13），但**变倍的像素级正确性只在真机验证**：`2×` 假设 PSNR
   **24.0 dB** vs 未变倍 **11.6 dB** / `3×` **13.9 dB**（同一场景连拍两帧）——
   RGA 的 bilinear 与 ffmpeg 的 `flags=bilinear` 不完全同算法，24 dB 已是"同一内容"的合理量级。
6. 相机端 1/30 s 曝光造成的运动模糊与变倍无关，放大后只会更明显（见 TESTLOG §5.87）。
