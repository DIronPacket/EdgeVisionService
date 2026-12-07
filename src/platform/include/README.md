# src/platform/include —— 平台层抽象接口（上层唯一可见的契约）

> 这些头是**上下层之间的合同**：`module_*` 节点只 include 它们，实现方（`capture/` `decoder/`
> `encoder/` `rga/`）负责兑现。改这里等于改合同 —— 所有实现与所有使用者都要跟着改。
> 目录与开关见 [../README.md](../README.md)。

## 1. 六个接口

| 头文件 | 接口 | 关键方法 | 实现方 |
| --- | --- | --- | --- |
| `capture_interface.h` | `CaptureInterface` | `open(src)` / `read_frame(FrameBuffer*)` / `set_output_size(w,h)` / `close()` / `is_opened()` | `FfmpegCapture`、`V4l2Capture` |
| `decoder_interface.h` | `DecoderInterface` + `create_decoder()` | `open(is_h265)` / `decode(data,len)` / `set_decode_callback()`（+ 可选能力 `set_extradata()` / `needs_annexb()`，见 §4-5） | `MppDecoder`（rk3588）/ `NullDecoder`（其它平台，`open()` 恒 false） |
| `encoder_interface.h` | `EncoderInterface` + `CodingType` + `EncodeCallback` + **`CreateEncoder()`** | `open(w,h,codec,fps,bitrate_kbps)` / `encode(FrameBuffer*)` / `set_encode_callback()` | `MppEncoder`（rk3588）/ `NullEncoder`（其它平台，`open()` 恒 false） |
| `rga_interface.h` | `plat::RgaInterface` + `RgaImage` / `RgaRect` + `CreateRga()` | `ready()` / `backend()` / `last_error()` / `blit(src,srect,dst,drect)` / `crop_to_origin(src,srect,dst)` | `RockchipRga`（rk3588，`rga/rockchip_rga.cpp`）/ `NullRga`（`rga/null_rga.cpp`） |
| `processor_interface.h` | `ProcessorInterface` | `process(src,dst)` | **暂无实现类**（图像处理走 `common/preprocess`；硬件 2D 走 `rga_interface.h`） |
| `encoded_packet_source.h`（2026-12-07 新增） | `EncodedPacketSource` + `EncodedPacketView` + **`CreatePacketSource()`** | `open_demux(src)` / `set_annexb_output(bool)` / `read_packet(EncodedPacketView*)` / `extradata(size_t* len)` / `close()` / `is_opened()` | `FfmpegCapture`（同一个类的**另一条通路**，与 `CaptureInterface` 正交；`CreatePacketSource()` 在 `capture/capture_factory.cpp`） |

`encoded_packet_source.h` 是**只 demux、不解码**的契约：给硬解（MPP）喂编码包用，出口是 Annex-B 视图 +
`pts_ms`/`dts_ms`/`key`，不碰像素也不碰 `FrameBuffer`。它单独成头而**不是** `CaptureInterface` 的重载，就是为了守
「pipeline 只 include `include/` 下的合同、不 include `ffmpeg_capture.h` 里那堆 `extern "C"` 的 `libav*`」
—— T14 断言 3 用 grep 把这条钉住。包视图 `view.data` 的生命周期只到下一次 `read_packet()` / `close()`。

两个回调类型的签名（C 风格函数指针，不用 `std::function`）：

```cpp
using CaptureFrameCallback = void(*)(FrameBuffer&, void* user_arg);
using EncodeCallback       = void(*)(const uint8_t* pkt, size_t len, CodingType type,
                                     uint64_t pts_us, void* user_arg);
using DecodeFrameCallback  = void(*)(const FrameBuffer&, void* user_arg);
```

## 2. 三条硬约定

1. **不暴露第三方类型**：MPP / FFmpeg / V4L2 的头只能出现在实现里；接口里只允许
   `FrameBuffer` / `PixelFormat` / `CodingType` 这些自定义类型。这样 `platform_api` 的传播才不会
   把 `libav*` 拖进所有上层编译单元。
