# module_osd —— 声明式叠加节点（OsdNode）

一句话：**配置里写"画什么"，节点每帧把 NV12 帧原地改一遍**。没有算法、没有推理，
上游给什么帧就在什么帧上画；下游（push / record / print）拿到的就是叠加后的画面。

```
vi0 → (vpss0) → osd0 → push0 → record0 → print0
                  ↑
        必须在 push 之前：push 编码的是叠加之后的画面
```

## 1. 当前进度（2026-12-02）

| 阶段 | 内容 | 状态 |
| --- | --- | --- |
| S0 | 板端探针：RGA / CPU 各路径可行性 + 单次耗时 | **已完成**（结论见 §6） |
| S1 | `module_osd` 骨架：JSON 解析 / 校验 / 生命周期 / 节点注册 / T9 验收 | **已完成** |
| S2 | `pre::FrameDrawer` 像素基元（`fill_span` / `put_pixel` / `put_chroma` / `draw_box` / `blit`） | **已完成**（T9 J 段 47 项，见 §7） |
| S3 | `pre::OsdRenderer` 文字排版（UTF-8 / 换行 / 测量 / 底条，FreeType 后端） | **已完成**（`BUILD_FREETYPE_OSD=ON` 时可用；缺字体只跳文字） |
| S4 | `draw_frame()` 接五类元素（text / box / crosshair / track / pip） | **已完成**（T9 K 段 21 项 + 帧级 `.nv12` 像素采样，见 §9） |
| S5 | PiP（RGA 两段式 `imcrop` → 私有 `pip_buf` → `improcess`，含 CPU 回退与后端计数） | **已完成**（T9 L 段 19 项 + 真实链路像素校验，见 §10） |
| S6 | 参数对象 `OsdParams`：运行期热更（`hot_*`）+ 关机原子回写 `config/osd.json` 对应段 | **已完成**（T9 M 段 65 项，见 §11） |
| S7 | `ai` 元素（M2-2）：从块上 `"ai"` 槽位读 AI 检测结果，画框 + 类名/置信度标签 | **已完成**（T9 O 段 51 项 + 实跑 `[osd0] ai 元素累计画框=N`，见 §12） |

> ★ **当前状态：`enable=true` 就真的画**。`draw_once()` 是唯一入口（`run()` 与 T9 都走它）：
> `enable=false` 或没有生效元素时**一个像素都不读写**（K2 用 `memcmp` 全帧 0 差异锁住）；
> 五类元素分别落到 `pre::FrameDrawer`（box / crosshair / track 边框 / PiP 搬移）与
> `pre::OsdRenderer`（text / track 标签）。
> 文字需要 `make CMAKE_FLAGS="-DBUILD_FREETYPE_OSD=ON"` 重新 configure（字体取自
> `install/<平台>`，板端系统只有 `libfreetype.so.6` 没头文件）；没编 FreeType 时文字类元素
> **跳过并告警一次**，同帧的框 / 十字 / PiP 照画。
> 想验证"节点接进链路不破坏视频"，把 `config/node.json` 里该节点的 `enable` 改成 `false` 即可
> （`enable=false` 时节点一个字节都不动，与不接等价）。

## 2. 配置形状

> ★ **2026-12-02 起：OSD 配置默认外置到 `config/osd.json`**，`node.json` 里只写一行引用：
>
> ```json
> { "type": "osd", "name": "osd", "config": { "include": "osd.json" } }
> ```
>
> `NodeConfigManager` 会**按该节点所属 `channel`** 展开这个文件（见 `config/README.md` §5.7）：
>
> 1. `channels["<channel>"]` 存在 → **整段用它**（通道专属参数优先级最高，且**不与 `general` 合并**）；
> 2. 否则用 `general`（通用通道参数）；
> 3. 两者都没有 → 空配置 → 节点 `enable=false`（纯透传零开销）。
>
> 为什么是"替换"而不是"合并"：OSD 的 `elements` 是**绝对像素坐标**，
> 1080p 的十字准星（960,540）套到 576p 上是错的；合并会产出"半对半错"的配置，
> 而错误只在画面上看得出来。整段替换让"谁生效"只需看一条规则。
> 路径相对 **`node.json` 所在目录**解析（不是 cwd），`include` 不能与其它配置键混写。

`set_data()` 收到的是**展开后**的节点配置（`NodeConfigManager` 包成 `{"osd": {...}}`），
所以写配置时**不要自己再包一层 osd**。展开后与内联写法完全等价：

