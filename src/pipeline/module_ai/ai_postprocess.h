#ifndef AI_POSTPROCESS_H
#define AI_POSTPROCESS_H

// ============================================================
// 后处理（纯 CPU、纯 C++14）：置信度过滤 + class_filter + 按类 IoU-NMS
//
// 为什么单独一个文件：这层**不依赖** RKNN / RGA / 内存池 / json，
// 只有 DetBox 和浮点运算，所以将来能编成独立单测（P4 的 run_t11_ai.sh）。
//
// 为什么是"按类 NMS"而不是全类一起：YOLO 的框只在同类之间有重叠语义；
// 全类一起做会把"人前面的一只狗"裁掉。这也是 P0 探针里 cand 计数的口径
// （DESIGN_AI §5.1 nms_bench2 的"[4] int8 直读 + 只扫1类 = 0.095 ms"）。
//
// 阶段：P1 = FilterAndNms 已实现（可编译、可单测）；
//      DFL 解码（9 路输出 → DetBox）在 **P2** 才写 —— 模型真实输出是 9 个
//      tensor（不是 [1,84,8400]），布局要按 P0 实测结果写，不在 P1 猜。
// ============================================================

#include "ai_types.h"

#include <cstdint>
#include <vector>

// 后处理参数（由 AiConfig 的三条阈值 + 类别白名单构成）
struct AiDecodeParams {
  float conf_threshold;      // 低于它的候选直接丢
  float nms_threshold;       // IoU 高于它的重复框丢掉（保留分高的）
  int max_det;               // 输出上限（多了按分数截断）
  std::vector<int> class_filter;  // 空 = 不筛（全 80 类）

  AiDecodeParams() : conf_threshold(0.35f), nms_threshold(0.45f), max_det(20) {}
};

// ============================================================
// 一个输出张量的只读视图（int8 直读，不转 float）
//
// 为什么自己反量化：`rknn_outputs_get(want_float=1)` 会把 9 路输出全拷成
// float；本后处理只在 sum 快速筛通过的少数候选上做反量化
// （P0 实测：8400 候选 → 只算 1 类 0.095 ms，见 DESIGN_AI §5.1）。
// ============================================================
struct AiTensorView {
  const int8_t *data;
  float scale;
  int zp;
  int w;
  int h;

  AiTensorView() : data(NULL), scale(1.0f), zp(0), w(0), h(0) {}

  bool valid() const { return data != NULL && w > 0 && h > 0 && scale > 0.0f; }

  int plane() const { return w * h; }

  // idx = y * w + x（同一个格点在第 ch 个通道上的反量化值）
  float At(int ch, int idx) const {
    return (static_cast<float>(data[ch * plane() + idx]) - static_cast<float>(zp)) *
           scale;
  }
};

// 一个检测尺度：三路输出 + 该尺度的 stride（640 输入下 8 / 16 / 32）
//
// 为什么按"通道数"配对而不是按输出序号：9 路输出的顺序由导出配置决定
// （Qengineering 版是 box/cls/sum 交替），换一份导出就可能变；按 [1,64,H,W] /
// [1,80,H,W] / [1,1,H,W] 的通道数 + H/W 配对，换模型不用改代码。
struct AiGrid {
  AiTensorView box;  // 64 通道 = 4 方向 × 16 bin 的 DFL raw
  AiTensorView cls;  // 80 通道（图内已 sigmoid）
  AiTensorView sum;  // 1 通道（80 类分数和，用来快速筛）
  int stride;

  AiGrid() : stride(0) {}

  bool valid() const {
    return box.valid() && cls.valid() && sum.valid() && stride > 0 &&
           box.w == cls.w && box.w == sum.w && box.h == cls.h && box.h == sum.h;
  }
};

// 输入坐标系 → 源坐标系的反变换（letterbox 的 pad/scale 由 ai_engine 预处理时算好）
//   为什么要 x/y 两套 scale：拉伸模式（letterbox=false）下 x、y 的缩放比不同，
//   只用一个系数会把 16:9 的源还原成错的宽高比。
struct AiDecodeGeom {
  float src_w;    // 源宽（输出框所在的坐标系）
  float src_h;
  float pad_x;    // letterbox 左/上填充；拉伸模式下都是 0
  float pad_y;
  float scale_x;  // 源 → 模型输入 的横向缩放系数
  float scale_y;

  AiDecodeGeom()
      : src_w(0), src_h(0), pad_x(0), pad_y(0), scale_x(0), scale_y(0) {}

  bool valid() const {
    return src_w > 0.0f && src_h > 0.0f && scale_x > 0.0f && scale_y > 0.0f;
  }
};

// 9 路 int8 输出 → DetBox（坐标已还原到源分辨率）。
//   流程：sum 通道快速筛（< conf 直接跳过 80 类遍历与 DFL）→ 类别白名单里取最大
//   分 → DFL（4 方向 × 16 bin 的 softmax 加权和）→ 阈值 → FilterAndNms。
//   num_cls 是模型类别数（COCO = 80）；grids 里无效的尺度会被跳过。
std::vector<DetBox> DecodeYolov8(const std::vector<AiGrid> &grids, int num_cls,
                                 const AiDecodeParams &p, const AiDecodeGeom &g);

// 置信度过滤 + 类别过滤 + 按类贪心 IoU-NMS + 截断到 max_det。
//   输入：任意顺序的候选框；输出：按 score 降序、同类别互不重叠的框。
//   复杂度 O(n log n + k·n)（n = 候选数，k = 保留数），P0 实测 8400 候选
//   全类扫描最坏 1.49 ms、只算 1 类 0.139 ms（DESIGN_AI §5.1）。
std::vector<DetBox> FilterAndNms(const std::vector<DetBox> &cands,
                                const AiDecodeParams &p);

#endif // AI_POSTPROCESS_H
