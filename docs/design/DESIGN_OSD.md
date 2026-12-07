# DESIGN_OSD —— 声明式叠加节点（`module_osd`）

> 状态：**S0–S6 全部落地（2026-12-02）；S7 = `ai` 元素（M2-2，2026-12-06）**
> 落地部分：**S0 板端探针**（RGA 能力矩阵与单次耗时）+ **S1 骨架**（JSON 解析 / 严格校验 /
> 生命周期 / 工厂注册 / 链路接入 / T9 验收）+ **S2 像素基元**（`pre::FrameDrawer` 的
> `draw_box` / `blit` / `fill_span` 真实现，含半透明混合与越界裁剪）+ **S3 文字排版**
> （`pre::OsdRenderer` + FreeType）+ **S4 五类元素接线**（`OsdNode::draw_once()` → `draw_frame()`）+
> **S5 PiP 的 RGA 两段式**（`imcrop` → 私有 `pip_buf` → `improcess`，含 CPU 回退与后端计数）+
> **S6 参数对象**（`OsdParams`：写时复制快照 + `hot_*` 运行期热更 + `stop()` 原子回写
> `config/osd.json` 对应段，见 §9）+
> **S7 `ai` 元素**（`type:"ai"`：从块上 `kAiResultSlot` 槽位读 `AiResult` 画框 + 类名/置信度标签，
> 绘制在 `module_osd/osd_ai_draw.{h,cpp}`；设计与验收见 `module_osd/README.md` §12 与
> `DESIGN_AI.md` §7 M2-2，本文不再重复）。
> `config/node.json` 里该节点 **`enable=true`**：ch0 现网画面左上角 "CAM0" + 右下角十字准星。
> 证据：[TESTLOG §5.35](../history/TESTLOG.md)（探针原始输出 + S0/S1 回归）、
> [TESTLOG §5.36](../history/TESTLOG.md)（S2 像素断言 + 回归）、
> [TESTLOG §5.37](../history/TESTLOG.md)（S3/S4 接线 + 帧级像素采样 + 负向对照）、
> [TESTLOG §5.39](../history/TESTLOG.md)（S5 两段式 + 三条硬下限 + 真实链路像素校验）；
> 代码现状：[`src/pipeline/module_osd/README.md`](../../src/pipeline/module_osd/README.md)。

---

## 0. 一页结论

1. **配置决定一切**：一条链路要不要叠加、叠加什么，全部写在 `config/node.json` 的 `osd.config` 里；
   节点不信代码里的常量，也不认"默认画时间戳"这种隐式行为。
2. **只有 PiP 走硬件，且必须是两段**：实测本板 RGA 的 **colorfill 6 个变体全部 EIO**（dmesg 直指 dma-buf 映射失败），
   **跨格式混合 / 色彩转换（NV12↔RGBA8888）全部 EIO**；唯一稳定可用的是 **`imcrop` / `improcess` 的 1:1 搬移**
   （1080p 单次 0.78~1.27 ms、像素逐行校验一致）。因为 `imcrop` 的 `rect` **只约束源、目标固定落原点**，
   PiP 走「`imcrop` → 私有 `pip_buf` → `improcess` 贴到目标偏移」两段（§2.4）；还有两条硬下限：
   **rect 宽 ≥ 68**、**中转缓冲 stride 16 对齐**。矩形 / 十字 / 文字一律 **CPU 直写 NV12**。
3. **叠加在 `push` 之前、原地改**：`vi → [vpss] → osd → push → record → print`。
   编码、推流、录像看到的是叠加后的同一块内存，所以"直播与录像画面一致"是拓扑保证，不是两处代码对齐。
4. **失败不掐断视频**：配置非法 → 节点关闭并透传；运行期某帧画失败 → 记一次日志，帧照常下传。
5. **栈复用前人成果**：文字排版用 `pre::OsdRenderer`（UTF-8 / 换行 / 测量 / 底条），
   像素写入用 `pre::FrameDrawer`，颜色在**配置期**按 BT.601 有限范围转 YUV，逐帧零转换。

