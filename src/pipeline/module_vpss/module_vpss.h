#ifndef MODULE_VPSS_H
#define MODULE_VPSS_H

#include "frame_buffer.h"
#include "image_preprocessor.h" // pre::ImagePreprocessor / pre::PreprocessConfig
#include "pipeline_node.h"
#include "rga_interface.h" // 平台层硬件 2D：电子变倍 = 一次 blit（裁 ROI + 放大 + 色转）

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// ==========================================
// VpssNode：流水线中间的图像处理节点（格式转换 + 叠加）
//
//   vi(采集) --> vpss(本节点) --> push(编码推流) --> print(耗时统计)
//
// 生命周期三段式，与 ViNode / PushNode / PrintNode 完全一致：
//   create()      起名字 + 建队列（中间节点用 USER 队列）
//   set_data()    解析 JSON 的 "vpss" 段，必须在 start() 之前调用
//   start()/stop() 起停工作线程；run() 是工作线程主循环
//
// 数据流约定（改之前先读 HANDOFF §2.4）：
//   1. 不 new 块、不额外申请块：上游把源帧挂在块的 src_slot（默认 "nv12"）槽位上，
//      本节点把处理结果写进**自己持有的**输出帧（ring），下游按 out_slot 取；
//   2. 下游取法：block->_memMeta->data<FrameBuffer *>("vpss_out")；
//      想直接喂现有 PushNode，把 push 的 src_slot 配成 "vpss_out"（默认 "nv12" = 全幅）；
//   3. 取块必有归还：run() 任何分支的出口都必须 m_queue.release(block)；
//   4. 输出帧是**节点自持的 out_frames 帧环形**（2026-12-08 从"每块一份"改过来）：
//      见 next_out_frame() 与 README §2.1 —— 每块一份会把池子里的每一块都撑出一份
//      1080p（64 × 2.97 MiB ≈ 190 MiB 常驻），环形只占 out_frames × 一帧。
//
// 电子变倍（2026-12-08，用户提出「RGA 里有没有变倍的函数」→ 结论：blit 就是）：
//   RGA 的 blit(src, srect, dst, drect) 在 srect 与 drect 尺寸不同时即为缩放，
//   所以**不新增任何 RGA 原语**（rga_interface.h §"只有两个原语"），
//   取源帧中以 (cx,cy) 为中心的 src/ratio 大小矩形，放大回整幅：
//     · 输出尺寸恒等于源尺寸 ⇒ push / record / osd 的分辨率配置一行都不用改；
//     · 一次 improcess 同时完成 裁 + 放 + 色转，CPU 不碰像素（实测 1.7 ms/帧@1080p，
//       单次放大上限 7×：8× 被驱动拒单，见 TESTLOG 2026-12-08 探针）；
//     · 平台无 RGA（null 后端 / BUILD_RGA=OFF）→ 变倍自动关闭并告警一次，
//       节点退回各自原有行为（透传 / 转码），不把链路拖死。
//
// 配置示例（config/node.json 里 ch0 的 vpss 段）：
//   "vpss": {
//     "enable": true,           // false = 纯透传（默认，接进链路不影响现有行为）
//     "src_slot": "nv12",       // 上游源帧所在槽位
//     "out_slot": "vpss_out",   // 本节点输出帧挂载的槽位（push.src_slot 要指过来）
//     "dst_fmt": "",            // nv12|yuv420p|yuv422|bgr888，空 = 不转码
//     "align": 16,              // 输出 stride 对齐
//     "zoom": { "ratio": 2.0, "cx": 0.5, "cy": 0.5 },  // 电子变倍（1.0 = 关闭）
//     "out_frames": 12,         // 自持输出帧数（环形深度，见 README §2.1）
//     "preprocess": { ... }     // 直接转交 pre::PreprocessConfig（字体/画框/文本）
//   }
// ==========================================
class VpssNode : public PipelineNode
{
public:
  VpssNode();

  ~VpssNode() override;

  // 重写基类的核心生命周期接口
  void start() override;
  void stop() override;
  void create(int channel_id, const std::string &name) override;
  void set_data(const char *config) override;

  // 当前输出帧槽位名（供同进程内其它模块查询，例如按需接不同的下游）
  const std::string &out_slot() const { return out_slot_; }