```json
{
  "type": "osd",
  "name": "osd",
  "config": {
    "enable": true,
    "src_slot": "nv12",
    "font": { "path": "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
              "size": 24, "bitmap_path": "" },
    "engine": { "blend": "auto", "rga_pip": true },
    "elements": [
      { "type": "text", "text": "CAM0 2026-12-02", "x": 16, "y": 12,
        "color": "#FFFFFF", "bg": true, "bg_color": "#000000", "bg_alpha": 128 },
      { "type": "box", "rect": [100, 200, 320, 180], "color": "#FF0000", "thickness": 3 },
      { "type": "crosshair", "x": 960, "y": 540, "size": 40, "color": "#00FF00" },
      { "type": "track", "rect": [640, 300, 120, 260], "label": "person 92%",
        "color": "#FFFF00", "bg": true },
      { "type": "pip", "src_rect": [0, 0, 640, 360], "dst_rect": [1280, 720, 640, 360],
        "border_thickness": 2, "border_color": "#FFFFFF" }
    ]
  }
}
```

`config/osd.json` 的实际组织（真实文件里有 `_comment` 说明，这里省略）：

```json
{
  "general": {
    "enable": true,
    "font": { "size": 24 },
    "elements": [ { "type": "text", "text": "EVS", "x": 16, "y": 12 },
                  { "type": "crosshair", "x": 512, "y": 288, "size": 40 },
                  { "type": "box", "rect": [16, 40, 120, 60] } ]
  },
  "channels": {
    "0": {
      "enable": true,
      "font": { "size": 24 },
      "elements": [ { "type": "text", "text": "CAM0 1920x1080", "x": 16, "y": 12 },
                    { "type": "crosshair", "x": 960, "y": 540, "size": 40 } ]
    }
  }
}
```

> 上例即现状：`general` 是 1024x576（ch1~ch3 文件源）的参数，`channels["0"]` 是 1080p
> 摄像头的参数。ch0 走专属段时**只有 2 个元素**（没有 general 的 `box`）——
> 这正是"替换而非合并"的行为，T3 与帧级采样都在锁它。

### 2.1 段级字段

| 字段 | 类型 | 默认 | 说明 |
| --- | --- | --- | --- |
| `enable` | bool | `false` | `false` = **纯透传**（不取帧、不碰像素、零开销；与不接本节点等价） |
| `src_slot` | string | `"nv12"` | 取上游帧的槽位名。`ViNode` / `VpssNode` 都写 `"nv12"`；vpss 启用时按 `out_slot` 改 |
| `font.path` | string | `""` | ttf/otf 绝对路径；空 = 不加载矢量字 |
| `font.size` | int | `24` | 字号（像素），范围 `6~256` |
| `font.bitmap_path` | string | `""` | `.evsfont` 点阵字；矢量字失败时的退路 |
| `engine.blend` | string | `"auto"` | `auto` / `cpu` / `rga`。当前三者等价于 CPU（见 §6），留着是为日后把半透明合成切给 RGA |
| `engine.rga_pip` | bool | `true` | PiP 是否允许走 RGA（`false` = 强制 CPU 搬移；帧无 dma-buf、框宽 < 68、目标越界或驱动报错时也会自动回落 CPU，见 §10） |

**未知字段一律忽略**（前后兼容：老配置给新节点跑不会崩），但**已知字段类型/取值错就整体拒掉**（见 §5）。

### 2.2 元素通用字段

| 字段 | 类型 | 默认 | 说明 |
| --- | --- | --- | --- |
| `type` | string | — | **必填**：`text` / `box` / `crosshair` / `track` / `pip` / `ai`，其它值直接拒 |
| `enable` | bool | `true` | `false` = 保留在配置里但不生效（调试图层用） |
| `color` | string / array | 白 `#FFFFFF` | 前景色，见 §3 |
| `alpha` | int | `255` | 整体不透明度 `0~255`；255 走不透明快速覆盖，其余按 YUV 线性混合 |
| `thickness` | int | `2` | 线宽 `0~64`；空心框/十字必须 ≥ 1，实心块可 0 |
| `filled` | bool | `false` | `true` = 实心（隐私遮挡 / 半透明遮罩） |

### 2.3 六类元素各自要什么

| type | 必填 | 可选 | 语义 |
| --- | --- | --- | --- |
| `text` | `text` | `x`, `y`, `scale`(1~8), `padding`(0~64), `bg`, `bg_color`, `bg_alpha` | UTF-8 文本，`(x,y)` = 文本块**左上角**；支持 `\n` |
| `box` | `rect` | — | 矩形框；`filled=false` + `thickness` = 空心框 |
| `crosshair` | `x`, `y` | `size`(1~4096) | 十字准星，`(x,y)` = **中心**，`size` = 单侧臂长（总跨度 `2*size+1`） |
| `track` | `rect` | `label` | 目标框 + 左上角标签（检测结果可视化）；`label` 为空就只画框 |
| `pip` | `src_rect`, `dst_rect` | `border_thickness`(0~64), `border_color` | 画中画：源帧内 `src_rect` **1:1** 搬到 `dst_rect`（宽高必须相等） |
| `ai` | — | `label`(`none`/`cls`/`cls_score`/`score`), `max_labels`(1~100), `scale`, `padding`, `bg`, `bg_color`, `bg_alpha` | **动态**检测框（见 §12）：框的位置/数量来自块上 `"ai"` 槽位，配置只管怎么画 |