---

## 1. 目标与非目标

| 类别 | 内容 |
| --- | --- |
| **目标** | ① 五类元素（`text` / `box` / `crosshair` / `track` / `pip`）由 JSON 声明；② 每帧开销可测、可关；③ 非法配置**整体拒绝并透传**，不产生"画一半"的中间态；④ 与现有节点同构（`PipelineNode` + `USER` 队列 + `name+channel` 命名），加进 `node.json` 即生效 |
| **非目标** | ① 不做推理 / 检测：`track` 只画调用方给的框，不产生框；② 不做缩放：PiP 硬约束 1:1，缩放属 VPSS/RGA 预处理；③ 不做动态刷新策略（1 Hz 时间戳等）：配置是静态的，动态内容留给上层写配置或后续 AI 节点；④ 不支持 NV12 以外的输入格式（`fmt != FMT_NV12` 直接跳过本帧） |
| **刻意不做** | 不在节点里维护第二套绘图代码 —— 像素写入统一走 `pre::FrameDrawer`，避免"节点一套、预处理一套"两份 YUV 循环各自长 bug |

---

## 2. 板端事实（S0 / S0-b 探针，2026-12-02）

探针不入库（`/tmp/cline/rga_probe*.cpp`），原始输出全文见
[TESTLOG §5.35](../history/TESTLOG.md)；结论按"表驱动"落到代码注释与本文。

### 2.1 RGA 环境

| 项 | 实测值 |
| --- | --- |
| 头文件版本 | `RGA_API_VERSION = 1.9.1_[4]`，`imcheckHeader()` = 1（头/库匹配） |
| 硬件 | `RGA version: RGA_2_Enhance RGA_3`；max input 8192×8192，scale 0.0625~16 |
| 库 | `install/rk3588/lib/librga.so`（216 KB，`FindRGA.cmake` 只认 `install/<平台>`） |
| 内存 | 池块（MPP DRM）能取出 dma-buf fd（`FrameMemFd()`，实测 fd=8/9/10），`wrapbuffer_fd` 可直接用 |

### 2.2 能力矩阵（池块 + `wrapbuffer_fd`）

| 调用 | 结果 | 备注 |
| --- | --- | --- |
| `imcheck` NV12→NV12 1080p | **2（无错）** | 参数层面都合法 |
| `imcrop` 1:1（320×180 / 640×360 / 720p / 1080p） | **1（成功）** | 像素逐行比对一致 → PiP 可用 |
| `imfill` / `imfillArray` / `imrectangle(thk=-1)` / `imrectangle(thk=2)` / `imrectangleArray(×2)` | **0（EIO）** | 6 个变体全失败 |
| `imblend` RGBA8888→RGBA8888 同尺寸 | 1（成功） | 但对 NV12 画面没有意义 |
| `imblend` RGBA8888→**NV12** | **0（EIO）** | 跨格式混合不可用 |
| `imcvtcolor` NV12→RGBA8888 / RGBA8888→NV12 | **0（EIO）** | 双向都失败 |

`imcrop` 单次耗时（30 次平均，两次独立运行，括号内为第二次）：

| 尺寸 | 耗时 | 数据量 |
| --- | --- | --- |
| 320×180 | 0.073 ms（0.103） | 0.09 MB |
| 640×360 | 0.124 ms（0.210） | 0.35 MB |
| 1280×720 | 0.368 ms（0.567） | 1.38 MB |
| 1920×1080 | 0.775 ms（1.269） | 3.11 MB |

### 2.3 colorfill 为什么失败（dmesg 证据，不是猜测）

```text
 rga: 25674 : Failed to map attachment, ret[-5]
 rga: 25674 : rga_mm_map_dma_buffer core[4] map dma buffer error!
 rga: 25674 : ID[200]: src channel map job buffer failed!
 rga: 25674 : ID[200]: request commit failed!
```

