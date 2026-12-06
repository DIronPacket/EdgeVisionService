#ifndef MODULE_AI_TYPES_H
#define MODULE_AI_TYPES_H

// ============================================================
// AI 检测节点的**纯数据**（C++14；不依赖 RKNN / RGA / 内存池 / json）
//
// 为什么单独一个头：DESIGN_AI §4.3 要求「结果结构」与「引擎 / RGA 封装」解耦
// —— 下游（画框 / 上报 / 未来的 OSD 动态元素）只认识 DetBox / AiResult，
// 不需要 include 任何 rknn 头（rknn_api.h 全工程只出现在 ai_engine.cpp）。
//
// 放置位置（ch0）：vi → vpss → **ai** → osd → push → record → print
//   ai 在 osd 之前：ai 画的框随后被 push 编码，osd 的静态元素再叠在最上层。
//
// 阶段说明（DESIGN_AI §7）：
//   P1（本文件现在的状态）= 只有形状 + 配置默认值，节点纯透传；
//   P2 = ai_engine / ai_postprocess 填内容，AiResult 才真正产生。
// ============================================================

#include <cstdint>
#include <string>
#include <vector>

// 一个检测框。坐标**已还原到源分辨率**（1080p 帧 = 1920x1080 下的像素），
// 下游不用再乘缩放系数：letterbox 的反变换只发生在 ai 内部（DESIGN_AI §6.1）。
struct DetBox {
  int cls;      // 类别 id（COCO：0 = person）
  float score;  // 0~1（已反量化）
  int x;        // 左上角 x
  int y;        // 左上角 y
  int w;        // 宽（>0）
  int h;        // 高（>0）
};

// 块上的槽位名：AiNode 把每路最新结果挂这里（每帧覆盖，槽位即所有权）。
//   OSD 的 "ai" 元素（M2-2）就是从这里读 —— 两侧共用这一个常量，
//   避免一边写 "ai"、一边读 "ai " 这种拼写不一致在运行期静默变成"画不出框"。
constexpr const char *kAiResultSlot = "ai";

// 一次推理的结果（P2 起由 ai_engine 填；P1 只有结构，不会产生实例）
struct AiResult {
  uint64_t ts_ms;             // 对应帧的采集时间戳（FrameBuffer::timestamp_ms）
  float infer_ms;             // 本次 NPU 推理耗时
  uint32_t dropped;           // 累计丢帧数（抽帧 + 覆盖式丢弃）
  std::vector<DetBox> boxes;  // 已过 conf + NMS + class_filter

  AiResult() : ts_ms(0), infer_ms(0.0f), dropped(0) {}
};

// 一条待上报的检测结果（P3：`report.detect`）。
//
// 为什么要在节点里排一个队、再由媒体主循环取走发布（而不是算完就发）：
//   `src/comm/README.md` §5 三条硬约束 —— 收/发都不许在业务线程里做。推理结果由
//   推理线程写回、由节点线程挂槽位，真正 publish 必须发生在 media_service 的主循环
//   （MediaCommandBridge::publish_reports）。队列本身就是背压边界（有上限，丢最旧）。
//
// width / height 是**画框与上报共用的坐标系**（= 结果对应帧的源分辨率）；
// DetBox 的 x/y/w/h 已经在这个坐标系里，下游不用再乘缩放系数。
struct AiReport {
  int channel;             // 通道号（= AiNode::channel_id_）
  int width;               // 源宽（像素）
  int height;              // 源高（像素）
  uint64_t ts_ms;          // 结果对应帧的采集时间（抽帧会滞后 1~3 帧，与信封 ts 不同）
  float infer_ms;          // 本次 NPU 推理耗时
  uint32_t dropped;        // 累计丢帧数（抽帧 + 覆盖式丢弃）
  std::vector<DetBox> boxes;

  AiReport() : channel(0), width(0), height(0), ts_ms(0), infer_ms(0.0f), dropped(0) {}
};

// 提交给推理线程的一次请求。
//   为什么传 fd 而不是 FrameBuffer*：池块在 AiNode::run() 里提交完就不再由主链
//   持有（DESIGN_AI §4.1「不持块」），跨线程再去解引用 block 上的 FrameBuffer
//   就是读别人可能已经改写的内存；dma-buf fd 是 RGA 能直接读的句柄。
//
// frame（P2 硬化版的关键）：主链把"归还池块"的责任一并交给推理线程 ——
//   池块引用计数是完整的（`getBlock` 后不 `release`、由别的线程 `release` 是合法
//   用法，DESIGN_AI §5.4），所以推理线程 RGA 一做完就立刻调用 frame.release()
//   把块还给池子。**持有时间必须最短**（≈1.8 ms），否则会把整个池子拖死。
//   handle / user 对引擎是不透明指针（分别是 pool::MemBlock* 与归还者上下文），
//   这样 ai_types.h 不依赖内存池，ai_engine 也不知道池子的存在。
struct AiFrameRef {
  void *handle;                          // 不透明：要归还的东西（= pool::MemBlock*）
  void *user;                            // 不透明：归还者上下文（= pool::MemQueue*）
  void (*release)(void *user, void *handle);  // 归还回调（nullptr = 不用归还）

