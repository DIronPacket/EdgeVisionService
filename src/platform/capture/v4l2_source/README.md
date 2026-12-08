# src/platform/capture/v4l2_source —— V4L2 采集后端（`V4l2Capture`）

> 定位：从 `/dev/videoN` 直接取摄像头/HDMI 采集卡的帧（rk3588 板端主用路径）。
> **只在 `TARGET_PLATFORM=rk3588` 时编进来**（`capture/CMakeLists.txt` 条件分支）。
> 接口契约见 [../../include/README.md](../../include/README.md)；选后端的逻辑见 [../README.md](../README.md) §2。

## 1. 构成

| 文件 | 行数 | 内容 |
| --- | --- | --- |
| `v4l2_capture.h` | ~100 | `V4l2Capture : CaptureInterface` + `V4L2Buffer{start,length,dma_fd}` + 源/目标尺寸字段 + `m_rga`（硬件 2D）+ MJPG 软解成员（`m_jdec/m_jframe/m_jpkt/m_sws_jpeg/m_last_jpeg`） |
| `v4l2_capture.cpp` | ~660 | `parse_src_param` / `open`（mmap 多缓冲 + `VIDIOC_EXPBUF` + S_FMT 回读校验） / `SelectConvertBackend` / `EnsureSws` / **MJPG 软解（`EnsureMjpegDecoder` / `DecodeMjpegFrame` / `ConvertYuv420ToNv12`）** / `read_frame` / `set_output_size` / `close` |

## 2. `src` 五段契约（**最容易踩的地方**）

`open(src)` 要求 `src` 是 **5 段**冒号分隔字符串，段数不等于 5 直接返回 false：

```text
/dev/video0 : 640 : 480 : NV12 : 30
   seg[0]     seg[1] seg[2] seg[3] seg[4]
   设备路径    宽     高     像素格式   fps
```

- 格式段认 3 个值：
  - `NV12` / `YUV420P`：**元数据**用（真实写入布局恒为 NV12，见 P0-14 的视图重绑注释）；
    设备的像素格式仍是下面两种之一。
  - `MJPG`（也接受 `MJPEG`）：要求设备输出 **JPEG 压缩帧**，由 libavcodec 软解成 NV12。
    这是拿到**真 1080p30** 的唯一途径（见 §3.1）。
- 宽高/fps 用 `std::stoi` 解析 —— **非数字会抛异常**（配置写错时表现为进程 terminate，
  报错栈能定位到 `parse_src_param`）。

上层不会手写这五段：`ViNode::ResolveSrc()` 把 `dev:/dev/video0` 补成
`/dev/video0:640:480:NV12:<fps>`（宽高取 `vi.width/height` 的默认值、fps 取 `vi.fps`）。
★ 想要真 1080p 必须**写全五段**并选 `MJPG`，例如 `dev:/dev/video0:1920:1080:MJPG:30`。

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

### 3.1 MJPG 源（2026-12-08 加：真 1080p30）

```text
open()   S_FMT(MJPEG)  → **回读校验**（驱动换格式/尺寸就判死）→ S_PARM → REQBUFS → QUERYBUF + mmap
         → STREAMON → EnsureMjpegDecoder()（avcodec_find_decoder(MJPEG)，thread_count=2）
read_frame()  DQBUF → 用 buf.bytesused 取这一帧的 JPEG 长度
         ├─ 与上一帧逐字节相同（相机弱光下重复帧凑帧率，实测 16%）→ QBUF 后丢弃，返回 false
         └─ avcodec_send_packet/receive_frame → 平面 YUV420
              ├─ 源尺寸 == 目标尺寸：ConvertYuv420ToNv12()（Y 走 full→limited LUT + UV 交织，2.35 ms）
              └─ 需要缩放：sws_scale（本机 libswscale **无 NEON**，1080p 要 14 ms，尽量别走这条）
close()  FreeMjpegDecoder()（sws_jpeg / AVFrame / AVPacket / AVCodecContext）→ 再关 dma-buf / 设备 fd
```

为什么必须走 MJPG（该机 = UVC「1080P USB Camera」实测）：

| 格式 | 1080p | 640x480 |
| --- | --- | --- |
| `YUYV` | **5 fps**（USB2：1920*1080*2B*30 ≈ 124 MB/s 带不动） | 30 fps |
| `NV12` | 5 fps | 30 fps |
| `MJPG` | **30 fps**（压缩后 ~4.5 MB/s） | 30 fps |

只写 `dev:/dev/video0` 会拿到 `YUYV 640x480` 再由 RGA 放大 3 倍（横向 3×、纵向 2.25×，
4:3→16:9 画幅都变）—— 画面糊、运动时就是用户报的「残影」。见 BUG_CASES §2.54 / TESTLOG §5.87。