`ret[-5]` = `-EIO`，位置是 **dma-buf 映射**（`rga_mm_map_dma_buffer`），不是参数检查。
**同一批缓冲的 `imcrop` 却成功**，说明"这块 DRM 缓冲 RGA 完全用不了"这个解释不成立，
只能是 **fill 类任务的分派 / 映射路径**（驱动选了 `core[4]`）在这块板上不工作。
补充实测（S0-c）：把同一个 `imfill` 从 `wrapbuffer_fd` 换成 `wrapbuffer_virtualaddr`
（普通 malloc 内存）后，**libRGA 直接 SIGSEGV**（dmesg 有 `rga_request_put_current_mm`
调用栈），本轮不再深挖 —— 结论按"池块上的 colorfill 不可用"处理。

> **与历史记录的不一致（必须如实写）**：2026-11-11 的 RGA 探针（TESTLOG §5.17 / STATUS §5.2）
> 记录过"矩形宽度 < 68 被驱动拒、68 起通过"，即当时 colorfill 能**提交到驱动**。
> 本轮在 DRM 池块上用 `wrapbuffer_fd` 复现不出来。差异变量有两个（内存 / 句柄类型、库来源），
> 本轮没做二分定位。**据此不做"RGA 能画矩形"的承诺**，OSD 走 CPU；真要重启这条路，
> 先按 STATUS §5.2 的"逐通道纯色 + 不同 alpha 回读"做标定，再谈接进节点。

---

## 2.4 S5 补充探针：`imcrop` 的真实语义 + 两条硬下限（2026-12-02）

S0 只回答了"能不能用"，S5 落地时必须回答"怎么用"。四个一次性探针（`/tmp/rga_s5_probe{,2..6}.cpp`，
原始输出见 [TESTLOG §5.39](../history/TESTLOG.md)）的结论：

| 编号 | 问题 | 实测 | 落进代码的结论 |
| --- | --- | --- | --- |
| S5-a | `imcrop(src,dst,rect)` 的 `rect` 约束谁？ | dst 小缓冲：SUCCESS 且图像落 **(0,0)**；dst 与 src 同尺寸时"落点 = rect.x/y"的假象成立 | `rect` **只约束源**；目标偏移必须用 `improcess` 的独立 `drect` |
| S5-b | `improcess` 能给独立 `srect`/`drect` 吗？ | 640×360 → 中转 → 1080p `(1200,700)`：SUCCESS，Y/UV **0 不一致** | PiP 第二段用它 |
| S5-c | 多大尺寸能跑？ | rect **宽 66 FAILED / 68 SUCCESS**（高 16…108 都试过）；与缓冲尺寸、stride 无关 | `kRgaMinRectWidth = 68`；窄于此直接 CPU |
| S5-d | 中转缓冲 stride 有要求吗？ | `stride = 68` FAILED；`stride = 80`（逻辑宽仍 68）SUCCESS 且像素一致 | `kPipBufStrideAlign = 16`（`FrameBuffer::Allocate` 的 align） |

> 与 §2.3 呼应：2026-11-11 的 colorfill 探针也记录过「矩形宽 < 68 被驱动拒」。两条不同路径
> （`imrectangle` / `imcrop`）撞到同一个 68，说明这是**驱动参数下限**，不是某条路径的偶发。
> 另：S5-c/S5-d 的失败在 dmesg 里表现为 `RGA_MMU unsupported memory larger than 4G!` /
> `job buffer map failed!`，**不是**根因（详见 BUG_CASES §2.25 / M19）。

**两段式的形状**（2026-12-07 起实现在 platform 层：`plat::RgaInterface::crop_to_origin` + `blit`，
后端 `src/platform/rga/rockchip_rga.cpp`；节点 `module_osd` 不再 include 任何 RGA 头）：

