# src/platform/rtsp —— 推流子库（ZLMediaKit 包装）

> 定位：一个 **C 接口**的薄包装，把 ZLMediaKit 的 RTSP 服务 + 一路流封装成
> 「一次启动 → 反复送帧 → 一次停止」。上层使用者是 `PushNode`
> （[../../pipeline/module_push/README.md](../../pipeline/module_push/README.md)）。
> 为什么要包一层 C：ZLM 的 C++ 头很重且版本敏感，包装成 C 后 `pipeline_api` 只需认
> 一个句柄 + 三个函数，也不必让每个编译单元都 include ZLM 头。

## 1. 构成

| 文件 | 行数 | 内容 |
| --- | --- | --- |
| `zlm_push_server.h` | 57 | **纯 C 头**（自带 `extern "C"` 保护）：错误码、`ZlmFrameCodec`、`ZlmOutputCb`、四个函数 |
| `zlm_push_server.cpp` | 301 | 实现：内部维护 `g_server_map` / `g_stream_map`，一键起 RTSP server + stream，送帧，销毁 |
| `CMakeLists.txt` | 33 | `add_library(rtsp SHARED …)` + `find_package(ZLMediaKit REQUIRED)`；ZLM 头 **PUBLIC**、ZLM 库 **PRIVATE**（`-Wl,--start-group … --end-group` + `pthread dl rt`） |

## 2. 接口

```c
// 一键启动 RTSP 服务 + 一路流；成功返回句柄，失败返回 NULL 并把错误码写进 *out_code
ZlmServerStreamHandle zlm_rtsp_onekey_start(uint16_t rtsp_port, ZlmFrameCodec type,
                                            const char* app, const char* stream,
                                            int w, int h, int fps,
                                            ZlmOutputCb event_cb, void* user_data,
                                            int* out_code);

// 送一帧 H.264/H.265 码流（Annex-B）
int zlm_rtsp_input_encodeData(ZlmServerStreamHandle h, ZlmFrameCodec type,
                              const uint8_t* data, int len, uint64_t dts, uint64_t pts);

// 销毁：所有流关完后自动停 server
void zlm_rtsp_stop(ZlmServerStreamHandle h);

// 自检（只读，供测试/诊断，不参与业务）
int zlm_rtsp_stream_count(void);   // 正常 stop 之后应为 0
int zlm_rtsp_server_count(void);   // 最后一个流 stop 之后应为 0
```

错误码：`ZLM_ERR_OK(0)` / `INVALID_HANDLE(-1)` / `INVALID_PARAM(-2)` / `ENCODER_INIT(-3)` /
`NETWORK(-4)` / `TIMEOUT(-5)` / `REACH_MAX_INST(-6)` / `STREAM_EXIST(-7)` / `NOT_FOUND(-8)` / `INTERNAL(-99)`。

`ZlmFrameCodec`：`ZLM_FRAME_VIDEO_H264` / `ZLM_FRAME_VIDEO_H265` / `ZLM_FRAME_AUDIO_AAC`
（音频分支在业务里未使用）。

## 3. 使用要点

1. **码流必须是 Annex-B**（带 `00 00 01` 起始码），直接从 MPP 编码器出来就是这个格式。
2. **一个句柄 = 一个 server + 一路流**：多路推流的做法是每路各调一次 `onekey_start`
   （内部用 map 管多实例，`REACH_MAX_INST` 是上限保护）。
3. **`zlm_rtsp_stop()` 后不要再送帧**：句柄已失效，后续 `input_encodeData` 返回 `INVALID_HANDLE`。
4. **自检计数是排障利器**：进程退出后 `zlm_rtsp_stream_count() == 0 && zlm_rtsp_server_count() == 0`
   才算干净退出；测试脚本用它们断言没有泄漏的流/服务。
5. `event_cb` 是 ZLM 的事件回调（出流/连接事件），业务里可以传 `NULL`。

## 4. 已知限制

1. 只做 **RTSP**：`PushNode` 的 `rtmp` / `rtp` 分支会告警降级（后端未实现）。
2. 依赖 `install/<平台>/lib` 里的 ZLMediaKit：`-Wl,--start-group/--end-group` 是因为 ZLM 的静态库
   之间有循环依赖，链接顺序不能省。
3. 没有鉴权 / TLS：URL 即 `rtsp://<ip>:<port>/<app>/<stream>`，同网段谁都能拉。
4. 没有录制 / 截图能力（录像在 `module_record`，走文件而不是 ZLM）。
5. `zlm_push_server.cpp` 里的 `g_server_map` / `g_stream_map` 是**进程级全局**，
   多实例共享锁；不要在回调里调用 `zlm_rtsp_stop()`（可能自锁）。
