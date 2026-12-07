#ifndef MODULE_OSD_H
#define MODULE_OSD_H

// ============================================================
// OsdNode —— 声明式叠加节点（JSON 描述要画什么，节点逐帧往上画）
//
// 配置形状（set_data 收到的是 {"osd": {...}}，由 NodeConfigManager 包好）：
//   {
//     "enable":    true,            // false = 纯透传（零开销，与不接本节点一致）
//     "src_slot":  "nv12",          // 上游帧槽位（ViNode / VpssNode 都写 "nv12"）
//     "font":      { "path": "/usr/share/fonts/truetype/ubuntu/Ubuntu-M.ttf",
//                    "size": 24, "bitmap_path": "" },
//     "engine":    { "blend": "auto", "rga_pip": true },
//     "elements":  [ ... ]
//   }
//
// 元素类型（"type"）：
//   text      —— 一段 UTF-8 文本，(x,y) 是文本块左上角；支持 '\n'
//   box       —— 矩形框 / 实心遮挡块
//   crosshair —— 十字准星（(x,y) 是中心，size 是单侧臂长）
//   track     —— 目标框 + 标签（检测结果可视化：框 + 左上角文字）
//   pip       —— 画中画：把 src_rect（源帧内）1:1 搬到 dst_rect（同尺寸）
//
// 颜色写法：字符串 "#RRGGBB"，或数组 [r,g,b] / [r,g,b,a]（r/g/b/a 都是 0~255，
//   注意这里是 **sRGB** 分量，节点内部按 BT.601 有限范围转成 YUV 后再写进 NV12；
//   链路全程 NV12，所以颜色只在配置期换算一次，逐帧零转换开销）。
//
// 逐帧开销的分工（依据 2026-12-02 板端 S0/S0-b 探针，原始记录见 TESTLOG §5.35）：
//   | 动作 | 实现 | 实测 |
//   | --- | --- | --- |
//   | 1:1 搬移（PiP） | **RGA 两段式**（`imcrop` 源→私有 `pip_buf`，再 `improcess` `pip_buf`→目标；CPU 兜底） | 单次 imcrop 实测：640x360 = 0.124 / 0.210 ms、1080p = 0.775 / 1.269 ms（30 次平均，两段式 ≈ 两倍） |
//   | 画矩形 / 十字 / 文字 / 标签 | CPU 直接写 NV12（不透明 = 覆盖；半透明 = YUV 线性混合） | 未实测（S2 接 NodeProfiler 再记；量级估算 < 0.1 ms/块，受内存带宽限制） |
//   | RGA 填充（imfill / imfillArray / imrectangle*） | **不能用**：本板 6 个变体全部 EIO，dmesg 直指 `Failed to map attachment, ret[-5]` + `rga_mm_map_dma_buffer core[4]`（dma-buf 映射失败，不是参数错） | 全线失败 |
//   | RGA 跨格式（imcvtcolor NV12↔RGBA / imblend RGBA→NV12） | **不能用**：同为 EIO —— 只有 RGBA→RGBA 同格式 imblend 成功，对 NV12 帧没有意义 | 全线失败 |
// 所以「只有 PiP 走硬件」，其余一律 CPU —— 这是实测约束，不是偏好。
//
// 与 pre:: 的关系：文字排版（UTF-8 解码 / 换行 / 测量 / 底条）用 pre::OsdRenderer，
//   像素写入用 pre::FrameDrawer（本节点不自己写 YUV 循环，避免第二套绘图代码）。
//   二者都是「往已有内存里写」，不分配帧内存，符合 HANDOFF §2.4。
//
// 放置位置：vi → [vpss] → osd → push → record → print
//   osd 必须在 push 之前（push 编码的是 osd 之后的画面）；
//   块是「原地修改」——本节点直接改 "nv12" 槽位里的像素，下游看到的就是叠加后的帧。
//   代价：同一块若有多个下游分支（如 print + push 并行），它们看到的都是叠加后的帧。
//
// 线程模型：
//   · 绘制：一个节点实例只有一个 run() 线程；
//   · 配置：set_data 在 start() 之前调用（PipelineBuilder 保证）；
//   · 热更：hot_* 可以被**任意线程**在运行期调用（未来的通信指令入口就是这里）——
//     参数对象 OsdParams 内部写时复制，绘制线程每帧取一次快照，不会读到半份配置；
//   · 落盘：stop() 时若参数被改过，自动回写 config/osd.json 的对应段（见 osd_params.h）。
// ============================================================