```
   帧(fd) ──imcrop(rect=src_rect)──▶ pip_buf(fd, stride 16 对齐) ──improcess(srect=0,0:drect=dst)──▶ 帧(fd)
     │                                    │
     └── 第一段只裁源，落 pip_buf 原点      └── 私有缓冲：源/目标在帧内重叠也不会自我覆盖
```

门禁（`module_osd.cpp` `draw_pip()`，任一条不满足就走 CPU，**不往驱动里塞必失败的 job**）：
`engine.rga_pip` · `fb.fd() >= 0` · `rga_.ready()`（`imcheckHeader` 通过）· `w >= 68` ·
目标框整体在帧内（RGA 不做裁剪）· `pip_buf_` 分配成功（`fd >= 0`）。
两段任一失败 → `pip_fallback_count_++` + 告警一次（带 `last_error()`）→ 落回 CPU。

---

## 3. 判据：哪些活交给 RGA，哪些留给 CPU

| 判据 | 含义 | 结论 |
| --- | --- | --- |
| **一次搬运量 ≥ 几十 KB** 且是纯 1:1 拷贝 | RGA 的固定成本（ioctl 往返 + 任务提交）能被摊薄 | PiP 走 RGA（640×360 = 0.124 ms，与 memcpy 同量级但不吃 CPU） |
| **逐像素 / 逐字符** 的小写 | RGA 每次调用都有固定开销（ioctl 往返 + 任务提交；本节点未单独标定，属量级判断），写几个字反而更慢 | 文字 / 框 / 十字全部 CPU |
| **需要精确 alpha 语义或需要回读校验** | RGA 的 alpha / 通道序在本板未标定（STATUS §5.2 实测输出值不符预期） | 半透明混合 CPU（线性插值，语义可控） |
| **驱动明确返回 EIO** | 重试无意义，且会把日志刷满 | 不重试、不写降级重试循环；`engine.rga_pip=false` 时 PiP 也回 CPU |
| **低于驱动参数下限**（rect 宽 < 68 / stride 非 16 对齐） | 这类调用**必失败**，重试与日志都是纯损耗 | 门禁前置判断，直接走 CPU（§2.4） |

---

## 4. 取舍（三个方案，为什么选 A）

| 方案 | 做法 | 为什么淘汰 / 采用 |
| --- | --- | --- |
| **A（采用）解析即编译** | `set_data()` 一次把 JSON 编译成 `std::vector<OsdElement>`（颜色已转 YUV），运行期只读 | 逐帧零解析、零字符串、零分配；配置错误在 `start()` 之前就暴露（T3/T9 都能静态断言） |
| B 每帧解析 JSON | 每帧 `json::parse` 一遍配置 | 1080p30 下每帧多 10~30 µs 解析 + 堆分配抖动，且错误只能在运行期出现 |
| C 硬编码样式 + 少量开关 | 代码里写死"左上角时间 + 右上角通道名" | 与 ROADMAP「OSD 可配置」目标冲突；每加一种画法都要改代码并重新编译 |

次级取舍：

- **原地改 vs 输出新块**：ROADMAP §73–75 曾建议"OSD 输出独立块，不原地改"。
  本期选**原地改**，理由是内存池块容量按格式固定、为 OSD 再造一块等于全链路多一次整帧拷贝
  （1080p NV12 = 3.1 MB/帧 × 30 fps × 4 路 ≈ 373 MB/s）。
  代价写进 README 与本文 §7：**同一块的多个下游分支共享叠加结果**，且无法"只给录像加 OSD"。
  何时改回去：出现"某分支要干净原图"的需求时，改为"osd 输出独立块 + 引用计数"（依赖扇出补完）。
- **字体**：矢量字走 FreeType（`BUILD_FREETYPE_OSD=ON`，本仓库 `install/rk3588` 已有 2.10.1），
  点阵字（`.evsfont`）作为退路；两者都缺失时**文字类元素跳过、框照画**，不整体禁用节点。