`rect` 写法统一是 `[x, y, w, h]`，`w` / `h` 必须 > 0，坐标上限 16384。

## 3. 颜色怎么写

两种写法，都表示 **sRGB** 分量：

```json
"color": "#FF0000"            // 字符串，#RRGGBB（大写小写都行）
"color": [255, 0, 0]          // 数组 [r,g,b]
"color": [255, 255, 255, 96]  // 数组 [r,g,b,a]：第 4 位就是 alpha（等价于另写 "alpha": 96）
```

节点在**配置期**就把 RGB 转成 BT.601 **有限范围** YUV（`pre::FrameDrawer::rgb_to_yuv`：
`Y = 0.257R + 0.504G + 0.098B + 16` 等），逐帧零转换开销。参考值：

| sRGB | YUV |
| --- | --- |
| `#FFFFFF` 白 | (235, 128, 128) |
| `#FF0000` 红 | (82, 90, 240) |
| `[0,255,0]` 绿 | (145, 54, 34) |

`bg_color`（文字底块）默认黑 `(16,128,128)`；`bg_alpha` 默认 255，暗背景下建议 128 左右。

## 4. 语义与开销

- **原地修改**：直接改 `"nv12"` 槽位里的像素，不分配新帧、不拷贝整帧（符合 HANDOFF §2.4）。
  代价：同一块若有多个下游分支，它们看到的都是叠加后的帧。
- **不掐断视频**：任何一帧叠加失败（帧格式不对、字体没加载、元素越界）只记一次日志，
  帧照常推给下游。视频断流的代价远大于少画几笔。
- **只支持 NV12**：`fmt != FMT_NV12` 或宽高非法 → 本帧跳过（`draw_frame` 返回 false）。
- **一个实例一个线程**：`set_data()` 在 `start()` 之前调用（`PipelineBuilder` 保证），运行期不改配置。
- 节点名 = `name + channel`（如 `osd0`），队列类型 `USER`，与 push / vpss / print / record 一致。

## 5. 校验口径与失败语义

**未知字段忽略**（前向兼容：老配置给新代码跑不会崩），**已知字段类型 / 范围 / 枚举错整体拒**：

```text
elements[0].rect: box 元素必须有 rect
elements[2].rect: 宽高必须 > 0（当前 0x0）
elements[1].color: 颜色字符串必须是 "#RRGGBB"（当前 "#GG0000"）
font.size: 取值 300 超出范围 [6, 256]
engine.blend: 只能是 "auto" / "cpu" / "rga"（当前 "gpu"）
```

- 「整体拒」= 节点不进运行态（`is_enabled()==false`、元素清空、帧原样透传），
  并在 `last_error()` 里留下**第一条**错误。**不存在"画了一半"的中间态**。
- `enable=false` 或过滤掉 `enable=false` 的元素后为空 → `[osd0] Osd Node 透传（enable=false）`，
  不进 `draw_frame()`、不取帧、不碰像素（零开销，与不接本节点等价）。
- 运行期单帧失败（帧不是 NV12 / 无源槽位 / 元素全越界）只写一次日志，**帧照常下传**。

## 6. 板端探针结论（2026-12-02，决定"谁画"）

完整表格与 dmesg 证据见 [DESIGN_OSD §2](../../../docs/design/DESIGN_OSD.md)，
原始输出见 [TESTLOG §5.35](../../../docs/history/TESTLOG.md)。一句话版：

| 能力 | 结论 | 用在哪 |
| --- | --- | --- |
| `imcrop` 1:1（池块 + dma-buf fd） | **可用**，像素逐行校验一致；640×360 = 0.124/0.210 ms、1080p = 0.775/1.269 ms（两次实测）。**注意 `rect` 只约束源，图像固定落 dst 原点**（S5 探针纠正，见 §10） | PiP 第一段（S5） |
| `improcess`（独立 `srect` / `drect`） | **可用**，像素一致 | PiP 第二段（S5：贴到目标偏移） |
| `imfill` / `imfillArray` / `imrectangle*` | **EIO ×6**（dmesg：`Failed to map attachment, ret[-5]`） | 不用，矩形走 CPU |
| `imblend` / `imcvtcolor`（NV12 ↔ RGBA8888） | **EIO**（只有 RGBA→RGBA 成功） | 不用，文字 / 半透明混合走 CPU |
| CPU 直写 NV12 | 320×180 整帧填充 **0.13 ms/帧**（`pre::FrameDrawer::draw_box` 实心整帧，T9 J14）；**实测 1080p**：`osd0` 两元素（text + crosshair）单帧 **0.94~1.54 ms**（`config/node.json` ch0 摄像头 1080p@30，TESTLOG §5.37） | text / box / crosshair / track |