2. **帧内存的所有权在调用方**：`read_frame(FrameBuffer*)` 写进**调用方准备**的帧；
   实现方不 `new`/`delete` 调用方的内存（内部临时缓冲除外）。`FrameBuffer` 的
   `Allocate`/`BindMemory` 语义见 [../../common/README.md](../../common/README.md) §3。
3. **禁止拷贝**：四个接口都 `= delete` 了拷贝构造与赋值 —— 实现里持有 fd / 句柄，拷一份必然双释放。

## 3. 改接口的流程

1. 先确认能不能用**新增虚函数 + 默认实现**解决（如 `CaptureInterface::set_output_size()`
   默认空实现，老后端不用改）；
2. 若是纯虚新增：所有实现方必须同步改（`grep -rn "public CaptureInterface" src/`）；
3. 改完跑：`scripts/tests/run_t8_deps.sh`（库边界没被破坏）+ 对应节点的冒烟；
4. 在 TESTLOG 记 L2（跨层契约变更）。

## 4. 已知限制

1. `processor_interface.h` 是**孤儿接口**：没有实现类，也没有工厂。别以为调它能做 RGA 加速 ——
   硬件 2D 现在走 `rga_interface.h`（`plat::RgaInterface`）。
   为什么没直接复用它：`process(const FrameBuffer&, FrameBuffer&)` 只够表达"整幅进整幅出"，
   而 PiP 要"源矩形 → 目标矩形"、AI 要"整幅 → 落笔矩形（letterbox）"，都得有矩形与偏移；
   硬塞进去要么加一堆重载，要么把 `FrameBuffer` 的 stride 语义（3 字节格式是字节）带进接口。
   将来若真要合并，正确做法是把 `ProcessorInterface` 改成 `RgaInterface` 的别名，**不是**再写一份。
2. **编解码两侧的工厂都已闭环**（2026-12-07）：
   * `CreateEncoder()` —— 新增，命名沿用 `CreateCapture` / `CreateRga`；rk3588 → `MppEncoder`，
     其它平台 → `NullEncoder`。
   * `create_decoder()` —— 声明早就在本目录的 `decoder_interface.h` 里，但**实现缺了半年**
     （`grep -rn create_decoder src/` 只命中头文件，谁调谁链接失败）；本轮补上
     （rk3588 → `MppDecoder`，其它平台 → `NullDecoder`），并用 T13 的「编码 → 解码」回环
     第一次真把它跑起来（顺带修掉死代码里 3 个必崩点，见 BUG_CASES §2.48）。
   * 两者都**不带参数**：编码格式由 `open(..., CodingType, ...)` 决定、H.264/H.265 由 `open(bool)` 决定。
   * 命名不统一（一个 PascalCase 一个全小写）是历史包袱，统一改名属独立任务，别在本目录"顺手改"。
3. 回调都是**裸函数指针**：要带上下文必须用 `void* user_arg`，没有类型安全。
4. 接口没有 `dtor` 之外的生命周期保护：`close()` 之后再 `read_frame()` 是调用方的责任。
5. **解码器的两个「可选能力」都带默认实现**（2026-12-07 加，`decoder_interface.h`）：
   `set_extradata(const uint8_t*, size_t)`（Annex-B 参数集预热，默认返回 `false` = 不收）与 `needs_annexb()`
   （该后端是否要求 Annex-B 起始码，默认 `false`）。这样 `NullDecoder` 之类的空后端零改动，
   而 `MppDecoder` 覆写成「要求起始码 + 第一次 `decode()` 时把预热参数集拼在包前」。
   为什么不做成纯虚：§3 第 1 条的同一条理由 —— 能用「新增虚函数 + 默认实现」解决的，绝不逼所有实现改。