---

## 5. 形状（能直接照着写代码）

### 5.1 文件与依赖

```text
src/pipeline/module_osd/
├── module_osd.h      OsdElement / OsdConfig / OsdNode / static ParseConfig()
├── module_osd.cpp    解析 + 校验 + 生命周期 + run() + draw_frame()（S4 填肉）
└── README.md         配置字段表 + 当前进度 + 语义
src/common/preprocess/
├── frame_drawer.{h,cpp}     fill_span / put_pixel / put_chroma / draw_box / blit（S2 已实现）
└── osd_renderer.{h,cpp}     UTF-8 解码 / 换行 / 测量 / 底条（S3 填肉）
config/
└── osd.json          OSD 配置（general + channels["<id>"]，2026-12-02 起从 node.json 外置）
```

依赖方向：`pipeline_api`（含 `module_osd`）→ `frame_pool_api` + `common_api`；
RGA（`librga`）由 `pipeline_api` **PRIVATE** 链接，`evs_media` 之外的进程不加载（T8 断言 13）。

**配置来源不归本节点管**：`node.json` 里只写 `{"include": "osd.json"}`，
展开由 `NodeConfigManager::ExpandInclude()` 完成（按节点 `channel` 选 `channels[id]`，
**整段替换** `general`），`OsdNode::ParseConfig()` 收到的一直是展开后的普通对象。
口径见 `config/README.md` §5.7；为什么替换而不是合并见 `src/pipeline/module_osd/README.md` §2。

### 5.2 关键签名

```cpp
// 纯函数：不碰硬件、不起线程，T9 直接调它做断言
static bool OsdNode::ParseConfig(const std::string &config_str,
                                 OsdConfig &out, std::string &err);

// 每帧：返回 false 表示本帧一个元素都没画成（调用方只记日志，帧照常下传）
bool OsdNode::draw_frame(FrameBuffer &fb);
```

### 5.3 JSON 形状（字段全集见 [module README](../../src/pipeline/module_osd/README.md) §2）

`node.json` 里的实际写法（配置在 `config/osd.json`，`NodeConfigManager` 按 `channel` 展开）：

```json
{ "type": "osd", "name": "osd", "config": { "include": "osd.json" } }
```

展开后（= 内联写法的等价形态，`OsdNode::ParseConfig()` 实际看到的东西）：

```json
{ "type": "osd", "name": "osd",
  "config": {
    "enable": true, "src_slot": "nv12",
    "font":   { "path": ".../DejaVuSans.ttf", "size": 24 },
    "engine": { "blend": "auto", "rga_pip": true },
    "elements": [
      { "type": "text",  "text": "CAM0", "x": 16, "y": 12, "color": "#FFFFFF", "bg": true },
      { "type": "box",   "rect": [100, 200, 320, 180], "color": "#FF0000", "thickness": 3 },
      { "type": "crosshair", "x": 960, "y": 540, "size": 40 },
      { "type": "track", "rect": [640, 300, 120, 260], "label": "person 92%" },
      { "type": "pip",   "src_rect": [0,0,640,360], "dst_rect": [1280,720,640,360] }
    ] } }
```

校验口径（`ParseConfig`）：**未知字段忽略**（前向兼容），**已知字段类型 / 范围 / 枚举错整体拒**，
错误串带定位前缀（`elements[2].rect: 宽高必须 > 0（当前 0x0）`）。
上限：元素 ≤ 64、坐标 ≤ 16384、`thickness` / `padding` ≤ 64、`scale` 1~8、`alpha` 0~255。

---

## 6. 顺序（每步都能独立验收）