所以 `engine.blend` 的 `auto` / `cpu` / `rga` **当前三者等价**（都走 CPU），字段保留给日后标定通过的
RGA 合成路径；`engine.rga_pip=false` 可以强制 PiP 也走 CPU（RGA 不可用时的退路）。
## 7. `pre::FrameDrawer` 契约（S2，2026-12-02）

位置 `src/common/preprocess/frame_drawer.{h,cpp}`（在 `common_api` 里，`pipeline_api` 传递依赖它）。
S4 接 `draw_frame()` 时只用这一层，不要在 `module_osd.cpp` 里直接碰 `data[]`。

| 接口 | 语义 |
| --- | --- |
| `draw_box(dst, BoxStyle)` | `rect` 与帧求交集后绘制；`filled=true` 或 `2*thickness >= w/h` → 实心；`thickness<=0` → 1；`alpha=255` 覆盖、`<255` 与底色线性混合、`0` 完全不写 |
| `blit(dst, BlitParam)` | 源 = `MASK8`（掩码当 alpha，前景色由调用方给）/ `RGBA8888` / `BGRA8888`（逐像素 RGB→YUV）；`dst_rect.w/h<=0` → 取源尺寸；整数最近邻、无插值；`blend=false` → `alpha>=128` 才画且画成不透明 |
| `rgb_to_yuv(r,g,b)` | BT.601 **有限范围**，白 = (235,128,128) |

改实现时**不要破坏**下面 6 条（每条都有 T9 断言锁着）：

1. **越界一律裁剪，不报错**：与帧无交集返回 `OK`（贴边字幕是常态）；只有空帧/缺源指针才 `ERR_INVALID_ARG`。
2. **写 Y 必须同时写色度**，否则画出来的框只有亮度变化、看着发灰。
3. **BGR888 目标不走 `locate_pixel`**：单独 3 字节/像素 + YUV→BGR 分支（本仓库 FFmpeg 头无 `extern "C"`，见 BUG_CASES B15）。
4. **半透明必须"色度单元优先遍历"**：4:2:0 的 UV 由 2×2 像素共享，逐像素读改写会把 alpha 复合 2~4 次
   → 遮挡块明显偏深（`alpha=128` 时 U 应 109，逐像素混出来是 96）。见 §8 与 BUG_CASES B22。
5. **blit 缩放只用整数最近邻**（反向映射 `sx=(x-dx)*src_w/dw`），保证每个目标像素都落在源图内。
6. **逐帧路径不 printf、不分配内存、不改 `data_size`**（缓冲与元数据归上游内存池管）。

## 8. 已知限制（S2 引入）

1. **半透明色度是"逐单元近似"**：同一 2×2 单元内若有不同 alpha / 不同颜色的像素（典型是抗锯齿字形边缘），
   整单元共用一次 UV 混合 —— box 用统一颜色；blit 取"本单元第一个被画到的像素"的颜色与 alpha。
   要逐像素精确只能先转 RGBA 合成，而本板 `imcvtcolor` NV12↔RGBA 是 EIO（§6）。
2. **`blit` 不插值**：放大只会像素复制，缩小有 aliasing。字形/图标按目标尺寸渲染，别靠缩放。
3. **YUV422P 的 `data[2]` 偏移按 420P 算法算**（`FrameBuffer::BindDataPointers` 的历史问题，`locate_pixel` 注释已标）：
   接真实 4:2:2 数据前先确认上游布局。

## 9. S4 接线的口径与实测（2026-12-02）

1. **入口唯一**：`run()` 不再自己判 `enable_`，一律走 `draw_once()`（T9 K 段直接调它，所以测试验的
   就是线上那条路径）。`enable=false` / 无生效元素 → 返回 false 且不碰任何像素（K2 `memcmp` 锁死）。
2. **元素分发只做翻译**：`draw_element()` 把 `OsdElement` 翻成 `pre::BoxStyle` / `BlitParam` /
   `TextStyle`，**不写第二套 YUV 循环**（否则裁剪与色度口径必然和 `FrameDrawer` 漂移）。
3. **PiP 的约束**：源/目标坐标 `& ~1` 偶数对齐（4:2:0 共享 UV）、源区域必须整块在帧内
   （越界整块跳过 + 告警一次）；硬件路径额外要求框宽 ≥ 68 且目标框整体在帧内，否则走 CPU；
   两条后端都先经中转（CPU：`pip_scratch_`；RGA：`pip_buf_`），所以同帧内 src/dst 重叠不会自我覆盖。