#include "pipeline_node.h"
#include "frame_buffer.h"        // PiP 中转缓冲（FrameBuffer pip_buf_）需要完整类型
#include "osd_params.h"          // 数据结构（OsdElement / OsdConfig）+ 参数对象 OsdParams
#include "osd_renderer.h"        // 文字排版门面（UTF-8 / 换行 / 测量 / 底条）
#include "preprocess_define.h"
#include "rga_interface.h"       // 平台层硬件 2D（PiP 两段式）；头里无 im2d / RGA 类型

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// AI 检测结果（M2-2 的 "ai" 元素要用）：只前置声明 —— 本文件的接口只出现
// `const AiResult *`，完整定义在 module_osd.cpp（include "osd_ai_draw.h"）里用到。
// 这样"只是接了 OSD、没接 AI"的使用者不必顺着包含链去读 ai_types.h。
struct AiResult;

// 叠加元素 / 字体 / 引擎 / 整份配置的数据结构搬到了 osd_params.h ——
// 参数对象 OsdParams 要在同一层做「解析 → 校验 → 热更 → 回写」，
// struct 与它放在同一个文件才不会出现两份定义。这里 include 进来，外部用法不变
// （T9 / node_factory 只需 include "module_osd.h"）。

// 一个叠加元素（OsdElement）、字体配置（OsdFontCfg）、引擎配置（OsdEngineCfg）、
// 解析后的整份配置（OsdConfig）、参数对象（OsdParams）都在 osd_params.h 里。

class OsdNode : public PipelineNode
{
public:
  OsdNode();
  ~OsdNode() override;

  void start() override;
  void stop() override;
  void create(int channel_id, const std::string &name) override;
  void set_data(const char *config) override;

  // ---- 供 T9 验收与诊断用的只读访问（set_data 之后、start 之后调用都安全）----
  bool is_enabled() const;            // 参数对象里的 enable（快照）
  size_t element_count() const;       // 生效元素数（enable=true）
  std::string last_error() const;
  OsdConfig config() const;           // 当前快照的拷贝（诊断用，别每帧调）

  // ---- 单帧绘制入口（S4）----
  // run() 每帧调它；T9 的 K 段也直接调它做像素断言（不需要起线程 / 内存池 / 字体）。
  // 语义与 run() 的透传分支一致：未启用或没有生效元素 → 返回 false 且**原帧一个
  // 字节都不动**；否则逐元素画，返回 true 表示至少画上了一个。
  bool draw_once(FrameBuffer &fb);

  // 同一入口的带检测结果版本（M2-2）：ai != NULL 时 "ai" 元素才有东西可画。
  //   为什么不做成"节点从槽位自己取"：draw_once 是**纯帧 + 配置**的接口，
  //   不持有块；T9 断言像素时构造一个 AiResult 就够，不必伪造内存池和 MemMeta。
  //   run() 里才是"从块上取槽位 → 调这个重载"（见 module_osd.cpp）。
  bool draw_once(FrameBuffer &fb, const AiResult *ai);

  // ---- "ai" 元素（M2-2）的累计产出 ----
  // 为什么单独暴露：画面上"有没有框"只能靠肉眼/抓帧，但"OSD 到底画了几个框"
  //   必须有数字证据（实跑日志 + 测试断言都靠它），否则无法区分
  //   "AI 没检测到目标"与"OSD 没读到槽位"。
  unsigned long ai_box_total() const { return ai_box_total_; }