  // 变倍 ROI（纯函数，T15 直接断言）：源帧中以 (cx,cy) 归一化坐标为中心、
  // 宽高为 src/ratio 的矩形，偶数对齐并夹紧在帧内；ratio<=1 或参数非法 → 空矩形。
  // 放 public 是为了让 test_vpss 能复用**同一份**实现（复制一份断言只证明测试自己是对的）。
  static plat::RgaRect ZoomRoi(int src_w, int src_h, double ratio, double cx,
                               double cy);

  // ==========================================
  // 运行期热更（线程安全；通信指令 `zoom.ratio` 走这里，2026-12-09）
  //
  // 语义：hot_* **只写期望值**，由 run() 线程在下一帧开头落地（reconcile_zoom()）。
  // 为什么不能在这里直接改：
  //   · 建 RGA 实例 / 改 zoom_enabled_ / 改 need_process_ 都是"能力位"，
  //     run 线程正在用它们决定本帧走哪条分支；
  //   · 跨线程改这些标志 = 半状态（hot 线程刚置 need_process_=true，run 线程
  //     正好读到旧 zoom_enabled_），表现为"偶尔一帧黑 / 偶尔不变倍"，最难查。
  // 所以约定：hot 线程写 zoom_want_*（带锁）→ 置 zoom_pending_ → run 线程
  // 在帧边界一次性落地（此时它本来就没在用这些值）。
  //
  // 返回 false 的两种情形（**期望值一字不改**）：取值非法；RGA 后端已确认不可用。
  // 节点 enable=false（纯透传）时同样返回 false —— 别让调用方以为"命令成功了"。
  // ==========================================
  bool hot_set_zoom(double ratio, double cx, double cy, std::string *err = NULL);
  // 通信指令的统一入口：{"zoom":{"ratio":2.5,"cx":0.5,"cy":0.5}}（只给 ratio 也行）
  bool hot_apply_patch(const std::string &patch_json, std::string *err = NULL);

  // 当前**期望**的倍率（日志 / 回执 / 测试用）。是否已经落地看日志那行
  // "电子变倍已就绪 / 不可用"，以及 hot_zoom_backend()。
  double hot_zoom_ratio() const;
  // RGA 后端可用性："unknown"（还没落地过）/ "ready" / "unavailable"
  const char *hot_zoom_backend() const;

private:
  // 内部工作线程函数
  void run();

  // 把"期望值"落地成本帧真正使用的参数（只在 run 线程调用）。
  // 需要时建 RGA 实例、重算 need_process_，并把结果打进日志。
  void reconcile_zoom();

  // need_process_ 的唯一算法（open_preprocessor / reconcile_zoom 共用一份；
  // 两处各写一遍迟早漏掉一项，见 BUG_CASES B55 同型问题）
  void recompute_need_process();

  // 把 "preprocess" 段解析成 pre::PreprocessConfig 并 open 预处理门面。
  // 失败只降级为透传，不影响上下游（联调期最怕一个节点把整条链路拖死）
  void open_preprocessor();

  // 电子变倍：建 RGA 实例并确认后端可用；后端不可用时把 zoom_enabled_ 拉回 false
  // 并告警一次（节点退回原有行为），所以必须在 open_preprocessor() 之前调用 ——
  // need_process_ 要用 zoom_enabled_。
  void open_zoom();

  // 取上游写好的源帧；块里没有该槽位时返回 nullptr
  FrameBuffer *get_src_frame(pool::MemBlock *block);

  // 取本轮用的输出帧：首次（或源分辨率/格式变化时）按需分配 out_ring_size_ 个，
  // 之后按帧序环形复用；并把该帧以**借用**方式挂到块的 out_slot 槽位上
  // （FrameRef：槽位不拥有它，节点自己 release_out_frames() 释放）。
  FrameBuffer *next_out_frame(pool::MemBlock *block, const FrameBuffer &src);

  // 透传分支也要把**本帧**挂到 out_slot_ 上（借用源帧，零拷贝零额外内存）。
  //
  // 为什么必须有（BUG_CASES B58）：槽位挂在**池化块**上，而 MemBlock::reset()
  // 不清槽位，所以"这帧不挂"不等于"下游取不到" —— 下游取到的是这块上一轮挂的
  // 那张旧 FrameRef（指向变倍环里的某一帧，内容永远停在关变倍那一刻）。
  // 表现为 ratio 降到 1.0 后推流画面卡在最后一帧，而下游一行告警都不打
  // （它确实"取到了帧"，只是取到了旧的）。
  // 契约：只要 enable_ 为真，out_slot_ **每帧**都指向本帧（处理过 → 输出帧环；
  // 未处理 → 源帧本身）。enable_=false 时不挂（下游按既有语义回退 nv12）。
  void mount_src_as_output(pool::MemBlock *block);

