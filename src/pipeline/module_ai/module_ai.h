#ifndef MODULE_AI_H
#define MODULE_AI_H

// ============================================================
// AiNode —— AI 检测节点（RKNN + YOLOv8n；形态 B「链内异步」）
//
// 位置（ch0）：vi → vpss → **ai** → osd → push → record → print
//   ai 在 osd 之前：ai 画的框随后被 push 编码；osd 的静态元素叠在最上层。
//
// 形态 B 一句话：主链线程**只**做"抽帧判断 + 提交 + 画上次的框"，
//   推理在进程级单例 AiEngine 的线程里跑（DESIGN_AI §4.1）。
//   为什么不在这里同步调 rknn_run：单帧 18 ms（P0 实测），会让 30 fps 直接崩。
//
// 本阶段（P3，DESIGN_AI §7）：
//   · 抽帧（target_fps）→ 把帧 fd + 池块归还凭据交给进程级 AiEngine；
//   · 主链**只做**时间戳比较 + 提交 + 挂槽位 + 画框（RGA/NPU/NMS 全在推理线程，
//     满足 §5.6 R1「主链禁止同步等硬件」）；
//   · 结果挂到块的 "ai" 槽位（下游 / 未来的 OSD 动态元素从这里读）；
//   · **画框（M1）**：用「每路最新结果」在当前帧的 Y 平面上画矩形边框（DESIGN_AI §6.1）；
//   · **上报**：新结果进有界队列（min_interval_ms 节流 / only_on_change 只在框变化时报），
//     由媒体主循环取走发布 `evs/v1/media/report/detect` —— 节点自己**不**碰 MQTT
//     （`src/comm/README.md` §5：publish 只许在主循环里做）。
//
// 配置形状（set_data 收到的是 {"ai": {...}}，由 NodeConfigManager 包好；
// 内容来自 config/ai.json，字段全集见 module_ai/README.md §2）：
//   {
//     "enable": false,                 // false = 纯透传（上线默认关）
//     "src_slot": "nv12",              // 上游帧槽位
//     "model": "/opt/edgevision/models/yolov8n.rknn",
//     "input": { "width": 640, "height": 640, "fmt": "rgb888", "letterbox": true },
//     "target_fps": 8,                 // 抽帧频率（4 路 × 8 = 32 次/秒）
//     "conf_threshold": 0.35, "nms_threshold": 0.45, "max_det": 20,
//     "class_filter": [0],             // 空 = 全 80 类（NMS 慢 10×）
//     "draw":   { "enable": true, "thickness": 2, "color": "0,255,0" },
//     "report": { "enable": true, "min_interval_ms": 1000, "only_on_change": true }
//   }
//
// 三条与内存池相关的纪律（HANDOFF §2.4，本节点全部照办）：
//
//   1. `m_queue.getBlock(100)` 之后**每一个**分支出口都要 `m_queue.release(block)`；
//   2. 中间节点处理完 `push_input_pipe(block)`，不当终点；
//   3. **不跨线程解引用块**：交给引擎的是 fd（AiRequest），块的归还通过
//      `AiFrameRef` 回调交给推理线程 —— submit() 返回 true 的那一路**不要**
//      再 release，RGA 一完成推理线程就会替我们还。
//
// 线程模型：
//   · 一个节点实例一个 run() 线程；
//   · set_data 在 start() 之前调用（PipelineBuilder 保证）；
//   · 引擎是进程级单例，多通道开 AI 时共享同一个 context（内部引用计数）。
// ============================================================

#include "ai_track.h"      // M2 跟踪补帧（IOU 关联 + 外推；纯 CPU，可单测）
#include "ai_types.h"
#include "pipeline_node.h"
#include "rga_interface.h" // 预处理后端（平台层硬件 2D：NV12→RGB888）

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

class AiNode : public PipelineNode {
public:
  AiNode();
  ~AiNode() override;

  void start() override;
  void stop() override;
  void create(int channel_id, const std::string &name) override;
  void set_data(const char *config) override;