  // ---- PiP 后端统计（S5）----
  // 为什么要暴露：PiP 有"硬件 / 回退 CPU / 走 CPU"三条路，日志只打印第一次失败的原因，
  // 测试与排障需要知道**到底走了哪条**——否则"看起来画对了"可能是 RGA 失败后 CPU 补的。
  struct PipStats
  {
    unsigned long cpu = 0;      // 走 CPU 搬移（rga_pip=false，或帧没有 dma-buf fd）
    unsigned long rga = 0;      // 两段式 RGA 全部成功
    unsigned long fallback = 0; // 尝试过 RGA 但失败（参数越界 / 驱动报错）→ 本帧回落 CPU
  };
  PipStats pip_stats() const;

  // RGA 后端状态："rga" / "cpu(no-rga)"（构建未开）/ "cpu(version-mismatch)"（头库版本不符）
  const char *pip_backend() const;

  // 配置解析 + 校验（纯函数，不碰硬件、不起线程；T9 直接调它做断言）
  //   config_str：{"osd": {...}} 形态的 JSON 字符串（与 set_data 的入参一致）
  //   成功返回 true 并填 out；失败返回 false 并把原因写进 err（形如
  //   "elements[2].rect: 宽必须 > 0（当前 0）"），out 内容不保证。
  static bool ParseConfig(const std::string &config_str, OsdConfig &out,
                          std::string &err);

  // ==========================================
  // 运行期热更（线程安全；未来的通信指令入口直接调这些，不用重建节点）
  //
  // 语义：改的是**参数对象**（OsdParams），下一个取到快照的帧就生效（run 线程每帧
  // 取一次），不需要重配链路、不需要重建节点。校验失败返回 false 且参数一字未改。
  // 成功时节点会打印一行 `[osd0] 热更: ...`，并把 dirty 标记置上 —— 进程退出
  // （stop()）时自动回写 config 里对应的那段 JSON。
  // ==========================================
  bool hot_set_enabled(bool on, std::string *err = NULL);
  // selector：元素 id（显式 id 或自动 id "crosshair#1"）或类型名（该类型全部命中）
  bool hot_set_element_enabled(const std::string &selector, bool on,
                               std::string *err = NULL);
  // field：color / bg_color / border_color
  bool hot_set_element_color(const std::string &selector, const std::string &rgb,
                             std::string *err = NULL,
                             const std::string &field = "color");
  // 通用 patch：{"enable":..,"src_slot":..,"font":{..},"engine":{..},"elements":[..]}
  bool hot_apply_patch(const std::string &patch_json, std::string *err = NULL);

  std::string hot_dump() const;             // 当前参数 JSON（回执 / 调试）
  bool hot_dirty() const;                   // 有没有未回写的改动
  std::string hot_include_file() const;     // 回写目标文件（空 = 内联，无法回写）
  std::string hot_include_key() const;      // 回写目标段（channels/0 / general / 空）
  bool hot_save_now(std::string *err = NULL); // 立刻回写（一般是 stop() 自动做）

private:
  void run();

  // 在一帧上画完所有元素（cfg 是本帧的快照，ai 是本帧的检测结果或 NULL）。
  // 返回 false 表示本帧一个元素都没画成
  // （调用方只记日志，帧照常往下游走 —— 叠加失败不该掐断视频）。
  bool draw_frame(FrameBuffer &fb, const OsdConfig &cfg, const AiResult *ai);

  // 单个元素分发（配置 → pre:: 结构体 → S2 原语）。返回 true = 真的画上了
  bool draw_element(FrameBuffer &fb, const OsdConfig &cfg, const OsdElement &e,
                    const AiResult *ai);

  // 文本类元素（TEXT / TRACK 的标签）。字体不可用时告警一次并返回 false
  bool draw_text_element(FrameBuffer &fb, const OsdElement &e, int x, int y,
                         const std::string &text);

