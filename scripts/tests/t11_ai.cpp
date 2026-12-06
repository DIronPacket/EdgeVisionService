// ============================================================
// T11 验收：AI 检测节点的**可离线验证**部分（不碰 NPU / RGA / 模型文件）
//
// 覆盖：
//   A. ParseConfig：段级错误 / 默认值 / 数值边界 / 32 倍数 / 320 输入 / class_filter /
//      draw 颜色 / report 节流参数 / 未知字段前向兼容
//   B. RgbToY：BT.601 亮度折算与越界夹取（画框只写 Y 平面，颜色只剩亮度）
//   C. DrawBoxes：只写 Y 平面（U/V 一字节不动）、线宽夹取 [1,20] 且不超框一半、
//      越界裁剪、整框在帧外跳过、行距按 stride[0]（像素）而不是 width、非 NV12 拒绝
//   D. ShouldSubmit（P4 抽帧调度）：首帧立即 / 周期内跳过 / deadline 累加不漂移
//      （30 fps 栅格 × 20 s → 160 次 = 8.0 fps；旧算法 last=now 只有 150 次 = 7.5 fps）/
//      长停顿后只补一次并重新对齐 / interval=0 与空指针安全
//   E. 节点行为：NodeFactory 注册 "ai"、enable=false 纯透传、坏配置保持关闭、
//      没有推理结果时 drain_reports 恒 0
//
// 需要硬件（rknn_init / 真实推理 / 画面真有框）的部分**不在**本程序里，
// 由 scripts/tests/run_t11_ai.sh 的第 4 步（可选实跑）覆盖。
// 记录见 docs/history/TESTLOG.md（L2 · T11）。
// ============================================================

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

#include "frame_buffer.h"
#include "module_ai.h"
#include "node_factory.h"

namespace
{

int g_pass = 0;
int g_fail = 0;

void Check(bool ok, const std::string &what)
{
  if (ok)
  {
    ++g_pass;
    std::cout << "[PASS] " << what << std::endl;
  }
  else
  {
    ++g_fail;
    std::cout << "[FAIL] " << what << std::endl;
  }
}

bool Has(const std::string &s, const char *needle)
{
  return s.find(needle) != std::string::npos;
}

// 一块栈上 NV12 测试帧：内存归 vector，FrameBuffer 只是视图（析构不释放）。
//   stride_px 是 Y 平面行距（像素）：真实视频常带 padding，故意让它与 w 不同，
//   这样 DrawBoxes 若把 width 当行距会立刻断言失败（HANDOFF §1.7）。
struct Nv12Frame
{
  std::vector<uint8_t> buf;
  FrameBuffer fb;

  Nv12Frame(int w, int h, int stride_px)
      : buf(static_cast<size_t>(stride_px) * static_cast<size_t>(h) * 3 / 2, 0x80)
  {
    fb.BindMemory(buf.data(), w, h, PixelFormat::FMT_NV12);
    fb.stride[0] = stride_px;
  }