  // ---- 诊断 / 后续验收用的只读入口（set_data 之后调用安全）----
  bool is_enabled() const;       // 配置里的 enable
  AiConfig config() const;       // 当前配置快照的拷贝（诊断用，别每帧调）
  std::string last_error() const;
  const char *pre_backend() const; // 预处理后端："rga" / "cpu(no-rga)" / "cpu(version-mismatch)"

  // 配置解析 + 校验（纯函数：不碰硬件、不起线程、不装载模型）
  //   config_str：{"ai": {...}} 形态（与 set_data 的入参一致）
  //   成功返回 true 并填 out；失败返回 false 并把原因写进 err
  //   （形如 "input.width: 必须是 32 的倍数（当前 600）"），out 内容不保证。
  //   P4 的 run_t11_ai.sh 会像 T9 那样直接调它做断言。
  static bool ParseConfig(const std::string &config_str, AiConfig &out,
                          std::string &err);

  // ---- P3：画框 / 上报（媒体主循环与 T11 探针共用这两个入口）----

  // 在 NV12 帧的 **Y 平面**上画 box 的矩形边框（纯 CPU：不碰 RGA / NPU / 内存池）。
  //
  // 为什么只写 Y：`DetBox` 是「检测框」，颜色只是给人看的标记；NV12 写 Y 一个平面
  //   就够（U/V 保留原图像的色度，框看起来是"同色偏亮的线"）。代价是最小（20 个框
  //   ≈ 2.4 万字节 memset，DESIGN_AI §5.3 预算 0.1–0.2 ms），且不需要第二条 RGA 通路。
  //
  // thickness 会被夹到 [1, 20]，并且不超过框自身宽高的一半（否则四个边条互相盖住、
  //   小框会变成实心块）。越界的框按帧边界裁剪；完全在帧外的框跳过。
  // 返回写入的像素数（0 = 没有可画的框 / 帧不是 NV12 / 没有 CPU 可写指针）。
  static size_t DrawBoxes(FrameBuffer &fb, const std::vector<DetBox> &boxes,
                          int thickness, uint8_t y_value);

  // 配置里的 "r,g,b" → 只写 Y 平面时用的亮度（BT.601 全范围：0.299R+0.587G+0.114B）。
  // 为什么不写 U/V：见 DrawBoxes 的注释；纯绿色算出来是 149（(150×255+128)>>8）。
  static uint8_t RgbToY(int r, int g, int b);

  // ---- P4：抽帧调度（纯函数；run() 每帧调一次，T11 用它模拟帧栅格做回归）----
  //
  // 为什么不是 "now - last >= interval"：我们只能在**帧到达时**判断，提交时刻被帧栅格
  //   量化（30 fps → 33.3 ms）。`last = now` 会把每次的量化误差都吃进去：125 ms 落成
  //   133 ms（4 个栅格），长期稳定 7.5 fps 而不是 8。deadline 累加（`next_due += interval`）
  //   只让**单次**间隔在 100/133 之间抖动，**长期平均严格等于 interval**（20 s 160 次）。
  //
  // 参数：now_us 当前帧到达时刻；interval_us 期望间隔；next_due_us 跨帧状态（0 = 还没提交过）。
  // 返回 true = 本帧该提交。落后超过一个间隔（长时间没帧 / 引擎连续拒绝）时**重新对齐**，
  //   不补跑：补跑只会把 NPU 打满、还可能瞬间塞满队列。
  static bool ShouldSubmit(uint64_t now_us, uint64_t interval_us,
                           uint64_t *next_due_us);

  // 取走待上报的检测结果（**只在媒体主循环调用**，见文件头「上报」一条）。
  // 返回取走的条数；未启用 / report.enable=false / 还没结果时恒为 0。
  size_t drain_reports(std::vector<AiReport> *out);

  // 当前跟踪轨迹数（M2 诊断用：0 = 没开跟踪或画面里没目标）
  size_t track_count() const;

