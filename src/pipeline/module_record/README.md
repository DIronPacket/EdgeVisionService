# src/pipeline/module_record —— 录像节点（`RecordNode`）

> 定位：把流落成文件，三种格式由配置 `format` 选：**fMP4 / ES 裸流 / NV12 原始帧**。
> 位置：`fmp4` / `es` 接在 `push` **之后**（读块的 `"encoded"` 槽位，不重新编码）；
> `nv12` 只要上游有 `"nv12"` 槽位（`vi` 之后即可，不依赖 push）。
> 编码包的生产者见 [../module_push/README.md](../module_push/README.md) §2；FFmpeg 封装在 `mp4_muxer.*`。

## 1. 构成

| 文件 | 行数 | 内容 |
| --- | --- | --- |
| `module_record.h` | 198 | `RecordNode` 声明 + 三种格式的配置字段 + 分段/清理/水位状态 + 运行期开关（`live_enable_` / `hot_set_enabled` / 参数集探针） |
| `module_record.cpp` | 1227 | 全部实现：`set_data` / `run` / `observe_packet` / `hot_*` / `handle_packet` / `handle_frame` / 开段收口 / 保留策略 / 磁盘与内存水位 |
| `mp4_muxer.h` / `.cpp` | 65 / — | **pimpl 包装**的 fMP4 封装器：`CollectParamSets` / `open` / `write` / `close_and_commit` / `abort_and_remove` |

`mp4_muxer` 把 FFmpeg 类型全部关在 `.cpp` 的 `Impl` 里 —— 对外头文件不暴露 `libav*`
（HANDOFF §2.3 的硬规定）。

## 2. 三种格式

| `format` | 产物 | 切段边界 | 适用 |
| --- | --- | --- | --- |
| `fmp4`（默认） | `.mp4`（fMP4：moov 在头 + 每关键帧一个分片） | 下一个 IDR | 可播可 seek；**掉电最多丢当前分片** |
| `es` | `.h265` / `.h264`（Annex-B 裸流，纯 append） | 下一个 IDR | 零封装开销；段首自带 VPS/SPS/PPS；**无时间戳/索引，播放器不能拖进度** |
| `nv12` | `.nv12` + 同名 `.json` 元数据 | 到 `segment_seconds` 直接切 | 不经过编码器；1080p30 ≈ 93 MB/s、720p30 ≈ 41 MB/s，只适合短时留存 / 算法回灌 |

`nv12` 的旁挂 `.json` 记宽高 / 帧数 / 估算 fps / `ffplay` 与 `ffmpeg` 命令，方便直接回放。

## 3. 配置

```json
"record": {
  "enable": true,
  "format": "fmp4",              // fmp4 | es | nv12
  "dir": "recordings",           // 落盘目录
  "stream": "rec",               // 文件名前缀
  "segment_seconds": 300,        // 单段时长（fmp4/es 按关键帧对齐）
  "max_files": 0,                // 0 = 不按文件数限制
  "retention_days": 0,           // 0 = 不按天数限制
  "min_free_mb": 256,            // 目录所在分区最低剩余（磁盘水位）
  "min_free_mem_percent": 20,    // 可用内存 < 总内存该比例 → 暂停录制（0 = 关闭）
  "min_free_mem_mb": 0           // 可用内存绝对下限（0 = 不检查）
}
```

**编码类型不单独配置**：`fmp4` / `es` 一律跟随上游 push 的编码器（`EncodedPacket.codec` 与参数集），
保证录像与推流是同一路码流。

## 4. 落盘与存活策略（三种格式共用）

1. **先写 `.tmp`** → `fsync`（文件 + 目录）→ **原子 rename** 成最终名；
2. **分段**：`fmp4` / `es` 等下一个 IDR；`nv12` 到 `segment_seconds` 直接切；
3. **清理**：文件数上限 / 保留天数 → `apply_retention()`；磁盘水位不足 → 开新段前拒绝（`disk_has_room()`）；
4. **内存水位**：可用内存低于阈值时**先把当前段收口再暂停**，恢复后从下一个关键帧续录
   （`/proc/meminfo` 每秒最多读一次，不逐帧读）。

节点本身**只读不消费**块：照常 `push_input_pipe` + `release`，所以它既能做中间节点
（后面接 print），也能做终点节点。

## 5. 实现要点 / 易踩坑

1. **参数集要先攒齐**：`CollectParamSets()` 从码流里摘 VPS/SPS/PPS（先到先得）；
   IDR 到了但参数集还没齐时不写段，只告警一次（`warned_no_param_sets_`）。
   ★ **2026-12-09**：`observe_packet()` 在**录制关闭时也跑**（只读码流、不写盘）——
   MPP 只在流启动后的头几个 IDR 里带 VPS/SPS/PPS，默认配置 `enable=false` 时若不在
   关闭期攒，运行期一开录就是"参数集不完整 → 封装器打开失败"（实测，TESTLOG §5.89）。
2. **`wants_encoded_packet()`**：`format != NV12 && (live_enable || !param_ready_)` ——
   ① 在录 → 要码流；② 没在录但参数集没齐 → 也要（探针，攒齐后立刻停发，回到零开销）；
   ③ `nv12` 模式恒不要（落的是原始帧，不需要编码包）。
   ★ 判据必须是**运行期** `live_enable_`，不能用配置项 `enable_`：否则通信指令打开录制后
   push 不会发布编码包（一段都录不到且没有报错）。
3. **运行期开关（`record.enable`，2026-12-09）**：`hot_set_enabled()` 只改一个
   `std::atomic<bool> live_enable_`；真正的"开始/收口"由录制线程在帧边界做
   （`run()` 里的开关跃变段）：开 → 从下一个 IDR 开新段；关 → `close_segment(true)`
   收口当前段（写 trailer + fsync + 原子 rename）。**不要**从下发命令的线程去
   `close_segment()` —— 那会和正在写段的线程抢 muxer / fd。
4. **块只读不删**：`"encoded"` 槽位归块（`MemMeta`）所有，节点读指针即可，**不要 delete**。
5. **告警位**：`warned_missing_pkt_` / `warned_missing_frame_` / `warned_bad_frame_` /
   `warned_no_idr_` / `warned_mem_pause_` 全是一次性，避免逐帧刷屏。
6. 文件名 / 目录拼接全在 `make_final_path()`，改命名规则只改这一个函数。

## 6. 已知限制

1. **无索引 / 无播放列表**：不生成 mp4 索引文件，也没有"回放/下载"接口（云端拉文件另做）。
2. `max_files` 与 `retention_days` 同时为 0 时**永不清理**，磁盘会一直涨到水位线才停录。
3. `es` 格式没有时间戳，只能顺解；需要可拖进度请用 `fmp4`。
4. `nv12` 是**未压缩**的，注意磁盘与写入带宽（只适合短时留存）。
5. 单实例单目录：多路录像要各自配 `dir`（同名前缀会互相覆盖清理）。