  // PiP：帧内 1:1 搬移（RGA 两段式；帧无 dma-buf 或 RGA 失败时回退 CPU）
  bool draw_pip(FrameBuffer &fb, const OsdConfig &cfg, const OsdElement &e);

  // PiP 的 CPU 搬移（S4 的实现，原样保留作兜底）：
  //   源/目标坐标偶数对齐 + 整块先进 pip_scratch_ 再回写（同帧重叠也不自我覆盖）。
  bool pip_copy_cpu(FrameBuffer &fb, int sx, int sy, int w, int h, int dx, int dy, int vx0,
                    int vy0, int vx1, int vy1);

  // 确保 PiP 中转缓冲是 w×h 的 DRM 缓冲（尺寸变化才重分配；非 DRM 后端返回 false）
  bool ensure_pip_buf(int w, int h);

  // 打开字体：先 ttf，再退到点阵字；都没有则文字类元素全部跳过（只告警一次）
  void open_font(const OsdFontCfg &font);

  // 字号 / 字体路径变了才重开字体（热更改了 font 时生效；run 线程内调用）
  void maybe_reload_font(const OsdConfig &cfg);

  // 热更成功后的统一日志（打印 enable / 生效元素数 / 命中细节由调用方给）
  void log_hot_update(const std::string &what);

private:
  std::atomic<bool> running_;
  std::thread thread_;

  mutable std::mutex cfg_mtx_;      // 只保护 last_error_（参数本身由 OsdParams 保护）
  std::string last_error_;
  OsdParams params_;                // 参数对象：raw JSON + 编译快照 + 回写目标

  // 运行期状态（只在 run() / draw_once() 的调用线程访问）
  OsdFontCfg font_applied_;         // 最近一次真正加载的字体（与快照比对，变了才重开）
  pre::OsdRenderer text_renderer_;  // 文字排版（字体未就绪时 draw_text 返回 ERR_NOT_OPEN）
  pre::FrameDrawer drawer_;          // 无状态像素原语（框 / 十字 / 贴图）
  std::vector<uint8_t> pip_scratch_; // PiP CPU 搬移的中间缓冲（懒分配、跨帧复用）
  // PiP 的硬件 2D 后端（platform/rga 子库；编译期/运行期都会自检）。
  // 用接口指针而不是具体类：换平台只换 CreateRga() 的实现，本文件不用改。
  std::unique_ptr<plat::RgaInterface> rga_;
  FrameBuffer pip_buf_;              // PiP 的 DRM 中转缓冲（S5，懒分配，随对象释放）
  unsigned long pip_cpu_count_ = 0;
  unsigned long pip_rga_count_ = 0;
  unsigned long pip_fallback_count_ = 0;
  unsigned long ai_box_total_ = 0;  // "ai" 元素累计画上的框数（M2-2，诊断用）
  unsigned long ai_miss_ = 0;       // 连续多少帧块上没有 "ai" 槽位（宽限期用）
  unsigned long frame_no_ = 0;      // 已处理帧数（AI 诊断行按它定节奏）
  bool font_ready_ = false;         // 字体可用且确实有文字类元素
  bool warned_no_src_ = false;      // 块上没有源帧槽位
  bool warned_bad_frame_ = false;   // 帧不是可写的 NV12
  bool warned_no_font_ = false;     // 有文字元素但字体不可用
  bool warned_no_draw_ = false;     // 本帧一个元素都没画成
  bool warned_text_fail_ = false;   // 文字绘制返回非 OK
  bool warned_pip_rga_fail_ = false; // RGA 两段式失败（打印一次原因后回退 CPU）
  bool warned_pip_buf_ = false;     // 中转缓冲分配失败
  bool warned_pip_src_ = false;     // PiP 源区域越界
  bool warned_no_ai_ = false;       // 有 ai 元素但块上没有 "ai" 槽位（上游没接 AiNode）
};

#endif // MODULE_OSD_H
