# src/platform/capture/v4l2_source —— V4L2 采集后端（`V4l2Capture`）

> 定位：从 `/dev/videoN` 直接取摄像头/HDMI 采集卡的帧（rk3588 板端主用路径）。
> **只在 `TARGET_PLATFORM=rk3588` 时编进来**（`capture/CMakeLists.txt` 条件分支）。
> 接口契约见 [../../include/README.md](../../include/README.md)；选后端的逻辑见 [../README.md](../README.md) §2。

## 1. 构成

| 文件 | 行数 | 内容 |
| --- | --- | --- |
| `v4l2_capture.h` | ~66 | `V4l2Capture : CaptureInterface` + `V4L2Buffer{start,length,dma_fd}` + 源/目标尺寸字段 + `m_rga`（硬件 2D） |
| `v4l2_capture.cpp` | ~400 | `parse_src_param` / `open`（mmap 多缓冲 + `VIDIOC_EXPBUF`） / `SelectConvertBackend` / `EnsureSws` / `read_frame` / `set_output_size` / `close` |

## 2. `src` 五段契约（**最容易踩的地方**）

`open(src)` 要求 `src` 是 **5 段**冒号分隔字符串，段数不等于 5 直接返回 false：

```text
/dev/video0 : 640 : 480 : NV12 : 30
   seg[0]     seg[1] seg[2] seg[3] seg[4]
   设备路径    宽     高     像素格式   fps
```

- 格式只认 `"NV12"` / `"YUV420P"` 两个字符串（其它返回 false）；
- 宽高/fps 用 `std::stoi` 解析 —— **非数字会抛异常**（配置写错时表现为进程 terminate，
  报错栈能定位到 `parse_src_param`）。

上层不会手写这五段：`ViNode::ResolveSrc()` 把 `dev:/dev/video0` 补成
`/dev/video0:640:480:NV12:<fps>`（宽高取 `vi.width/height` 的默认值、fps 取 `vi.fps`）。

## 3. 数据流

```text
open()   open(/dev/videoN) → S_FMT(YUYV) → S_PARM(fps) → REQBUFS → QUERYBUF + mmap × N
         + VIDIOC_EXPBUF（每块导出一个 dma-buf fd）→ QBUF 全部入队 → STREAMON
         → SelectConvertBackend()（RGA 或 sws，二选一，只此一次）
read_frame()  DQBUF → 拿这块缓冲的 dma-buf fd
         ├─ RGA：一条 blit(YUYV 640x480 → NV12 1920x1080)，源/目标都是 dma-buf，CPU 不碰像素
         └─ 回落：sws_scale（YUYV → NV12 + 缩放）
         → 写进调用方的 FrameBuffer → QBUF 还回驱动
close()  delete RGA 实例 → close(dma_fd) → munmap → close(设备 fd)
```

- **多缓冲是 mmap 出来的**：`m_buffers` 存每块的 `start/length/dma_fd`，DQBUF 拿索引 → 还回时按索引 QBUF。
- **`set_output_size(w,h)` 必须在 `open()` 前调用**：目标尺寸参与 sws / RGA 的缩放配置
  （NV12 要求宽高为偶数）。
- **后端一行日志**：`[V4l2Capture] YUYV 640x480 → NV12 1920x1080 色转+缩放后端: rga`（或 `sws(cpu)`），
  `convert_backend()` 可查。

## 4. 实现要点

1. **`src` 契约只有 5 段**：想加参数（如 buffer 数量）必须同时改 `parse_src_param` 与
   `ResolveSrc()` 的拼接，**两边是对偶的**。
2. **`set_capture_callback()` 是空实现**：本后端走拉模式（`read_frame` 同步取帧）。
3. **`m_sws_ctx` 只在走 CPU 回退时才建**（RGA 可用时压根不建，省几 MB 内部表），
   `close()` 里释放；析构函数会调 `close()`，所以"忘记 close"不会漏 fd，
   但**重复 close 必须有幂等保护**（`m_opened` 标志）。
4. 设备不支持 YUYV 时 `S_FMT` 会静默回落到驱动支持的格式 —— `open()` 之后
   **不应假设实际格式等于请求格式**（当前实现未回读校验，属于已知薄弱点）。
5. **RGA 后端的三条判据**（`SelectConvertBackend()`）：`CreateRga().ready()` /
   每块缓冲 `VIDIOC_EXPBUF` 成功 / 源宽高为偶数。任一不成立就走 `sws_scale`。
   `blit` 失败**一次**就打告警并永久回落（接口约定 `ready()` 只查一次，别每帧刷日志）。
6. **EXPBUF 的 fd 是 dup 出来的**：归本对象所有，`close()` 必须自己 `close()`；
   顺序是先拆 RGA 再关 fd 再 `munmap`（反了会掩盖泄漏）。

## 5. 已知限制

1. 仅 rk3588 编译；x86 上 `CreateCapture(CAPTURE_V4L2)` 返回 `nullptr`。
2. 源格式固定 `S_FMT(YUYV)`，不支持 MJPEG；`src` 里的 `NV12`/`YUV420P` 只决定**元数据**
   （真实写入布局恒为 NV12 —— 见 P0-14 的视图重绑注释）。
3. 没有超时与断线重连：采集卡掉线时 `DQBUF` 行为依赖驱动，节点层没有恢复逻辑。
4. 没有多平面（V4L2 `_MPLANE`）支持，只有单平面设备。
5. 未做 `VIDIOC_S_PARM` 帧率兜底：`S_PARM` 失败只 `perror`，**不保证设备真的按这个帧率出帧**。
6. **RGA 路径的真机端到端待补**（2026-12-07）：RGA 吃 MPP DRM 缓冲已多轮验证，
   吃 **vb2（V4L2 导出的）dma-buf** 这一条还差一次摄像头空出来时的 30 s 冒烟
   （看 `色转+缩放后端: rga` + `vi0` 耗时是否从 8~9 ms 降到 1~2 ms）。
