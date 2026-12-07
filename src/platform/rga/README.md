# src/platform/rga/ —— 硬件 2D 加速（`rga_api`）

> 定位：**全工程唯一的硬件 2D 后端**。缩放 / 裁剪 / 格式转换 / 1:1 搬移都从这里出，
> 上层（`module_osd` 的 PiP、`module_ai` 的 NV12→RGB888）只 include
> [`../include/rga_interface.h`](../include/rga_interface.h)，不认识 `rockchip/im2d.h`、
> 也不认识将来海思的 TDE / HiFB。
>
> 为什么收敛（2026-12-07，用户要求）：硬件 2D **每家芯片都不一样**（RK3588 = RGA3，
> 海思 = TDE，早期瑞芯微 = RGA2）。以前 `module_osd/osd_rga.{h,cpp}` 与
> `module_ai/ai_preprocess.{h,cpp}` 各自 pimpl 一套：换芯片要改两个节点，
> im2d 的头跟着节点到处走，连"头库版本自检 / 状态码翻译 / 参数闸门"都写了两份。

## 1. 接口（上层唯一契约）

```cpp
namespace plat {
enum class RgaFormat { UNKNOWN, NV12, YUV420P, RGB888, BGR888 };
struct RgaImage { int fd, width, height, stride /*★像素步长*/; RgaFormat fmt; };
struct RgaRect  { int x, y, w, h; };

class RgaInterface {
  bool ready() const;                 // 编译期有后端 + 运行期头库版本一致
  const char *backend() const;        // "rga" / "cpu(no-rga)" / "cpu(version-mismatch)"
  const std::string &last_error() const;
  // 通用原语：src 的 srect → dst 的 drect（可缩放、可色转、可带目标偏移）
  bool blit(const RgaImage &src, const RgaRect &srect,
            const RgaImage &dst, const RgaRect &drect);
  // 快路径：src 的 srect 1:1 裁到 dst 原点（PiP 第一段，走 imcrop）
  bool crop_to_origin(const RgaImage &src, const RgaRect &srect, const RgaImage &dst);
};
RgaInterface *CreateRga();           // 工厂：按平台返回实现，不会返回 NULL
}
```

**只有两个原语**。想用硬件做"两个原语拼不出来"的事之前先想清楚：每加一个原语，
每个平台都要实现一遍（这就是抽象层的成本）。OSD 的 PiP 用 `crop_to_origin + blit`
两段（源偏移与目标偏移无法用一次调用同时表达，且先过中转缓冲天然避免自我覆盖）；
AI 的 letterbox 用一次 `blit`（`drect` 就是落笔框，边条由调用方预填）。

## 2. 文件

| 文件 | 作用 |
| --- | --- |
| `rockchip_rga.cpp` | **rk3588 后端**：`imcrop` / `improcess`（`IM_SYNC`）；全工程唯一 include `rockchip/im2d.h` 的 TU |
| `null_rga.cpp` | 空后端（非 rk3588 / `BUILD_RGA=OFF`）：`ready()==false`，调用返回 false，节点走自己的 CPU 回退 |
| `CMakeLists.txt` | 按 `TARGET_PLATFORM` + `BUILD_RGA` **二选一编译**，两份 TU 各自提供 `CreateRga()` |
| `../include/rga_interface.h` | 纯虚接口 + `RgaImage` / `RgaRect`（无任何厂商类型） |

新增一家芯片 = 本目录加 `hisi_rga.cpp`（实现同一接口 + 提供 `CreateRga()`）+ CMake 多一个
`elseif` 分支；`rga_interface.h` 与所有 `module_*` 一行都不用改。

## 3. 构建与依赖纪律

- **target 叫 `rga_api`，产物 `librga_api.so`** —— 不能叫 `rga`：厂商库就是 `librga.so`，
  同名产物会把 `DT_NEEDED librga.so` 解析到自己身上（2026-12-07 实测，见
  `docs/history/BUG_CASES.md` B47）。
- `rga_api` **故意不挂进 `platform_api`**：`platform_api` 是 INTERFACE 库，挂进去等于
  `evs_comm` / `evs_upgrade` 也 DT_NEEDED `librga.so`。只有 `pipeline_api` PRIVATE 链接它
  （HANDOFF §2.5 第 8 条）。`scripts/tests/run_t12_rga.sh` 会把这条纪律变成断言。
- 开关：根 `CMakeLists.txt` 的 `BUILD_RGA`（默认 ON；`-DBUILD_RGA_OSD=OFF` 作为旧名仍然生效）。

## 4. 板端实测（本板 RGA3，`rga_api version 1.9.1_[4]`）

以 `scripts/tests/t12_rga.cpp` 为准（`bash scripts/tests/run_t12_rga.sh`，T12）：