  AiFrameRef() : handle(NULL), user(NULL), release(NULL) {}

  bool valid() const { return handle != NULL && release != NULL; }

  // 归还并置空：**幂等**（重复调用不会重复 release，避免池块计数下溢）
  void Release() {
    if (valid()) {
      release(user, handle);
      handle = NULL;
      user = NULL;
      release = NULL;
    }
  }
};

struct AiRequest {
  uint64_t ts_ms;
  int src_fd;      // NV12 帧背后的 dma-buf（pool::FrameMemFd）；<0 = 不可用
  int src_w;       // 源宽（像素）
  int src_h;       // 源高（像素）
  int src_stride;  // 源 Y 平面 stride（像素）
  AiFrameRef frame;  // 池块的"保活 + 归还"凭据（见上）

  AiRequest() : ts_ms(0), src_fd(-1), src_w(0), src_h(0), src_stride(0) {}
};

// 模型输入描述（唯一支持的格式是 rgb888：rknn 模型要 NHWC 3 通道）
struct AiInputCfg {
  int width;
  int height;
  std::string fmt;  // "rgb888"
  bool letterbox;   // true = 保持长宽比 + 填充边；P2 起生效（P1 只校验）

  AiInputCfg() : width(640), height(640), fmt("rgb888"), letterbox(true) {}
};

// 画框参数（P3 接线；P1 只解析）
struct AiDrawCfg {
  bool enable;
  int thickness;  // 边框粗细（像素，1~20）
  int r;          // 0~255（配置里写 "0,255,0" 或 [0,255,0]）
  int g;
  int b;

  AiDrawCfg() : enable(true), thickness(2), r(0), g(255), b(0) {}
};

// 上报参数（P3 接线；P1 只解析）
struct AiReportCfg {
  bool enable;
  int min_interval_ms;
  bool only_on_change;

  AiReportCfg() : enable(true), min_interval_ms(1000), only_on_change(true) {}
};

// 跟踪补帧参数（M2；P3 之前是"把上一次结果原样画上去"，框会原地粘 125 ms）
//
// 为什么需要：抽帧 8 fps + 画面 30 fps，检测结果每 125 ms 才更新一次。
//   P3 的做法（每帧画 latest 的框）会让框"一顿一顿"地跳；跟踪器用两次检测之间的
//   位移估速度，每帧按当前帧时间外推，框看起来是连续移动的（体验问题，不是精度问题）。
//
// 为什么默认 enable=false：它**改变已验收的 P3 画框行为**（画的坐标不再等于检测坐标）。
//   要开就在 config/ai.json 里显式写 "track": { "enable": true } —— 与 draw/report 一样，
//   每个会改画面的开关都必须显式，不能靠默认值悄悄改。
struct AiTrackCfg {
  bool enable;
  float iou_threshold;  // 关联阈值：两框 IOU ≥ 它才认为是同一个目标
  int lost_ms;          // 多久没被检测到就删轨迹（8 fps 下 500 ms = 允许漏检 4 拍）
  int max_predict_ms;   // 外推上限：超过就停在最后位置（防止长时间漏检时框飞出去）
  int min_hits;         // 至少被检测到几次才输出（1 = 首帧就画，>1 = 抑制单帧误检）
  int max_tracks;       // 轨迹上限（= 同时可跟踪的目标数，防止误检撑爆内存）

  AiTrackCfg()
      : enable(false), iou_threshold(0.3f), lost_ms(500), max_predict_ms(500),
        min_hits(1), max_tracks(64) {}
};

// 节点配置（= config/ai.json 展开后的那一段，字段表见
// src/pipeline/module_ai/README.md §2 与 DESIGN_AI §6.2）
struct AiConfig {
  bool enable;             // false = 纯透传（零开销；上线默认关）
  std::string src_slot;    // 上游帧槽位（ViNode / VpssNode 都写 "nv12"）
  std::string model;       // .rknn 绝对路径；不存在 → 降级透传 + error 日志
  AiInputCfg input;
  int target_fps;          // 抽帧频率（4 路 × 8 = 32 次/秒）
  float conf_threshold;    // 与 NMS 前的候选筛选共用
  float nms_threshold;
  int max_det;
  std::vector<int> class_filter;  // 空 = 全 80 类（NMS 慢 10×）
  AiDrawCfg draw;
  AiReportCfg report;
  AiTrackCfg track;  // M2：跟踪补帧（默认关，见 AiTrackCfg 注释）

  AiConfig()
      : enable(false), src_slot("nv12"), model(""), target_fps(8),
        conf_threshold(0.35f), nms_threshold(0.45f) {
    max_det = 20;
    class_filter.push_back(0);  // 默认只算 person（性能开关，见 DESIGN_AI §5.2）
  }
};

#endif // MODULE_AI_TYPES_H
