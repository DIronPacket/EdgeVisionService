#include "ai_track.h"

#include <algorithm>
#include <cmath>

namespace {

// 速度平滑系数：v = v_old*(1-a) + v_new*a
//   0.6 的取舍 —— 太小（0.2）跟不上真实转向，框会一直"慢半拍"；太大（1.0）等于直接用
//   两次检测的瞬时位移，检测框抖 1~2 px 就会让速度跳变（1080p 下 125 ms 的 2 px 误差
//   = 16 px/s，外推 4 帧就偏 2 px）。0.6 是经验值，不暴露到 JSON（多一个旋钮就多一个
//   "配错了不知道"的机会）。
const float kVelAlpha = 0.6f;

// 关联对的排序：IOU 大的优先（贪心）。等价于 SORT 里匈牙利算法的"够用版" ——
//   目标数 ≤ max_det(20)，贪心与最优匹配的差异在实际画面上看不出来，
//   而实现从"写匈牙利"降到"排个序"。
struct PairCmp {
  bool operator()(const std::pair<float, std::pair<size_t, size_t> > &a,
                  const std::pair<float, std::pair<size_t, size_t> > &b) const {
    return a.first > b.first;
  }
};

} // namespace

TrackManager::TrackManager() : next_id_(1) {}

TrackManager::~TrackManager() {}

void TrackManager::SetCfg(const AiTrackCfg &cfg) {
  cfg_ = cfg;
  Reset();
}

void TrackManager::Reset() {
  tracks_.clear();
  next_id_ = 1;
}

DetBox TrackManager::ToBox(const Track &t) {
  DetBox b;
  b.cls = t.cls;
  b.score = t.score;
  b.x = static_cast<int>(std::lround(t.x));
  b.y = static_cast<int>(std::lround(t.y));
  b.w = static_cast<int>(std::lround(t.w));
  b.h = static_cast<int>(std::lround(t.h));
  return b;
}

float TrackManager::Iou(const DetBox &a, const DetBox &b) {
  if (a.w <= 0 || a.h <= 0 || b.w <= 0 || b.h <= 0)
    return 0.0f;
  const int ax2 = a.x + a.w;
  const int ay2 = a.y + a.h;
  const int bx2 = b.x + b.w;
  const int by2 = b.y + b.h;
  const int ix1 = std::max(a.x, b.x);
  const int iy1 = std::max(a.y, b.y);
  const int ix2 = std::min(ax2, bx2);
  const int iy2 = std::min(ay2, by2);
  if (ix2 <= ix1 || iy2 <= iy1)
    return 0.0f;
  const float inter = static_cast<float>(ix2 - ix1) * static_cast<float>(iy2 - iy1);
  const float uni = static_cast<float>(a.w) * static_cast<float>(a.h) +
                    static_cast<float>(b.w) * static_cast<float>(b.h) - inter;
  return uni > 0.0f ? inter / uni : 0.0f;
}

void TrackManager::Prune(uint64_t now_ms) {
  const uint64_t lost = static_cast<uint64_t>(cfg_.lost_ms < 0 ? 0 : cfg_.lost_ms);
  std::vector<Track> keep;
  keep.reserve(tracks_.size());
  for (size_t i = 0; i < tracks_.size(); ++i) {
    const Track &t = tracks_[i];
    const uint64_t idle = now_ms > t.last_ms ? now_ms - t.last_ms : 0;
    if (idle > lost)
      continue; // 太久没被检测到 → 删（外推出来的框早就不可信了）
    keep.push_back(t);
  }
  tracks_.swap(keep);
}

