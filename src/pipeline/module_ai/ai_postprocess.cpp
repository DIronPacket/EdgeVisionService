#include "ai_postprocess.h"

#include <algorithm>
#include <cmath>

namespace {

// 交并比：都是整数像素框，用 double 算避免大框溢出（float 精度也够，但没必要）
double Iou(const DetBox &a, const DetBox &b) {
  const int ax2 = a.x + a.w;
  const int ay2 = a.y + a.h;
  const int bx2 = b.x + b.w;
  const int by2 = b.y + b.h;

  const int ix1 = a.x > b.x ? a.x : b.x;
  const int iy1 = a.y > b.y ? a.y : b.y;
  const int ix2 = ax2 < bx2 ? ax2 : bx2;
  const int iy2 = ay2 < by2 ? ay2 : by2;

  const int iw = ix2 - ix1;
  const int ih = iy2 - iy1;
  if (iw <= 0 || ih <= 0)
    return 0.0;
  const double inter = static_cast<double>(iw) * ih;
  const double uni = static_cast<double>(a.w) * a.h +
                     static_cast<double>(b.w) * b.h - inter;
  if (uni <= 0.0)
    return 0.0;
  return inter / uni;
}

bool ClassAllowed(int cls, const std::vector<int> &filter) {
  if (filter.empty())
    return true; // 空 = 不筛（全 80 类）
  for (size_t i = 0; i < filter.size(); ++i) {
    if (filter[i] == cls)
      return true;
  }
  return false;
}

// 分数高的在前；同分按类别 / 坐标定序，保证同一份输入产出同一份输出
// （NMS 是贪心的，顺序不定会导致"同样的画面框轻微跳动"）。
bool ScoreGreater(const DetBox &a, const DetBox &b) {
  if (a.score != b.score)
    return a.score > b.score;
  if (a.cls != b.cls)
    return a.cls < b.cls;
  if (a.y != b.y)
    return a.y < b.y;
  return a.x < b.x;
}

} // namespace

std::vector<DetBox> FilterAndNms(const std::vector<DetBox> &cands,
                                 const AiDecodeParams &p) {
  std::vector<DetBox> kept;
  if (p.max_det <= 0)
    return kept;

  // 1. 置信度 + 类别 + 几何合法性过滤（w/h ≤ 0 的框没有任何意义，
  //    后面算 IoU 还会出现负面积）
  std::vector<DetBox> pool;
  pool.reserve(cands.size());
  for (size_t i = 0; i < cands.size(); ++i) {
    const DetBox &c = cands[i];
    if (c.score < p.conf_threshold)
      continue;
    if (c.w <= 0 || c.h <= 0)
      continue;
    if (!ClassAllowed(c.cls, p.class_filter))
      continue;
    pool.push_back(c);
  }
  if (pool.empty())
    return kept;

  // 2. 分数降序（stable_sort：同分保持输入顺序，配合 ScoreGreater 的定序键）
  std::stable_sort(pool.begin(), pool.end(), ScoreGreater);

  // 3. 按类贪心 NMS：每个框只和"已保留的同类框"比 IoU
  std::vector<char> removed(pool.size(), 0);
  kept.reserve(static_cast<size_t>(p.max_det));
  for (size_t i = 0; i < pool.size(); ++i) {
    if (removed[i])
      continue;
    kept.push_back(pool[i]);
    if (static_cast<int>(kept.size()) >= p.max_det)
      break;
    for (size_t k = i + 1; k < pool.size(); ++k) {
      if (removed[k] || pool[k].cls != pool[i].cls)
        continue;
      if (Iou(pool[i], pool[k]) > p.nms_threshold)
        removed[k] = 1;
    }
  }
  return kept;
}

