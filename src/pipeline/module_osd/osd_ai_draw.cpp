#include "osd_ai_draw.h"

#include <cstdio>

namespace
{

// COCO 80 类名（顺序 = 官方 dataset 的 category id 顺序 = yolov8n 的输出通道顺序）。
// 为什么内置而不是配置化：类别名单由**模型**决定，不是由部署场景决定；
//   换模型时类别表一般跟着换，写成配置项只会多一处"配置和模型不一致"的坑。
const char *kCocoNames[80] = {
    "person",        "bicycle",      "car",           "motorcycle",   "airplane",
    "bus",           "train",        "truck",         "boat",         "traffic light",
    "fire hydrant",  "stop sign",    "parking meter", "bench",        "bird",
    "cat",           "dog",          "horse",         "sheep",        "cow",
    "elephant",      "bear",         "zebra",         "giraffe",      "backpack",
    "umbrella",      "handbag",      "tie",           "suitcase",     "frisbee",
    "skis",          "snowboard",    "sports ball",   "kite",         "baseball bat",
    "baseball glove", "skateboard",  "surfboard",     "tennis racket", "bottle",
    "wine glass",    "cup",          "fork",          "knife",        "spoon",
    "bowl",          "banana",       "apple",         "sandwich",     "orange",
    "broccoli",      "carrot",       "hot dog",       "pizza",        "donut",
    "cake",          "chair",        "couch",         "potted plant", "bed",
    "dining table",  "toilet",       "tv",            "laptop",       "mouse",
    "remote",        "keyboard",     "cell phone",    "microwave",    "oven",
    "toaster",       "sink",         "refrigerator",  "book",         "clock",
    "vase",          "scissors",     "teddy bear",    "hair drier",   "toothbrush"};

} // namespace

const char *OsdAiClassName(int cls)
{
  if (cls >= 0 && cls < 80)
    return kCocoNames[cls];

  // 越界不返回 NULL：标签拼接永远拿到可打印字符串，画面上出现 "cls80"
  // 比整条标签消失更好排障（说明模型输出与类名表不匹配，该换表了）。
  // thread_local：绘制线程只有一个，但 T9 可能并发调；静态缓冲不引入锁。
  static thread_local char buf[16];
  std::snprintf(buf, sizeof(buf), "cls%d", cls);
  return buf;
}

std::string OsdAiLabelText(const DetBox &b, int label_mode)
{
  char score[16];
  score[0] = '\0';
  if (label_mode == 2 || label_mode == 3)
  {
    // 两位小数：0.87 —— 与上报 JSON 的精度口径一致（DESIGN_AI §6.3）
    std::snprintf(score, sizeof(score), "%.2f", static_cast<double>(b.score));
  }

  switch (label_mode)
  {
  case 1:
    return OsdAiClassName(b.cls);
  case 2:
    return std::string(OsdAiClassName(b.cls)) + " " + score;
  case 3:
    return score;
  default:
    return std::string(); // 0（none）与未知值：不画标签
  }
}

int OsdAiDraw(FrameBuffer &fb, const AiResult &ai, const OsdAiStyle &st,
              pre::FrameDrawer &drawer, pre::OsdRenderer &text)
{
  if (ai.boxes.empty())
    return 0;

  // 标签高度按当前字体算一次（逐框重复问 font_height() 没必要）；
  // 字体不可用时 line_h = 0，下面的 ready() 判断会把标签整体跳过。
  const bool text_ok = (st.label_mode > 0) && text.is_ready();
  const int line_h = text_ok ? text.font_height() * st.scale : 0;

  int drawn = 0;
  int labeled = 0;
  for (size_t i = 0; i < ai.boxes.size(); ++i)
  {
    const DetBox &b = ai.boxes[i];
    if (b.w <= 0 || b.h <= 0)
      continue; // 脏数据不画（解码层已保证 > 0，这里是防御）

    pre::BoxStyle bs;
    bs.rect = pre::Rect(b.x, b.y, b.w, b.h);
    bs.color = st.color;
    bs.thickness = st.thickness;
    bs.filled = st.filled;
    bs.alpha = st.alpha;

    const bool box_ok = (drawer.draw_box(fb, bs) == pre::PreStatus::OK);
    if (box_ok)
      ++drawn;

    // 标签：只给前 max_labels 个框画（20 个框 × 一行字在 1080p 上太挤，
    //   而且标签宽度会盖住画面中间的内容 —— 数量是配置项，不是写死的）。
    if (!text_ok || labeled >= st.max_labels)
      continue;

    const std::string label = OsdAiLabelText(b, st.label_mode);
    if (label.empty())
      continue;

    // 框外上方优先；贴顶（上方放不下）时挪到框内顶部 —— 与 track 元素同口径：
    //   贴边目标的标签不该跑到屏幕外（那样看上去"只有框没有类名"）。
    const int above = b.y - line_h - st.padding;
    const int label_y = (above >= 0) ? above : (b.y + st.padding);

    pre::TextStyle ts;
    ts.color = st.color;
    ts.alpha = st.alpha;
    ts.scale = st.scale;
    ts.bg_color = st.bg_color;
    ts.bg_alpha = st.bg_alpha;
    ts.bg_padding = st.padding;
    ts.draw_bg = st.draw_bg;

    const pre::PreStatus s =
        st.draw_bg ? text.draw_banner(fb, label, b.x, label_y, ts)
                   : text.draw_text(fb, label, b.x, label_y, ts);
    if (s == pre::PreStatus::OK)
      ++labeled;
  }

  return drawn;
}