4. **逐帧路径零日志**：每种失败只允许打一次（5 个 `warned_*` 标志）。
5. **实测**（`config/node.json` ch0 1080p@30，元素 = text + crosshair）：`osd0` **0.94~1.54 ms/帧**，
   链路 29.2~30.4 fps 不掉帧（TESTLOG §5.37）。
6. **帧级验收做法**（可复用）：临时配置 `file 源 → osd → record{format=nv12}` 录 10 s，
   取一帧按颜色分类统计命中数与 bbox；`enable=false` 再录一遍作**负向对照**。
   判据要点：PiP 要求 `dst` 内部与 `src` **逐像素 0 差异**，而不是"有个框"。


## 10. S5：PiP 的 RGA 两段式（2026-12-02；2026-12-07 起实现在 platform 层）
**为什么必须两段**（S5 探针的结论，纠正了 S0 的理解）：`imcrop(src, dst, rect)` 里的 `rect`
**只约束源**，图像永远落到 `dst` 的 `(0,0)`。S0 的探针把 `dst` 开成与 `src` 同尺寸，所以
"落点 = 裁剪偏移"的假象成立。PiP 要 `src(sx,sy) → dst(dx,dy)`（两个不同偏移），只能用
`improcess` 给独立的 `srect` / `drect`：

```
帧(fd) ──crop_to_origin(srect=src_rect)──▶ pip_buf(fd, stride 16 对齐) ──blit(0,0 → drect)──▶ 帧(fd)
```

★ **2026-12-07 起这两个原语属于 platform 层的 `rga` 子库**（`plat::RgaInterface`，
`crop_to_origin()` / `blit()`，实现 `src/platform/rga/rockchip_rga.cpp`）；本节点不再 include
任何 RGA 头，`osd_rga.{h,cpp}` 已删除。换芯片（海思 TDE 等）只换 platform 层实现，本节
的门禁 / 计数 / 日志字段都不变 —— 详见 [../../platform/rga/README.md](../../platform/rga/README.md)。

私有 `pip_buf_` 顺带解决"源与目标在同一帧内重叠"的自我覆盖（CPU 路径的 `pip_scratch_` 同一个作用）。

**两条硬下限**（写死成命名常量，不是可调项）：

| 常量 | 值 | 依据 |
| --- | --- | --- |
| `kRgaMinRectWidth` | `68` | rect 宽 66 一律 `IM_STATUS_FAILED`、68 起成功；与 rect 高 / 缓冲尺寸 / stride 都无关。窄于此**直接走 CPU**，不往驱动里塞必失败的 job |
| `kPipBufStrideAlign` | `16` | 中转缓冲 `stride == w`（68）时 `imcrop` 失败；补到 80（逻辑宽仍报 68）成功且逐像素一致 |

**走 CPU 的全部门禁**（`draw_pip()`，任一条不满足就直接 CPU）：
`engine.rga_pip=false` · `fb.fd() < 0`（堆模式构建 / `BindMemory` 视图）· `rga_->ready()==false`
（platform 的 `rga` 子库没启用后端，或 `imcheckHeader()` 版本不匹配）· 框宽 `< 68` · 目标框没有整体落在帧内
（RGA 不做裁剪）· `pip_buf_` 分配失败。**两段式**任一失败 → `fallback++` + 告警一次
（带 `last_error()`）→ 本帧落回 CPU，视频不断流。

**可观测性**（T9 与排障都靠它，因为 CPU 兜底后画面同样正确）：

- 加载配置时：`[osd0] PiP 后端: rga（engine.rga_pip=true）；帧无 dma-buf 或驱动报错时自动回退 CPU`
- 代码里：`pip_backend()`（`rga` / `cpu(no-rga)` / `cpu(version-mismatch)`）、
  `pip_stats()` 返回 `{cpu, rga, fallback}` 三个计数（同线程口径）。T9 L 段就是靠它证明"这次是硬件画的"。

**实测**（TESTLOG §5.39）：T9 当时 191 项 PASS（L 段 19 项，其中 L5 把"同一份帧、同一份配置，
RGA 与 CPU 各画一次再整块 `memcmp`"当判据；S6 起全量 **256 项**，见 §11）；真实链路 `file → osd(pip 320×180) → record{nv12}`：
`osd0` **0.76~1.20 ms/帧**、24fps 不掉帧、录像帧 312×172 区域 **Y/UV 0 差异**。


## 11. 参数对象与运行期热更（S6，2026-12-02）

S1~S5 的配置是"`set_data` 一次编译，运行期只读"。要让外部指令（关 OSD / 单独关光标 /
改颜色 / 改字号）在运行期生效、并且**关机后还留着**，就必须把配置抽成对象。这一节说清
"谁可以改、怎么和绘制线程共存、怎么落盘"。