// ============================================================
// YOLOv8 解码：9 路 int8 输出 → DetBox（坐标已还原到源分辨率）
//
// 这里刻意**不复用** FilterAndNms 之外的任何东西：DFL 是纯浮点运算，
// 与 RKNN / RGA 无关（ai_postprocess 不 include 任何硬件头，可独立单测）。
// ============================================================
namespace {

// 4 方向 × 16 bin 的 DFL：softmax 后按 bin 序号加权求和（单位：格）
//   为什么要减 max：logit 反量化后可能是任意实数（zp=-58、scale=0.117 时范围
//   ±7 左右），直接 exp 会溢出；减 max 是标准做法且不影响结果。
float DflDistance(const AiTensorView &box, int k, int idx) {
  float v[16];
  float mx = -1e30f;
  for (int j = 0; j < 16; ++j) {
    v[j] = box.At(k * 16 + j, idx);
    if (v[j] > mx)
      mx = v[j];
  }
  float sum = 0.0f;
  for (int j = 0; j < 16; ++j) {
    v[j] = expf(v[j] - mx);
    sum += v[j];
  }
  if (sum <= 0.0f)
    return 0.0f;
  float acc = 0.0f;
  for (int j = 0; j < 16; ++j)
    acc += (v[j] / sum) * static_cast<float>(j);
  return acc;
}

int ClampToInt(float v, int lo, int hi) {
  if (v < static_cast<float>(lo))
    return lo;
  if (v > static_cast<float>(hi))
    return hi;
  return static_cast<int>(v + 0.5f);
}

// 输入坐标系（模型输入像素）→ 源坐标系：先按 letterbox 去边条，再除缩放系数
float MapCoord(float v, float pad, float scale, float limit) {
  float out = (v - pad) / scale;
  if (out < 0.0f)
    out = 0.0f;
  if (out > limit)
    out = limit;
  return out;
}

} // namespace

std::vector<DetBox> DecodeYolov8(const std::vector<AiGrid> &grids, int num_cls,
                                 const AiDecodeParams &p, const AiDecodeGeom &g) {
  std::vector<DetBox> cands;
  if (num_cls <= 0 || !g.valid())
    return cands;

  // 候选数上限按经验预留（正常画面几十个；NMS 会再截断到 max_det）
  cands.reserve(256);

  for (size_t gi = 0; gi < grids.size(); ++gi) {
    const AiGrid &grid = grids[gi];
    if (!grid.valid())
      continue;
    const float stride = static_cast<float>(grid.stride);
    for (int y = 0; y < grid.sum.h; ++y) {
      for (int x = 0; x < grid.sum.w; ++x) {
        const int idx = y * grid.sum.w + x;

        // 1. sum 快速筛：80 类分数和都低于阈值 → 这个格点不可能有框，
        //    跳过 80 次反量化 + DFL（P0 实测这一步把后处理从 1.49 压到 0.095 ms）
        if (grid.sum.At(0, idx) < p.conf_threshold)
          continue;

        // 2. 类别白名单里取最大分（空 = 全类），顺便做类别过滤
        int best_cls = -1;
        float best_score = 0.0f;
        for (int c = 0; c < num_cls; ++c) {
          if (!ClassAllowed(c, p.class_filter))
            continue;
          const float s = grid.cls.At(c, idx);
          if (s > best_score) {
            best_score = s;
            best_cls = c;
          }
        }
        if (best_cls < 0 || best_score < p.conf_threshold)
          continue;

        // 3. DFL：四个方向各 16 个 bin，加权和 × stride = 到格点的距离（输入像素）
        const float d0 = DflDistance(grid.box, 0, idx) * stride;
        const float d1 = DflDistance(grid.box, 1, idx) * stride;
        const float d2 = DflDistance(grid.box, 2, idx) * stride;
        const float d3 = DflDistance(grid.box, 3, idx) * stride;

        const float cx = (static_cast<float>(x) + 0.5f) * stride;
        const float cy = (static_cast<float>(y) + 0.5f) * stride;

        // 4. 输入像素 → 源像素（去 letterbox 边条 + 除缩放系数），并夹到画面内
        const float x1 = MapCoord(cx - d0, g.pad_x, g.scale_x, g.src_w);
        const float y1 = MapCoord(cy - d1, g.pad_y, g.scale_y, g.src_h);
        const float x2 = MapCoord(cx + d2, g.pad_x, g.scale_x, g.src_w);
        const float y2 = MapCoord(cy + d3, g.pad_y, g.scale_y, g.src_h);

        DetBox b;
        b.cls = best_cls;
        b.score = best_score;
        b.x = ClampToInt(x1, 0, static_cast<int>(g.src_w) - 1);
        b.y = ClampToInt(y1, 0, static_cast<int>(g.src_h) - 1);
        b.w = ClampToInt(x2, 0, static_cast<int>(g.src_w)) - b.x;
        b.h = ClampToInt(y2, 0, static_cast<int>(g.src_h)) - b.y;
        if (b.w <= 0 || b.h <= 0)
          continue;
        cands.push_back(b);
      }
    }
  }

  return FilterAndNms(cands, p);
}
