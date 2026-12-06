# src/platform/capture/v4l2_source —— V4L2 采集后端（`V4l2Capture`）

> 定位：从 `/dev/videoN` 直接取摄像头/HDMI 采集卡的帧（rk3588 板端主用路径）。
> **只在 `TARGET_PLATFORM=rk3588` 时编进来**（`capture/CMakeLists.txt` 条件分支）。
> 接口契约见 [../../include/README.md](../../include/README.md)；选后端的逻辑见 [../README.md](../README.md) §2。

## 1. 构成

| 文件 | 行数 | 内容 |
| --- | --- | --- |
| `v4l2_capture.h` | 46 | `V4l2Capture : CaptureInterface` + `V4L2Buffer{start,length}` + 源/目标尺寸字段 |
| `v4l2_capture.cpp` | 276 | `parse_src_param` / `open`（mmap 多缓冲） / `read_frame` / `set_output_size` / `close` |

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
open()   VIDIOC_QUERYCAP → S_FMT(NV12) → REQBUFS → QUERYBUF + mmap × N → QBUF 全部入队 → STREAMON
read_frame()  DQBUF → 取到 Y/UV 平面指针 →（需要缩放时 sws_scale）→ 写进调用方的 FrameBuffer → QBUF 还回驱动
close()  STREAMOFF → munmap → REQBUFS(0) → close(fd)
```

- **多缓冲是 mmap 出来的**：`m_buffers` 存每块的 `start/length`，DQBUF 拿索引 → 还回时按索引 QBUF。
- **`set_output_size(w,h)` 必须在 `open()` 前调用**：目标尺寸参与 sws 缩放配置
  （NV12 要求宽高为偶数）。

## 4. 实现要点

1. **`src` 契约只有 5 段**：想加参数（如 buffer 数量）必须同时改 `parse_src_param` 与
   `ResolveSrc()` 的拼接，**两边是对偶的**。
2. **`set_capture_callback()` 是空实现**：本后端走拉模式（`read_frame` 同步取帧）。
3. **`m_sws_ctx` 只在需要缩放时建**，`close()` 里释放；析构函数会调 `close()`，
   所以"忘记 close"不会漏 fd，但**重复 close 必须有幂等保护**（`m_opened` 标志）。
4. 设备不支持 NV12 时 `S_FMT` 会静默回落到驱动支持的格式 —— `open()` 之后
   **不应假设实际格式等于请求格式**（当前实现未回读校验，属于已知薄弱点）。

## 5. 已知限制

1. 仅 rk3588 编译；x86 上 `CreateCapture(CAPTURE_V4L2)` 返回 `nullptr`。
2. 不支持 MJPEG / YUYV 等常见 UVC 格式（只 NV12 / YUV420P）。
3. 没有超时与断线重连：采集卡掉线时 `DQBUF` 行为依赖驱动，节点层没有恢复逻辑。
4. 没有多平面（V4L2 `_MPLANE`）支持，只有单平面设备。
5. 未做 `VIDIOC_S_PARM` 帧率设置：`src` 里的 `fps` 只被上层用于节流循环，
   **不保证设备真的按这个帧率出帧**。