| 步 | 内容 | 验收判据 | 状态 |
| --- | --- | --- | --- |
| **S0** | 板端探针：RGA 各能力 + 单次耗时 + dmesg 根因 | 能力矩阵与 §2.2 一致；`imcrop` 像素校验一致 | **完成** |
| **S1** | 骨架：解析 / 校验 / 生命周期 / 工厂 / 链路接入 | `run_t9_osd.sh` ALL PASS；`run_t3_node_json.sh` 116 项全过（2026-12-02 起含 B2 的 include 展开断言）；`make run-media` 链路含 `osd0` 且正常启停 | **完成** |
| **S2** | `FrameDrawer` 像素基元：`fill_span` / `put_pixel`（Y，或 BGR888 三通道）/ `put_chroma`（每色度单元一次）/ `draw_box`（空心 + 实心 + 半透明）/ `blit`（MASK8 · RGBA · BGRA，整数最近邻） | 单元断言：四角像素、色度单元值、越界裁剪、`alpha=0/128/255` 边界、BGR888 通道序、YUV420P 三平面；320×180 整帧填充 < 20 ms | **完成**（T9 J 段 47 项，`J14` 0.13 ms/帧） |
| **S3** | `OsdRenderer` 文字排版：UTF-8 解码、换行、测量、底条、FreeType 后端 + 点阵退路 | 文本块尺寸可预测；缺字体时返回 `ERR_NOT_OPEN` 而不是崩溃 | **完成**（FreeType 取自 `install/<平台>`；缺字体 = 跳过文字 + 告警一次，T9 K7/K8 锁住；顺带修 `draw_banner()` 底条漏乘 `scale`，BUG_CASES §2.23） |
| **S4** | `draw_frame()` 接 text / box / crosshair / track / pip | 抓一帧落 `.nv12` 逐像素采样（五类元素颜色 + PiP 逐像素一致）；单帧耗时入 profiler | **完成**（T9 K 段 21 项 + `.nv12` 采样五类全中、PiP 33728 像素 0 差异、`enable=false` 负向对照全 0；1080p `osd0` 0.94~1.54 ms/帧，TESTLOG §5.37） |
| **S5** | PiP：RGA 两段式（`imcrop` → 私有 `pip_buf` → `improcess`）+ CPU 回退 + 后端计数 | 像素级比对：PiP 区域 == 源区域；**同一份输入下 RGA 与 CPU 结果整块 `memcmp` 相同**；`pip_stats()` 能证明这次是谁画的 | **完成**（T9 L 段 19 项：L5 双后端字节级一致、L6 锁 stride 16 对齐、L3b/L4 锁"该走 CPU 时必须 CPU"；真实链路 `osd0` 0.76~1.20 ms/帧、录像帧 312×172 区域 Y/UV 0 差异，TESTLOG §5.39） |

**S5 为什么要两段式**（S0 时的理解已在 S5 被推翻，见 §2.4 / BUG_CASES §2.25）：
`imcrop(src, dst, rect)` 的 `rect` **只约束源**，图像永远落到 dst 的 `(0,0)` ——
S0 之所以以为"rect 同时是源框与目标落位"，是因为当时探针的 dst 与 src 同尺寸。
PiP 要 `src(sx,sy) → dst(dx,dy)` 两个不同偏移，只能用 `improcess` 给独立的 `srect` / `drect`。
两段式顺带解决"源与目标在同一帧内重叠"的自我覆盖：第一段裁到本节点**私有** `pip_buf`
（按 PiP 尺寸懒分配、stride 16 对齐），第二段从 `pip_buf` 贴到目标偏移，两次搬移各自不相交。

---

## 7. 语义与风险