  void release_out_frames();

  // ===== 关键实现：本节点真正干活的地方（当前 = 电子变倍 + 可选叠加）=====
  bool process_frame(pool::MemBlock *block, FrameBuffer *src, FrameBuffer *dst);

private:
  std::atomic<bool> running_;
  std::thread thread_;

  json cfg_;
  std::mutex cfg_mtx_;

  // ---- 由 set_data 解析得到（运行期不再变更，改配置请重启节点）----
  bool enable_ = false;                  // false: 纯透传，不建输出帧、不做任何处理
  std::string src_slot_ = "nv12";        // 上游源帧槽位（ViNode 写的就是这个名字）
  std::string out_slot_ = "vpss_out";    // 输出帧槽位
  PixelFormat dst_fmt_ = PixelFormat::FMT_UNKNOWN; // UNKNOWN = 只叠加不转码
  int align_ = 16;                       // 输出 stride 对齐

  // ---- 电子变倍（2026-12-08）----
  //   ratio <= 1 / 未配置 → 关闭；上限 kMaxZoomRatio 见 .cpp（实测 7× 可用、8× 拒单）。
  double zoom_ratio_ = 1.0;
  double zoom_cx_ = 0.5;
  double zoom_cy_ = 0.5;
  int out_ring_size_ = 12;       // 自持输出帧数（环形深度）
  bool zoom_enabled_ = false;    // ratio>1 且 RGA 后端就绪才为 true
  std::unique_ptr<plat::RgaInterface> rga_;

  // ---- 运行期热更的"期望值"（2026-12-09，通信指令 zoom.ratio）----
  //   写在 hot 线程（带锁），读在 run 线程（reconcile_zoom 一次性取走）。
  //   ★ 为什么不复用上面三个 effective 值：process_frame 每帧都在读它们，
  //     跨线程写它们就是数据竞争；分成"期望 / 生效"两套后，竞争面只剩锁内拷贝。
  mutable std::mutex zoom_mtx_;
  double zoom_want_ratio_ = 1.0;
  double zoom_want_cx_ = 0.5;
  double zoom_want_cy_ = 0.5;
  std::atomic<bool> zoom_pending_;   // 有新的期望值待落地（run 线程 exchange(false)）
  // RGA 后端可用性三态（0 未知 / 1 就绪 / 2 不可用）：
  //   开放它是为了让 hot_set_zoom 能**诚实拒单** —— 后端不可用时返回 true 等于
  //   "命令成功但什么都没发生"，那正是本项目最怕的静默失效。
  std::atomic<int> zoom_backend_;

  // 输出帧环（节点自持：stop() / 析构里 release_out_frames() 统一还）
  std::vector<FrameBuffer *> out_frames_;
  size_t out_index_ = 0;
  int out_w_ = 0;                // 已分配环的宽高/格式（源变了就整环重建）
  int out_h_ = 0;
  PixelFormat out_fmt_ = PixelFormat::FMT_UNKNOWN;

  // "preprocess" 段的原始 JSON（等 parse_config 实现后由它解析成 pre_cfg_）
  std::string pre_json_;

  pre::PreprocessConfig pre_cfg_;
  pre::ImagePreprocessor pre_;

  // ---- 运行期状态 ----
  bool pre_opened_ = false;   // 预处理门面是否可用（false => 不做 CPU 转码/叠加）
  bool need_process_ = false; // 是否配了变倍 / 转码 / 叠加项（都没配就没必要多拷一份）
  uint64_t frame_no_ = 0;     // 已推给下游的帧数（仅用于首帧日志）
  uint64_t zoom_frames_ = 0;  // 已完成变倍的帧数（仅用于首帧日志）

  // 告警只打一次，避免逐帧刷屏把串口/日志打爆
  bool warned_no_src_ = false;
  bool warned_no_dst_ = false;
  bool warned_proc_fail_ = false;
  bool warned_zoom_rga_fail_ = false; // blit 单帧失败（打印一次原因，之后静默丢帧）
  bool warned_overlay_fail_ = false;  // 变倍成功但叠加失败（不丢帧，只告警一次）
};

#endif