### 11.1 三层数据（`osd_params.{h,cpp}`）

| 层 | 内容 | 干什么用 |
| --- | --- | --- |
| `raw_`（json） | 与 `config/osd.json` 里的**那一段**同构，`_comment` 一并留着 | 热更只改这一层；回写就是把它写回去 → 不会把用户的紧凑写法/注释"规范化"掉 |
| `snapshot_`（`shared_ptr<const OsdConfig>`） | `raw_` 经同一套 `ParseOsdSegment` 校验后的不可变配置 | 绘制线程每帧取一次，热更时整份替换（写时复制） |
| `include_file_` / `include_key_` | `NodeConfigManager::ExpandInclude()` 注入的 `_include_file` / `_include_key` | 回写目标："哪个文件的哪一段" |

线程模型：**写路径**（外部线程）在锁内"拷一份 → 改 → 校验 → 原子替换 shared_ptr"；
**读路径**（`run()`）锁内只拷一个 `shared_ptr`。所以绘制线程永远看到完整一致的一份配置，
不会画出"改了一半的 elements"；热更失败则旧参数原样保留（不半生效）。

### 11.2 节点 API（线程安全，任意线程可调）

| 方法 | 等价 patch | 说明 |
| --- | --- | --- |
| `hot_set_enabled(bool, err*)` | `{"enable":false}` | 整节点开关；关掉后**一个字节都不读写**（T9 `memcmp` 全 0 差异） |
| `hot_set_element_enabled(selector, bool, err*)` | `{"elements":[{"select":…,"enable":…}]}` | 单独开关某个/某类元素 |
| `hot_set_element_color(selector, "#RRGGBB", err*, field)` | `{"elements":[{"select":…,"color":"#RRGGBB"}]}` | `field` ∈ `color` / `bg_color` / `border_color` |
| `hot_apply_patch(json, err*)` | — | 通用 patch（下节语义），可同时改段级与元素级 |
| `hot_dump()` | — | 当前参数的 JSON（**不含** `_include_*` 元信息），给指令回执 |
| `hot_dirty()` / `hot_include_file()` / `hot_include_key()` | — | 是否有未回写改动 / 回写目标 |
| `hot_save_now(err*)` | — | 立即回写（一般不用：`stop()` 会自动做） |

`selector` 的三种写法（`SelectorToJson`，优先级从上到下）：

1. **显式 id**：配置里写了 `"id": "center"` → `hot_set_element_enabled("center", false)`；
2. **类型名**：`text` / `box` / `crosshair` / `track` / `pip` → 该类型**全部命中**（批量）；
3. **自动 id**：没写 `id` 的元素自动叫 `<type>#<数组下标>`，如 `crosshair#1`。

> 为什么加 id：热更按"下标"寻址会随配置增删漂移；显式 `id` 是稳定名字，自动 id 至少在当前
> 参数对象里唯一且可推理。自动 id **不会**被写进配置文件（只有用户显式给过 `id` 才落盘）。

### 11.3 patch 语义

```json
{
  "enable": false,                    // 段级：整节点开关
  "src_slot": "nv12",                 // 段级：换上游槽位
  "engine": { "rga_pip": false },     // 段级：浅合并（给哪个字段改哪个字段）
  "font":   { "size": 36 },           // 段级：浅合并；字号/路径变了 run 线程才重开字体
  "elements": [
    { "select": {"id": "center"}, "color": "#FF0000", "alpha": 200 },
    { "select": {"type": "pip"}, "remove": true },
    { "type": "text", "text": "LIVE", "x": 16, "y": 60 }      // 不带 select = 追加
  ]
}
```

规则（都为了"可推理 + 不半生效"）：

- `select` 可用键：`id` / `type` / `index`（可组合，如 `{"type":"crosshair","index":0}`）；
  命中 0 条 → **整条 patch 拒绝**（err 带可用写法），不静默成功。
- 删除统一是 `"remove": true`，**在所有合并之后**才执行（先删会让后面的下标错位）；
- 追加 = 条目里没有 `select`；追加内容同样要过统一校验（缺 `rect` / 类型不对一样拒）；
- 段级未知键、`select` 未知键 → **拒绝**（控制面要挡拼写错误，不像配置文件那样"未知字段忽略"）；
- 任何一步失败 → 参数对象**一字未改**（先在副本上合并，校验通过才 `Commit`）。

### 11.4 关机回写（`stop()` 自动，原子写）

- 触发点：`OsdNode::stop()`（`~OsdNode()` 也会调，幂等）。**只有 `dirty()` 为真才写**——
  没热更过的进程不会重排文件、不会改 mtime。