实测开销（1080p，单路）：解码 7.0 ms + 手写转换 1.2 ms ≈ **8.1 ms/帧**（含 ioctl），
总链路 15.2 ms/帧，出帧率 = 相机真实唯一帧率（≈25 fps，重复帧已丢）。
**软解是 CPU 活**：3 路都上 MJPG 1080p 约 24 ms 解码，再加 3 路编码 ~21 ms 就有超 33 ms 预算的风险。

## 4. 实现要点

1. **`src` 契约只有 5 段**：想加参数（如 buffer 数量）必须同时改 `parse_src_param` 与
   `ResolveSrc()` 的拼接，**两边是对偶的**。
2. **`set_capture_callback()` 是空实现**：本后端走拉模式（`read_frame` 同步取帧）。
3. **`m_sws_ctx` 只在走 CPU 回退时才建**（RGA 可用时压根不建，省几 MB 内部表），
   `close()` 里释放；析构函数会调 `close()`，所以"忘记 close"不会漏 fd，
   但**重复 close 必须有幂等保护**（`m_opened` 标志）。
4. 设备不支持请求的格式时 `S_FMT` 本来会静默回落到驱动支持的格式 —— 2026-12-08 起
   **回读校验**（`fmt.fmt.pix.pixelformat` / `width` / `height` 与请求不符就判死并打印实际值），
   避免「配置写 MJPG、实际给 YUYV」这类最难查的静默降级。
5. **RGA 后端的三条判据**（`SelectConvertBackend()`）：`CreateRga().ready()` /
   每块缓冲 `VIDIOC_EXPBUF` 成功 / 源宽高为偶数。任一不成立就走 `sws_scale`。
   `blit` 失败**一次**就打告警并永久回落（接口约定 `ready()` 只查一次，别每帧刷日志）。
6. **EXPBUF 的 fd 是 dup 出来的**：归本对象所有，`close()` 必须自己 `close()`；
   顺序是先拆 RGA 再关 fd 再 `munmap`（反了会掩盖泄漏）。

## 5. 已知限制

1. 仅 rk3588 编译；x86 上 `CreateCapture(CAPTURE_V4L2)` 返回 `nullptr`。
2. 源格式两种：`YUYV`（默认，未压缩 + RGA 零拷贝转 NV12）和 `MJPG`（压缩帧 + **libavcodec 软解**）。
   `src` 里的 `NV12`/`YUV420P` 只决定**元数据**（真实写入布局恒为 NV12 —— 见 P0-14 的视图重绑注释）。
   MPP 的 jpeg 硬解在本机**不可用**（`mpp_init(MJPEG)` 返回 0 但 `decode_get_frame` 取不到帧），
   所以 MJPG 只能软解 —— 30 fps 单路约 10% 单核，多路要算清余量。
3. 没有超时与断线重连：采集卡掉线时 `DQBUF` 行为依赖驱动，节点层没有恢复逻辑。
4. 没有多平面（V4L2 `_MPLANE`）支持，只有单平面设备。
5. 未做 `VIDIOC_S_PARM` 帧率兜底：`S_PARM` 失败只 `perror`，**不保证设备真的按这个帧率出帧**。
6. **RGA 路径的真机端到端待补**（2026-12-07）：RGA 吃 MPP DRM 缓冲已多轮验证，
   吃 **vb2（V4L2 导出的）dma-buf** 这一条还差一次摄像头空出来时的 30 s 冒烟
   （看 `色转+缩放后端: rga` + `vi0` 耗时是否从 8~9 ms 降到 1~2 ms）。
7. **相机弱光下会重复帧**（2026-12-08 实测）：UVC 拿不到标称帧率时重复上一帧凑数，
   该机 `YUYV 640x480@30` 与 `MJPG 1080p` 都是**每 ~7 帧重复 1 帧（16%）**。
   MJPG 路径按「压缩帧逐字节比较」把这些帧丢掉（`duplicate_frames_dropped()` 计数，
   每 60 个打一行日志）；**YUYV 路径没做去重**（1.2 MB 逐字节比不划算，且那条路径现在只用于小分辨率）。
   代价是通路帧率降到相机真实唯一帧率（≈25 fps），换来「每一帧都是新画面」。
8. 该机 `libswscale` **没有 NEON**（`install/rk3588/lib` 与 `3rdparty/rk3588/ffmpeg/lib` md5 相同），
   1080p 同尺寸转换 14 ms；所以 MJPG 路径优先走手写 `ConvertYuv420ToNv12()`，只在需要缩放时回 sws。
