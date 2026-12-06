#ifndef MODULE_AI_TRACK_H
#define MODULE_AI_TRACK_H

// ============================================================
// TrackManager —— 轻量跟踪器（IOU 贪心关联 + 匀速外推），M2「跟踪补帧」用
//
// 要解决的问题（不是精度问题，是**观感**问题）：
//   检测跑 8 fps（125 ms 一拍），画面 30 fps（33 ms 一帧）。P3 的做法是"每帧把
//   上一次的框原样画上去"——同一个人的框在 125 ms 内**完全不动**，然后突然跳到新位置，
//   看起来像卡顿。跟踪器用相邻两次检测的位移估出速度，按**当前帧**的时间外推位置，
//   于是每帧都有一个新的、平滑移动的框（DESIGN_AI §3.3 第 4 条）。
//
// 为什么不是完整 ByteTrack（诚实记录，别在文档里吹）：
//   ByteTrack 的两大件 —— ①卡尔曼滤波（8 维状态、协方差传播）②两阶段关联（低分框
//   二次匹配）—— 本项目都用不上：
//     · 抽帧后每拍最多 20 个框（max_det），IOU 贪心 O(n·m) = 400 次浮点运算，
//       实测 <10 μs，比卡尔曼的矩阵运算还便宜，且不需要 <Eigen>（新库 = 违反硬约束 2）；
//     · 低分框二次关联的价值在于"遮挡后接上"，但我们**画的是补帧**、不是轨迹 ID
//       报表，接不上最坏是丢一个框，不影响视频、不影响上报（上报走原始检测框）。
//   所以这里是 **SORT 的最简形态**：IOU 匹配 + 速度 EMA + 超时删除。文档与日志里
//   一律叫"跟踪补帧"，不写 ByteTrack（BUG_CASES §2.44 之后的新增取舍见 WORKLOG）。
//
// 纯 CPU / 零依赖 / 可单测：只 include ai_types.h（DetBox / AiTrackCfg），
//   不碰 json / rknn / rga / 内存池 —— 所以 T11 可以把它当纯函数直接断言（F 段）。
//
// 线程：**不是线程安全的**，只在 AiNode::run() 的节点线程里用（与 last_result_ts_
//   等字段同一条纪律：单线程独占，不加锁）。
// ============================================================

#include "ai_types.h"

#include <cstdint>
#include <vector>

class TrackManager {
public:
  // 一条轨迹的当前状态（带 id）：DetBox 没有 id 字段（它是"检测结果"的形状，
  //   上报协议也按那个形状走），所以想带 id（诊断 / 未来的框上文字）用这个形态。
  struct Sighting {
    int id;
    int cls;
    float score;
    int x;
    int y;
    int w;
    int h;

    Sighting() : id(0), cls(0), score(0.0f), x(0), y(0), w(0), h(0) {}
  };

  TrackManager();
  ~TrackManager();

  // 换配置（start() 时从 AiConfig 取一次纯量；内部会 Reset，避免半新半旧的轨迹）
  void SetCfg(const AiTrackCfg &cfg);
  AiTrackCfg cfg() const { return cfg_; }

  // 清空全部轨迹（stop / 熔断 / 换配置时调）
  void Reset();

  // 用一帧**新检测结果**更新轨迹。
  //   ts_ms 必须是这帧的**采集时间**（FrameBuffer::timestamp_ms），不是处理时刻 ——
  //   速度是"像素/毫秒"，时间基混用会让外推系统性偏快/偏慢。
  //   cfg_.enable=false 时直接返回（不建轨迹、不占内存，行为与 P3 完全一致）。
  void Update(const std::vector<DetBox> &dets, uint64_t ts_ms);

  // 按 now_ms 把每条轨迹外推到"当前帧"，写进 out（清空后重填）。
  // 返回条数。Out 里的坐标**可能超出画面**（匀速外推不做边界裁剪，
  //   裁剪交给 DrawBoxes —— 它本来就要按帧边界裁一次，重复做没意义）。
  size_t PredictSightings(uint64_t now_ms, std::vector<Sighting> *out) const;

  // 同上，但直接给 DetBox（喂 DrawBoxes 用；id 在这里被丢掉）
  size_t Predict(uint64_t now_ms, std::vector<DetBox> *out) const;

  // 当前轨迹总数（含还没到 min_hits 的）
  size_t size() const { return tracks_.size(); }

  // 两框 IOU（并集为空 / 无交集 → 0）。公开出来是为了 T11 直接断言数值。
  static float Iou(const DetBox &a, const DetBox &b);

private:
  struct Track {
    int id;
    int cls;
    float score;
    float x, y, w, h;  // 左上角 + 宽高（与 DetBox 同语义，方便直接转）
    float vx, vy;      // 速度（像素/毫秒；EMA 平滑，见 kVelAlpha）
    uint64_t last_ms;  // 上次被检测到的时间
    int hits;          // 累计被检测到几次
    int misses;        // 连续没被检测到几拍（诊断用）

    Track()
        : id(0), cls(0), score(0.0f), x(0), y(0), w(0), h(0), vx(0), vy(0),
          last_ms(0), hits(0), misses(0) {}

    float cx() const { return x + w * 0.5f; }
    float cy() const { return y + h * 0.5f; }
  };

  // 删掉"太久没被检测到"的轨迹（idle > lost_ms）
  void Prune(uint64_t now_ms);

  static DetBox ToBox(const Track &t);

  AiTrackCfg cfg_;
  std::vector<Track> tracks_;
  int next_id_;
};

#endif // MODULE_AI_TRACK_H