- 写哪儿：`_include_file` 那张文件的 `_include_key` 那一份段（`channels/<ch>` / `general` /
  整个文件）。内联配置（`node.json` 里直接写的那段）**明确拒绝**：
  `err = "该节点的配置是内联在 node.json 里的…无法回写"`（不猜是哪一段）。
- 怎么保证不毁现场：读原文件 → 只替换目标段 → 先序列化**再解析一次自检** → `.tmp` +
  `fsync` + `rename` + `fsync 目录`。写失败/被别的进程改坏都**不覆盖**原文件。
- 细节两条（踩过才知道）：
  1. 原段的 `_comment` 会被带进新段（热更不该丢用户注释）；
  2. `nlohmann::json` 的对象是**按 key 排序**的，所以回写会把整份文件按字典序重排——
     值/注释/结构都不变，但**手写格式会变**。这也是"只在 dirty 时写"的原因之一。
- 崩溃（SIGSEGV / SIGKILL）不会回写：那是"进程没走到 stop()"，参数只留在内存里。要强一致
  的话得在每次热更后立刻 `hot_save_now()`（代价是一次 fsync）。

### 11.5 接通信的正确姿势（本次不做，只留接口）

媒体进程目前没有总线。将来 `evs_comm` 收到控制指令后的链路是：

```
MQTT/UDP 指令 → CommManager 回调（带通道名）→ 找到该通道的 OsdNode*
              → hot_apply_patch(json, &err) → 回执用 hot_dump()
```

要点：① 不要在指令线程里碰像素——只改参数对象；② 回执用 `hot_dump()` 而不是自己拼；
③ 校验失败的错误串直接回给上位机（与配置文件用的是同一套错误格式，`elements[2].rect: …`）；
④ 需要"立刻落盘"就调 `hot_save_now()`，否则等进程 `stop()`。

**实测**（TESTLOG §5.41）：T9 增 M 段 65 项 → 全量 **256 项 PASS**。含
`enable=false` 整帧 `memcmp` 0 差异、按三种 selector 开关元素、改颜色逐分量比对、
非法 patch 原子回滚、回写后"段内新值 + 注释保留 + 其它段不动 + 无 `.tmp` + 往返一致"、
以及绘制线程与热更线程并发 300 次无撕裂。

## 12. `ai` 元素：OSD 画 AI 检测框（M2-2，2026-12-06）

一句话：**框从哪来由上游决定，画成什么样由本节点决定**。`type: "ai"` 的元素不再读
配置里的 `rect`，而是每帧去块的 `"ai"` 槽位取 `AiResult`，对里面每个 `DetBox`
画边框，再按 `label` 规则拼一行字（类名 / 置信度）。

```
vi → vpss → ai（推理 8 fps，每帧把 latest 挂到块的 "ai" 槽位）
                → osd（ai 元素：读槽位 → 遍历 boxes → 框 + 标签）
                     → push / record（编码的是叠加后的画面）
```

### 12.1 为什么走"槽位"而不是给节点之间加指针

| 方案 | 代价 | 结论 |
| --- | --- | --- |
| `OsdNode` 持有 `AiNode*` | 两个节点互相知道对方存在；链路重建 / 热更时指针随时失效；跨通道复用要额外映射 | ✗ |
| 全局注册表（channel → AiResult） | 多一层生命周期管理，且绕开了"块即数据载体"这个已有约定 | ✗ |
| **块上的 `"ai"` 槽位** | 零新增结构：`AiNode` 本来就要挂（`set_ptr<AiResult*>(kAiResultSlot, …)`），`OsdNode` 只 `data<AiResult*>()` 读 | ✓ |

槽位名两侧共用 `ai_types.h` 的 `kAiResultSlot`：一边写 `"ai"`、一边读 `"ai "` 这种
拼写错误在运行期只会表现成"画不出框"，很难查 —— 用常量把这个可能性消掉。

`AiNode` **每帧**都覆盖槽位（不只是发生推理的那一帧），所以 OSD 每帧都能读到
"当前最近一次"结果；8 fps 检测 → 30 fps 画框的连续性由 M2-1 的跟踪补帧在 AI
侧解决（本元素只是把 boxes 原样画出来）。

### 12.2 配置与字段

```json
{
  "id": "ai",
  "type": "ai",
  "enable": true,
  "color": "#00FF00",      // 框与标签同色
  "thickness": 2,
  "label": "cls_score",    // none / cls / cls_score / score
  "max_labels": 10,        // 最多给前 N 个框画标签（框全部画）
  "scale": 1,
  "bg": true,              // 标签铺黑底块（暗背景下更好读）
  "bg_color": "#000000",
  "bg_alpha": 160,
  "padding": 3
}
```