| 用例 | 结果 |
| --- | --- |
| `imcheckHeader` | 成功（头库版本一致），`backend()="rga"` |
| `crop_to_origin` 640×360 NV12 裁 (64,64,128,64) → 128×64 | 成功，8192/8192 像素与源一致 |
| `blit` NV12→NV12 贴到 (256,192) | 成功，框内=源、框外未被写 |
| `blit` NV12→RGB888 整幅缩到 320×180 | 成功，Y=100 → (97,97,97) |
| `blit` NV12→BGR888 | 成功（本板驱动支持；早期探针失败是自己 stride 传错） |
| `blit` **YUYV422** 640×480 → NV12 1920×1080（色转 + 3 倍放大） | 成功，抽 4 点（含右下角）Y/UV 与源一致；**1.65 ms/帧**（同样的事 `sws_scale` ≈8 ms） |
| `blit` **YUV420P(I420)** → NV12（源侧 1920×1080 池块） | **EIO**：任务被派到 `core[4]`(RGA2E)，dmesg `rga_mm_map_dma_buffer core[4] … ret[-5]`；源/目标任一侧是 420P 都一样，MPP DRM / dma-heap system / system-uncached 三种缓冲全试过（TESTLOG §5.82）。**绕开 dma-buf 用 CPU 指针（`wrapbuffer_virtualaddr`）也不行**：RGA2E 要物理地址，页在 4G 之上 → `RGA_MMU unsupported memory larger than 4G`，**且 librga 在这条路径上直接段错误**。T12 第 ⑦ 段把这条当**翻红告警**钉住 |
| 越界矩形 | **拒绝**并给出 `参数越界（src… 取自 …，dst… 放进 …）` |

## 5. 六个硬约束（改实现前必读）

1. **`RgaImage::stride` 永远是像素步长**：`wrapbuffer_fd` 的 `wstride/hstride` 也是像素，
   直接透传；但 `FrameBuffer::stride[0]` 对 3 字节格式记的是**字节**（`stride_w*3`），
   调用方必须先除 3（不换算 → `RGA_BLIT fail: Invalid argument`，DESIGN_AI §8 坑 9）。
2. **YUV 4:2:0 的宽高与偏移必须偶数**，否则色度错半格（驱动行为，`Precheck` 会拒）。
   ★ **4:2:2（`YUYV422`）只约束水平方向**（宽度与 `x`/`w` 偶数，高度不限）——
   与 4:2:0 的检查分开写（`Is422Packed`），混用会把合法奇数高画面拒掉。
3. **矩形必须整块落在各自图内**：RGA 不会帮你裁目标，越界会写到别人的内存上
   （比 CPU 路径危险得多）→ 一律返回 false，让调用方回退 CPU。
   ★ 但**不要**拿 `drect` 去和"源尺寸"比大小：letterbox 的画布（640×640）比源
   （1024×576）高是正常用法（BUG_CASES §2.41 就是这么挂的）。
4. **本板不支持 RGA 填充 / 混合**：`imfill` / `imfillArray` / `imblend→NV12` /
   `imcvtcolor NV12↔RGBA` 全部 EIO（dma-buf 映射失败）。文本光栅化、半透明混合
   仍在 CPU（DESIGN_OSD §2.2），本模块只做搬运与色转。
   ★ 根因（2026-12-07 查清）：这些操作与**三平面格式**一样只能跑在 **RGA2E(core 4)**
   上，而 RGA2E 在本板映射不了 dma-buf（能导 dma-buf 的只有 RGA3 那 4 个 core，
   且只吃半平面/打包格式）→ 报 `rga_mm_map_dma_buffer core[4] … ret[-5]`。
5. **源只认 dma-buf fd**（`RgaImage.fd`），不认裸指针：`BindMemory()` 出来的视图
   `fd()==-1`，调用方要么放弃硬件路径、要么自己导出 fd（采集侧就是这么做的：
   `VIDIOC_EXPBUF` 把 V4L2 的 MMAP 缓冲导成 fd 再交给 `blit`）。
6. **`RgaFormat::YUV420P` 在本板不可用**（2026-12-07 实测，见上表最后一行）：
   平面格式绕不过 core 4。三种 dma-buf 都不行；**换成 CPU 指针（`wrapbuffer_virtualaddr`）同样不行**
   （RGA2E 要物理地址，匿名页在 4G 之上；同一条路径 librga 还会**段错误**，不是返回错误码）。
   所以「FFmpeg 软解出来的 yuv420p → NV12」**必须留 CPU**
   （实测只要 **0.53 ms/帧**，见 TESTLOG §5.82），别再试着接硬件 —— 要提速就该
   换 MPP 硬解（出口即 NV12，连色转都不存在）。T12 第 ⑦ 段是这条的翻红告警。
