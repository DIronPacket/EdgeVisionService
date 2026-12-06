# src/pipeline/module_push —— 编码 + RTSP 推流节点（`PushNode`）

> 定位：把上游帧**编码成 H.264/H.265** 并通过 ZLMediaKit 的 RTSP 服务推出去。
> 它同时是"编码包的生产者"：录制节点需要的 Annex-B 码流由它挂到块的 `"encoded"` 槽位上。
> 编码后端见 [../../platform/encoder/README.md](../../platform/encoder/README.md)；
> 推流服务见 [../../platform/rtsp/README.md](../../platform/rtsp/README.md)。

## 1. 构成

| 文件 | 行数 | 内容 |
| --- | --- | --- |
| `module_push.h` | 90 | `PushNode` 声明 + 编码器/ZLM 句柄 + 推流参数 + `publish_encoded_` 状态 |
| `module_push.cpp` | ~370 | 生命周期、`set_data()` 解析、`init_zlm_push()`、`run()`、`publish_encoded_packet()`、`sendFrame()` 静态回调 |

## 2. 数据流

```text
上游块 "nv12" 槽位 ──▶ MppEncoder::encode(fb)
                          │ 编码回调（在编码线程里同步触发）
                          ▼
                      sendFrame(pkt_data, len, codec, pts_us, user_arg)
                          │
              ┌───────────┴────────────┐
              ▼                        ▼
   pending_encoded_ += 本帧码流    zlm_rtsp_input_encodeData()
   （仅当本链有录制节点，见 §4）    （RTSP 推流；m_handle 为空时跳过）
              │
              ▼
      push_input_pipe(block) → 下游（record / print）
```

**顺序是"先攒录制包、再推 RTSP"**（`sendFrame` 里就是这两段）：`enable=false` 或端口被占
（`m_handle == nullptr`）时**只发布不上推** —— 录像节点照样能拿到码流，这是有意的降级。

`wants_encoded_packet()` 默认 `false`：**没有录制节点时零额外拷贝**（`publish_encoded_` 在
`start()` 时扫下游得出，下游有 `record` 才置 true）。

## 3. 配置

```json
"push": {
  "enable": true,
  "codec": "h265",            // h264/avc | h265/hevc
  "protocol": "rtsp",         // rtsp | rtmp | rtp（后两者后端未实现）
  "transport": "tcp",         // 仅记录，RTSP 实际传输由播放端决定
  "port": 8550, "app": "live", "stream": "ch0",
  "width": 1920, "height": 1080, "fps": 30,
  "bitrate_kbps": 4096,
  "gop": 30                   // 预留：EncoderInterface 尚未暴露 GOP 参数
}
```

## 4. 实现要点

1. **`set_data()` 必须在 `start()` 之前**：端口 / app / stream / 分辨率都靠它决定，
   `start()` 里才 `init_zlm_push()` 建服务与流。
2. **码流时间戳由节点自己推进**（`frame_index_ * frame_interval_us_`，`frame_interval_us_`
   由配置 fps 算出），不直接信任上游时间戳 —— 否则码流时间戳与实际帧率不符，播放端会加速/卡顿。
3. **分辨率不一致只告警一次**（`warned_size_mismatch_`）：上游帧尺寸与配置不符时按配置尺寸编码，
   逐帧刷日志会打爆串口。
4. **编码包只在有录制下游时发布**：`publish_encoded_` 为 false 时连 `std::vector` 都不碰。
5. `sendFrame()` 是**静态**回调（C 风格函数指针），`user_arg` 传 `this`，内部把码流同时送
   ZLM 与 `pending_encoded_`。

## 5. 已知限制

1. `protocol` 只支持 `rtsp`：`rtmp` / `rtp` 分支会明确告警并降级（后端未实现）。
2. `gop` 解析了但**没生效**（`EncoderInterface` 未暴露 GOP）。
3. `transport` 只是记录：RTSP 的 TCP/UDP 由播放端决定，服务端不强制。
4. 编码器是 `MppEncoder`（**rk3588 硬编码**）；x86 上 `encoder/CMakeLists.txt` 里 ffmpeg 后端那行是注释状态。
5. 无音频：只有视频轨道。