void TrackManager::Update(const std::vector<DetBox> &dets, uint64_t ts_ms) {
  if (!cfg_.enable)
    return;

  // 先删过期轨迹：否则"死"轨迹会跟新目标抢匹配，ID 一直不释放
  Prune(ts_ms);

  const size_t n = dets.size();
  const size_t m = tracks_.size();

  // ---- 1) 收集所有"同类别且 IOU 达标"的候选对，按 IOU 降序 ----
  std::vector<std::pair<float, std::pair<size_t, size_t> > > pairs;
  if (n > 0 && m > 0)
    pairs.reserve(n * m);
  for (size_t d = 0; d < n; ++d) {
    if (dets[d].w <= 0 || dets[d].h <= 0)
      continue;
    const DetBox &db = dets[d];
    for (size_t t = 0; t < m; ++t) {
      if (tracks_[t].cls != db.cls)
        continue; // 类别不同绝不关联（人变成车 = 两个目标，不是同一个）
      const DetBox tb = ToBox(tracks_[t]);
      const float iou = Iou(db, tb);
      if (iou < cfg_.iou_threshold)
        continue;
      pairs.push_back(std::make_pair(iou, std::make_pair(d, t)));
    }
  }
  std::sort(pairs.begin(), pairs.end(), PairCmp());

  std::vector<char> det_used(n, 0);
  std::vector<char> trk_used(m, 0);

  // ---- 2) 贪心分配 ----
  for (size_t i = 0; i < pairs.size(); ++i) {
    const size_t d = pairs[i].second.first;
    const size_t t = pairs[i].second.second;
    if (det_used[d] || trk_used[t])
      continue;
    det_used[d] = 1;
    trk_used[t] = 1;

    Track &tr = tracks_[t];
    const DetBox &db = dets[d];
    const uint64_t dt = ts_ms > tr.last_ms ? ts_ms - tr.last_ms : 0;
    if (dt > 0) {
      // 速度 = 两次检测的位移 / 真实时间差（不是假设的 125 ms）
      const float nvx =
          (static_cast<float>(db.x) + db.w * 0.5f - tr.cx()) / static_cast<float>(dt);
      const float nvy =
          (static_cast<float>(db.y) + db.h * 0.5f - tr.cy()) / static_cast<float>(dt);
      tr.vx = tr.vx * (1.0f - kVelAlpha) + nvx * kVelAlpha;
      tr.vy = tr.vy * (1.0f - kVelAlpha) + nvy * kVelAlpha;
    }
    // 位置/尺寸一律用检测值（外推只用于"两拍之间"的插值，不做轨迹平滑 ——
    //   平滑会让框滞后，而我们要解决的恰恰是滞后）
    tr.x = static_cast<float>(db.x);
    tr.y = static_cast<float>(db.y);
    tr.w = static_cast<float>(db.w);
    tr.h = static_cast<float>(db.h);
    tr.score = db.score;
    tr.last_ms = ts_ms;
    ++tr.hits;
    tr.misses = 0;
  }

  // ---- 3) 没配上的检测 → 新轨迹（受 max_tracks 限制，满了就丢新目标）----
  for (size_t d = 0; d < n; ++d) {
    if (det_used[d])
      continue;
    const DetBox &db = dets[d];
    if (db.w <= 0 || db.h <= 0)
      continue;
    if (static_cast<int>(tracks_.size()) >= cfg_.max_tracks)
      break;
    Track t;
    t.id = next_id_++;
    t.cls = db.cls;
    t.score = db.score;
    t.x = static_cast<float>(db.x);
    t.y = static_cast<float>(db.y);
    t.w = static_cast<float>(db.w);
    t.h = static_cast<float>(db.h);
    t.last_ms = ts_ms;
    t.hits = 1;
    tracks_.push_back(t);
  }

  // ---- 4) 没配上的轨迹：misses++（**不删除**，等下拍 Prune；这样漏检 1~4 拍时
  //        还能继续外推画框 —— 这正是"补帧"的价值）----
  for (size_t t = 0; t < tracks_.size() && t < trk_used.size(); ++t) {
    if (!trk_used[t])
      ++tracks_[t].misses;
  }
}

size_t TrackManager::PredictSightings(uint64_t now_ms,
                                      std::vector<Sighting> *out) const {
  if (out)
    out->clear();
  const uint64_t cap =
      static_cast<uint64_t>(cfg_.max_predict_ms < 0 ? 0 : cfg_.max_predict_ms);
  size_t count = 0;
  for (size_t i = 0; i < tracks_.size(); ++i) {
    const Track &t = tracks_[i];
    if (t.hits < cfg_.min_hits)
      continue; // 还没攒够命中数（抑制单帧误检）
    uint64_t dt = now_ms > t.last_ms ? now_ms - t.last_ms : 0;
    // 外推上限：超过就停在 last + v*cap。为什么不是"到了上限就不再动" ——
    //   两者等价（dt 被截断成常数），这里写截断只是为了同一个表达式算下游。
    //   不设上限的话，目标离开画面 1 s 后框会飞出去几百像素（画出来更难看）。
    if (dt > cap)
      dt = cap;
    const float fdt = static_cast<float>(dt);
    Sighting s;
    s.id = t.id;
    s.cls = t.cls;
    s.score = t.score;
    s.x = static_cast<int>(std::lround(t.x + t.vx * fdt));
    s.y = static_cast<int>(std::lround(t.y + t.vy * fdt));
    s.w = static_cast<int>(std::lround(t.w));
    s.h = static_cast<int>(std::lround(t.h));
    if (s.w <= 0 || s.h <= 0)
      continue;
    if (out)
      out->push_back(s);
    ++count;
  }
  return count;
}

size_t TrackManager::Predict(uint64_t now_ms, std::vector<DetBox> *out) const {
  std::vector<Sighting> tmp;
  const size_t n = PredictSightings(now_ms, out ? &tmp : NULL);
  if (out) {
    out->clear();
    out->reserve(tmp.size());
    for (size_t i = 0; i < tmp.size(); ++i) {
      DetBox b;
      b.cls = tmp[i].cls;
      b.score = tmp[i].score;
      b.x = tmp[i].x;
      b.y = tmp[i].y;
      b.w = tmp[i].w;
      b.h = tmp[i].h;
      out->push_back(b);
    }
  }
  return n;
}