  void Clear(uint8_t v) { std::fill(buf.begin(), buf.end(), v); }
  uint8_t At(int x, int y) const { return buf[static_cast<size_t>(y) * fb.stride[0] + x]; }
};

DetBox MakeBox(int x, int y, int w, int h, float score = 0.9f, int cls = 0)
{
  DetBox b;
  b.cls = cls;
  b.score = score;
  b.x = x;
  b.y = y;
  b.w = w;
  b.h = h;
  return b;
}

// ---------------------------------------------------------------- A
void TestParseConfig()
{
  std::cout << "\n===== A. ParseConfig（JSON → AiConfig，纯函数）=====" << std::endl;
  AiConfig c;
  std::string err;

  Check(!AiNode::ParseConfig("", c, err) && !err.empty(), "A1 空串被拒");
  Check(!AiNode::ParseConfig("{ai:", c, err) && Has(err, "JSON"), "A2 JSON 语法错误被拒");
  Check(!AiNode::ParseConfig("[1,2]", c, err), "A3 顶层非对象被拒");
  Check(!AiNode::ParseConfig(R"json({"osd":{}})json", c, err) && Has(err, "没有 ai 段"),
        "A4 缺 ai 段被拒（提示保持关闭 = 纯透传）");
  Check(!AiNode::ParseConfig(R"json({"ai":5})json", c, err), "A5 ai 段非对象被拒");
  Check(!AiNode::ParseConfig(R"json({"ai":{"enable":"yes"}})json", c, err), "A6 enable 类型错被拒");
  Check(!AiNode::ParseConfig(R"json({"ai":{"src_slot":""}})json", c, err), "A7 空 src_slot 被拒");
  Check(!AiNode::ParseConfig(R"json({"ai":{"enable":true}})json", c, err) && Has(err, "model"),
        "A8 enable=true 缺 model 被拒（比跑起来才发现便宜）");

  err.clear();
  Check(AiNode::ParseConfig(R"json({"ai":{}})json", c, err), "A9 空 ai 段合法（全默认）");
  Check(!c.enable && c.src_slot == "nv12" && c.target_fps == 8 && c.input.width == 640 &&
            c.input.height == 640 && c.input.fmt == "rgb888" && c.input.letterbox &&
            std::fabs(c.conf_threshold - 0.35f) < 1e-6f &&
            std::fabs(c.nms_threshold - 0.45f) < 1e-6f && c.max_det == 20 &&
            c.class_filter.size() == 1 && c.class_filter[0] == 0 && c.draw.enable &&
            c.draw.thickness == 2 && c.report.enable && c.report.min_interval_ms == 1000 &&
            c.report.only_on_change && !c.track.enable &&
            std::fabs(c.track.iou_threshold - 0.3f) < 1e-6f && c.track.lost_ms == 500 &&
            c.track.max_predict_ms == 500 && c.track.min_hits == 1 &&
            c.track.max_tracks == 64,
        "A10 默认值：关闭 / 640x640 / 8fps / conf0.35 / filter{0} / report on 1000ms / track off");

  // ---- input ----
  Check(!AiNode::ParseConfig(R"json({"ai":{"input":{"width":600,"height":640}}})json", c, err) &&
            Has(err, "32 的倍数"),
        "A11 width=600（非 32 倍数）被拒");
  Check(AiNode::ParseConfig(R"json({"ai":{"input":{"width":320,"height":320}}})json", c, err) &&
            c.input.width == 320 && c.input.height == 320,
        "A12 320x320 合法（P4 320 输入通路；实际尺寸仍以模型 INPUT_ATTR 为准）");
  Check(!AiNode::ParseConfig(R"json({"ai":{"input":{"width":1281}}})json", c, err),
        "A13 width=1281 越上界被拒");
  Check(!AiNode::ParseConfig(R"json({"ai":{"input":{"width":32}}})json", c, err),
        "A14 width=32 越下界被拒");
  Check(!AiNode::ParseConfig(R"json({"ai":{"input":{"fmt":"bgr888"}}})json", c, err) &&
            Has(err, "rgb888"),
        "A15 fmt=bgr888 被拒（只支持 rgb888）");
  Check(AiNode::ParseConfig(R"json({"ai":{"input":{"letterbox":false}}})json", c, err) &&
            !c.input.letterbox && c.input.width == 640,
        "A16 input 只给 letterbox → 宽高保持默认 640");

  // ---- 数值边界 ----
  Check(!AiNode::ParseConfig(R"json({"ai":{"target_fps":0}})json", c, err), "A17 target_fps=0 被拒");
  Check(!AiNode::ParseConfig(R"json({"ai":{"target_fps":121}})json", c, err), "A18 target_fps=121 被拒");
  Check(AiNode::ParseConfig(R"json({"ai":{"target_fps":30}})json", c, err) && c.target_fps == 30,
        "A19 target_fps=30 合法（抽帧频率与源同速）");
  Check(!AiNode::ParseConfig(R"json({"ai":{"conf_threshold":1.5}})json", c, err), "A20 conf=1.5 被拒");
  Check(!AiNode::ParseConfig(R"json({"ai":{"nms_threshold":-0.1}})json", c, err), "A21 nms=-0.1 被拒");
  Check(!AiNode::ParseConfig(R"json({"ai":{"max_det":301}})json", c, err), "A22 max_det=301 被拒");

  // ---- class_filter ----
  Check(AiNode::ParseConfig(R"json({"ai":{"class_filter":[]}})json", c, err) && c.class_filter.empty(),
        "A23 class_filter=[] 表示不筛类别（NMS 走全 80 类，慢 10×）");
  Check(AiNode::ParseConfig(R"json({"ai":{"class_filter":[0,2,16]}})json", c, err) &&
            c.class_filter.size() == 3 && c.class_filter[2] == 16,
        "A24 class_filter 多类按序保留");
  Check(!AiNode::ParseConfig(R"json({"ai":{"class_filter":"0"}})json", c, err),
        "A25 class_filter 非数组被拒");
  Check(!AiNode::ParseConfig(R"json({"ai":{"class_filter":[0,1000]}})json", c, err),
        "A26 class_filter 越界（>999）被拒");
  Check(!AiNode::ParseConfig(R"json({"ai":{"class_filter":[0.5]}})json", c, err),
        "A27 class_filter 非整数被拒");

  // ---- draw ----
  Check(!AiNode::ParseConfig(R"json({"ai":{"draw":{"thickness":0}}})json", c, err), "A28 thickness=0 被拒");
  Check(!AiNode::ParseConfig(R"json({"ai":{"draw":{"thickness":21}}})json", c, err), "A29 thickness=21 被拒");
  Check(AiNode::ParseConfig(R"json({"ai":{"draw":{"thickness":20,"color":[0,255,0]}}})json", c, err) &&
            c.draw.thickness == 20 && c.draw.r == 0 && c.draw.g == 255 && c.draw.b == 0,
        "A30 thickness=20 与数组颜色 [0,255,0] 合法");
  Check(!AiNode::ParseConfig(R"json({"ai":{"draw":{"color":"0,255"}}})json", c, err),
        "A31 颜色少一个分量被拒");
  Check(!AiNode::ParseConfig(R"json({"ai":{"draw":{"color":"0,256,0"}}})json", c, err),
        "A32 颜色分量 >255 被拒");
  Check(AiNode::ParseConfig(R"json({"ai":{"draw":{"color":"10,20,30"}}})json", c, err) && c.draw.r == 10 &&
            c.draw.g == 20 && c.draw.b == 30,
        "A33 颜色字符串按 r,g,b 解析");

  // ---- report ----
  Check(AiNode::ParseConfig(R"json({"ai":{"report":{"enable":false,"min_interval_ms":0}}})json", c, err) &&
            !c.report.enable && c.report.min_interval_ms == 0,
        "A34 report 关闭 + 下限 0 合法");
  Check(!AiNode::ParseConfig(R"json({"ai":{"report":{"min_interval_ms":-1}}})json", c, err),
        "A35 report 负数被拒");

  // ---- track（M2 跟踪补帧）----
  Check(AiNode::ParseConfig(
            R"json({"ai":{"track":{"enable":true,"iou_threshold":0.5,"lost_ms":300,"max_predict_ms":0,"min_hits":2,"max_tracks":8}}})json",
            c, err) &&
            c.track.enable && std::fabs(c.track.iou_threshold - 0.5f) < 1e-6f &&
            c.track.lost_ms == 300 && c.track.max_predict_ms == 0 &&
            c.track.min_hits == 2 && c.track.max_tracks == 8,
        "A37 track 全字段生效（默认关，写 enable=true 才开）");
  Check(!AiNode::ParseConfig(R"json({"ai":{"track":{"iou_threshold":1.5}}})json", c, err) &&
            Has(err, "0.950"),
        "A38 track.iou_threshold=1.5 被拒（上限 0.95）");
  Check(!AiNode::ParseConfig(R"json({"ai":{"track":{"lost_ms":10}}})json", c, err),
        "A39 track.lost_ms=10 被拒（下限 50）");
  Check(!AiNode::ParseConfig(R"json({"ai":{"track":5}})json", c, err),
        "A40 track 段非对象被拒");

  // ---- 前向兼容 ----
  Check(AiNode::ParseConfig(R"json({"ai":{"enable":false,"future_key":{"x":1}}})json", c, err),
        "A36 未知字段被忽略（老配置 + 新字段不会互相打挂）");
}

// ---------------------------------------------------------------- B
void TestRgbToY()
{
  std::cout << "\n===== B. RgbToY（画框只写 Y 平面，颜色只剩亮度）=====" << std::endl;
  Check(AiNode::RgbToY(0, 255, 0) == 149, "B1 纯绿 (0,255,0) → Y=149（不是 255，所以框是亮线不是纯绿）");
  Check(AiNode::RgbToY(255, 0, 0) == 77, "B2 纯红 → Y=77");
  Check(AiNode::RgbToY(0, 0, 255) == 29, "B3 纯蓝 → Y=29");
  Check(AiNode::RgbToY(255, 255, 255) == 255, "B4 纯白 → Y=255");
  Check(AiNode::RgbToY(0, 0, 0) == 0, "B5 黑 → Y=0");
  Check(AiNode::RgbToY(-10, 300, 0) == AiNode::RgbToY(0, 255, 0), "B6 越界分量被夹到 0/255");
}

// ---------------------------------------------------------------- C
void TestDrawBoxes()
{
  std::cout << "\n===== C. DrawBoxes（NV12 只写 Y 平面）=====" << std::endl;
  const int W = 64;
  const int H = 48;
  const size_t y_size = static_cast<size_t>(W) * H;
  Nv12Frame f(W, H, W);

  // 16x16 框、2 px 线宽：上下边 = 2 行 × 2 条 × 16 = 64；左右边 = (16-4) 行 × 2 × 2 = 48
  std::vector<DetBox> boxes;
  boxes.push_back(MakeBox(8, 8, 16, 16));
  const size_t n = AiNode::DrawBoxes(f.fb, boxes, 2, 149);
  Check(n == 112, "C1 16x16 框 / 2 px 线宽写入 112 像素（64 + 48）");
  Check(f.At(8, 8) == 149 && f.At(23, 8) == 149 && f.At(8, 23) == 149 && f.At(23, 23) == 149,
        "C2 四角命中 y_value");
  Check(f.At(9, 9) == 149, "C3 线宽确实是 2 px（(9,9) 仍在线条上）");
  Check(f.At(10, 10) == 0x80, "C4 线宽不是 3 px（(10,10) 没被写）");
  Check(f.At(16, 16) == 0x80, "C5 框内部未改（空心边框）");
  bool uv_intact = true;
  for (size_t i = y_size; i < f.buf.size(); ++i)
    if (f.buf[i] != 0x80)
      uv_intact = false;
  Check(uv_intact, "C6 U/V 平面一个字节都没动（只写 Y：色度保留原图）");

  // 线宽夹取：<1 → 1，>20 → 20
  f.Clear(0x80);
  const size_t n0 = AiNode::DrawBoxes(f.fb, boxes, 0, 149);
  f.Clear(0x80);
  const size_t n1 = AiNode::DrawBoxes(f.fb, boxes, 1, 149);
  Check(n0 == n1 && n1 > 0, "C7 thickness=0 被夹到 1（与 1 px 结果一致）");

  std::vector<DetBox> big;
  big.push_back(MakeBox(0, 0, 40, 40));
  f.Clear(0x80);
  const size_t n20 = AiNode::DrawBoxes(f.fb, big, 20, 149);
  f.Clear(0x80);
  const size_t n100 = AiNode::DrawBoxes(f.fb, big, 100, 149);
  Check(n20 == n100 && n20 > 0, "C8 thickness 上限夹到 20（100 与 20 结果一致）");
  Check(f.At(20, 20) == 149, "C9 40x40 框 / 20 px 线宽会铺满（线宽夹到框的一半）");

  // 越界裁剪：左上角出界 10 px 的 16x16 框 → 仍有可见的 L 形
  f.Clear(0x80);
  std::vector<DetBox> clipped;
  clipped.push_back(MakeBox(-10, -10, 16, 16));
  const size_t nc = AiNode::DrawBoxes(f.fb, clipped, 1, 200);
  Check(nc > 0 && f.At(0, 0) == 200 && f.At(5, 5) == 200,
        "C10 半出界框按帧边界裁剪后仍绘制（(0,0) 与 (5,5) 命中）");

  // 整框在帧外 / 宽高非法 → 一个字节都不写
  f.Clear(0x80);
  std::vector<DetBox> outside;
  outside.push_back(MakeBox(W + 10, 0, 8, 8));
  outside.push_back(MakeBox(0, H + 10, 8, 8));
  outside.push_back(MakeBox(0, 0, 0, 8));
  outside.push_back(MakeBox(0, 0, 8, -1));
  Check(AiNode::DrawBoxes(f.fb, outside, 2, 200) == 0, "C11 整框在帧外 / 宽高<=0 → 跳过");
  Check(AiNode::DrawBoxes(f.fb, std::vector<DetBox>(), 2, 200) == 0, "C12 空 boxes → 0");

  // 行距按 stride[0]（像素）而不是 width：W=32 但行距 40
  Nv12Frame padded(32, 16, 40);
  std::vector<DetBox> sbox;
  sbox.push_back(MakeBox(4, 4, 8, 8));
  AiNode::DrawBoxes(padded.fb, sbox, 1, 149);
  Check(padded.At(4, 4) == 149 && padded.At(11, 11) == 149,
        "C13 行距按 stride[0]（像素）走：padding 帧上框位置正确");
  Check(padded.At(12, 4) == 0x80, "C14 框右侧未越写（stride 边界没算错）");

  // 非 NV12（BGR888）→ 拒绝绘制（不猜布局）
  FrameBuffer bgr;
  std::vector<uint8_t> bgrbuf(32 * 16 * 3, 0x40);
  bgr.BindMemory(bgrbuf.data(), 32, 16, PixelFormat::FMT_BGR888);
  Check(AiNode::DrawBoxes(bgr, sbox, 2, 149) == 0, "C15 非 NV12 帧 → 不画（返回 0）");
}

// ---------------------------------------------------------------- D
void TestShouldSubmit()
{
  std::cout << "\n===== D. ShouldSubmit（P4 抽帧调度：deadline 累加）=====" << std::endl;
  const uint64_t I = 125000; // 1e6 / target_fps(8)
  uint64_t due = 0;

  Check(AiNode::ShouldSubmit(0, I, &due) && due == I, "D1 首帧立即提交，deadline 推进一个周期");
  Check(!AiNode::ShouldSubmit(30000, I, &due), "D2 周期内被跳过（30 fps 下 33 ms 的帧不等）");
  Check(AiNode::ShouldSubmit(I, I, &due) && due == 2 * I,
        "D3 到点提交，deadline 按 interval 累加（不是 now + interval）");
  Check(!AiNode::ShouldSubmit(I + 1, I, &due), "D4 刚提交过 → 下一帧仍跳过");

  uint64_t zero = 0;
  Check(!AiNode::ShouldSubmit(1000, 0, &zero) && zero == 0, "D5 interval=0 → 恒不提交（防每帧提交 / 除零）");
  Check(!AiNode::ShouldSubmit(1000, I, NULL), "D6 next_due 为空指针 → 安全返回 false");

  // 30 fps 栅格（33333 μs）模拟 20 s = 600 帧：
  //   deadline 累加 → 160 次（8.0 fps）；旧算法 last=now → 150 次（7.5 fps）。
  //   这就是 P4 要修的"抖动"：帧栅格把 125 ms 量化成 133 ms，而 last=now 每帧都吃这个误差。
  uint64_t d_new = 0;
  uint64_t last_old = 0;
  int n_new = 0;
  int n_old = 0;
  for (int i = 0; i < 600; ++i) {
    const uint64_t now = static_cast<uint64_t>(i) * 33333;
    if (AiNode::ShouldSubmit(now, I, &d_new))
      ++n_new;
    if (now == 0 || now - last_old >= I) {
      ++n_old;
      last_old = now;
    }
  }
  Check(n_new == 160, "D7 deadline 累加：20 s 提交 160 次（8.0 fps，长期无漂移）");
  Check(n_old == 150, "D8 旧算法 last=now：同一栅格只有 150 次（7.5 fps）—— 漂移可复现");

  // 长停顿（5 s 没帧 / 引擎长时间拒绝）→ 只补一次并重新对齐，不突发补跑
  uint64_t d2 = 0;
  AiNode::ShouldSubmit(0, I, &d2); // 首帧，due = I
  Check(AiNode::ShouldSubmit(5000000, I, &d2) && d2 == 5000000 + I,
        "D9 长停顿后只补一次，并把 deadline 重新对齐到 now + interval");
  Check(!AiNode::ShouldSubmit(5000001, I, &d2), "D10 重新对齐后下一帧不重复提交（不补跑）");

  // target_fps 变成 30（与源同速）时不需要改算法、也没有魔数容差
  uint64_t d3 = 0;
  int n30 = 0;
  for (int i = 0; i < 600; ++i) {
    const uint64_t now = static_cast<uint64_t>(i) * 33333;
    if (AiNode::ShouldSubmit(now, 33333, &d3))
      ++n30;
  }
  Check(n30 == 600, "D11 target_fps=30（interval=33333）→ 600 帧全提交（无硬编码容差）");
}

// ---------------------------------------------------------------- E
void TestNodeBehaviour()
{
  std::cout << "\n===== E. 节点行为（不起线程、不碰 NPU）=====" << std::endl;

  Check(NodeFactory::getInstance().has_type("ai"), "E1 NodeFactory 已注册 ai");
  std::shared_ptr<PipelineNode> p = NodeFactory::getInstance().create("ai");
  Check(p != nullptr, "E2 NodeFactory::create(\"ai\") 返回对象");
  if (p)
    p->create(9, "probe"); // 只为验证 create() 不崩；不 start()，不碰硬件

  AiNode node;
  node.create(0, "ai");
  node.set_data(R"json({"ai":{"enable":false}})json");
  Check(!node.is_enabled(), "E3 enable=false → is_enabled()==false（纯透传）");
  Check(node.config().target_fps == 8 && node.config().input.width == 640,
        "E4 set_data 后 config() 可读回默认值");

  std::vector<AiReport> out;
  Check(node.drain_reports(&out) == 0 && out.empty(), "E5 没有推理结果时 drain_reports 恒 0");
  Check(node.reports_queued() == 0 && node.reports_dropped() == 0, "E6 上报计数初值 0");

  // 坏配置不拖死链路：保持关闭，原因留在 last_error()（重启前一直是透传）
  AiNode bad;
  bad.create(1, "ai");
  bad.set_data(R"json({"ai":{"enable":true}})json"); // 缺 model
  Check(!bad.is_enabled() && !bad.last_error().empty(),
        "E7 坏配置 → 节点保持关闭且 last_error() 有原因");

  // P4 现状：report 关闭时 drain 仍然恒 0（上报是独立开关，不影响画框）
  AiNode quiet;
  quiet.create(2, "ai");
  quiet.set_data(
      R"json({"ai":{"enable":false,"report":{"enable":false,"min_interval_ms":1000}}})json");
  out.clear();
  Check(!quiet.config().report.enable && quiet.drain_reports(&out) == 0,
        "E8 report.enable=false → 不上报（P4 现状，不影响 draw）");
}

// ---------------------------------------------------------------- F
// M2 跟踪补帧（TrackManager）：IOU 关联 + 速度外推 + 生命周期。
//   全部纯函数断言：不起线程、不碰 NPU/RGA/内存池 —— 与 A~D 段同一套思路。
void TestTrack()
{
  std::cout << "\n===== F. TrackManager（M2 跟踪补帧：IOU 关联 + 外推）=====" << std::endl;

  // ---- IOU（关联的判据，先钉死数值）----
  const DetBox a = MakeBox(100, 100, 100, 200);
  Check(std::fabs(TrackManager::Iou(a, a) - 1.0f) < 1e-6f, "F1 完全重合 IOU=1");
  Check(TrackManager::Iou(a, MakeBox(300, 300, 50, 50)) == 0.0f, "F2 不相交 IOU=0");
  // 交集 50×200=10000，并集 20000+20000-10000=30000 → 1/3
  Check(std::fabs(TrackManager::Iou(a, MakeBox(150, 100, 100, 200)) - 1.0f / 3.0f) < 1e-5f,
        "F3 半重叠 IOU=1/3");
  Check(TrackManager::Iou(MakeBox(0, 0, 0, 10), a) == 0.0f, "F4 零面积框 IOU=0（不除零）");

  AiTrackCfg cfg;
  cfg.enable = true; // 默认关 → 测试里显式开
  TrackManager t1;
  t1.SetCfg(cfg);

  std::vector<DetBox> d1;
  d1.push_back(MakeBox(100, 100, 100, 200));
  t1.Update(d1, 1000);
  std::vector<TrackManager::Sighting> sg;
  Check(t1.size() == 1 && t1.PredictSightings(1000, &sg) == 1 && sg[0].id == 1 &&
            sg[0].x == 100 && sg[0].w == 100,
        "F5 首拍建轨迹：id=1，按检测值原样输出");

  t1.Update(d1, 1125); // 同一位置再检测一次
  sg.clear();
  t1.PredictSightings(1125, &sg);
  Check(t1.size() == 1 && sg.size() == 1 && sg[0].id == 1 && sg[0].x == 100,
        "F6 第二拍同位置：id 稳定、不新增轨迹、不移动");

  // ---- 外推：两拍估速度，两拍之间按时间插值 ----
  //  x: 100 @0 ms → 125 @125 ms（右移 25 px，IOU=0.6 关联上）
  //  vx = 0.6 × (25/125) = 0.12 px/ms
  TrackManager t2;
  t2.SetCfg(cfg);
  std::vector<DetBox> e1;
  e1.push_back(MakeBox(100, 100, 100, 100));
  t2.Update(e1, 0);
  std::vector<DetBox> e2;
  e2.push_back(MakeBox(125, 100, 100, 100));
  t2.Update(e2, 125);
  std::vector<TrackManager::Sighting> s2;
  t2.PredictSightings(187, &s2);
  Check(s2.size() == 1 && s2[0].x == 132 && s2[0].w == 100 && s2[0].h == 100,
        "F7 外推：vx=0.12 px/ms，62 ms → x=132（宽高不变）");

  t2.PredictSightings(2000, &s2);
  Check(s2.size() == 1 && s2[0].x == 185,
        "F8 外推上限 max_predict_ms=500：x 停在 185（不飞出去）");

  // ---- 关联规则：同类别 + IOU 达标才认同一个目标 ----
  TrackManager t3;
  t3.SetCfg(cfg);
  std::vector<DetBox> p1;
  p1.push_back(MakeBox(100, 100, 100, 200, 0.9f, 0)); // person
  t3.Update(p1, 1000);
  std::vector<DetBox> p2;
  p2.push_back(MakeBox(100, 100, 100, 200, 0.9f, 2)); // car，位置完全一样
  t3.Update(p2, 1125);
  Check(t3.size() == 2, "F9 类别不同绝不关联（person + car = 2 条轨迹）");

  TrackManager t4;
  t4.SetCfg(cfg);
  std::vector<DetBox> r1;
  r1.push_back(MakeBox(0, 0, 100, 100));
  t4.Update(r1, 1000);
  std::vector<DetBox> r2;
  r2.push_back(MakeBox(500, 500, 100, 100)); // 完全不相交 → IOU=0 < 0.3
  t4.Update(r2, 1125);
  Check(t4.size() == 2, "F10 不相交 → 新建轨迹（旧轨迹还在 lost 窗口里）");

  // ---- 生命周期：lost_ms=500，超时才删 ----
  std::vector<DetBox> none;
  t4.Update(none, 1400); // 轨迹1 idle=400（留）、轨迹2 idle=275（留）
  const size_t after_400 = t4.size();
  t4.Update(none, 1600); // 轨迹1 idle=600（删）、轨迹2 idle=475（留）
  Check(after_400 == 2 && t4.size() == 1,
        "F11 lost_ms=500：400 ms 保留 / 600 ms 删除");

  // ---- 补帧的核心：这一拍**没检测到**也要继续画（外推）----
  t2.Update(none, 200); // t2 最后一拍是 125，idle=75 < lost
  t2.PredictSightings(200, &s2);
  Check(s2.size() == 1 && s2[0].x == 134,
        "F12 漏检一拍仍外推画框（75 ms → x=134）");

  // ---- min_hits：抑制单帧误检 ----
  AiTrackCfg hits2 = cfg;
  hits2.min_hits = 2;
  TrackManager t5;
  t5.SetCfg(hits2);
  std::vector<DetBox> u1;
  u1.push_back(MakeBox(10, 10, 50, 50));
  t5.Update(u1, 1000);
  std::vector<TrackManager::Sighting> s5;
  t5.PredictSightings(1000, &s5);
  const bool hidden_first = (s5.empty() && t5.size() == 1); // 建了轨迹但还不输出
  t5.Update(u1, 1125);
  t5.PredictSightings(1125, &s5);
  Check(hidden_first && s5.size() == 1,
        "F13 min_hits=2：第一拍不输出、第二拍才输出");

  // ---- 开关 / 容量 ----
  TrackManager t6; // 默认 cfg：enable=false
  t6.SetCfg(AiTrackCfg());
  t6.Update(u1, 1000);
  std::vector<DetBox> out6;
  Check(t6.size() == 0 && t6.Predict(1000, &out6) == 0,
        "F14 track.enable=false → 不建轨迹、不输出（= P3 行为，零开销）");

  AiTrackCfg cap2 = cfg;
  cap2.max_tracks = 2;
  TrackManager t7;
  t7.SetCfg(cap2);
  std::vector<DetBox> many;
  many.push_back(MakeBox(0, 0, 50, 50));
  many.push_back(MakeBox(200, 0, 50, 50));
  many.push_back(MakeBox(400, 0, 50, 50));
  t7.Update(many, 1000);
  Check(t7.size() == 2, "F15 max_tracks=2：3 个不相交检测只建 2 条");

  // ---- 检测顺序颠倒（NMS 输出顺序本来就不稳定）→ ID 必须跟着目标走 ----
  TrackManager t8;
  t8.SetCfg(cfg);
  std::vector<DetBox> o1;
  o1.push_back(MakeBox(0, 0, 100, 100));
  o1.push_back(MakeBox(500, 0, 100, 100));
  t8.Update(o1, 1000);
  std::vector<DetBox> o2;
  o2.push_back(MakeBox(498, 0, 100, 100)); // 第二个目标的下一拍（顺序反了）
  o2.push_back(MakeBox(2, 0, 100, 100));
  t8.Update(o2, 1125);
  std::vector<TrackManager::Sighting> s8;
  t8.PredictSightings(1125, &s8);
  int x_by_id[3] = {-1, -1, -1};
  for (size_t i = 0; i < s8.size(); ++i) {
    if (s8[i].id >= 1 && s8[i].id <= 2)
      x_by_id[s8[i].id] = s8[i].x;
  }
  Check(s8.size() == 2 && x_by_id[1] == 2 && x_by_id[2] == 498,
        "F16 检测顺序颠倒：ID 跟目标走（id1→x=2，id2→x=498）");

  // ---- 画框选择（节点里的那一步，抽成静态函数就是为了能在这里断言）----
  std::vector<DetBox> raw;
  raw.push_back(MakeBox(7, 8, 9, 10));
  std::vector<DetBox> picked;
  AiNode::SelectDrawBoxes(raw, false, t2, 187, &picked);
  Check(picked.size() == 1 && picked[0].x == 7,
        "F17 track=off → 画的坐标就是检测坐标（P3 行为不变）");

  AiNode::SelectDrawBoxes(raw, true, t2, 187, &picked);
  Check(picked.size() == 1 && picked[0].x == 132,
        "F18 track=on → 画外推坐标（132，不是 raw 的 7）");

  TrackManager t9; // 有 enable=true 的配置，但一次 Update 都还没有
  t9.SetCfg(cfg);
  AiNode::SelectDrawBoxes(raw, true, t9, 0, &picked);
  Check(picked.size() == 1 && picked[0].x == 7,
        "F19 track=on 但还没有轨迹 → 退回检测原框（不丢第一帧）");

  // ---- Reset / 换配置：轨迹不许跨"运行"活着（stop→start 会重新数 ID）----
  t8.Reset();
  std::vector<TrackManager::Sighting> s9;
  Check(t8.size() == 0 && t8.PredictSightings(1125, &s9) == 0,
        "F20 Reset() 清空轨迹与输出");

  t8.SetCfg(cfg); // SetCfg 内部 Reset
  Check(t8.size() == 0 && t8.cfg().enable, "F21 SetCfg() 换配置同时清空轨迹");
}

} // namespace

int main()
{
  std::cout << "===== T11 AI（离线：配置 / 亮度 / 画框 / 抽帧调度 / 节点行为）=====" << std::endl;

  TestParseConfig();
  TestRgbToY();
  TestDrawBoxes();
  TestShouldSubmit();
  TestNodeBehaviour();
  TestTrack();

  std::cout << "\n===== 汇总 =====" << std::endl;
  std::cout << "PASS=" << g_pass << "  FAIL=" << g_fail << std::endl;
  if (g_fail == 0)
  {
    std::cout << "T11 AI: ALL PASS" << std::endl;
    return 0;
  }
  std::cout << "T11 AI: FAIL=" << g_fail << std::endl;
  return 1;
}