| 项 | 语义 / 风险 | 处理 |
| --- | --- | --- |
| 原地修改共享帧 | 同一块交给多个下游时，分支都看到叠加后的画面；无法"只给录像加 OSD" | README + 本文写明；需要时按 §4 改成独立输出块（依赖扇出引用计数） |
| 只支持 NV12 | `fmt != FMT_NV12`、宽高非法、无源槽位 → 本帧跳过 | `draw_frame` 返回 false，各写一次日志（`warned_*` 标志防刷屏） |
| 颜色 | 配置写 sRGB（`#RRGGBB` / `[r,g,b(,a)]`），配置期按 BT.601 有限范围转 YUV | 逐帧零转换；白 = (235,128,128)、红 = (82,90,240) |
| 字体缺失 | 文字 / `track` 标签跳过，框 / 十字 / PiP 照画 | 一次告警，不整体禁用节点 |
| 越界 | 元素坐标可超画面（多路分辨率不同是常态） | S2/S4 统一裁剪到帧边界（不裁剪就写到邻居内存 → 必须做） |
| 每帧失败容忍 | 叠加失败不应掐断视频 | 单帧失败只记日志；节点状态不变 |
| 配置热更 | 运行期**可以**改参数（S6，2026-12-02）：`hot_*` / `OsdParams` 写时复制快照，下一帧生效；退出（`stop()`）时原子回写 `config/osd.json` 的对应段 | 指令线程只改参数对象、不碰像素；校验失败整条拒绝（不半生效）；回写只在 dirty 时发生 |

---

## 8. 未做 / 已知限制（照实写）

1. **PiP 的硬件路径有两条参数下限**（S5 实测，不是可调项）：rect 宽 **< 68** 时驱动一律 EIO →
   节点直接走 CPU（`kRgaMinRectWidth`）；中转缓冲 stride 必须 **16 对齐**（`kPipBufStrideAlign`，
   68 宽按 80 分配）。超出这两条的配置功能正确、只是走 CPU；`pip_stats()` 可查
   cpu / rga / fallback 三个计数，日志里也能看到 `[osd0] PiP 后端: rga`。
   早期 S4 的"`engine.rga_pip=true` 只告警一次 S5 未接"已不存在。
2. **文字依赖 FreeType 构建开关**：`BUILD_FREETYPE_OSD=OFF`（默认）时 text / track 标签被跳过
   （告警一次），框 / 十字 / PiP 照画。字体必须来自 `install/<平台>`（板端系统只有
   `libfreetype.so.6`，没有头文件，CMake 自带 `FindFreetype` 找不到）。
3. **RGA 只验证了 `imcrop`**：colorfill / 跨格式混合 / 色彩转换在本板 EIO（§2.2），
   `engine.blend` 的 `auto/cpu/rga` 当前**三者等价**（字段留着，等 blend 路径标定通过再切）。
4. **`wrapbuffer_virtualaddr` + `imfill` 在 libRGA 内 SIGSEGV**：已记录，未深挖（非本节点路径）。
5. **本节点自己产生的动态内容**（1 Hz 时间戳、实时帧率 / 码率）未做：配置是静态的，节点不自己读系统时间。
   （**例外**：`type: "ai"` 元素画的是上游 `AiNode` 挂到块上 `"ai"` 槽位的检测结果 ——
   动态数据由别的节点产生、本节点只负责画，见 `module_osd/README.md` §12 与 `DESIGN_AI.md` §7 M2-2。
   时间戳 / 帧率这类"本节点自己算"的动态文本仍未做。）
6. **PiP 不支持缩放**：`src_rect.w/h` 必须等于 `dst_rect.w/h`；要缩放先在 VPSS/RGA 预处理里做。
7. **多分支语义**：见 §7 第一行 —— 这是设计选择，不是遗漏。
8. **配置外置的 `include` 不递归、不合并**（2026-12-02）：`include` 只能是该段唯一键；外部文件里再写
   `include` 直接拒；`channels[id]` 命中就**整段替换** `general`（屏上元素坐标是绝对像素，
   合并只会在画面上"半对半错"）。同一份 `osd.json` 被多个通道引用时，各自按自己 `channel` 展开，
   互不影响（`ExpandInclude` 逐节点调用，不改写外部文件对象）。