  // 画框用的框（M2）：track.enable=true 时是**外推到 now_ms 的轨迹**，
  // 否则是 raw 的拷贝（= P3 行为）。抽出来是为了让 T11 能直接断言两条路径的差别，
  // 不用起线程 / 不用真帧。
  static void SelectDrawBoxes(const std::vector<DetBox> &raw, bool track_on,
                              const TrackManager &tracker, uint64_t now_ms,
                              std::vector<DetBox> *out);

  // 累计入队 / 因队列满被丢的数量（诊断用；main 循环与 T11 断言用）
  size_t reports_queued() const;
  size_t reports_dropped() const;

private:
  void run();

  // 打印一行生效配置（启动日志，联调先看这一行确认 include 展开对不对）
  void log_config(const AiConfig &cfg) const;

  // P3：把一条**新结果**按 min_interval / only_on_change 决定要不要入上报队列
  //   （只在节点线程调用；last_report_* 三个字段因此不用加锁）
  void maybe_queue_report(const AiResult &res, const FrameBuffer *src, uint64_t now_us);

  // 交给 AiEngine 的"归还池块"回调（C 函数指针形态：引擎不认识 pool 类型）
  static void ReleaseBlock(void *queue, void *block);

private:
  std::atomic<bool> running_;
  std::thread thread_;

  mutable std::mutex cfg_mtx_;
  AiConfig cfg_;
  std::string last_error_;

  // ---- 运行期状态 ----
  bool enable_ = false;    // 配置开关（只影响是否尝试起引擎）
  bool active_ = false;    // enable_ && 引擎就绪；false => run() 走纯透传
  // 预处理后端（platform/rga 子库；P2 起由引擎使用，节点这一份只打启动日志）：
  // 用接口指针而不是具体类 —— 换平台只换 CreateRga() 的实现，本文件不用改。
  std::unique_ptr<plat::RgaInterface> pre_;
  uint64_t frame_no_ = 0;  // 已处理帧数（告警限流用）

  // start() 时从 cfg_ 里取出来的纯量：run() 每帧都要用，避免每帧加锁
  std::string src_slot_;          // 上游帧槽位名
  uint64_t submit_interval_us_;   // 抽帧间隔（1e6 / target_fps）
  uint64_t next_due_us_ = 0;      // 下一次"应当"提交的绝对时刻（0 = 首帧立即；见 ShouldSubmit）

  // 告警只打一次，避免逐帧刷屏把串口 / 日志打爆
  bool warned_passthrough_ = false;
  bool warned_no_src_ = false;
  bool warned_submit_fail_ = false;

  // ---- P3 运行期状态（start() 从 cfg_ 取一次纯量，run() 每帧不再加锁）----
  bool draw_on_ = false;            // draw.enable
  int draw_thickness_ = 2;          // draw.thickness（1~20）
  uint8_t draw_y_ = 0;              // draw.color 折算出来的 Y 值（见 RgbToY）
  bool report_on_ = false;          // report.enable
  uint64_t report_interval_ms_ = 0; // report.min_interval_ms
  bool report_only_on_change_ = true;

  // ---- M2 运行期状态（跟踪补帧：8 fps 检测 → 30 fps 画框）----
  bool track_on_ = false;           // track.enable
  TrackManager tracker_;            // 只在节点线程用（不加锁）

  uint64_t last_result_ts_ = 0;      // 已处理过的最新结果时间戳（同一结果不重复入队）
  uint64_t last_report_ms_ = 0;      // 上次入队的单调时刻（节流用；0 = 还没报过）
  std::string last_report_sig_;      // 上次入队的签名（only_on_change 用）

  // 待上报队列：节点线程 push、媒体主循环 drain（唯一需要跨线程保护的部分）
  mutable std::mutex rep_mtx_;
  std::vector<AiReport> rep_queue_;
  size_t rep_dropped_ = 0;           // 队列满被丢的最旧条数
  size_t rep_queued_ = 0;            // 累计入队条数
  size_t draw_frames_ = 0;           // 真正画过框的帧数（诊断行用）
  size_t track_frames_ = 0;          // 其中用外推轨迹画的帧数（证明补帧在工作）
};

#endif // MODULE_AI_H