| 字段 | 默认 | 说明 |
| --- | --- | --- |
| `label` | `cls_score` | `none` = 只画框；`cls` = `person`；`cls_score` = `person 0.87`；`score` = `0.87`。**是枚举，不是任意文本**（静态文字用 `text` 元素） |
| `max_labels` | `10` | 20 个框各带一行字会盖住半个画面，所以"框全画、字只画前 N 个" |
| 其余 | 同 `track` | `color` / `alpha` / `thickness` / `filled` / `scale` / `bg*` / `padding` 语义与 `box`/`track` 完全一致 |

标签排版与 `track` 元素同口径：**框外上方优先**，上方放不下（贴顶目标）就挪到框内顶部。

### 12.3 两类"没东西可画"，都不算错

| 情况 | 行为 | 日志 |
| --- | --- | --- |
| 块上没有 `"ai"` 槽位（上游没接 AiNode / 接在 osd 之后） | 该元素跳过，其它元素照常 | 连续 60 帧（30 fps ≈ 2 s）都没有才告警一次 —— 冷启动头几百毫秒 AI 还没出结果，那期间空槽位是正常的 |
| 有槽位但 `boxes` 为空（画面里没目标） | 同上，**不**触发"一个元素都没画成"的告警 | 无（这是正常业务状态） |

第二条特意在 `draw_frame()` 里提前 `continue` 而不是让它返回 `false`：否则只配了
一个 `ai` 元素的节点会在"画面里没人"时每帧误报一次告警。

### 12.4 与 `config/ai.json` 的 `draw.enable` 的关系（**二选一**）

同一条链路上有两处能画框：

| 谁画 | 优点 | 代价 |
| --- | --- | --- |
| `ai.json` 的 `draw.enable=true`（`AiNode` 自己在 Y 平面画） | 不走 OSD 参数对象；能画 M2-1 的**外推框**（30 fps 平滑） | 只有框，没有文字（AI 节点不引字体） |
| `osd.json` 的 `ai` 元素（本节） | 有类名/置信度文字；颜色/线宽/开关可热更；元素顺序可控（能压在静态文字下面） | 画的是**槽位里的检测原框**（8 fps 的位置），不平滑 |

**两个都开 = 同一个框画两遍**（颜色不同时能看到双线）。所以 `config/osd.json` 里
这个元素默认 `enable: false`，注释里写明"打开时把 `ai.json` 的 `draw.enable` 设 false"。

### 12.5 已知限制（诚实记录）

1. **没有 track id 标签**：`AiResult` 里不带轨迹 id（M2-1 的 `TrackManager` 只在 AI
   节点内部用），要给框编号得先扩 `report.detect` 的协议（`media.json` codegen）。
2. **坐标必须是同一帧的坐标系**：`DetBox` 是"AI 看到的那一帧"的像素坐标。当前
   链路 `ai` 与 `osd` 在同一个块上（同一帧），所以直接用；将来若把 OSD 放到另一个
   缩放分支（子码流 M2-3），必须按比例换算，**不能**让本元素去猜。
3. **每帧一次哈希查找**：`cfg->needs_ai()` 为真时才查（不配 `ai` 元素 = 零额外开销）；
   配了的话是一次 `unordered_map` 查找（~50 ns 量级），在 `osd0` 段的 0.05 ms 里可忽略。
4. **字体不可用只画框**：与 `text`/`track` 一致（告警一次后跳过文字）。

### 12.6 验收（T9 O 段 51 项 + 实跑）

| 组 | 守什么 |
| --- | --- |
| O1~O5 | 解析默认值 / `label` 四取值 / 非法 `label` 被拒 / `max_labels` 边界 / 空心框线宽 |
| O6 | 热更 `selector:"ai"` 命中（类型表从 5 项扩到 6 项时最容易漏的一处） |
| O7 | `needs_ai()` 只看生效元素（`enable=false` 不该让节点去读槽位） |
| O8~O9 | COCO 类名表 + 越界兜底；`OsdAiLabelText` 四种模式的字符串 |
| O10~O11 | 无结果 / 空 boxes → **帧 0 字节改动**、返回 `false` |
| O12~O13 | 框角像素 = 元素颜色、框内原样、几何与 `DetBox` 一致；多框计数跨帧累加 |
| O14 | 越界框交给 `FrameDrawer` 裁剪，不崩 |
| O15 | `enable=false` 时喂结果也不动像素 |

实跑（TESTLOG §5.73）：`vi=test1.mp4(1024x576@24) → vpss → ai → osd`，
`ai.json` 的 `draw.enable=false` + `osd.json` 的 `ai` 元素 `enable=true`，
日志 `[OsdNode] … ai=1` → `[osd0] ai 元素累计画框=N 个（已处理 300 帧）` →
`FreeMem 释放 50 块 / 150 槽位`、`RC=0`。