9. **热更只覆盖"参数"**（S6）：能改的元素/段级字段见 `module_osd/README.md` §11，**不能**在运行期
   加新的节点、改链路顺序、改 `src_slot` 之外的拓扑关系（那是 `PipelineBuilder` 的事）。
   回写会把整份 `osd.json` 按 `nlohmann::json` 的 key 顺序重排（值/注释不变、手写格式变），
   所以只在 `dirty()` 时写；崩溃（SIGSEGV / SIGKILL）不会回写。

---

## 9. 参数对象：热更与关机回写（S6，2026-12-02）

### 9.1 要解决的问题

S1~S5 的 `set_data` 是"一次编译、运行期只读"。而真实需求是：上位机发一条指令
「关掉 OSD」「只关十字」「把框改成红色」，画面下一个取到快照的帧就该变；并且**下次开机**
还是这个状态。这三件事分别对应：可写的参数对象、与绘制线程的并发、落盘。

### 9.2 方案：三层数据 + 写时复制

```
raw_ (json，与 osd.json 的段同构)  ──ParseOsdSegment──▶  snapshot_ (shared_ptr<const OsdConfig>)
        ▲                                                        │
        │ patch（拷一份→改→校验→替换）                             │ 每帧取一次（锁内拷指针）
   外部指令线程                                                run() 绘制线程
        │
        └── Persist()（原子写回 _include_file 的 _include_key 段）
```

- **为什么 raw_ 是"文件段的镜像"而不是"从结构体序列化回去"**：序列化会丢掉用户手写的
  `_comment` / 紧凑写法 / 字段顺序，还会把"没写的字段"补成显式默认值。让 raw_ 始终等于
  "文件里那段"，回写就是原样写回，只有被 patch 动的键才变化。
- **为什么快照用 `shared_ptr<const>`**：C++14 没有 `atomic<shared_ptr>`，但"锁内拷指针、
  锁外整帧使用"已经满足"整帧看到一致的一份"。写路径改的是新对象，老的快照在最后一帧用完
  后自然析构 → 天然读写分离，不需要给 `elements` 做细粒度锁。
- **为什么热更也要走同一套 `ParseOsdSegment`**：否则会出现"配置文件里写 non-legal 被拒，
  热更却能塞进去"的两套口径；`elements[2].rect: 宽必须 > 0` 这种错误串在两边完全一致，
  上位机拿到的报错格式也就统一了。

### 9.3 回写（关机落盘）

| 关注点 | 处理 |
| --- | --- |
| 什么时候写 | 只在 `dirty()`（被热更改过）且走到 `stop()` 时；没改过一个字节都不碰 |
| 写哪儿 | `_include_file` 的 `_include_key` 段（`channels/<ch>` / `general` / 整文件）；内联配置明确拒绝 |
| 怎么写 | `.tmp` → `fsync(file)` → `rename` → `fsync(dir)`；序列化后再 `json::parse` 自检一次 |
| 注释 | 旧段的 `_comment` 带进新段（不因热更丢说明） |
| 失败 | 读不到 / 原文件已不是合法 JSON / 目标段消失 → **不覆盖**，只报错（本次热更只在内存里） |

`_include_file` / `_include_key` 由 `NodeConfigManager::ExpandInclude()` 注入 —— 只有它知道
"这段配置来自哪个文件的哪一段"。命名以 `_` 开头（与 `_comment` 同类元信息），
`hot_dump()` 与 `Persist()` 都会先剔掉，不会漏进用户配置。

### 9.4 不做什么

- 不做"改完立刻广播给其它进程"：命令入口只有 MQTT 下行一条（2026-12-03 起 `evs_media` 已接，见 `src/comm/protocol/README.md` §5），**没有进程间广播**；`docs/design/DESIGN_IPC.md` 的 UDP / shm 仍是设计稿。
- 不做"崩溃也回写"：那需要每次热更后立刻 `hot_save_now()`（一次 fsync），默认不做。
- 不做运行期拓扑变更（加节点 / 改连线）：那属于重建链路，不在参数范畴。

